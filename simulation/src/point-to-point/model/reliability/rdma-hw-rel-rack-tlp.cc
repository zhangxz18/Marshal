#include "rdma-hw-rel-rack-tlp.h"
#include "rdma-hw-rel-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>
#include <ns3/log.h>
#include <ns3/abort.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <iostream>

namespace ns3 {
NS_OBJECT_ENSURE_REGISTERED(RdmaReliabilityRackTlp);
NS_OBJECT_ENSURE_REGISTERED(RdmaReliabilityRtoOnly);

TypeId RdmaReliabilityRackTlp::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaReliabilityRackTlp")
        .SetParent<RdmaReliabilityRtoEarly>().SetGroupName("PointToPoint");
    return tid;
}

void RdmaReliabilityRackTlp::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    RdmaReliabilityRtoEarly::Initialize(qp, hw);
    m_retxMode = hw->m_ooo_retx_mode;
    m_perPath = m_retxMode == 4;
    // Falcon's paper leaves RTO selection to the adaptive engine, without a
    // fixed numeric value. Use the selected 320us fallback for mode 4; retain
    // RTT-scaled RTO for the generic connection-level RACK mode (3).
    if (m_perPath) m_rtoNs = 320000;
    m_qp = PeekPointer(qp);
    m_scopes.resize(m_perPath ? qp->m_num_paths : 1);
    for (auto& scope : m_scopes) {
        scope.rtt = scope.minRtt = scope.srtt = std::max<uint64_t>(1, qp->m_baseRtt);
        scope.activity = Simulator::Now().GetNanoSeconds();
    }
}

bool RdmaReliabilityRackTlp::HasPendingRetransmission() const {
    if (m_pendingRetransmissions.empty()) return false;
    if (!m_rdmaHw->m_falcon_nic_cc || !m_qp || m_qp->m_cc_mode != CC_MODE_FALCON) return true;
    return m_qp->GetTotalInflight() < m_qp->GetWin() ||
           m_pendingRetransmissions.begin()->first == m_qp->snd_una;
}

unsigned RdmaReliabilityRackTlp::ScopeId(uint8_t path) const {
    unsigned id = m_perPath ? path : 0;
    NS_ABORT_MSG_IF(id >= m_scopes.size(), "RACK path outside configured scope array");
    return id;
}

void RdmaReliabilityRackTlp::OnAckReceived(Ptr<RdmaQueuePair> qp,
                                           uint32_t seq, uint8_t path) {
    auto sent = m_lastSentNs.find(seq);
    bool newly = !qp->m_sndBitmap.GetBit(seq);
    // Use the packet's data path, never the reverse ACK routing path.
    unsigned id = ScopeId(qp->m_sndBitmap.GetPathId(seq));
    Scope& s = m_scopes[id];
    uint64_t now = Simulator::Now().GetNanoSeconds();
    if (newly) {
        s.activity = now;
        if (s.probeOutstanding && s.probeSeq == seq) s.probeOutstanding = false;
        if (sent != m_lastSentNs.end()) {
            uint64_t sample = now - sent->second;
            auto attempt = m_retransmissionAttempts.find(seq);
            bool retransmitted = attempt != m_retransmissionAttempts.end() && attempt->second > 0;
            // With no echoed transmission identity, any ACK after an actual
            // retransmission is ambiguous. The optional conservative policy
            // rejects all such timing/witness samples, not the ACK itself.
            // Default: preserve the existing min-RTT plausibility heuristic.
            bool accepted = !retransmitted ||
                (!m_rdmaHw->m_rack_ignore_retx_ack_samples && sample >= s.minRtt);
            if (m_printEvents) {
                std::cout << "[RACK_ACK_SAMPLE] scope=" << id << " seq=" << seq
                          << " retransmitted=" << retransmitted << " accepted=" << accepted
                          << " sample_ns=" << sample << " min_rtt_ns=" << s.minRtt
                          << " ignore_retx=" << m_rdmaHw->m_rack_ignore_retx_ack_samples
                          << std::endl;
            }
            if (accepted) {
                s.rtt = std::max<uint64_t>(1, sample);
                if (!retransmitted) s.minRtt = std::min(s.minRtt, s.rtt);
                s.srtt = (7 * s.srtt + s.rtt) / 8;
                if (!s.delivered || sent->second > s.deliveredTx ||
                    (sent->second == s.deliveredTx && seq > s.deliveredSeq)) {
                    s.delivered = true;
                    s.deliveredTx = sent->second;
                    s.deliveredSeq = seq;
                    s.deliveredPath = qp->m_sndBitmap.GetPathId(seq);
                }
            }
        }
    }
    RdmaReliabilityRtoEarly::OnAckReceived(qp, seq, path);
    if (newly) Refresh(qp, id, true);
}

uint32_t RdmaReliabilityRackTlp::OnPacketSent(Ptr<RdmaQueuePair> qp,
                                              uint64_t seq, uint8_t path) {
    unsigned id = ScopeId(path);
    uint32_t attempt = RdmaReliabilityRtoEarly::OnPacketSent(qp, seq, path);
    if (attempt == 0) m_scopes[id].activity = Simulator::Now().GetNanoSeconds();
    // Do not recursively trigger NIC transmission from packet construction.
    Refresh(qp, id, false);
    return attempt;
}

void RdmaReliabilityRackTlp::Refresh(Ptr<RdmaQueuePair> qp, unsigned id, bool detect) {
    Scope& s = m_scopes[id];
    Simulator::Cancel(s.rackTimer);
    Simulator::Cancel(s.tlpTimer);
    s.rackTimer = EventId();
    s.tlpTimer = EventId();
    uint64_t now = Simulator::Now().GetNanoSeconds();
    uint64_t reo = std::min<uint64_t>(s.srtt, static_cast<uint64_t>(
        std::ceil(m_rdmaHw->m_rack_reo_wnd_rtt_factor * s.minRtt)));
    uint64_t rackDeadline = 0, earliestRto = std::numeric_limits<uint64_t>::max();
    bool queued = false, hasPending = false, hasOutstanding = false;
    for (const auto& entry : m_pendingRetransmissions) {
        if (ScopeId(entry.second.pathId) == id) hasPending = true;
    }
    for (const auto& entry : m_lastSentNs) {
        uint64_t seq = entry.first;
        if (ScopeId(qp->m_sndBitmap.GetPathId(seq)) != id || qp->m_sndBitmap.GetBit(seq)) continue;
        if (m_pendingRetransmissions.count(seq)) continue;
        hasOutstanding = true;
        earliestRto = std::min(earliestRto, entry.second + m_rtoNs);
        bool before = s.delivered && (entry.second < s.deliveredTx ||
            (entry.second == s.deliveredTx && seq < s.deliveredSeq));
        if (!before) continue;
        uint64_t deadline = entry.second + s.rtt + reo;
        if (detect && now >= deadline) {
            bool added = QueueRetransmission(qp, seq, qp->m_sndBitmap.GetPathId(seq), RETX_RACK);
            queued |= added;
            if (added && m_printEvents) {
                std::cout << "[RACK_EVENT] now_ns=" << now << " scope=" << id
                          << " seq=" << seq << " tx_ns=" << entry.second
                          << " path=" << static_cast<unsigned>(qp->m_sndBitmap.GetPathId(seq))
                          << " witness_seq=" << s.deliveredSeq << " witness_tx_ns=" << s.deliveredTx
                          << " witness_path=" << static_cast<unsigned>(s.deliveredPath)
                          << " rtt_ns=" << s.rtt << " reo_ns=" << reo << std::endl;
            }
            if (s.probeOutstanding && s.probeSeq == seq) s.probeOutstanding = false;
        } else {
            // RFC 8985's reordering timer waits for all eligible candidates
            // in this scan (maximum remaining time), with ACK-triggered scans
            // still recovering individually expired packets earlier.
            rackDeadline = std::max(rackDeadline, std::max(now + 1, deadline));
        }
    }
    if (rackDeadline) {
        s.rackTimer = Simulator::Schedule(NanoSeconds(rackDeadline - now),
            &RdmaReliabilityRackTlp::RackTimeout, this, qp, id);
    } else if (hasOutstanding && !queued && !hasPending && !s.probeOutstanding) {
        uint64_t pto = std::max<uint64_t>(1, static_cast<uint64_t>(
            std::ceil(m_rdmaHw->m_tlp_pto_rtt_factor * s.srtt)));
        uint64_t deadline = s.activity + pto;
        // The per-packet fallback timer already handles the earlier RTO.
        if (deadline < earliestRto) {
            s.tlpTimer = Simulator::Schedule(NanoSeconds(deadline > now ? deadline - now : 1),
                &RdmaReliabilityRackTlp::TlpTimeout, this, qp, id);
        }
    }
    if (queued) TriggerTransmit(qp);
}

void RdmaReliabilityRackTlp::RackTimeout(Ptr<RdmaQueuePair> qp, unsigned id) {
    m_scopes[id].rackTimer = EventId();
    Refresh(qp, id, true);
}

void RdmaReliabilityRackTlp::TlpTimeout(Ptr<RdmaQueuePair> qp, unsigned id) {
    Scope& s = m_scopes[id];
    s.tlpTimer = EventId();
    if (s.probeOutstanding) return;
    // Falcon paper section 4.1: probe the lowest unacknowledged PSN.
    for (const auto& entry : m_lastSentNs) {
        uint64_t seq = entry.first;
        uint8_t path = qp->m_sndBitmap.GetPathId(seq);
        if (ScopeId(path) != id || qp->m_sndBitmap.GetBit(seq) || m_pendingRetransmissions.count(seq)) continue;
        if (QueueRetransmission(qp, seq, path, RETX_TLP)) {
            s.probeOutstanding = true;
            s.probeSeq = seq;
            TriggerTransmit(qp);
        }
        return;
    }
}

void RdmaReliabilityRackTlp::HandleRto(Ptr<RdmaQueuePair> qp) {
    // Only a real expiration starts a new episode in the affected scope.
    // A stale shared timer (after ACK/retransmission) must not permit a
    // second outstanding TLP or reset other paths' probe state.
    uint64_t now = Simulator::Now().GetNanoSeconds();
    for (const auto& packet : m_lastSentNs) {
        if (!qp->m_sndBitmap.GetBit(packet.first) &&
            !m_pendingRetransmissions.count(packet.first) &&
            now >= packet.second + m_rtoNs) {
            Scope& s = m_scopes[ScopeId(qp->m_sndBitmap.GetPathId(packet.first))];
            s.probeOutstanding = false;
            Simulator::Cancel(s.tlpTimer);
        }
    }
    RdmaReliabilityRtoEarly::HandleRto(qp);
    for (unsigned i = 0; i < m_scopes.size(); ++i) Refresh(qp, i, false);
}

void RdmaReliabilityRackTlp::OnFlowComplete(Ptr<RdmaQueuePair> qp) {
    for (auto& s : m_scopes) {
        Simulator::Cancel(s.rackTimer);
        Simulator::Cancel(s.tlpTimer);
    }
    RdmaReliabilityRtoEarly::OnFlowComplete(qp);
    m_qp = nullptr;
}

TypeId RdmaReliabilityRtoOnly::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaReliabilityRtoOnly")
        .SetParent<RdmaReliabilityRtoEarly>().SetGroupName("PointToPoint");
    return tid;
}
bool RdmaReliabilityRtoOnly::OnResourceNack(Ptr<RdmaQueuePair> qp,
    uint32_t seq, uint8_t path, uint32_t attempt) {
    if (!m_rdmaHw->m_ar_resource_nack_enabled) return false;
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
bool RdmaReliabilityRtoOnly::HasPendingRetransmission() const {
    return !m_pendingRetransmissions.empty() &&
        (!m_rdmaHw->m_ar_retx_cwnd_check ||
         (m_qp && (m_qp->GetWin() == 0 ||
                   m_qp->GetTotalInflight() < m_qp->GetWin())));
}
void RdmaReliabilityRtoOnly::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    RdmaReliabilityRtoEarly::Initialize(qp, hw);
    m_qp = PeekPointer(qp);
    m_retxMode = 5;
    if (qp->m_cc_mode == CC_MODE_DCQCN) {
        m_rtoNs = 320000; // AR: fixed timeout, independent of base RTT.
    }
}

REGISTER_RELIABILITY_ALGORITHM(3, RdmaReliabilityRackTlp);
// The macro names its registrar after the class; use a distinct alias.
using RdmaReliabilityPathRackTlp = RdmaReliabilityRackTlp;
REGISTER_RELIABILITY_ALGORITHM(4, RdmaReliabilityPathRackTlp);
REGISTER_RELIABILITY_ALGORITHM(5, RdmaReliabilityRtoOnly);
} // namespace ns3
