#ifndef RDMA_HW_CC_DCQCN_H
#define RDMA_HW_CC_DCQCN_H

#include "rdma-hw-cc-algorithm.h"

namespace ns3 {

/**
 * Single-path Mellanox DCQCN.  ECN is returned directly in normal ACKs in
 * this simulator, so marked ACKs drive the existing DCQCN timer state machine.
 */
class RdmaCongestionControlDcqcn : public RdmaCongestionControl {
  public:
    static TypeId GetTypeId();

    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;
    void HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;
    void UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
    DataRate GetCurrentRate(Ptr<RdmaQueuePair> qp,
                            uint8_t path_id) override;

  private:
    void HandleCongestionNotification(Ptr<RdmaQueuePair> qp);
};

} // namespace ns3

#endif /* RDMA_HW_CC_DCQCN_H */
