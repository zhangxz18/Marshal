#ifndef RDMA_DATA_LOSS_TRACKER_H
#define RDMA_DATA_LOSS_TRACKER_H

#include <ns3/tag.h>

#include <cstdint>

namespace ns3 {

/** Identifies one transmission attempt without adding bytes on the wire. */
class RdmaDataAttemptTag : public Tag {
  public:
    static TypeId GetTypeId(void);
    TypeId GetInstanceTypeId(void) const override;

    RdmaDataAttemptTag();
    explicit RdmaDataAttemptTag(uint32_t attemptId);

    uint32_t GetSerializedSize(void) const override;
    void Serialize(TagBuffer buffer) const override;
    void Deserialize(TagBuffer buffer) override;
    void Print(std::ostream& os) const override;

    uint32_t GetAttemptId() const;

  private:
    uint32_t m_attemptId;
};

/**
 * Simulation-only ground truth for classifying retransmissions.  Packet tags
 * identify attempts; this tracker records whether an attempt was discarded by
 * a link error model or by receiver admission.
 */
class RdmaDataLossTracker {
  public:
    enum DropReason {
        LINK_DROP = 1,
        RECEIVER_DROP = 2,
        SWITCH_DROP = 4,
    };

    static void MarkDrop(uint32_t sip, uint32_t dip, uint16_t sport,
                         uint16_t dport, uint16_t pg, uint64_t seq,
                         uint32_t attemptId, DropReason reason);

    static uint8_t GetDropReasons(uint32_t sip, uint32_t dip, uint16_t sport,
                                  uint16_t dport, uint16_t pg, uint64_t seq,
                                  uint32_t attemptId);

    static void EraseFlow(uint32_t sip, uint32_t dip, uint16_t sport,
                          uint16_t dport, uint16_t pg);
};

} // namespace ns3

#endif /* RDMA_DATA_LOSS_TRACKER_H */
