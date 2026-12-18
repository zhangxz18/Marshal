#ifndef RDMA_HW_CC_EQDS_H
#define RDMA_HW_CC_EQDS_H

#include "rdma-hw-cc-algorithm.h"
#include <ns3/header.h>
#include <ns3/event-id.h>
#include <deque>
#include <map>
#include <tuple>

namespace ns3 {

// A real wire header, following the existing UDP/SeqTs or ACK header.
// Credit is payload bytes; pull numbers and targets count payload MTUs.
class EqdsHeader : public Header {
public:
    enum Kind { DATA = 0, RTS = 1, PULL = 2 };
    static const uint8_t CONTROL_TOS = 0x20;
    uint64_t kind = DATA, target = 0, pull = 0;
    static TypeId GetTypeId();
    TypeId GetInstanceTypeId() const override;
    uint32_t GetSerializedSize() const override { return 24; }
    void Serialize(Buffer::Iterator i) const override;
    uint32_t Deserialize(Buffer::Iterator i) override;
    void Print(std::ostream& os) const override;
};

class RdmaCongestionControlEqds : public RdmaCongestionControl {
public:
    static TypeId GetTypeId();
    void Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) override;
    void HandleAck(Ptr<RdmaQueuePair>, Ptr<Packet>, CustomHeader&, uint8_t) override {}
    void HandleCnp(Ptr<RdmaQueuePair>, Ptr<Packet>, CustomHeader&, uint8_t) override {}
    void UpdateRate(Ptr<RdmaQueuePair>, uint8_t) override {}
    DataRate GetCurrentRate(Ptr<RdmaQueuePair> qp, uint8_t) override;
    void OnFlowComplete(Ptr<RdmaQueuePair> qp) override;
    void ReceivePull(Ptr<RdmaQueuePair> qp, const EqdsHeader& header);
    static void ApplyPull(Ptr<RdmaQueuePair> qp, uint64_t pull);
    void OnDataSent(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, uint32_t bytes, bool retransmission);
private:
    uint64_t Target(Ptr<RdmaQueuePair> qp) const;
    void SendRts(Ptr<RdmaQueuePair> qp);
    void CheckRts(Ptr<RdmaQueuePair> qp);
    EventId m_rtsEvent;
    uint64_t m_window = 0, m_lastActivity = 0, m_rtsCount = 0, m_dataCount = 0;
    uint64_t m_newSent = 0;
};

// One scheduler per receiving NIC, shared by all its incoming QPs.
// Each QP represents one tunnel in this CC-only adaptation.
class EqdsReceiver : public Object {
public:
    static TypeId GetTypeId();
    static Time CreditInterval(uint32_t wireBytes, uint64_t bitsPerSecond);
    void Demand(Ptr<RdmaHw> hw, uint32_t nic, const CustomHeader& ch,
                const EqdsHeader& header, bool rts);
private:
    using Key = std::tuple<uint32_t, uint32_t, uint16_t, uint16_t, uint16_t>;
    struct Sender {
        uint64_t target = 0, pull = 0;
        bool active = false;
    };
    void Tick();
    void SendPull(const Key& key, const Sender& sender);
    void DoDispose() override;
    Ptr<RdmaHw> m_hw;
    uint32_t m_nic = 0;
    std::map<Key, Sender> m_senders;
    std::deque<Key> m_active;
    EventId m_event;
    Time m_next;
};

} // namespace ns3
#endif
