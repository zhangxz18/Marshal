#ifndef RDMA_HW_REL_ECMP_SR_H
#define RDMA_HW_REL_ECMP_SR_H
#include "rdma-hw-rel-rto-early.h"
#include <set>
namespace ns3 {
// IRN-style ACK-bitmap recovery, BDP-FC, and a fixed 320-us timeout.
class RdmaReliabilityEcmpSr : public RdmaReliabilityRtoEarly {
public:
    static TypeId GetTypeId();
    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void OnAckReceived(Ptr<RdmaQueuePair> qp, uint32_t seq, uint8_t path) override;
    void OnNackReceived(Ptr<RdmaQueuePair>, uint32_t, uint8_t) override {}
    uint32_t OnPacketSent(Ptr<RdmaQueuePair>, uint64_t, uint8_t) override;
    bool BlocksNewData() const override;
    void OnFlowComplete(Ptr<RdmaQueuePair>) override;
protected:
    void DetectEarlyLoss(Ptr<RdmaQueuePair> qp, uint64_t seq) override;
    void ArmRto(Ptr<RdmaQueuePair> qp) override;
    void HandleRto(Ptr<RdmaQueuePair> qp) override;
    void QueueHoles(Ptr<RdmaQueuePair> qp);
    RdmaQueuePair* m_qp = nullptr;
    bool m_recovery = false;
    uint64_t m_highestAck = 0, m_highestSentEnd = 0, m_recoveryEnd = 0;
    uint64_t m_bdpBytes = 0;
    std::set<uint64_t> m_recoveryQueued;
};
}
#endif
