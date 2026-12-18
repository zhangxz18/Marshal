#ifndef RDMA_HW_REL_MPRDMA_H
#define RDMA_HW_REL_MPRDMA_H
#include "rdma-hw-rel-rto-early.h"
#include <set>
namespace ns3 {
// ACK-gap adaptation of NSDI'18 recovery: large receive buffer, no NACK.
class RdmaReliabilityMprdma : public RdmaReliabilityRtoEarly {
public:
    static TypeId GetTypeId();
    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    uint32_t OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq, uint8_t path) override;
    bool BlocksNewData() const override { return m_recovery; }
    bool HasPendingRetransmission() const override;
    void OnNackReceived(Ptr<RdmaQueuePair>, uint32_t, uint8_t) override {}
    void OnFlowComplete(Ptr<RdmaQueuePair> qp) override;
protected:
    void DetectEarlyLoss(Ptr<RdmaQueuePair> qp, uint64_t seq) override;
    void HandleRto(Ptr<RdmaQueuePair> qp) override;
    RdmaQueuePair* m_qp = nullptr;
    bool m_recovery = false;
    uint64_t m_highestSentEnd = 0, m_recoveryEnd = 0, m_highestAck = 0;
    uint64_t m_episodes = 0, m_tailTriggered = 0;
    std::set<uint64_t> m_todo, m_tailAttempted;
};
}
#endif
