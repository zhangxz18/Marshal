#include "rdma-hw-rel-uet-ooo.h"
#include "rdma-hw-rel-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>

namespace ns3 {
NS_OBJECT_ENSURE_REGISTERED(RdmaReliabilityUetOoo);
TypeId RdmaReliabilityUetOoo::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaReliabilityUetOoo")
        .SetParent<RdmaReliabilityRtoEarly>().SetGroupName("PointToPoint");
    return tid;
}
void RdmaReliabilityUetOoo::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    RdmaReliabilityRtoEarly::Initialize(qp, hw);
    m_retxMode = REL_UET_OOO;
    m_rtoNs = 100000; // Old six-scenario policy: initial 100 us plus optional backoff.
    m_highestSentEnd = m_recoveryEnd = 0;
    m_qp = PeekPointer(qp);
    m_recovery = false;
    m_episodes = 0;
    m_minThreshold = std::numeric_limits<double>::max();
    m_maxThreshold = 0;
    m_oooAcks.clear();
    m_oooRetransmitted.clear();
}
uint64_t RdmaReliabilityUetOoo::RtoInterval(uint64_t seq) const {
    if (!m_rdmaHw->m_uet_rto_backoff) return m_rtoNs;
    auto it = m_retransmissionAttempts.find(seq);
    uint32_t shift = it == m_retransmissionAttempts.end() ? 0 : std::min(30u, it->second);
    // Saturate before integer multiplication to avoid overflow.
    return static_cast<uint64_t>(std::min(8e9, std::ldexp(static_cast<double>(m_rtoNs), shift)));
}
bool RdmaReliabilityUetOoo::OnResourceNack(Ptr<RdmaQueuePair> qp,
    uint32_t seq, uint8_t path, uint8_t code, uint32_t attempt) {
    if (code != 0x07 && code != 0x0b) return false;
    auto sent = m_lastSentNs.find(seq);
    auto count = m_retransmissionAttempts.find(seq);
    uint32_t current = count == m_retransmissionAttempts.end() ? 0 : count->second;
    if (sent == m_lastSentNs.end() || current != attempt ||
        !qp->m_ooo_sent_seq.count(seq) || qp->m_sndBitmap.GetBit(seq)) return false;
    // No extra delay: ordinary cwnd gates retransmission. No loss CC callback.
    if (!QueueRetransmission(qp, seq, path, RETX_NACK)) return false;
    m_lastSentNs.erase(seq);
    if (m_rtoEvent.IsRunning()) Simulator::Cancel(m_rtoEvent);
    m_rtoEvent = EventId();
    ArmRto(qp);
    TriggerTransmit(qp);
    return true;
}
bool RdmaReliabilityUetOoo::HasPendingRetransmission() const {
    // Legacy default: early recovery gates sequence range before enqueue;
    // other recovery checks inflight at send time. Optional strict mode
    // also checks inflight during early recovery. No snd_una exception.
    if (!m_rdmaHw->m_uet_retx_cwnd_check && m_recovery &&
        !m_pendingRetransmissions.empty()) return true;
    return !m_pendingRetransmissions.empty() && m_qp &&
        m_qp->GetTotalInflight() < m_qp->GetWin();
}

void RdmaReliabilityUetOoo::DetectEarlyLoss(Ptr<RdmaQueuePair> qp, uint64_t seq) {
    m_oooAcks.insert(seq);
    m_oooAcks.erase(m_oooAcks.begin(), m_oooAcks.lower_bound(qp->snd_una));
    m_oooRetransmitted.erase(seq);
    if (m_recovery && qp->snd_una >= m_recoveryEnd) m_recovery = false;
    if (m_lastSentNs.empty()) return;
    const uint64_t mtu = std::max(1u, m_rdmaHw->m_mtu);
    // One QP = one PDC = one CCC. avg_tx_pkt_size uses configured MTU.
    const double maxwnd = qp->HasNscc() ? qp->Nscc().m_max_wnd :
        std::max<double>(mtu, 1.5 * qp->m_max_rate.GetBitRate() * qp->m_baseRtt / 8e9);
    const uint64_t thresholdBytes = std::max<uint64_t>(
        std::min<uint64_t>(m_rdmaHw->m_uet_loss_retx_factor * qp->GetWin(), maxwnd),
        static_cast<uint64_t>(m_rdmaHw->m_uet_min_retx_pkts) * mtu);
    const uint64_t threshold = thresholdBytes / mtu;
    m_minThreshold = std::min(m_minThreshold, static_cast<double>(threshold));
    m_maxThreshold = std::max(m_maxThreshold, static_cast<double>(threshold));
    if (!m_recovery) {
        if (m_oooAcks.size() < threshold || !m_pendingRetransmissions.empty()) return;
        m_recovery = true;
        m_recoveryEnd = m_highestSentEnd;
        ++m_episodes;
    }
    bool queued = false;
    // Exclusive end: byte representation of Sleek's next original PSN.
    const uint64_t windowEnd = qp->snd_una + (qp->GetWin() / mtu) * mtu;
    for (const auto& packet : m_lastSentNs) {
        if (packet.first >= m_recoveryEnd || packet.first >= windowEnd) break;
        if (!m_oooRetransmitted.count(packet.first))
            queued |= QueueRetransmission(qp, packet.first,
                qp->m_sndBitmap.GetPathId(packet.first), RETX_EARLY, seq);
    }
    if (queued) {
        if (m_printEvents)
            std::cout << "[UET_RECOVERY] ooo_count=" << m_oooAcks.size()
                      << " threshold_pkts=" << threshold << " cwnd_bytes=" << qp->GetWin() << std::endl;
        TriggerTransmit(qp);
    }
}
uint32_t RdmaReliabilityUetOoo::OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq, uint8_t path) {
    auto it = m_nextSendReasons.find(seq);
    if (it == m_nextSendReasons.end())
        m_highestSentEnd = std::max(m_highestSentEnd,
            std::min(qp->GetSendLimit(), seq + std::max(1u, m_rdmaHw->m_mtu)));
    if (it != m_nextSendReasons.end() && it->second == RETX_EARLY)
        m_oooRetransmitted.insert(seq);
    auto attempt = RdmaReliabilityRtoEarly::OnPacketSent(qp, seq, path);
    return attempt;
}
void RdmaReliabilityUetOoo::OnFlowComplete(Ptr<RdmaQueuePair> qp) {
    std::cout << "[UET_SUMMARY] implementation=sleek_range initial_rto_ns=" << m_rtoNs
              << " episodes=" << m_episodes
              << " min_threshold_pkts=" << (m_maxThreshold ? m_minThreshold : 0)
              << " max_threshold_pkts=" << m_maxThreshold << std::endl;
    RdmaReliabilityRtoEarly::OnFlowComplete(qp);
    m_qp = nullptr;
    m_oooAcks.clear();
    m_oooRetransmitted.clear();
}
REGISTER_RELIABILITY_ALGORITHM(REL_UET_OOO, RdmaReliabilityUetOoo);
}
