#include "rdma-hw-lb-factory.h"
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaLoadBalancerFactory");

RdmaLoadBalancerFactory&
RdmaLoadBalancerFactory::GetInstance() {
    static RdmaLoadBalancerFactory instance;
    return instance;
}

void
RdmaLoadBalancerFactory::Register(uint32_t lbMode, const std::string& name,
                                  CreatorFunc creator) {
    NS_LOG_FUNCTION(this << lbMode << name);

    auto it = m_registry.find(lbMode);
    if (it != m_registry.end()) {
        NS_LOG_WARN("Load balancer with mode " << lbMode
                    << " is already registered as " << it->second.first
                    << ". Overwriting with " << name);
    }

    m_registry[lbMode] = std::make_pair(name, creator);
    NS_LOG_INFO("Registered LB algorithm: " << name << " (mode " << lbMode << ")");
}

Ptr<RdmaLoadBalancer>
RdmaLoadBalancerFactory::Create(uint32_t lbMode) {
    NS_LOG_FUNCTION(this << lbMode);

    auto it = m_registry.find(lbMode);
    if (it == m_registry.end()) {
        NS_LOG_WARN("Load balancer with mode " << lbMode
                    << " is not registered. Returning nullptr.");
        return nullptr;
    }

    NS_LOG_DEBUG("Creating LB algorithm: " << it->second.first
                 << " (mode " << lbMode << ")");
    return it->second.second();  // Call creator function
}

bool
RdmaLoadBalancerFactory::IsRegistered(uint32_t lbMode) const {
    return m_registry.find(lbMode) != m_registry.end();
}

std::vector<std::string>
RdmaLoadBalancerFactory::GetAvailableAlgorithms() const {
    std::vector<std::string> algorithms;
    for (const auto& entry : m_registry) {
        algorithms.push_back(entry.second.first + " (mode " +
                           std::to_string(entry.first) + ")");
    }
    return algorithms;
}

} // namespace ns3
