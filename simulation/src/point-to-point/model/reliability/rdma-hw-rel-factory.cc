#include "rdma-hw-rel-factory.h"
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaReliabilityFactory");

RdmaReliabilityFactory&
RdmaReliabilityFactory::GetInstance() {
    static RdmaReliabilityFactory instance;
    return instance;
}

void
RdmaReliabilityFactory::Register(uint32_t relMode, const std::string& name,
                                 CreatorFunc creator) {
    NS_LOG_FUNCTION(this << relMode << name);

    auto it = m_registry.find(relMode);
    if (it != m_registry.end()) {
        NS_LOG_WARN("Reliability mechanism with mode " << relMode
                    << " is already registered as " << it->second.first
                    << ". Overwriting with " << name);
    }

    m_registry[relMode] = std::make_pair(name, creator);
    NS_LOG_INFO("Registered reliability mechanism: " << name << " (mode " << relMode << ")");
}

Ptr<RdmaReliability>
RdmaReliabilityFactory::Create(uint32_t relMode) {
    NS_LOG_FUNCTION(this << relMode);

    auto it = m_registry.find(relMode);
    if (it == m_registry.end()) {
        NS_LOG_WARN("Reliability mechanism with mode " << relMode
                    << " is not registered. Returning nullptr.");
        return nullptr;
    }

    NS_LOG_DEBUG("Creating reliability mechanism: " << it->second.first
                 << " (mode " << relMode << ")");
    return it->second.second();  // Call creator function
}

bool
RdmaReliabilityFactory::IsRegistered(uint32_t relMode) const {
    return m_registry.find(relMode) != m_registry.end();
}

std::vector<std::string>
RdmaReliabilityFactory::GetAvailableAlgorithms() const {
    std::vector<std::string> algorithms;
    for (const auto& entry : m_registry) {
        algorithms.push_back(entry.second.first + " (mode " +
                           std::to_string(entry.first) + ")");
    }
    return algorithms;
}

} // namespace ns3
