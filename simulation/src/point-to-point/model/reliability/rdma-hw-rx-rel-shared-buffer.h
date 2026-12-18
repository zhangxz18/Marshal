#ifndef RDMA_HW_RX_REL_SHARED_BUFFER_H
#define RDMA_HW_RX_REL_SHARED_BUFFER_H

#include <ns3/object.h>
#include <ns3/ptr.h>

#include <cstdint>
#include <map>
#include <unordered_map>

namespace ns3 {

class RdmaRxQueuePair;

/**
 * Receiver-side reliability state for a finite, NIC-shared reorder buffer.
 *
 * Only out-of-order RDMA payload bytes consume this buffer. In-order packets
 * are admitted independently of the current occupancy. One instance belongs
 * to one physical NIC and is shared by every RX QP using that NIC.
 */
class RdmaRxReliabilitySharedBuffer : public Object {
  public:
    static TypeId GetTypeId(void);

    RdmaRxReliabilitySharedBuffer();

    void SetCapacityBytes(uint64_t capacityBytes);
    uint64_t GetCapacityBytes() const;
    uint64_t GetUsedBytes() const;

    /** Reserve space for one out-of-order packet. */
    bool TryBuffer(Ptr<RdmaRxQueuePair> qp, uint32_t seq,
                   uint32_t payloadBytes);

    /**
     * Release buffered packets whose starting sequence is below newExpected.
     * This is called after the QP's expected sequence advances.
     */
    void ReleaseDelivered(Ptr<RdmaRxQueuePair> qp, uint64_t newExpected);

    /** Release all bytes held by a QP before the QP is deleted. */
    void RemoveQueuePair(Ptr<RdmaRxQueuePair> qp);

  private:
    typedef std::map<uint32_t, uint32_t> BufferedPackets;

    uint64_t m_capacityBytes;
    uint64_t m_usedBytes;
    std::unordered_map<const RdmaRxQueuePair*, BufferedPackets> m_buffered;
};

} // namespace ns3

#endif /* RDMA_HW_RX_REL_SHARED_BUFFER_H */
