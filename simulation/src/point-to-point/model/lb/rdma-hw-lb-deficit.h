#ifndef RDMA_HW_LB_DEFICIT_H
#define RDMA_HW_LB_DEFICIT_H

#include "rdma-hw-lb-algorithm.h"

namespace ns3 {

/**
 * Open-window deficit load balancer.
 *
 * Treats each path's open window (cwnd - inflight) as its current service
 * demand. On each transmission opportunity, the balancer accumulates a
 * normalized packet credit for every path with positive open window, selects
 * the path with the largest accumulated credit, and subtracts one packet worth
 * of credit from the selected path.
 */
class RdmaLoadBalancerDeficit : public RdmaLoadBalancer {
public:
    static TypeId GetTypeId();

    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    uint8_t SelectPath(Ptr<RdmaQueuePair> qp) override;
    void UpdatePathState(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                         uint64_t seq) override;
    bool IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
    uint32_t GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;

private:
    double m_deficit[16];
    uint8_t m_numPaths;
};

} // namespace ns3

#endif /* RDMA_HW_LB_DEFICIT_H */
