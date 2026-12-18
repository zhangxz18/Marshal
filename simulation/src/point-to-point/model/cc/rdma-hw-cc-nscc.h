#ifndef RDMA_HW_CC_NSCC_H
#define RDMA_HW_CC_NSCC_H

#include "rdma-hw-cc-algorithm.h"

namespace ns3 {

class RdmaCongestionControlNscc : public RdmaCongestionControl {
public:
    static TypeId GetTypeId();

    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;
    void HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;
    void OnInferredLoss(Ptr<RdmaQueuePair> qp, uint32_t bytes) override;
    void OnFlowComplete(Ptr<RdmaQueuePair> qp) override;
    void UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
    DataRate GetCurrentRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;

private:
    uint64_t GetMinRtt(Ptr<RdmaQueuePair> qp) const;
    uint32_t GetMtuBytes() const;
    double GetBdpBytes(Ptr<RdmaQueuePair> qp, uint64_t base_rtt) const;
    void UpdateBaseRtt(Ptr<RdmaQueuePair> qp, uint64_t rtt_sample);
    bool QuickAdapt(Ptr<RdmaQueuePair> qp, bool ecn, uint64_t delay,
                    uint64_t now);
    bool FastIncrease(Ptr<RdmaQueuePair> qp, uint32_t newly_rcvd_bytes,
                      uint64_t delay);
    void FairIncrease(Ptr<RdmaQueuePair> qp, uint32_t newly_rcvd_bytes);
    void ProportionalIncrease(Ptr<RdmaQueuePair> qp,
                              uint32_t newly_rcvd_bytes, uint64_t delay);
    void MultiplicativeDecrease(Ptr<RdmaQueuePair> qp, uint64_t now);
    void FulfillAdjustment(Ptr<RdmaQueuePair> qp, uint64_t now);
    void ClampCwnd(Ptr<RdmaQueuePair> qp);
    void PublishRateAndWindow(Ptr<RdmaQueuePair> qp);
};

} // namespace ns3

#endif /* RDMA_HW_CC_NSCC_H */
