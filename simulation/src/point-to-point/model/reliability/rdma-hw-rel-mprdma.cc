#include "rdma-hw-rel-mprdma.h"
#include "rdma-hw-rel-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>
#include <algorithm>
#include <iostream>

namespace ns3 {
NS_OBJECT_ENSURE_REGISTERED(RdmaReliabilityMprdma);
TypeId RdmaReliabilityMprdma::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaReliabilityMprdma")
        .SetParent<RdmaReliabilityRtoEarly>().SetGroupName("PointToPoint");
    return tid;
}
void RdmaReliabilityMprdma::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    RdmaReliabilityRtoEarly::Initialize(qp, hw);
    m_retxMode = REL_MPRDMA_RECOVERY;
    m_thresholdPkts = hw->m_mprdma_recovery_threshold_pkts;
    m_qp = PeekPointer(qp);
    m_recovery = false;
    m_highestSentEnd = m_recoveryEnd = m_highestAck = 0;
    m_episodes = m_tailTriggered = 0;
    m_todo.clear();
    m_tailAttempted.clear();
}
bool RdmaReliabilityMprdma::HasPendingRetransmission() const {
    return !m_pendingRetransmissions.empty() && m_qp &&
        m_qp->GetTotalInflight() < m_qp->GetWin();
}
uint32_t RdmaReliabilityMprdma::OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq, uint8_t path) {
    m_highestSentEnd = std::max(m_highestSentEnd,
        std::min(qp->GetSendLimit(), seq + std::max(1u, m_rdmaHw->m_mtu)));
    return RdmaReliabilityRtoEarly::OnPacketSent(qp, seq, path);
}
void RdmaReliabilityMprdma::DetectEarlyLoss(Ptr<RdmaQueuePair> qp, uint64_t seq) {
    m_highestAck = std::max(m_highestAck, seq);
    m_todo.erase(seq);
    m_tailAttempted.erase(seq);
    if (m_recovery && qp->snd_una >= m_recoveryEnd) {
        m_recovery = false;
        m_todo.clear();
    }
    uint64_t mtu = std::max(1u, m_rdmaHw->m_mtu);
    if (!m_recovery && !m_lastSentNs.empty() && m_highestAck > qp->snd_una &&
        (m_highestAck - qp->snd_una) / mtu > m_thresholdPkts) {
        m_recovery = true;
        m_recoveryEnd = m_highestSentEnd;
        ++m_episodes;
        for (const auto& packet : m_lastSentNs) {
            m_todo.insert(packet.first);
            qp->m_ooo_sent_seq.erase(packet.first); // declared lost, no longer in CC flight
        }
    }
    // One newly received, non-pruned ACK clocks at most one recovery packet.
    if (qp->Mprdma().m_last_ack_was_late || qp->GetTotalInflight() >= qp->GetWin()) return;
    uint8_t path = qp->Mprdma().m_last_acked_pathid;
    if (m_recovery) {
        while (!m_todo.empty()) {
            uint64_t candidate = *m_todo.begin();
            m_todo.erase(m_todo.begin());
            if (QueueRetransmission(qp, candidate, path, RETX_EARLY, seq)) {
                TriggerTransmit(qp);
                break;
            }
        }
    } else if (m_highestSentEnd >= qp->GetSendLimit()) {
        // FUSO-inspired tail recovery: use available ACK-clock credit when
        // no new data remains. Probe each outstanding PSN once, then use RTO.
        for (const auto& packet : m_lastSentNs) {
            if (m_tailAttempted.count(packet.first) || WasRetransmitted(packet.first)) continue;
            if (QueueRetransmission(qp, packet.first, path, RETX_EARLY, seq)) {
                m_tailAttempted.insert(packet.first);
                ++m_tailTriggered;
                TriggerTransmit(qp);
                break;
            }
        }
    }
}
void RdmaReliabilityMprdma::HandleRto(Ptr<RdmaQueuePair> qp) {
    m_rtoEvent = EventId();
    uint64_t now = Simulator::Now().GetNanoSeconds();
    bool expired = false;
    for (const auto& packet : m_lastSentNs)
        if (now >= packet.second + m_rtoNs) { expired = true; break; }
    if (!expired) { ArmRto(qp); return; }
    // Paper fallback: a timeout restarts all outstanding, unacknowledged PSNs.
    m_recovery = true;
    m_recoveryEnd = m_highestSentEnd;
    m_todo.clear();
    for (const auto& packet : m_lastSentNs)
        QueueRetransmission(qp, packet.first, qp->Mprdma().m_last_acked_pathid, RETX_RTO);
    m_lastSentNs.clear(); // timers restart only as replacements actually leave
    TriggerTransmit(qp);
}
void RdmaReliabilityMprdma::OnFlowComplete(Ptr<RdmaQueuePair> qp) {
    std::cout << "[MPRDMA_RECOVERY_SUMMARY] episodes=" << m_episodes
              << " tail_triggered=" << m_tailTriggered << std::endl;
    RdmaReliabilityRtoEarly::OnFlowComplete(qp);
    m_qp = nullptr;
    m_todo.clear();
    m_tailAttempted.clear();
}
REGISTER_RELIABILITY_ALGORITHM(REL_MPRDMA_RECOVERY, RdmaReliabilityMprdma);
}
