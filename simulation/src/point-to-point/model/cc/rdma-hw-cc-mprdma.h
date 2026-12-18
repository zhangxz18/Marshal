#ifndef RDMA_HW_CC_MPRDMA_H
#define RDMA_HW_CC_MPRDMA_H

#include "rdma-hw-cc-algorithm.h"
#include <ns3/common.h>

namespace ns3 {

/**
 * \ingroup point-to-point
 * \brief MPRDMA Congestion Control Algorithm
 *
 * This is the congestion control component of MPRDMA, which co-designs
 * congestion control with multipath load balancing.
 *
 * Key Design Principles:
 * - Per-path rate/window management
 * - Path-aware congestion signal processing
 * - Coordination with load balancer for efficient multipath utilization
 *
 * State Storage:
 * - Per-path state stored in qp->mprdma.* fields (add to RdmaQueuePair)
 * - Examples: m_rate[path_id], m_cwnd[path_id], m_last_update[path_id]
 */
class RdmaCongestionControlMprdma : public RdmaCongestionControl {
public:
    /**
     * \brief Get the type ID
     * \return the object TypeId
     */
    static TypeId GetTypeId();

    /**
     * \brief Initialize the MPRDMA congestion control
     * \param qp The queue pair
     * \param hw The RdmaHw parent object
     *
     * Initialize per-path congestion control state.
     */
    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;

    /**
     * \brief Handle ACK packet
     * \param qp The queue pair receiving the ACK
     * \param p The ACK packet
     * \param ch The custom header with INT/feedback
     * \param path_id The path ID this ACK arrived on
     *
     * Process per-path congestion signals (INT, RTT, etc.) and update
     * the corresponding path's rate/window.
     */
    void HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;

    /**
     * \brief Handle CNP (Congestion Notification Packet)
     * \param qp The queue pair
     * \param p The CNP packet
     * \param ch The custom header
     * \param path_id The path ID
     *
     * React to explicit congestion notification on a specific path.
     */
    void HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                   CustomHeader& ch, uint8_t path_id) override;

    /**
     * \brief Update sending rate for a path
     * \param qp The queue pair
     * \param path_id The path ID to update
     *
     * Recalculate rate/window based on current path state and feedback.
     */
    void UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;

    /**
     * \brief Get current sending rate for a path
     * \param qp The queue pair
     * \param path_id The path ID
     * \return Current rate for this path
     */
    DataRate GetCurrentRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
};

} // namespace ns3

#endif /* RDMA_HW_CC_MPRDMA_H */
