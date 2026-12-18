#include "rdma-hw-cc-factory.h"
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaCongestionControlFactory");

RdmaCongestionControlFactory&
RdmaCongestionControlFactory::GetInstance() {
    static RdmaCongestionControlFactory instance;
    return instance;
}

void
RdmaCongestionControlFactory::Register(uint32_t ccMode, const std::string& name,
                                       CreatorFunc creator) {
    NS_LOG_FUNCTION(this << ccMode << name);

    auto it = m_registry.find(ccMode);
    if (it != m_registry.end()) {
        NS_LOG_WARN("Congestion control algorithm with mode " << ccMode
                    << " is already registered as " << it->second.first
                    << ". Overwriting with " << name);
    }

    m_registry[ccMode] = std::make_pair(name, creator);
    NS_LOG_INFO("Registered CC algorithm: " << name << " (mode " << ccMode << ")");
}

Ptr<RdmaCongestionControl>
RdmaCongestionControlFactory::Create(uint32_t ccMode) {
    NS_LOG_FUNCTION(this << ccMode);

    auto it = m_registry.find(ccMode);
    if (it == m_registry.end()) {
        NS_LOG_WARN("Congestion control algorithm with mode " << ccMode
                    << " is not registered. Returning nullptr.");
        return nullptr;
    }

    NS_LOG_DEBUG("Creating CC algorithm: " << it->second.first
                 << " (mode " << ccMode << ")");
    return it->second.second();  // Call creator function
}

bool
RdmaCongestionControlFactory::IsRegistered(uint32_t ccMode) const {
    return m_registry.find(ccMode) != m_registry.end();
}

std::vector<std::string>
RdmaCongestionControlFactory::GetAvailableAlgorithms() const {
    std::vector<std::string> algorithms;
    for (const auto& entry : m_registry) {
        algorithms.push_back(entry.second.first + " (mode " +
                           std::to_string(entry.first) + ")");
    }
    return algorithms;
}

} // namespace ns3
