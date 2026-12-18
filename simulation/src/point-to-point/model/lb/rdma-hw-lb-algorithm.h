#ifndef RDMA_HW_LB_ALGORITHM_H
#define RDMA_HW_LB_ALGORITHM_H

#include <ns3/object.h>
#include <ns3/packet.h>
#include <cstdint>

namespace ns3 {

// Forward declarations
class RdmaQueuePair;
class RdmaHw;
class CustomHeader;

/**
 * \ingroup point-to-point
 * \brief Abstract base class for RDMA load balancing / path selection algorithms
 *
 * This class defines the interface for multipath load balancing algorithms.
 * Each RdmaQueuePair holds a reference to a concrete implementation.
 *
 * State Management:
 * - Path selection state is stored in RdmaQueuePair (e.g., m_rr_counter)
 * - Algorithms access state via the qp reference passed to each method
 *
 * Path IDs:
 * - Valid range: 0-15 (4 bits encoded in IPv4 identification field)
 * - Per-path state: qp->m_win_per_path[path_id], qp->m_ipid_per_path[path_id]
 *
 * Adding a New Algorithm:
 * 1. Subclass RdmaLoadBalancer
 * 2. Implement all virtual methods
 * 3. Register with REGISTER_LB_ALGORITHM macro
 */
class RdmaLoadBalancer : public Object {
public:
    /**
     * \brief Get the type ID
     * \return the object TypeId
     */
    static TypeId GetTypeId();

    /**
     * \brief Virtual destructor
     */
    virtual ~RdmaLoadBalancer() = default;

    /**
     * \brief Initialize the load balancer
     * \param qp The queue pair this load balancer instance is associated with
     * \param hw The RdmaHw parent object
     *
     * Called once when the QP is created. Use this to initialize any state.
     */
    virtual void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) = 0;

    /**
     * \brief Select a path for the next packet
     * \param qp The queue pair sending a packet
     * \return The selected path ID (0-15)
     *
     * Called on every packet transmission. Implement your path selection
     * algorithm here (random, round-robin, load-aware, etc.).
     */
    virtual bool CanSend(Ptr<RdmaQueuePair> qp) { return true; }
    virtual void OnPacketSent(Ptr<RdmaQueuePair> qp) {}
    virtual void OnFlowComplete(Ptr<RdmaQueuePair> qp) {}
    virtual uint8_t SelectPath(Ptr<RdmaQueuePair> qp) = 0;

    /**
     * \brief Update path state after packet transmission or ACK
     * \param qp The queue pair
     * \param path_id The path ID (0-15)
     * \param seq The packet sequence number
     *
     * Called after a packet is sent or ACKed. Use this to track per-path
     * inflight bytes, window, etc.
     */
    virtual void UpdatePathState(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                uint64_t seq) = 0;

    /**
     * \brief Check if a path is available for transmission
     * \param qp The queue pair
     * \param path_id The path ID to check
     * \return True if path is available (not overloaded)
     *
     * Used by load-aware algorithms to avoid congested paths.
     */
    virtual bool IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id) = 0;

    /**
     * \brief Get the number of inflight bytes/packets on a path
     * \param qp The queue pair
     * \param path_id The path ID
     * \return Number of inflight bytes (or packets * MTU)
     *
     * Calculate inflight data by examining qp->m_sndBitmap for unacked packets
     * on this path.
     */
    virtual uint32_t GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id) = 0;

    /**
     * \brief Optional ACK feedback hook for adaptive load balancers
     */
    virtual void OnAckReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                               CustomHeader& ch, uint8_t path_id,
                               bool ecn_marked);

    /**
     * \brief Optional NACK feedback hook for adaptive load balancers
     */
    virtual void OnNackReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                CustomHeader& ch, uint8_t path_id);

protected:
    Ptr<RdmaHw> m_rdmaHw;  ///< Reference to parent RdmaHw
};

} // namespace ns3

#endif /* RDMA_HW_LB_ALGORITHM_H */
