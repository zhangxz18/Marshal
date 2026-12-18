#ifndef RDMA_HW_CC_ALGORITHM_H
#define RDMA_HW_CC_ALGORITHM_H

#include <ns3/object.h>
#include <ns3/data-rate.h>
#include <ns3/packet.h>

namespace ns3 {

// Forward declarations
class RdmaQueuePair;
class RdmaHw;
class CustomHeader;

/**
 * \ingroup point-to-point
 * \brief Abstract base class for RDMA congestion control algorithms
 *
 * This class defines the interface that all congestion control algorithms
 * must implement. Each RdmaQueuePair holds a reference to a concrete
 * implementation of this class.
 *
 * State Management:
 * - Per-algorithm state is stored in RdmaQueuePair context structures
 * - Algorithms access state via the qp reference passed to each method
 * - For example, HPCC uses qp->hp.m_curRate[path_id]
 *
 * Adding a New Algorithm:
 * 1. Subclass RdmaCongestionControl
 * 2. Implement all virtual methods
 * 3. Register with REGISTER_CC_ALGORITHM macro
 * 4. Add state struct to RdmaQueuePair if needed
 *
 * \see RdmaCongestionControlFpcc for a complete example
 */
class RdmaCongestionControl : public Object {
public:
    /**
     * \brief Get the type ID
     * \return the object TypeId
     */
    static TypeId GetTypeId();

    /**
     * \brief Virtual destructor
     */
    virtual ~RdmaCongestionControl() = default;

    /**
     * \brief Initialize the congestion control algorithm
     * \param qp The queue pair this algorithm instance is associated with
     * \param hw The RdmaHw parent object (for accessing shared utilities)
     *
     * Called once when the QP is created. Use this to initialize per-path state
     * and set up any timers or events.
     */
    virtual void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) = 0;

    /**
     * \brief Handle an ACK packet
     * \param qp The queue pair receiving the ACK
     * \param p The ACK packet
     * \param ch The custom header containing INT and ACK information
     * \param path_id The path ID (0-15) this ACK arrived on
     *
     * Called when an ACK is received for this flow. Update rate/window based
     * on feedback signals (INT, RTT, ECN, etc.).
     */
    virtual void HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                          CustomHeader& ch, uint8_t path_id) = 0;

    /**
     * \brief Handle a CNP (Congestion Notification Packet)
     * \param qp The queue pair receiving the CNP
     * \param p The CNP packet
     * \param ch The custom header
     * \param path_id The path ID (0-15) this CNP arrived on
     *
     * Called when a CNP is received. Typically used by DCQCN-style algorithms.
     */
    virtual void HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                          CustomHeader& ch, uint8_t path_id) = 0;

    /**
     * \brief Update the sending rate for a path
     * \param qp The queue pair
     * \param path_id The path ID (0-15) to update
     *
     * Called periodically or on events to recalculate the sending rate.
     * Update qp->m_rate or per-path rate state.
     */
    virtual void UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) = 0;

    /**
     * \brief Get the current sending rate for a path
     * \param qp The queue pair
     * \param path_id The path ID (0-15)
     * \return The current rate for this path
     */
    virtual DataRate GetCurrentRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) = 0;

    /**
     * \brief Called when the flow completes
     * \param qp The completed queue pair
     *
     * Optional hook for cleanup (cancel timers, log statistics, etc.).
     */
    virtual void OnFlowComplete(Ptr<RdmaQueuePair> qp) {}

    /**
     * \brief Called on timeout events
     * \param qp The queue pair
     * \param path_id The path that timed out
     *
     * Optional hook for handling timeouts (RTO, etc.).
     */
    virtual void OnInferredLoss(Ptr<RdmaQueuePair> qp, uint32_t bytes) {}

    virtual void OnTimeout(Ptr<RdmaQueuePair> qp, uint8_t path_id) {}

protected:
    Ptr<RdmaHw> m_rdmaHw;  ///< Reference to parent RdmaHw for accessing shared state
    uint32_t m_ccMode;      ///< CC mode identifier (e.g., 3 for HPCC, 21 for FPCC)
};

} // namespace ns3

#endif /* RDMA_HW_CC_ALGORITHM_H */
