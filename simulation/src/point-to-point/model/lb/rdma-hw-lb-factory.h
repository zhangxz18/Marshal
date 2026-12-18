#ifndef RDMA_HW_LB_FACTORY_H
#define RDMA_HW_LB_FACTORY_H

#include "rdma-hw-lb-algorithm.h"
#include <map>
#include <string>
#include <functional>
#include <vector>

namespace ns3 {

/**
 * \ingroup point-to-point
 * \brief Factory for creating load balancer instances
 *
 * This factory uses the registry pattern to allow new load balancers to
 * auto-register without modifying core code. Use the REGISTER_LB_ALGORITHM
 * macro at the end of your implementation file.
 *
 * Example usage:
 * \code
 * // In rdma-hw-lb-roundrobin.cc:
 * REGISTER_LB_ALGORITHM(1, RdmaLoadBalancerRoundRobin);
 * \endcode
 */
class RdmaLoadBalancerFactory {
public:
    /**
     * \brief Function type for creating load balancer instances
     */
    using CreatorFunc = std::function<Ptr<RdmaLoadBalancer>()>;

    /**
     * \brief Get the singleton factory instance
     * \return Reference to the global factory
     */
    static RdmaLoadBalancerFactory& GetInstance();

    /**
     * \brief Register a load balancer algorithm
     * \param lbMode The LB mode identifier (e.g., 0 for random, 1 for round-robin)
     * \param name Human-readable algorithm name
     * \param creator Function that creates an instance of the algorithm
     */
    void Register(uint32_t lbMode, const std::string& name, CreatorFunc creator);

    /**
     * \brief Create an instance of a load balancer
     * \param lbMode The LB mode identifier
     * \return Pointer to new load balancer instance, or nullptr if not found
     */
    Ptr<RdmaLoadBalancer> Create(uint32_t lbMode);

    /**
     * \brief Check if a load balancer is registered
     * \param lbMode The LB mode identifier
     * \return True if load balancer is registered
     */
    bool IsRegistered(uint32_t lbMode) const;

    /**
     * \brief Get list of all registered load balancers
     * \return Vector of load balancer names
     */
    std::vector<std::string> GetAvailableAlgorithms() const;

private:
    /**
     * \brief Private constructor for singleton
     */
    RdmaLoadBalancerFactory() = default;

    /**
     * \brief Registry mapping LB mode to (name, creator) pairs
     */
    std::map<uint32_t, std::pair<std::string, CreatorFunc>> m_registry;
};

/**
 * \brief Auto-registration macro for load balancers
 * \param Mode The LB mode identifier (e.g., 0, 1, 2)
 * \param ClassName The class name (e.g., RdmaLoadBalancerRoundRobin)
 *
 * Place this macro at the END of your implementation .cc file:
 *
 * \code
 * // At end of rdma-hw-lb-roundrobin.cc:
 * REGISTER_LB_ALGORITHM(1, RdmaLoadBalancerRoundRobin);
 * \endcode
 */
#define REGISTER_LB_ALGORITHM(Mode, ClassName) \
    static struct ClassName##Registrar { \
        ClassName##Registrar() { \
            RdmaLoadBalancerFactory::GetInstance().Register( \
                Mode, #ClassName, []() -> Ptr<RdmaLoadBalancer> { \
                    return CreateObject<ClassName>(); \
                }); \
        } \
    } g_##ClassName##Registrar;

} // namespace ns3

#endif /* RDMA_HW_LB_FACTORY_H */
