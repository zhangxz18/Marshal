#ifndef RDMA_HW_CC_FALCON_H
#define RDMA_HW_CC_FALCON_H

#include "rdma-hw-cc-algorithm.h"
#include <ns3/common.h>
#include <ns3/tag.h>

namespace ns3 {

class FalconRxBufferTag : public Tag {
public:
    uint64_t bytes = 0;
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("ns3::FalconRxBufferTag").SetParent<Tag>().AddConstructor<FalconRxBufferTag>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 8; }
    void Serialize(TagBuffer b) const override { b.WriteU64(bytes); }
    void Deserialize(TagBuffer b) override { bytes = b.ReadU64(); }
    void Print(std::ostream& os) const override { os << bytes; }
};

class RdmaCongestionControlFalcon : public RdmaCongestionControl {
public:
    static TypeId GetTypeId();

    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;
    void HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;
    void OnFlowComplete(Ptr<RdmaQueuePair> qp) override;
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
