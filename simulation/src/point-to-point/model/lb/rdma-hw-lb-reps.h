#ifndef RDMA_HW_LB_REPS_H
#define RDMA_HW_LB_REPS_H

#include "rdma-hw-lb-algorithm.h"

namespace ns3 {

class RdmaLoadBalancerReps : public RdmaLoadBalancer {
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
    static const uint8_t kBufferSize = 8;
    static const uint8_t kEvSpaceSize = 16;

    void HandleAck(Ptr<RdmaQueuePair> qp, uint8_t ev, bool ecn_marked);
    void HandleFailureDetection(Ptr<RdmaQueuePair> qp);
    void ResetState(Ptr<RdmaQueuePair> qp);
    bool IsBufferEmpty(Ptr<RdmaQueuePair> qp) const;
    uint8_t GetRandomEv() const;
    uint32_t GetNumPktsCwnd(Ptr<RdmaQueuePair> qp) const;
    uint8_t GetNextEv(Ptr<RdmaQueuePair> qp);
};

} // namespace ns3

#endif /* RDMA_HW_LB_REPS_H */
