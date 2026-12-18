#ifndef RDMA_HW_LB_FALCON_H
#define RDMA_HW_LB_FALCON_H

#include "rdma-hw-lb-algorithm.h"

namespace ns3 {

class RdmaLoadBalancerFalcon : public RdmaLoadBalancer {
public:
    static TypeId GetTypeId();

    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    uint8_t SelectPath(Ptr<RdmaQueuePair> qp) override;
    void UpdatePathState(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                         uint64_t seq) override;
    bool IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
    uint32_t GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
    void OnAckReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader& ch,
                       uint8_t path_id, bool ecn_marked) override;
    void OnNackReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader& ch,
                        uint8_t path_id) override;

private:
    bool IsCongested(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                     uint64_t rtt_ns) const;
    uint64_t GetRoundLengthPackets(Ptr<RdmaQueuePair> qp,
                                   uint8_t path_id) const;
    uint8_t PickRepathPhysicalPath(Ptr<RdmaQueuePair> qp,
                                   uint8_t logical_path_id) const;
    void UpdateCongestionRounds(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                bool is_congested);
    int64_t GetRemainingWindow(Ptr<RdmaQueuePair> qp, uint8_t path_id) const;
    void RepathPath(Ptr<RdmaQueuePair> qp, uint8_t path_id, uint64_t now_ns);
};

} // namespace ns3

#endif /* RDMA_HW_LB_FALCON_H */
