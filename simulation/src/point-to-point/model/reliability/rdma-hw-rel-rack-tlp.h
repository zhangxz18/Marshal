#ifndef RDMA_HW_REL_RACK_TLP_H
#define RDMA_HW_REL_RACK_TLP_H

#include "rdma-hw-rel-rto-early.h"

namespace ns3 {

// RDMA adaptation of RFC 8985 with Falcon's lowest-unacknowledged-PSN TLP.
// Mode 3 shares state across a QP; mode 4 maintains it per logical path.
class RdmaReliabilityRackTlp : public RdmaReliabilityRtoEarly {
public:
    static TypeId GetTypeId();
    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void OnAckReceived(Ptr<RdmaQueuePair> qp, uint32_t seq, uint8_t path) override;
    uint32_t OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq, uint8_t path) override;
    bool HasPendingRetransmission() const override;
    void OnFlowComplete(Ptr<RdmaQueuePair> qp) override;

protected:
    struct Scope {
        uint64_t deliveredTx = 0, deliveredSeq = 0;
        uint8_t deliveredPath = 0;
        uint64_t rtt = 0, minRtt = 0, srtt = 0, activity = 0;
        uint64_t probeSeq = 0;
        bool delivered = false, probeOutstanding = false;
        EventId rackTimer, tlpTimer;
    };
    std::vector<Scope> m_scopes;
    bool m_perPath;
    RdmaQueuePair* m_qp = nullptr;
    unsigned ScopeId(uint8_t path) const;
    // Base ACK processing calls this after updating its bitmap. The subclass
    // performs its own timestamp-based scan instead of PSN-gap detection.
    void DetectEarlyLoss(Ptr<RdmaQueuePair>, uint64_t) override {}
    void HandleRto(Ptr<RdmaQueuePair> qp) override;
    void Refresh(Ptr<RdmaQueuePair> qp, unsigned id, bool detect);
    void RackTimeout(Ptr<RdmaQueuePair> qp, unsigned id);
    void TlpTimeout(Ptr<RdmaQueuePair> qp, unsigned id);
};

class RdmaReliabilityRtoOnly : public RdmaReliabilityRtoEarly {
    RdmaQueuePair* m_qp = nullptr;
public:
    bool OnResourceNack(Ptr<RdmaQueuePair> qp, uint32_t seq, uint8_t path, uint32_t attempt);
    static TypeId GetTypeId();
    bool HasPendingRetransmission() const override;
    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void OnNackReceived(Ptr<RdmaQueuePair>, uint32_t, uint8_t) override {}
protected:
    void DetectEarlyLoss(Ptr<RdmaQueuePair>, uint64_t) override {}
};

} // namespace ns3
#endif
