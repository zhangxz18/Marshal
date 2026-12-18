#ifndef RDMA_HW_LB_SINGLEPATH_H
#define RDMA_HW_LB_SINGLEPATH_H

#include "rdma-hw-lb-algorithm.h"

namespace ns3 {

class RdmaLoadBalancerSinglePath : public RdmaLoadBalancer {
public:
    static TypeId GetTypeId();

    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    uint8_t SelectPath(Ptr<RdmaQueuePair> qp) override;
    void UpdatePathState(Ptr<RdmaQueuePair> qp, uint8_t path_id, uint64_t seq) override;
    bool IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
    uint32_t GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
};

} // namespace ns3

#endif /* RDMA_HW_LB_SINGLEPATH_H */
