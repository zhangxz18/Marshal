#ifndef RDMA_HW_REL_BITMAP_H
#define RDMA_HW_REL_BITMAP_H

#include "rdma-hw-reliability.h"

#include <ns3/event-id.h>

#include <map>

namespace ns3 {

class RdmaReliabilityBitmap : public RdmaReliability {
public:
    static TypeId GetTypeId();

    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void OnAckReceived(Ptr<RdmaQueuePair> qp, uint32_t seq, uint8_t path_id) override;
    void OnNackReceived(Ptr<RdmaQueuePair> qp, uint32_t seq, uint8_t path_id) override;
    uint32_t OnPacketSent(Ptr<RdmaQueuePair> qp, uint64_t seq,
                          uint8_t path_id) override;
    bool ShouldRetransmit(Ptr<RdmaQueuePair> qp, uint64_t seq) override;
    bool HasPendingRetransmission() const override;
    uint64_t PendingRetransmissionCount() const override { return m_pendingRetransmissions.size(); }
    bool TakePendingRetransmission(Ptr<RdmaQueuePair> qp, uint64_t& seq,
                                   uint8_t& path_id) override;
    void OnFlowComplete(Ptr<RdmaQueuePair> qp) override;

    /**
     * Get the out-of-order degree: the gap (in packets) between the highest
     * received PSN in the bitmap and the expected PSN (bitmap base).
     */
    uint32_t GetOooDegree(Ptr<RdmaQueuePair> qp);

private:
    uint64_t m_lastPrintTime;   ///< Last OOO print timestamp (ns)
    uint32_t m_maxOooDegree;    ///< Max OOO degree since last print
    bool m_fixedBufferMode;
    uint64_t m_rtoNs;
    std::map<uint64_t, uint64_t> m_lastSentNs;
    std::map<uint64_t, uint8_t> m_pendingRetransmissions;
    EventId m_rtoEvent;

    void ArmRto(Ptr<RdmaQueuePair> qp);
    void HandleRto(Ptr<RdmaQueuePair> qp);
};

} // namespace ns3

#endif /* RDMA_HW_REL_BITMAP_H */
