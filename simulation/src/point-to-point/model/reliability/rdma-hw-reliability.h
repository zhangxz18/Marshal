#ifndef RDMA_HW_RELIABILITY_H
#define RDMA_HW_RELIABILITY_H

#include <ns3/object.h>
#include <cstdint>

namespace ns3 {

enum ReliabilityMode : uint32_t {
    REL_GBN = 0, REL_BITMAP = 1, REL_ER = 2, REL_RACK_FLOW = 3,
    REL_RACK_PATH = 4, REL_RTO = 5, REL_ECMP_SR = 6,
    REL_MPRDMA_RECOVERY = 7, REL_UET_OOO = 8,
};

inline bool IsPacketTimerReliability(uint32_t mode) {
    switch (mode) {
    case REL_ER: case REL_RACK_FLOW: case REL_RACK_PATH: case REL_RTO:
    case REL_ECMP_SR: case REL_MPRDMA_RECOVERY: case REL_UET_OOO:
        return true;
    default: return false;
    }
}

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
    virtual uint32_t OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq,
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

    /** True when a packet-specific NAK/RTO retransmission is queued. */
    virtual bool HasPendingRetransmission() const { return false; }
    // Read-only backlog observation for receiver-driven credit control.
    virtual uint64_t PendingRetransmissionCount() const { return 0; }
    virtual bool BlocksNewData() const { return false; }
    virtual bool WasRetransmitted(uint64_t seq) const { return false; }

    /**
     * Remove and return the next packet-specific retransmission request.
     * The caller sends this packet independently of the normal send window.
     */
    virtual bool TakePendingRetransmission(Ptr<RdmaQueuePair> qp,
                                           uint64_t& seq,
                                           uint8_t& path_id) {
        return false;
    }

    /** Cancel timers and discard state when the QP completes. */
    virtual void OnFlowComplete(Ptr<RdmaQueuePair> qp) {}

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
    uint32_t m_retxMode;      ///< 0=GBN, 1=SR, 2=ER, 3=flow RACK-TLP, 4=path RACK-TLP, 5=RTO
};

} // namespace ns3

#endif /* RDMA_HW_RELIABILITY_H */
