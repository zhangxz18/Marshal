#include "rdma-hw-rx-rel-shared-buffer.h"

#include <ns3/log.h>
#include <ns3/rdma-queue-pair.h>

#include <algorithm>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaRxReliabilitySharedBuffer");
NS_OBJECT_ENSURE_REGISTERED(RdmaRxReliabilitySharedBuffer);

TypeId
RdmaRxReliabilitySharedBuffer::GetTypeId(void) {
    static TypeId tid =
        TypeId("ns3::RdmaRxReliabilitySharedBuffer")
            .SetParent<Object>()
            .SetGroupName("PointToPoint");
    return tid;
}

RdmaRxReliabilitySharedBuffer::RdmaRxReliabilitySharedBuffer()
    : m_capacityBytes(1200000), m_usedBytes(0) {}

void
RdmaRxReliabilitySharedBuffer::SetCapacityBytes(uint64_t capacityBytes) {
    m_capacityBytes = capacityBytes;
}

uint64_t
RdmaRxReliabilitySharedBuffer::GetCapacityBytes() const {
    return m_capacityBytes;
}

uint64_t
RdmaRxReliabilitySharedBuffer::GetUsedBytes() const {
    return m_usedBytes;
}

bool
RdmaRxReliabilitySharedBuffer::TryBuffer(Ptr<RdmaRxQueuePair> qp,
                                          uint32_t seq,
                                          uint32_t payloadBytes) {
    const RdmaRxQueuePair* key = PeekPointer(qp);
    BufferedPackets& packets = m_buffered[key];
    if (packets.find(seq) != packets.end()) {
        return true;
    }
    if (payloadBytes > m_capacityBytes -
                           std::min(m_usedBytes, m_capacityBytes)) {
        return false;
    }
    packets[seq] = payloadBytes;
    m_usedBytes += payloadBytes;
    return true;
}

void
RdmaRxReliabilitySharedBuffer::ReleaseDelivered(Ptr<RdmaRxQueuePair> qp,
                                                  uint64_t newExpected) {
    const RdmaRxQueuePair* key = PeekPointer(qp);
    auto qpIt = m_buffered.find(key);
    if (qpIt == m_buffered.end()) {
        return;
    }

    BufferedPackets& packets = qpIt->second;
    auto it = packets.begin();
    while (it != packets.end() && it->first < newExpected) {
        uint64_t bytes = it->second;
        m_usedBytes = bytes > m_usedBytes ? 0 : m_usedBytes - bytes;
        it = packets.erase(it);
    }
    if (packets.empty()) {
        m_buffered.erase(qpIt);
    }
}

void
RdmaRxReliabilitySharedBuffer::RemoveQueuePair(Ptr<RdmaRxQueuePair> qp) {
    const RdmaRxQueuePair* key = PeekPointer(qp);
    auto qpIt = m_buffered.find(key);
    if (qpIt == m_buffered.end()) {
        return;
    }
    for (const auto& packet : qpIt->second) {
        uint64_t bytes = packet.second;
        m_usedBytes = bytes > m_usedBytes ? 0 : m_usedBytes - bytes;
    }
    m_buffered.erase(qpIt);
}

} // namespace ns3
