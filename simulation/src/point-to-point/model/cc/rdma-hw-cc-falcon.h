#ifndef RDMA_HW_CC_FALCON_H
#define RDMA_HW_CC_FALCON_H

#include "rdma-hw-cc-algorithm.h"
#include <ns3/common.h>

namespace ns3 {

class RdmaCongestionControlFalcon : public RdmaCongestionControl {
public:
    static TypeId GetTypeId();

    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;
    void HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;
    void UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
    DataRate GetCurrentRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;

private:
    uint64_t GetMinRtt(Ptr<RdmaQueuePair> qp) const;
    double GetMaxCwndBytes(Ptr<RdmaQueuePair> qp) const;
    double SumPathCwnds(Ptr<RdmaQueuePair> qp) const;
    double CalculateTargetDelay(uint64_t min_rtt, double cwnd_bytes,
                                double scale_alpha, double scale_beta,
                                double fs_range) const;
    void PublishWindows(Ptr<RdmaQueuePair> qp);
    void UpdateOooSendState(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                            uint64_t delay, uint64_t min_rtt);
};

} // namespace ns3

#endif /* RDMA_HW_CC_FALCON_H */
