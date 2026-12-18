#ifndef RDMA_HW_REL_FACTORY_H
#define RDMA_HW_REL_FACTORY_H

#include "rdma-hw-reliability.h"
#include <map>
#include <string>
#include <functional>
#include <vector>

namespace ns3 {

/**
 * \ingroup point-to-point
 * \brief Factory for creating reliability mechanism instances
 *
 * This factory uses the registry pattern to allow new reliability mechanisms
 * to auto-register without modifying core code. Use the REGISTER_RELIABILITY_ALGORITHM
 * macro at the end of your implementation file.
 *
 * Example usage:
 * \code
 * // In rdma-hw-rel-bitmap.cc:
 * REGISTER_RELIABILITY_ALGORITHM(1, RdmaReliabilityBitmap);
 * \endcode
 */
class RdmaReliabilityFactory {
public:
    /**
     * \brief Function type for creating reliability mechanism instances
     */
    using CreatorFunc = std::function<Ptr<RdmaReliability>()>;

    /**
     * \brief Get the singleton factory instance
     * \return Reference to the global factory
     */
    static RdmaReliabilityFactory& GetInstance();

    /**
     * \brief Register a reliability mechanism
     * \param relMode The reliability mode identifier (e.g., 0 for go-back-N, 1 for selective repeat)
     * \param name Human-readable algorithm name
     * \param creator Function that creates an instance of the mechanism
     */
    void Register(uint32_t relMode, const std::string& name, CreatorFunc creator);

    /**
     * \brief Create an instance of a reliability mechanism
     * \param relMode The reliability mode identifier
     * \return Pointer to new reliability instance, or nullptr if not found
     */
    Ptr<RdmaReliability> Create(uint32_t relMode);

    /**
     * \brief Check if a reliability mechanism is registered
     * \param relMode The reliability mode identifier
     * \return True if mechanism is registered
     */
    bool IsRegistered(uint32_t relMode) const;

    /**
     * \brief Get list of all registered reliability mechanisms
     * \return Vector of mechanism names
     */
    std::vector<std::string> GetAvailableAlgorithms() const;

private:
    /**
     * \brief Private constructor for singleton
     */
    RdmaReliabilityFactory() = default;

    /**
     * \brief Registry mapping reliability mode to (name, creator) pairs
     */
    std::map<uint32_t, std::pair<std::string, CreatorFunc>> m_registry;
};

/**
 * \brief Auto-registration macro for reliability mechanisms
 * \param Mode The reliability mode identifier (e.g., 0, 1)
 * \param ClassName The class name (e.g., RdmaReliabilityBitmap)
 *
 * Place this macro at the END of your implementation .cc file:
 *
 * \code
 * // At end of rdma-hw-rel-bitmap.cc:
 * REGISTER_RELIABILITY_ALGORITHM(1, RdmaReliabilityBitmap);
 * \endcode
 */
#define REGISTER_RELIABILITY_ALGORITHM(Mode, ClassName) \
    static struct ClassName##Registrar { \
        ClassName##Registrar() { \
            RdmaReliabilityFactory::GetInstance().Register( \
                Mode, #ClassName, []() -> Ptr<RdmaReliability> { \
                    return CreateObject<ClassName>(); \
                }); \
        } \
    } g_##ClassName##Registrar;

} // namespace ns3

#endif /* RDMA_HW_REL_FACTORY_H */
