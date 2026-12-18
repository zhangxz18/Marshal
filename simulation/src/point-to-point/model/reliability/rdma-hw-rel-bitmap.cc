#include "rdma-hw-rel-bitmap.h"
#include "rdma-hw-rel-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>
#include <ns3/log.h>
#include <iostream>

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

void RdmaReliabilityBitmap::OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq,
                                          uint8_t path_id) {
    // Track path ID in bitmap for multipath support
        qp->m_sndBitmap.SetPathId(seq, path_id);
}

bool RdmaReliabilityBitmap::ShouldRetransmit(Ptr<RdmaQueuePair> qp, uint64_t seq) {
    if (m_retxMode == 0) {
        // Go-back-N: retransmit all from snd_una
        return true;
    }
    // Selective repeat: skip already-ACKed packets
    return !qp->m_sndBitmap.GetBit(seq);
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
