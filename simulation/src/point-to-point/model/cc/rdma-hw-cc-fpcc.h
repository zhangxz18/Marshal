#ifndef RDMA_HW_CC_FPCC_H
#define RDMA_HW_CC_FPCC_H

#include "rdma-hw-cc-algorithm.h"
#include <ns3/common.h>

namespace ns3 {

class RdmaCongestionControlFpcc : public RdmaCongestionControl {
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
    void DoUpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id, bool first_period);
    void DoCalculateTargetCWND(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                               bool first_period, FPCC_MODE mode,
                               bool use_fixed_queue_len);
    void UpdateOooSendState(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                            double queueing_data);
    void UpdateOooSendProbeState(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                 uint64_t delay, uint64_t min_rtt);
};

} // namespace ns3

#endif /* RDMA_HW_CC_FPCC_H */
