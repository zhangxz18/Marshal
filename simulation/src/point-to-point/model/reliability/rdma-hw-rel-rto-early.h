#ifndef RDMA_HW_REL_RTO_EARLY_H
#define RDMA_HW_REL_RTO_EARLY_H

#include "rdma-hw-reliability.h"

#include <ns3/event-id.h>

#include <map>
#include <vector>

namespace ns3 {

/**
 * Per-packet ACK reliability with timeout and Falcon-style early
 * retransmission.  ACK(j) declares an older unacknowledged packet i lost when
 * j-i is greater than the configured packet threshold.  First retransmissions
 * have no age gate.  Further early retransmissions require the configured
 * recency interval since the last retransmission was actually sent.
 */
class RdmaReliabilityRtoEarly : public RdmaReliability {
public:
    static TypeId GetTypeId();

    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void OnAckReceived(Ptr<RdmaQueuePair> qp, uint32_t seq,
                       uint8_t path_id) override;
    void OnNackReceived(Ptr<RdmaQueuePair> qp, uint32_t seq,
                        uint8_t path_id) override;
    uint32_t OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq,
                          uint8_t path_id) override;
    bool ShouldRetransmit(Ptr<RdmaQueuePair> qp, uint64_t seq) override;
    bool HasPendingRetransmission() const override;
    uint64_t PendingRetransmissionCount() const override { return m_pendingRetransmissions.size(); }
    bool TakePendingRetransmission(Ptr<RdmaQueuePair> qp, uint64_t& seq,
                                   uint8_t& path_id) override;
    void OnFlowComplete(Ptr<RdmaQueuePair> qp) override;
    bool WasRetransmitted(uint64_t seq) const override {
        auto it = m_retransmissionAttempts.find(seq);
        return it != m_retransmissionAttempts.end() && it->second != 0;
    }

protected:
    enum RetransmissionReason {
        RETX_EARLY,
        RETX_RTO,
        RETX_NACK,
        RETX_RACK,
        RETX_TLP,
    };

    struct PendingRetransmission {
        uint8_t pathId;
        RetransmissionReason reason;
    };

    struct SentRetransmission {
        uint64_t seq;
        uint32_t previousAttemptId;
        RetransmissionReason reason;
    };

    struct RecoverySample {
        uint64_t seq, firstTxNs, retxNs, ackNs;
        RetransmissionReason reason;
    };
    std::map<uint64_t, uint64_t> m_firstTxNs;
    std::map<uint64_t, size_t> m_firstRetxIndex;
    std::vector<RecoverySample> m_recoverySamples;

    uint32_t m_thresholdPkts;
    uint64_t m_recencyNs;
    uint64_t m_rtoNs;
    bool m_printEvents;
    std::map<uint64_t, uint64_t> m_lastSentNs;
    std::map<uint64_t, PendingRetransmission> m_pendingRetransmissions;
    std::map<uint64_t, uint32_t> m_retransmissionAttempts;
    std::map<uint64_t, RetransmissionReason> m_nextSendReasons;
    std::vector<SentRetransmission> m_sentRetransmissions;
    EventId m_rtoEvent;

    uint64_t m_earlyTriggered;
    uint64_t m_earlySent;
    uint64_t m_earlyCancelled;
    uint64_t m_rtoTriggered;
    uint64_t m_rtoSent;
    uint64_t m_nackTriggered;
    uint64_t m_nackSent;
    uint64_t m_rackTriggered, m_rackSent, m_tlpTriggered, m_tlpSent;

    virtual void DetectEarlyLoss(Ptr<RdmaQueuePair> qp, uint64_t ackSeq);
    bool QueueRetransmission(Ptr<RdmaQueuePair> qp, uint64_t seq,
                             uint8_t pathId, RetransmissionReason reason,
                             uint64_t triggerAck = 0);
    virtual void ArmRto(Ptr<RdmaQueuePair> qp);
    virtual void HandleRto(Ptr<RdmaQueuePair> qp);
    virtual uint64_t RtoInterval(uint64_t seq) const { return m_rtoNs; }
    virtual void TriggerTransmit(Ptr<RdmaQueuePair> qp);
    static const char* ReasonName(RetransmissionReason reason);
};

} // namespace ns3

#endif /* RDMA_HW_REL_RTO_EARLY_H */
