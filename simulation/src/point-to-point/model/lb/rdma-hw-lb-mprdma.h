#ifndef RDMA_HW_LB_MPRDMA_H
#define RDMA_HW_LB_MPRDMA_H

#include "rdma-hw-lb-algorithm.h"
#include <ns3/event-id.h>

namespace ns3 {

/**
 * \ingroup point-to-point
 * \brief MPRDMA Load Balancing Algorithm
 *
 * This is the load balancing component of MPRDMA, which co-designs
 * multipath routing with congestion control.
 *
 * Key Design Principles:
 * - Congestion-aware path selection
 * - Coordination with congestion control component
 * - Adaptive to path heterogeneity and load imbalance
 *
 * Path Selection Strategies (examples to consider):
 * - Load-aware: select path with lowest inflight/window ratio
 * - Capacity-aware: prefer paths with higher available bandwidth
 * - Latency-aware: avoid paths with high queueing delay
 * - Hybrid: combine multiple metrics
 *
 * State Storage:
 * - Path selection state in qp->mprdma.* (add to RdmaQueuePair)
 * - Examples: m_path_weights[path_id], m_last_selected_path
 */
class RdmaLoadBalancerMprdma : public RdmaLoadBalancer {
public:
    /**
     * \brief Get the type ID
     * \return the object TypeId
     */
    static TypeId GetTypeId();

    /**
     * \brief Initialize the MPRDMA load balancer
     * \param qp The queue pair
     * \param hw The RdmaHw parent object
     *
     * Initialize path selection state and parameters.
     */
    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;

    /**
     * \brief Select a path for the next packet
     * \param qp The queue pair sending a packet
     * \return The selected path ID (0-15)
     *
     * Core path selection logic. Choose the best path based on:
     * - Current path load (inflight bytes)
     * - Path capacity (from CC feedback)
     * - Path congestion state
     * - Application requirements (latency/throughput)
     */
    uint8_t SelectPath(Ptr<RdmaQueuePair> qp) override;
    bool CanSend(Ptr<RdmaQueuePair> qp) override;
    void OnPacketSent(Ptr<RdmaQueuePair> qp) override;
    void OnFlowComplete(Ptr<RdmaQueuePair> qp) override;
    // Called after CC has classified the ACK, before recovery may transmit.
    void GrantAckCredit(Ptr<RdmaQueuePair> qp);
    uint8_t RecoveryPath(Ptr<RdmaQueuePair> qp, uint8_t ackPath);
private:
    uint32_t m_credit = 0;
    bool m_randomBurst = false;
    uint64_t m_nextProbeNs = 0;
    uint64_t m_lastAckNs = 0;
    uint64_t m_probeOpportunities = 0, m_probePackets = 0, m_burstTimeouts = 0;
    uint64_t m_ackPackets = 0, m_maxAckBurst = 0;
    EventId m_burstTimer;
    void ArmBurstTimer(Ptr<RdmaQueuePair> qp);
    void BurstTimeout(Ptr<RdmaQueuePair> qp);
public:

    /**
     * \brief Update path state after packet transmission or ACK
     * \param qp The queue pair
     * \param path_id The path ID
     * \param seq The packet sequence number
     *
     * Track per-path metrics for load balancing decisions:
     * - Inflight packets
     * - Completion rate
     * - Congestion signals
     */
    void UpdatePathState(Ptr<RdmaQueuePair> qp, uint8_t path_id, uint64_t seq) override;

    /**
     * \brief Check if a path is available for transmission
     * \param qp The queue pair
     * \param path_id The path ID to check
     * \return True if path is available (not overloaded)
     *
     * Determine if path can accept more traffic based on:
     * - Current inflight vs. window
     * - Congestion state
     * - Fairness constraints
     */
    bool IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;

    /**
     * \brief Get inflight bytes on a path
     * \param qp The queue pair
     * \param path_id The path ID
     * \return Number of inflight bytes
     */
    uint32_t GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id) override;
};

} // namespace ns3

#endif /* RDMA_HW_LB_MPRDMA_H */
