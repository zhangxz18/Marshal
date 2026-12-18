#include "rdma-data-loss-tracker.h"

#include <ns3/log.h>

#include <map>
#include <tuple>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaDataLossTracker");
NS_OBJECT_ENSURE_REGISTERED(RdmaDataAttemptTag);

namespace {

struct FlowKey {
    uint32_t sip;
    uint32_t dip;
    uint16_t sport;
    uint16_t dport;
    uint16_t pg;

    bool operator<(const FlowKey& other) const {
        return std::tie(sip, dip, sport, dport, pg) <
               std::tie(other.sip, other.dip, other.sport, other.dport,
                        other.pg);
    }
};

struct AttemptKey {
    uint64_t seq;
    uint32_t attemptId;

    bool operator<(const AttemptKey& other) const {
        return std::tie(seq, attemptId) <
               std::tie(other.seq, other.attemptId);
    }
};

std::map<FlowKey, std::map<AttemptKey, uint8_t>> g_dropReasons;

} // namespace

TypeId
RdmaDataAttemptTag::GetTypeId(void) {
    static TypeId tid = TypeId("ns3::RdmaDataAttemptTag")
                            .SetParent<Tag>()
                            .SetGroupName("PointToPoint")
                            .AddConstructor<RdmaDataAttemptTag>();
    return tid;
}

TypeId
RdmaDataAttemptTag::GetInstanceTypeId(void) const {
    return GetTypeId();
}

RdmaDataAttemptTag::RdmaDataAttemptTag() : m_attemptId(0) {}

RdmaDataAttemptTag::RdmaDataAttemptTag(uint32_t attemptId)
    : m_attemptId(attemptId) {}

uint32_t
RdmaDataAttemptTag::GetSerializedSize(void) const {
    return sizeof(m_attemptId);
}

void
RdmaDataAttemptTag::Serialize(TagBuffer buffer) const {
    buffer.WriteU32(m_attemptId);
}

void
RdmaDataAttemptTag::Deserialize(TagBuffer buffer) {
    m_attemptId = buffer.ReadU32();
}

void
RdmaDataAttemptTag::Print(std::ostream& os) const {
    os << "attempt=" << m_attemptId;
}

uint32_t
RdmaDataAttemptTag::GetAttemptId() const {
    return m_attemptId;
}

void
RdmaDataLossTracker::MarkDrop(uint32_t sip, uint32_t dip, uint16_t sport,
                              uint16_t dport, uint16_t pg, uint64_t seq,
                              uint32_t attemptId, DropReason reason) {
    FlowKey flow = {sip, dip, sport, dport, pg};
    AttemptKey attempt = {seq, attemptId};
    g_dropReasons[flow][attempt] |= static_cast<uint8_t>(reason);
}

uint8_t
RdmaDataLossTracker::GetDropReasons(uint32_t sip, uint32_t dip,
                                    uint16_t sport, uint16_t dport,
                                    uint16_t pg, uint64_t seq,
                                    uint32_t attemptId) {
    FlowKey flow = {sip, dip, sport, dport, pg};
    auto flowIt = g_dropReasons.find(flow);
    if (flowIt == g_dropReasons.end()) {
        return 0;
    }
    AttemptKey attempt = {seq, attemptId};
    auto attemptIt = flowIt->second.find(attempt);
    return attemptIt == flowIt->second.end() ? 0 : attemptIt->second;
}

void
RdmaDataLossTracker::EraseFlow(uint32_t sip, uint32_t dip, uint16_t sport,
                               uint16_t dport, uint16_t pg) {
    FlowKey flow = {sip, dip, sport, dport, pg};
    g_dropReasons.erase(flow);
}

} // namespace ns3
