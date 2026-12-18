#include "rdma-hw-rel-bitmap.h"
#include "rdma-hw-rel-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>
#include <ns3/log.h>
#include <iostream>
#include <algorithm>
#include <limits>

// #define PRINT_OOO_SENDER
#define OOO_PRINT_INTERVAL_NS 20000  // 20us

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaReliabilityBitmap");
NS_OBJECT_ENSURE_REGISTERED(RdmaReliabilityBitmap);

TypeId RdmaReliabilityBitmap::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaReliabilityBitmap")
        .SetParent<RdmaReliability>()
        .SetGroupName("PointToPoint");
    return tid;
}

void RdmaReliabilityBitmap::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    m_rdmaHw = hw;
    m_retxMode = qp->m_ooo_retx_mode;
    m_lastPrintTime = 0;
    m_maxOooDegree = 0;
    m_fixedBufferMode = hw->m_rx_reliability_mode == 1;
    m_rtoNs = 10 * std::max<uint64_t>(1, qp->m_baseRtt);
    m_lastSentNs.clear();
    m_pendingRetransmissions.clear();
}

void RdmaReliabilityBitmap::OnAckReceived(Ptr<RdmaQueuePair> qp, uint32_t seq,
                                           uint8_t path_id) {
    // Moved from RdmaHw::ReceiveAck OOO bitmap ACK processing
    // ACK: seq is the PSN of the received packet
    if (!qp->m_sndBitmap.GetBit(seq) && qp->HasFpcc()) {
        // Increment per-path total_acked counter (for CC eject rate calculation)
        bool ignore_for_cc = qp->ShouldIgnoreAckForFpcc(seq, false, path_id);
        qp->AccountFpccDataAck(path_id, ignore_for_cc);
    }
    qp->m_sndBitmap.SetBit(seq);
    uint64_t newBase = qp->m_sndBitmap.AdvanceBase();
    if (newBase > qp->snd_una) {
        qp->snd_una = newBase;
    }
    qp->NoteFpccAckProgress();
    qp->m_ooo_sent_seq.erase(seq);
    qp->m_ooo_sent_seq.erase(qp->m_ooo_sent_seq.begin(),
                             qp->m_ooo_sent_seq.lower_bound(qp->snd_una));
    if (m_fixedBufferMode) {
        m_lastSentNs.erase(seq);
        m_pendingRetransmissions.erase(seq);
    }

#ifdef PRINT_OOO_SENDER
    // Track max OOO degree and print every 20us
    uint32_t ooo = GetOooDegree(qp);
    if (ooo > m_maxOooDegree) {
        m_maxOooDegree = ooo;
    }
    uint64_t now = Simulator::Now().GetNanoSeconds();
    if (now - m_lastPrintTime >= OOO_PRINT_INTERVAL_NS) {
        std::cout << "[RECV_OOO] " << Simulator::Now().GetTimeStep()
                  << " Node" << m_rdmaHw->m_node->GetId()
                  << " OOO: " << *qp
                  << " max_ooo_degree=" << m_maxOooDegree << "pkts"
                  << std::endl;
        m_maxOooDegree = 0;
        m_lastPrintTime = now;
    }
#endif
}

uint32_t RdmaReliabilityBitmap::GetOooDegree(Ptr<RdmaQueuePair> qp) {
    return qp->m_sndBitmap.GetHighestSetBitIndex();
}

void RdmaReliabilityBitmap::OnNackReceived(Ptr<RdmaQueuePair> qp, uint32_t seq,
                                            uint8_t path_id) {
    if (m_fixedBufferMode) {
        if (qp->m_sndBitmap.GetBit(seq)) {
            return;
        }
        // The receiver explicitly reports that this transmission was dropped.
        // Remove the old attempt from inflight and queue exactly this PSN. The
        // retransmission is added back to inflight by OnPacketSent().
        qp->m_ooo_sent_seq.erase(seq);
        m_lastSentNs.erase(seq);
        m_pendingRetransmissions[seq] = path_id;
        return;
    }
    // Moved from RdmaHw::RecoverQueue
    if (m_retxMode == 0) {
        // Go-back-N: reset snd_nxt to snd_una, retransmit everything
        qp->snd_nxt = qp->snd_una;
        qp->m_ooo_sent_seq.clear();
    } else {
        qp->m_ooo_sent_seq.erase(seq);
    }
    // Selective repeat (mode 1): don't reset snd_nxt.
    // ShouldRetransmit will skip already-ACKed packets.
}

uint32_t RdmaReliabilityBitmap::OnPacketSent(Ptr<RdmaQueuePair> qp,
                                              uint64_t seq,
                                              uint8_t path_id) {
    // Track path ID in bitmap for multipath support
    qp->m_sndBitmap.SetPathId(seq, path_id);
    if (m_fixedBufferMode) {
        m_pendingRetransmissions.erase(seq);
        m_lastSentNs[seq] = Simulator::Now().GetNanoSeconds();
        if (!m_rtoEvent.IsRunning()) {
            ArmRto(qp);
        }
    }
    return 0;
}

bool RdmaReliabilityBitmap::ShouldRetransmit(Ptr<RdmaQueuePair> qp, uint64_t seq) {
    if (m_retxMode == 0) {
        // Go-back-N: retransmit all from snd_una
        return true;
    }
    // Selective repeat: skip already-ACKed packets
    return !qp->m_sndBitmap.GetBit(seq);
}

bool
RdmaReliabilityBitmap::HasPendingRetransmission() const {
    return m_fixedBufferMode && !m_pendingRetransmissions.empty();
}

bool
RdmaReliabilityBitmap::TakePendingRetransmission(Ptr<RdmaQueuePair> qp,
                                                  uint64_t& seq,
                                                  uint8_t& path_id) {
    while (!m_pendingRetransmissions.empty()) {
        auto it = m_pendingRetransmissions.begin();
        seq = it->first;
        path_id = it->second;
        m_pendingRetransmissions.erase(it);
        if (!qp->m_sndBitmap.GetBit(seq) && seq < qp->GetSendLimit()) {
            return true;
        }
    }
    return false;
}

void
RdmaReliabilityBitmap::ArmRto(Ptr<RdmaQueuePair> qp) {
    if (!m_fixedBufferMode) {
        return;
    }
    if (m_rtoEvent.IsRunning()) {
        return;
    }
    if (m_lastSentNs.empty()) {
        return;
    }

    uint64_t earliestDeadline = std::numeric_limits<uint64_t>::max();
    for (const auto& packet : m_lastSentNs) {
        earliestDeadline =
            std::min(earliestDeadline, packet.second + m_rtoNs);
    }
    uint64_t now = Simulator::Now().GetNanoSeconds();
    uint64_t delay = earliestDeadline > now ? earliestDeadline - now : 0;
    m_rtoEvent = Simulator::Schedule(NanoSeconds(delay),
                                     &RdmaReliabilityBitmap::HandleRto,
                                     this, qp);
}

void
RdmaReliabilityBitmap::HandleRto(Ptr<RdmaQueuePair> qp) {
    if (!m_fixedBufferMode) {
        return;
    }
    // The callback's EventId may still report itself as running while this
    // method executes. Clear it before arming the next earliest deadline.
    m_rtoEvent = EventId();
    uint64_t now = Simulator::Now().GetNanoSeconds();
    auto it = m_lastSentNs.begin();
    while (it != m_lastSentNs.end()) {
        uint64_t seq = it->first;
        if (qp->m_sndBitmap.GetBit(seq)) {
            it = m_lastSentNs.erase(it);
            continue;
        }
        if (now >= it->second + m_rtoNs) {
            uint8_t pathId = qp->m_sndBitmap.GetPathId(seq);
            qp->m_ooo_sent_seq.erase(seq);
            m_pendingRetransmissions[seq] = pathId;
            it = m_lastSentNs.erase(it);
            continue;
        }
        ++it;
    }
    ArmRto(qp);
    if (!m_pendingRetransmissions.empty()) {
        uint32_t nicIdx = m_rdmaHw->GetNicIdxOfQp(qp);
        m_rdmaHw->m_nic[nicIdx].dev->TriggerTransmit();
    }
}

void
RdmaReliabilityBitmap::OnFlowComplete(Ptr<RdmaQueuePair> qp) {
    if (m_rtoEvent.IsRunning()) {
        Simulator::Cancel(m_rtoEvent);
    }
    m_lastSentNs.clear();
    m_pendingRetransmissions.clear();
}

// Register for both go-back-N (mode 0) and selective repeat (mode 1)
REGISTER_RELIABILITY_ALGORITHM(0, RdmaReliabilityBitmap);

// Also register for mode 1 with a unique registrar name
static struct RdmaReliabilityBitmapSelectiveRegistrar {
    RdmaReliabilityBitmapSelectiveRegistrar() {
        RdmaReliabilityFactory::GetInstance().Register(
            1, "RdmaReliabilityBitmap",
            []() -> Ptr<RdmaReliability> { return CreateObject<RdmaReliabilityBitmap>(); });
    }
} g_RdmaReliabilityBitmapSelectiveRegistrar;

} // namespace ns3
