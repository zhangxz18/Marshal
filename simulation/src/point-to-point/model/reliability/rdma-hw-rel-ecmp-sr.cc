#include "rdma-hw-rel-ecmp-sr.h"
#include "rdma-hw-rel-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>
#include <algorithm>
#include <cmath>
#include <iostream>

namespace ns3 {
NS_OBJECT_ENSURE_REGISTERED(RdmaReliabilityEcmpSr);
TypeId RdmaReliabilityEcmpSr::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaReliabilityEcmpSr")
        .SetParent<RdmaReliabilityRtoEarly>().SetGroupName("PointToPoint");
    return tid;
}
void RdmaReliabilityEcmpSr::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    RdmaReliabilityRtoEarly::Initialize(qp, hw);
    m_retxMode = REL_ECMP_SR;
    m_rtoNs = 320000; // User-selected fixed timeout, not the IRN two-tier policy.
    m_qp = PeekPointer(qp);
    const uint64_t mtu = std::max(1u, hw->m_mtu);
    const double bdp = qp->m_max_rate.GetBitRate() * (qp->m_baseRtt / 8e9);
    m_bdpBytes = std::max<uint64_t>(1, std::ceil(bdp / mtu)) * mtu;
    m_recovery = false;
    m_highestAck = m_highestSentEnd = m_recoveryEnd = 0;
    m_recoveryQueued.clear();
}
bool RdmaReliabilityEcmpSr::BlocksNewData() const {
    return !m_pendingRetransmissions.empty() ||
        (m_qp && m_qp->snd_nxt >= m_qp->snd_una &&
         m_qp->snd_nxt - m_qp->snd_una >= m_bdpBytes);
}
uint32_t RdmaReliabilityEcmpSr::OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq, uint8_t path) {
    if (!m_nextSendReasons.count(seq))
        m_highestSentEnd = std::max(m_highestSentEnd,
            std::min(qp->GetSendLimit(), seq + std::max(1u, m_rdmaHw->m_mtu)));
    uint32_t attempt = RdmaReliabilityRtoEarly::OnPacketSent(qp, seq, path);
    Simulator::Cancel(m_rtoEvent);
    m_rtoEvent = EventId();
    ArmRto(qp);
    return attempt;
}
void RdmaReliabilityEcmpSr::OnAckReceived(Ptr<RdmaQueuePair> qp, uint32_t seq, uint8_t path) {
    RdmaReliabilityRtoEarly::OnAckReceived(qp, seq, path);
    Simulator::Cancel(m_rtoEvent);
    m_rtoEvent = EventId();
    ArmRto(qp);
}
void RdmaReliabilityEcmpSr::QueueHoles(Ptr<RdmaQueuePair> qp) {
    // One retransmission per PSN per recovery pass. Higher ACKs must not
    // repeatedly retransmit an already in-flight replacement.
    for (const auto& packet : m_lastSentNs) {
        if (packet.first >= m_highestAck) break;
        if (!m_recoveryQueued.count(packet.first) &&
            QueueRetransmission(qp, packet.first, qp->m_sndBitmap.GetPathId(packet.first),
                                RETX_EARLY, m_highestAck))
            m_recoveryQueued.insert(packet.first);
    }
    if (HasPendingRetransmission()) TriggerTransmit(qp);
}
void RdmaReliabilityEcmpSr::DetectEarlyLoss(Ptr<RdmaQueuePair> qp, uint64_t seq) {
    m_highestAck = std::max(m_highestAck, seq);
    if (m_recovery && qp->snd_una >= m_recoveryEnd) {
        m_recovery = false;
        m_recoveryQueued.clear();
    }
    if (m_lastSentNs.empty() || m_highestAck <= m_lastSentNs.begin()->first) return;
    if (!m_recovery) {
        m_recovery = true;
        m_recoveryEnd = m_highestSentEnd;
    }
    QueueHoles(qp);
}
void RdmaReliabilityEcmpSr::ArmRto(Ptr<RdmaQueuePair> qp) {
    if (m_rtoEvent.IsRunning() || m_lastSentNs.empty()) return;
    auto it = m_lastSentNs.begin();
    if (m_pendingRetransmissions.count(it->first)) return;
    uint64_t now = Simulator::Now().GetNanoSeconds();
    uint64_t due = it->second + m_rtoNs;
    m_rtoEvent = Simulator::Schedule(NanoSeconds(due > now ? due - now : 0),
        &RdmaReliabilityEcmpSr::HandleRto, this, qp);
}
void RdmaReliabilityEcmpSr::HandleRto(Ptr<RdmaQueuePair> qp) {
    m_rtoEvent = EventId();
    if (m_lastSentNs.empty()) return;
    auto it = m_lastSentNs.begin();
    if (m_pendingRetransmissions.count(it->first)) return;
    if (Simulator::Now().GetNanoSeconds() < it->second + m_rtoNs) {
        ArmRto(qp);
        return;
    }
    // Restart recovery: timeout provides evidence for the first missing PSN,
    // including a tail packet with no higher SACK. Other holes require SACK.
    m_recovery = true;
    m_recoveryEnd = m_highestSentEnd;
    m_recoveryQueued.clear();
    for (const auto& pending : m_pendingRetransmissions)
        m_recoveryQueued.insert(pending.first);
    if (QueueRetransmission(qp, it->first, qp->m_sndBitmap.GetPathId(it->first), RETX_RTO))
        m_recoveryQueued.insert(it->first);
    QueueHoles(qp);
}
void RdmaReliabilityEcmpSr::OnFlowComplete(Ptr<RdmaQueuePair> qp) {
    std::cout << "[IRN_SUMMARY] rto_ns=" << m_rtoNs << " bdp_bytes=" << m_bdpBytes << std::endl;
    RdmaReliabilityRtoEarly::OnFlowComplete(qp);
    m_qp = nullptr;
    m_recoveryQueued.clear();
}
REGISTER_RELIABILITY_ALGORITHM(REL_ECMP_SR, RdmaReliabilityEcmpSr);
}
