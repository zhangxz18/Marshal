#ifndef RDMA_HW_REL_UET_OOO_H
#define RDMA_HW_REL_UET_OOO_H
#include "rdma-hw-rel-rto-early.h"
#include <set>
#include <ns3/tag.h>
namespace ns3 {
// Simulator metadata: NACK code and rejected attempt, for stale-feedback filtering.
class UetResourceNackTag : public Tag {
public:
    uint8_t code = 0x07;
    uint32_t attempt = 0;
    static TypeId GetTypeId() {
        static TypeId tid = TypeId("ns3::UetResourceNackTag").SetParent<Tag>().AddConstructor<UetResourceNackTag>();
        return tid;
    }
    TypeId GetInstanceTypeId() const override { return GetTypeId(); }
    uint32_t GetSerializedSize() const override { return 5; }
    void Serialize(TagBuffer b) const override { b.WriteU8(code); b.WriteU32(attempt); }
    void Deserialize(TagBuffer b) override { code=b.ReadU8(); attempt=b.ReadU32(); }
    void Print(std::ostream& os) const override { os << unsigned(code) << ":" << attempt; }
};
class RdmaReliabilityUetOoo : public RdmaReliabilityRtoEarly {
public:
    static TypeId GetTypeId();
    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    uint32_t OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq, uint8_t path) override;
    bool HasPendingRetransmission() const override;
    bool BlocksNewData() const override { return !m_pendingRetransmissions.empty(); }
    void OnNackReceived(Ptr<RdmaQueuePair>, uint32_t, uint8_t) override {}
    bool OnResourceNack(Ptr<RdmaQueuePair> qp, uint32_t seq, uint8_t path, uint8_t code, uint32_t attempt);
    void OnFlowComplete(Ptr<RdmaQueuePair> qp) override;
protected:
    void DetectEarlyLoss(Ptr<RdmaQueuePair> qp, uint64_t seq) override;
    uint64_t RtoInterval(uint64_t seq) const override;
    RdmaQueuePair* m_qp = nullptr; // owner outlives this module
    std::set<uint64_t> m_oooAcks, m_oooRetransmitted;
    bool m_recovery = false;
    uint64_t m_episodes = 0;
    uint64_t m_highestSentEnd = 0, m_recoveryEnd = 0;
    double m_minThreshold = 0, m_maxThreshold = 0;
};
}
#endif
