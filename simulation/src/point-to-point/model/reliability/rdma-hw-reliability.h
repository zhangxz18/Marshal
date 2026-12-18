#ifndef RDMA_HW_RELIABILITY_H
#define RDMA_HW_RELIABILITY_H

#include <ns3/object.h>
#include <cstdint>

namespace ns3 {

// Forward declarations
class RdmaQueuePair;
class RdmaHw;

/**
 * \ingroup point-to-point
 * \brief Abstract base class for RDMA reliability / retransmission mechanisms
 *
 * This class defines the interface for reliability mechanisms including
 * ACK/NACK processing, retransmission, and out-of-order packet handling.
 * Each RdmaQueuePair holds a reference to a concrete implementation.
 *
 * State Management:
 * - Sender state: qp->m_sndBitmap (tracks ACKed packets)
 * - Sender state: qp->snd_nxt, qp->snd_una (next to send, highest unacked)
 * - Receiver state: managed by RdmaRxQueuePair
 *
 * Retransmission Modes:
 * - Mode 0: Go-back-N (reset snd_nxt to snd_una on NACK)
 * - Mode 1: Selective repeat (skip ACKed packets in bitmap)
 *
 * Adding a New Algorithm:
 * 1. Subclass RdmaReliability
 * 2. Implement all virtual methods
 * 3. Register with REGISTER_RELIABILITY_ALGORITHM macro
 */
class RdmaReliability : public Object {
public:
    /**
     * \brief Get the type ID
     * \return the object TypeId
     */
    static TypeId GetTypeId();

    /**
     * \brief Virtual destructor
     */
    virtual ~RdmaReliability() = default;

    /**
     * \brief Initialize the reliability mechanism
     * \param qp The queue pair this reliability instance is associated with
     * \param hw The RdmaHw parent object
     *
     * Called once when the QP is created.
     */
    virtual void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) = 0;

    /**
     * \brief Handle an ACK packet
     * \param qp The queue pair receiving the ACK
     * \param seq The sequence number being ACKed
     * \param path_id The path ID this ACK arrived on
     *
     * Called when an ACK is received. Update qp->m_sndBitmap to mark packet
     * as ACKed, and call qp->Acknowledge(seq) to advance snd_una.
     */
    virtual void OnAckReceived(Ptr<RdmaQueuePair> qp, uint32_t seq,
                              uint8_t path_id) = 0;

    /**
     * \brief Handle a NACK packet
     * \param qp The queue pair receiving the NACK
     * \param seq The sequence number being NACKed
     * \param path_id The path ID this NACK arrived on
     *
     * Called when a NACK is received. Trigger retransmission by resetting
     * snd_nxt (go-back-N) or marking for selective retransmission.
     */
    virtual void OnNackReceived(Ptr<RdmaQueuePair> qp, uint32_t seq,
                               uint8_t path_id) = 0;

    /**
     * \brief Track a sent packet
     * \param qp The queue pair sending the packet
     * \param seq The sequence number of the sent packet
     * \param path_id The path ID this packet is sent on
     *
     * Called after a packet is sent. Update qp->m_sndBitmap to track
     * the packet's path ID for multipath support.
     */
    virtual void OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq,
                             uint8_t path_id) = 0;

    /**
     * \brief Check if a packet should be retransmitted
     * \param qp The queue pair
     * \param seq The sequence number to check
     * \return True if packet should be retransmitted
     *
     * Used in selective repeat mode to skip already-ACKed packets.
     */
    virtual bool ShouldRetransmit(Ptr<RdmaQueuePair> qp, uint64_t seq) = 0;

    /**
     * \brief Schedule a retransmission timer
     * \param qp The queue pair
     * \param seq The sequence number to retransmit
     *
     * Optional: schedule timeout-based retransmission (not currently used).
     */
    virtual void ScheduleRetransmission(Ptr<RdmaQueuePair> qp, uint64_t seq) {}

    /**
     * \brief Handle a timeout event
     * \param qp The queue pair
     *
     * Optional: handle RTO-based retransmission (not currently used).
     */
    virtual void OnTimeout(Ptr<RdmaQueuePair> qp) {}

protected:
    Ptr<RdmaHw> m_rdmaHw;    ///< Reference to parent RdmaHw
    uint32_t m_retxMode;      ///< Retransmission mode (0=go-back-N, 1=selective repeat)
};

} // namespace ns3

#endif /* RDMA_HW_RELIABILITY_H */
