#ifndef RDMA_HW_CC_FACTORY_H
#define RDMA_HW_CC_FACTORY_H

#include "rdma-hw-cc-algorithm.h"
#include <map>
#include <string>
#include <functional>
#include <vector>

namespace ns3 {

/**
 * \ingroup point-to-point
 * \brief Factory for creating congestion control algorithm instances
 *
 * This factory uses the registry pattern to allow new algorithms to
 * auto-register without modifying core code. Use the REGISTER_CC_ALGORITHM
 * macro at the end of your implementation file to register your algorithm.
 *
 * Example usage:
 * \code
 * // In rdma-hw-cc-mynewcc.cc:
 * REGISTER_CC_ALGORITHM(50, RdmaCongestionControlMyNewCC);
 * \endcode
 *
 * Then in RdmaHw::CreateCCAlgorithm():
 * \code
 * Ptr<RdmaCongestionControl> cc = RdmaCongestionControlFactory::GetInstance().Create(50);
 * \endcode
 */
class RdmaCongestionControlFactory {
public:
    /**
     * \brief Function type for creating algorithm instances
     */
    using CreatorFunc = std::function<Ptr<RdmaCongestionControl>()>;

    /**
     * \brief Get the singleton factory instance
     * \return Reference to the global factory
     */
    static RdmaCongestionControlFactory& GetInstance();

    /**
     * \brief Register a congestion control algorithm
     * \param ccMode The CC mode identifier (e.g., 3 for HPCC, 21 for FPCC)
     * \param name Human-readable algorithm name
     * \param creator Function that creates an instance of the algorithm
     *
     * Called automatically by REGISTER_CC_ALGORITHM macro. Do not call directly.
     */
    void Register(uint32_t ccMode, const std::string& name, CreatorFunc creator);

    /**
     * \brief Create an instance of a congestion control algorithm
     * \param ccMode The CC mode identifier
     * \return Pointer to new algorithm instance, or nullptr if not found
     */
    Ptr<RdmaCongestionControl> Create(uint32_t ccMode);

    /**
     * \brief Check if an algorithm is registered
     * \param ccMode The CC mode identifier
     * \return True if algorithm is registered
     */
    bool IsRegistered(uint32_t ccMode) const;

    /**
     * \brief Get list of all registered algorithms
     * \return Vector of algorithm names
     */
    std::vector<std::string> GetAvailableAlgorithms() const;

private:
    /**
     * \brief Private constructor for singleton
     */
    RdmaCongestionControlFactory() = default;

    /**
     * \brief Registry mapping CC mode to (name, creator) pairs
     */
    std::map<uint32_t, std::pair<std::string, CreatorFunc>> m_registry;
};

/**
 * \brief Auto-registration macro for congestion control algorithms
 * \param Mode The CC mode identifier (e.g., 3, 21, 50)
 * \param ClassName The class name (e.g., RdmaCongestionControlHpcc)
 *
 * Place this macro at the END of your implementation .cc file:
 *
 * \code
 * // At end of rdma-hw-cc-hpcc.cc:
 * REGISTER_CC_ALGORITHM(3, RdmaCongestionControlHpcc);
 * \endcode
 *
 * This creates a static initializer that registers your algorithm before main().
 */
#define REGISTER_CC_ALGORITHM(Mode, ClassName) \
    static struct ClassName##Registrar { \
        ClassName##Registrar() { \
            RdmaCongestionControlFactory::GetInstance().Register( \
                Mode, #ClassName, []() -> Ptr<RdmaCongestionControl> { \
                    return CreateObject<ClassName>(); \
                }); \
        } \
    } g_##ClassName##Registrar;

} // namespace ns3

#endif /* RDMA_HW_CC_FACTORY_H */
