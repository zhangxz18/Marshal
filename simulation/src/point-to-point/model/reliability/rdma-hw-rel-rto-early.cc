#include "rdma-hw-rel-rto-early.h"
#include "rdma-hw-rel-factory.h"
#include "rdma-data-loss-tracker.h"
#include <ns3/rdma-hw-cc-algorithm.h>

#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>
#include <ns3/log.h>
#include <ns3/abort.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaReliabilityRtoEarly");
NS_OBJECT_ENSURE_REGISTERED(RdmaReliabilityRtoEarly);

TypeId
RdmaReliabilityRtoEarly::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaReliabilityRtoEarly")
        .SetParent<RdmaReliability>()
        .SetGroupName("PointToPoint");
    return tid;
}

void
RdmaReliabilityRtoEarly::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    m_rdmaHw = hw;
    m_retxMode = 2;
    m_thresholdPkts = hw->m_early_retx_threshold_pkts;
    m_recencyNs = std::max<uint64_t>(
        1, static_cast<uint64_t>(std::ceil(
               hw->m_early_retx_recency_rtt_factor *
               std::max<uint64_t>(1, qp->m_baseRtt))));
    m_rtoNs = std::max<uint64_t>(
        1, static_cast<uint64_t>(std::ceil(
               hw->m_retx_rto_rtt_factor *
               std::max<uint64_t>(1, qp->m_baseRtt))));
    m_printEvents = hw->m_printRetx;
    m_lastSentNs.clear();
    m_pendingRetransmissions.clear();
    m_retransmissionAttempts.clear();
    m_nextSendReasons.clear();
    m_sentRetransmissions.clear();
    m_earlyTriggered = 0;
    m_earlySent = 0;
    m_earlyCancelled = 0;
    m_rtoTriggered = 0;
    m_rtoSent = 0;
    m_nackTriggered = 0;
    m_nackSent = 0;
    m_rackTriggered = m_rackSent = m_tlpTriggered = m_tlpSent = 0;
    m_firstTxNs.clear();
    m_firstRetxIndex.clear();
    m_recoverySamples.clear();
}

void
RdmaReliabilityRtoEarly::OnAckReceived(Ptr<RdmaQueuePair> qp, uint32_t seq,
                                        uint8_t path_id) {
    bool newlyAcked = !qp->m_sndBitmap.GetBit(seq);
    if (m_rdmaHw->m_recovery_stats && newlyAcked) {
        auto sample = m_firstRetxIndex.find(seq);
        if (sample != m_firstRetxIndex.end()) {
            m_recoverySamples[sample->second].ackNs = Simulator::Now().GetNanoSeconds();
        }
        m_firstTxNs.erase(seq);
    }
    if (newlyAcked && qp->HasFpcc()) {
        bool ignoreForCc = qp->ShouldIgnoreAckForFpcc(seq, false, path_id);
        qp->AccountFpccDataAck(path_id, ignoreForCc);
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
    m_lastSentNs.erase(seq);
    m_retransmissionAttempts.erase(seq);

    auto pending = m_pendingRetransmissions.find(seq);
    if (pending != m_pendingRetransmissions.end()) {
        if (pending->second.reason == RETX_EARLY) {
            ++m_earlyCancelled;
        }
        m_pendingRetransmissions.erase(pending);
    }

    // A duplicate ACK carries no new bitmap information.  Only a newly
    // observed ACK can move the highest-known received PSN and expose holes.
    if (newlyAcked) {
        DetectEarlyLoss(qp, seq);
    }
}

void
RdmaReliabilityRtoEarly::DetectEarlyLoss(Ptr<RdmaQueuePair> qp,
                                          uint64_t ackSeq) {
    uint64_t now = Simulator::Now().GetNanoSeconds();
    uint64_t mtu = std::max<uint32_t>(1, m_rdmaHw->m_mtu);
    bool queued = false;

    for (const auto& packet : m_lastSentNs) {
        uint64_t candidate = packet.first;
        if (candidate >= ackSeq) {
            break;
        }
        if ((ackSeq - candidate) / mtu <= m_thresholdPkts) {
            continue;
        }
        if (qp->m_sndBitmap.GetBit(candidate)) {
            continue;
        }
        // Original transmissions may be recovered as soon as the ACK gap
        // exposes a hole.  Apply recency only after a retransmission has
        // actually been sent (of any reason), not when it was queued.
        auto attempt = m_retransmissionAttempts.find(candidate);
        if (attempt != m_retransmissionAttempts.end() && attempt->second > 0 &&
            now < packet.second + m_recencyNs) {
            continue;
        }
        uint8_t originalPath = qp->m_sndBitmap.GetPathId(candidate);
        queued |= QueueRetransmission(qp, candidate, originalPath,
                                      RETX_EARLY, ackSeq);
    }

    if (queued) {
        TriggerTransmit(qp);
    }
}

void
RdmaReliabilityRtoEarly::OnNackReceived(Ptr<RdmaQueuePair> qp, uint32_t seq,
                                         uint8_t path_id) {
    if (!m_rdmaHw->m_recovery_nack_enabled) {
        return;
    }
    if (qp->m_sndBitmap.GetBit(seq)) {
        return;
    }
    if (QueueRetransmission(qp, seq, path_id, RETX_NACK)) {
        TriggerTransmit(qp);
    }
}

uint32_t
RdmaReliabilityRtoEarly::OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq,
                                       uint8_t path_id) {
    uint32_t attemptId = 0;
    auto reason = m_nextSendReasons.find(seq);
    if (reason != m_nextSendReasons.end()) {
        if (m_rdmaHw->m_recovery_stats && !m_firstRetxIndex.count(seq)) {
            auto original = m_firstTxNs.find(seq);
            NS_ABORT_MSG_IF(original == m_firstTxNs.end(), "Retransmission has no original send timestamp");
            m_firstRetxIndex[seq] = m_recoverySamples.size();
            m_recoverySamples.push_back({seq, original->second,
                static_cast<uint64_t>(Simulator::Now().GetNanoSeconds()), 0, reason->second});
        }
        attemptId = ++m_retransmissionAttempts[seq];
        m_sentRetransmissions.push_back(
            {seq, attemptId - 1, reason->second});
        m_nextSendReasons.erase(reason);
    } else if (m_rdmaHw->m_recovery_stats) {
        m_firstTxNs.emplace(seq, Simulator::Now().GetNanoSeconds());
    }
    qp->m_sndBitmap.SetPathId(seq, path_id);
    m_pendingRetransmissions.erase(seq);
    m_lastSentNs[seq] = Simulator::Now().GetNanoSeconds();
    if (!m_rtoEvent.IsRunning()) {
        ArmRto(qp);
    }
    return attemptId;
}

bool
RdmaReliabilityRtoEarly::ShouldRetransmit(Ptr<RdmaQueuePair> qp,
                                           uint64_t seq) {
    return !qp->m_sndBitmap.GetBit(seq);
}

bool
RdmaReliabilityRtoEarly::HasPendingRetransmission() const {
    return !m_pendingRetransmissions.empty();
}

bool
RdmaReliabilityRtoEarly::TakePendingRetransmission(Ptr<RdmaQueuePair> qp,
                                                    uint64_t& seq,
                                                    uint8_t& path_id) {
    while (!m_pendingRetransmissions.empty()) {
        auto it = m_pendingRetransmissions.begin();
        seq = it->first;
        path_id = it->second.pathId;
        RetransmissionReason reason = it->second.reason;
        m_pendingRetransmissions.erase(it);
        if (qp->m_sndBitmap.GetBit(seq) || seq >= qp->GetSendLimit()) {
            if (reason == RETX_EARLY) {
                ++m_earlyCancelled;
            }
            continue;
        }
        if (reason == RETX_EARLY) {
            ++m_earlySent;
        } else if (reason == RETX_RTO) {
            ++m_rtoSent;
        } else if (reason == RETX_RACK) {
            ++m_rackSent;
        } else if (reason == RETX_TLP) {
            ++m_tlpSent;
        } else {
            ++m_nackSent;
        }
        m_nextSendReasons[seq] = reason;
        return true;
    }
    return false;
}

bool
RdmaReliabilityRtoEarly::QueueRetransmission(
    Ptr<RdmaQueuePair> qp, uint64_t seq, uint8_t pathId,
    RetransmissionReason reason, uint64_t triggerAck) {
    if (qp->m_sndBitmap.GetBit(seq) ||
        m_pendingRetransmissions.find(seq) !=
            m_pendingRetransmissions.end()) {
        return false;
    }

    m_pendingRetransmissions[seq] = {pathId, reason};
    const bool wasInflight = qp->m_ooo_sent_seq.erase(seq) != 0;
    if (wasInflight && m_rdmaHw->m_nscc_inferred_loss && qp->HasNscc() &&
        qp->m_ccAlgorithm && (reason == RETX_EARLY || reason == RETX_RTO)) {
        qp->m_ccAlgorithm->OnInferredLoss(qp, static_cast<uint32_t>(
            std::min<uint64_t>(m_rdmaHw->m_mtu, qp->GetSendLimit() - seq)));
    }
    if (reason == RETX_EARLY) {
        ++m_earlyTriggered;
    } else if (reason == RETX_RTO) {
        ++m_rtoTriggered;
    } else if (reason == RETX_RACK) {
        ++m_rackTriggered;
    } else if (reason == RETX_TLP) {
        ++m_tlpTriggered;
    } else {
        ++m_nackTriggered;
    }

    if (m_printEvents) {
        uint64_t now = Simulator::Now().GetNanoSeconds();
        uint64_t lastSent = 0;
        auto sent = m_lastSentNs.find(seq);
        if (sent != m_lastSentNs.end()) {
            lastSent = sent->second;
        }
        uint64_t mtu = std::max<uint32_t>(1, m_rdmaHw->m_mtu);
        uint64_t gapPkts = triggerAck > seq ? (triggerAck - seq) / mtu : 0;
        uint16_t src = (qp->sip.Get() >> 8) & 0xffff;
        uint16_t dst = (qp->dip.Get() >> 8) & 0xffff;
        std::cout << "[RETX_EVENT] " << now
                  << " Node" << m_rdmaHw->m_node->GetId()
                  << " flow=" << src << "->" << dst
                  << " reason=" << ReasonName(reason)
                  << " seq=" << seq
                  << " trigger_ack=" << triggerAck
                  << " gap_pkts=" << gapPkts
                  << " age_ns=" << (now >= lastSent ? now - lastSent : 0)
                  << " previous_attempt="
                  << (m_retransmissionAttempts.count(seq)
                          ? m_retransmissionAttempts.at(seq) : 0)
                  << " path=" << static_cast<uint32_t>(pathId)
                  << std::endl;
    }
    return true;
}

void
RdmaReliabilityRtoEarly::ArmRto(Ptr<RdmaQueuePair> qp) {
    if (m_rtoEvent.IsRunning() || m_lastSentNs.empty()) {
        return;
    }

    uint64_t earliestDeadline = std::numeric_limits<uint64_t>::max();
    for (const auto& packet : m_lastSentNs) {
        if (!qp->m_sndBitmap.GetBit(packet.first)) {
            earliestDeadline =
                std::min(earliestDeadline, packet.second + RtoInterval(packet.first));
        }
    }
    if (earliestDeadline == std::numeric_limits<uint64_t>::max()) {
        return;
    }
    uint64_t now = Simulator::Now().GetNanoSeconds();
    uint64_t delay = earliestDeadline > now ? earliestDeadline - now : 0;
    m_rtoEvent = Simulator::Schedule(NanoSeconds(delay),
                                     &RdmaReliabilityRtoEarly::HandleRto,
                                     this, qp);
}

void
RdmaReliabilityRtoEarly::HandleRto(Ptr<RdmaQueuePair> qp) {
    m_rtoEvent = EventId();
    uint64_t now = Simulator::Now().GetNanoSeconds();
    bool queued = false;
    auto it = m_lastSentNs.begin();
    while (it != m_lastSentNs.end()) {
        uint64_t seq = it->first;
        if (qp->m_sndBitmap.GetBit(seq)) {
            it = m_lastSentNs.erase(it);
            continue;
        }
        if (now >= it->second + RtoInterval(seq)) {
            uint8_t pathId = qp->m_sndBitmap.GetPathId(seq);
            queued |= QueueRetransmission(qp, seq, pathId, RETX_RTO);
            it = m_lastSentNs.erase(it);
            continue;
        }
        ++it;
    }
    ArmRto(qp);
    if (queued) {
        TriggerTransmit(qp);
    }
}

void
RdmaReliabilityRtoEarly::TriggerTransmit(Ptr<RdmaQueuePair> qp) {
    uint32_t nicIdx = m_rdmaHw->GetNicIdxOfQp(qp);
    m_rdmaHw->m_nic[nicIdx].dev->TriggerTransmit();
}

const char*
RdmaReliabilityRtoEarly::ReasonName(RetransmissionReason reason) {
    switch (reason) {
    case RETX_EARLY:
        return "early";
    case RETX_RTO:
        return "rto";
    case RETX_NACK:
        return "nack";
    case RETX_RACK:
        return "rack";
    case RETX_TLP:
        return "tlp";
    }
    return "unknown";
}

void
RdmaReliabilityRtoEarly::OnFlowComplete(Ptr<RdmaQueuePair> qp) {
    if (m_rtoEvent.IsRunning()) {
        Simulator::Cancel(m_rtoEvent);
    }
    uint16_t src = (qp->sip.Get() >> 8) & 0xffff;
    uint16_t dst = (qp->dip.Get() >> 8) & 0xffff;
    uint64_t actualLossRetx = 0;
    uint64_t spuriousRetx = 0;
    uint64_t ignoredRepeatSpuriousRetx = 0;
    uint64_t switchLossRetx = 0;
    uint64_t linkLossRetx = 0;
    uint64_t receiverDropRetx = 0;
    for (const auto& retransmission : m_sentRetransmissions) {
        uint8_t reasons = RdmaDataLossTracker::GetDropReasons(
            qp->sip.Get(), qp->dip.Get(), qp->sport, qp->dport, qp->m_pg,
            retransmission.seq, retransmission.previousAttemptId);
        if (reasons != 0) {
            ++actualLossRetx;
            if (reasons & RdmaDataLossTracker::SWITCH_DROP) ++switchLossRetx;
            if (reasons & RdmaDataLossTracker::LINK_DROP) {
                ++linkLossRetx;
            }
            if (reasons & RdmaDataLossTracker::RECEIVER_DROP) {
                ++receiverDropRetx;
            }
        } else if (retransmission.previousAttemptId > 0) {
            // A replacement for this PSN was already sent and its immediately
            // preceding attempt was not dropped.  Exclude this repeated,
            // still-in-flight retransmission from the loss-detection ratio.
            ++ignoredRepeatSpuriousRetx;
        } else {
            ++spuriousRetx;
        }
    }
    uint64_t totalRetx = actualLossRetx + spuriousRetx;
    uint64_t allRetx = totalRetx + ignoredRepeatSpuriousRetx;
    double spuriousRatio = totalRetx == 0
                               ? 0.0
                               : static_cast<double>(spuriousRetx) /
                                     static_cast<double>(totalRetx);
    std::cout << "[RETX_SUMMARY] " << Simulator::Now().GetNanoSeconds()
              << " Node" << m_rdmaHw->m_node->GetId()
              << " flow=" << src << "->" << dst
              << " threshold_pkts=" << m_thresholdPkts
              << " recency_ns=" << m_recencyNs
              << " rto_ns=" << m_rtoNs
              << " early_triggered=" << m_earlyTriggered
              << " early_sent=" << m_earlySent
              << " early_cancelled=" << m_earlyCancelled
              << " rto_triggered=" << m_rtoTriggered
              << " rto_sent=" << m_rtoSent
              << " nack_triggered=" << m_nackTriggered
              << " nack_sent=" << m_nackSent
              << " rack_triggered=" << m_rackTriggered
              << " rack_sent=" << m_rackSent
              << " tlp_triggered=" << m_tlpTriggered
              << " tlp_sent=" << m_tlpSent
              << " all_retx=" << allRetx
              << " ignored_repeat_spurious_retx="
              << ignoredRepeatSpuriousRetx
              << " total_retx=" << totalRetx
              << " actual_loss_retx=" << actualLossRetx
              << " spurious_retx=" << spuriousRetx
              << " spurious_ratio=" << spuriousRatio
              << " switch_loss_retx=" << switchLossRetx
              << " link_loss_retx=" << linkLossRetx
              << " receiver_drop_retx=" << receiverDropRetx
              << std::endl;
    if (m_rdmaHw->m_recovery_stats) {
        for (const auto& sample : m_recoverySamples) {
            uint8_t drop = RdmaDataLossTracker::GetDropReasons(
                qp->sip.Get(), qp->dip.Get(), qp->sport, qp->dport, qp->m_pg, sample.seq, 0);
            if (!drop) {
                continue;
            }
            NS_ABORT_MSG_IF(sample.ackNs < sample.retxNs, "Recovery sample missing final ACK");
            std::cout << "[RECOVERY_SAMPLE] flow=" << src << "->" << dst
                      << " sport=" << qp->sport << " seq=" << sample.seq
                      << " base_rtt_ns=" << qp->m_baseRtt
                      << " first_tx_ns=" << sample.firstTxNs
                      << " first_retx_ns=" << sample.retxNs
                      << " ack_ns=" << sample.ackNs
                      << " retx_delay_ns=" << sample.retxNs - sample.firstTxNs
                      << " recovery_delay_ns=" << sample.ackNs - sample.firstTxNs
                      << " reason=" << ReasonName(sample.reason)
                      << " drop_reason=" << static_cast<unsigned>(drop) << std::endl;
        }
    }
    RdmaDataLossTracker::EraseFlow(qp->sip.Get(), qp->dip.Get(), qp->sport,
                                   qp->dport, qp->m_pg);
    m_lastSentNs.clear();
    m_pendingRetransmissions.clear();
    m_retransmissionAttempts.clear();
    m_nextSendReasons.clear();
    m_sentRetransmissions.clear();
    m_firstTxNs.clear();
    m_firstRetxIndex.clear();
    m_recoverySamples.clear();
}

REGISTER_RELIABILITY_ALGORITHM(2, RdmaReliabilityRtoEarly);

} // namespace ns3
