#include "rdma-hw-cc-eqds.h"
#include "rdma-hw-cc-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/qbb-header.h>
#include <ns3/ipv4-header.h>
#include <ns3/ppp-header.h>
#include <ns3/simulator.h>
#include <ns3/abort.h>
#include <algorithm>
#include <cmath>
#include <iostream>

namespace ns3 {
NS_OBJECT_ENSURE_REGISTERED(EqdsHeader);
NS_OBJECT_ENSURE_REGISTERED(RdmaCongestionControlEqds);
NS_OBJECT_ENSURE_REGISTERED(EqdsReceiver);

TypeId EqdsHeader::GetTypeId() {
    static TypeId tid = TypeId("ns3::EqdsHeader").SetParent<Header>()
        .AddConstructor<EqdsHeader>();
    return tid;
}
TypeId EqdsHeader::GetInstanceTypeId() const { return GetTypeId(); }
void EqdsHeader::Serialize(Buffer::Iterator i) const {
    i.WriteHtonU64(kind); i.WriteHtonU64(target); i.WriteHtonU64(pull);
}
uint32_t EqdsHeader::Deserialize(Buffer::Iterator i) {
    kind = i.ReadNtohU64(); target = i.ReadNtohU64(); pull = i.ReadNtohU64();
    return GetSerializedSize();
}
void EqdsHeader::Print(std::ostream& os) const {
    os << "kind=" << kind << " target=" << target << " pull=" << pull;
}
TypeId RdmaCongestionControlEqds::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaCongestionControlEqds")
        .SetParent<RdmaCongestionControl>().SetGroupName("PointToPoint")
        .AddConstructor<RdmaCongestionControlEqds>();
    return tid;
}
TypeId EqdsReceiver::GetTypeId() {
    static TypeId tid = TypeId("ns3::EqdsReceiver").SetParent<Object>()
        .AddConstructor<EqdsReceiver>();
    return tid;
}

namespace {
void SendControl(Ptr<RdmaHw> hw, uint32_t nic, uint32_t sip, uint32_t dip,
                 uint16_t sport, uint16_t dport, uint16_t pg, const EqdsHeader& eq) {
    Ptr<Packet> p = Create<Packet>();
    p->AddHeader(eq);
    qbbHeader q; q.SetPG(pg); q.SetSport(sport); q.SetDport(dport); q.SetSeq(0);
    p->AddHeader(q);
    Ipv4Header ip;
    ip.SetSource(Ipv4Address(sip)); ip.SetDestination(Ipv4Address(dip));
    ip.SetProtocol(0xFC); ip.SetTtl(64); ip.SetTos(EqdsHeader::CONTROL_TOS);
    ip.SetPayloadSize(p->GetSize()); p->AddHeader(ip);
    PppHeader ppp; ppp.SetProtocol(0x0021); p->AddHeader(ppp);
    hw->m_nic[nic].dev->RdmaEnqueueHighPrioQ(p);
    hw->m_nic[nic].dev->TriggerTransmit();
}
}

void RdmaCongestionControlEqds::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    NS_ABORT_MSG_IF(!qp->m_ooo_enabled || hw->m_rx_reliability_mode != 1 ||
                    qp->m_ooo_retx_mode == 0 || qp->m_ooo_send_mode != 0 ||
                    qp->m_fixed_rate_enabled,
                    "EQDS requires per-packet shared-buffer reliability, in-order sending and credit control");
    m_rdmaHw = hw;
    qp->m_win = 0;
    for (unsigned i = 0; i < 16; ++i) qp->m_win_per_path[i] = 0;
    qp->m_eqdsCredit = qp->m_eqdsPull = qp->m_eqdsConsumed = 0;
    qp->m_eqdsMtu = hw->m_mtu;
    // Include the actual data header in the MTU serialization time.
    double wireBytes = hw->m_mtu + 2 + 20 + CustomHeader::GetUdpHeaderSize() + 24;
    uint64_t packets = hw->m_eqdsWindowPackets;
    if (!packets) packets = std::max<uint64_t>(1, std::ceil(
        qp->m_max_rate.GetBitRate() * (qp->m_baseRtt * 1e-9) / (8 * wireBytes)));
    m_window = packets * hw->m_mtu;
    // Run after the QP's LB and reliability initialization and NIC registration.
    m_rtsEvent = Simulator::ScheduleNow(&RdmaCongestionControlEqds::SendRts, this, qp);
}
DataRate RdmaCongestionControlEqds::GetCurrentRate(Ptr<RdmaQueuePair> qp, uint8_t) {
    return qp->m_max_rate;
}
uint64_t RdmaCongestionControlEqds::Target(Ptr<RdmaQueuePair> qp) const {
    // Request credit for queued work, not for already-transmitted unACKed
    // data. Loss recovery joins demand when the common reliability queues it.
    uint64_t queued = qp->GetSendLimit() > m_newSent ? qp->GetSendLimit() - m_newSent : 0;
    if (qp->m_reliability) queued += qp->m_reliability->PendingRetransmissionCount() * qp->m_eqdsMtu;
    uint64_t demand = std::min(m_window, queued);
    return (qp->m_eqdsConsumed + demand + qp->m_eqdsMtu - 1) / qp->m_eqdsMtu;
}
void RdmaCongestionControlEqds::SendRts(Ptr<RdmaQueuePair> qp) {
    if (qp->IsFinished() || qp->GetEarlyStop()) return;
    EqdsHeader h; h.kind = EqdsHeader::RTS;
    h.target = Target(qp); h.pull = qp->m_eqdsPull;
    ++m_rtsCount;
    SendControl(m_rdmaHw, m_rdmaHw->GetNicIdxOfQp(qp), qp->sip.Get(), qp->dip.Get(),
                qp->sport, qp->dport, qp->m_pg, h);
    m_lastActivity = Simulator::Now().GetNanoSeconds();
    m_rtsEvent = Simulator::Schedule(NanoSeconds(std::max<uint64_t>(1,
        m_rdmaHw->m_eqdsRtsRttFactor * qp->m_baseRtt)),
        &RdmaCongestionControlEqds::CheckRts, this, qp);
}
void RdmaCongestionControlEqds::CheckRts(Ptr<RdmaQueuePair> qp) {
    if (qp->IsFinished() || qp->GetEarlyStop()) return;
    uint64_t timeout = std::max<uint64_t>(1, m_rdmaHw->m_eqdsRtsRttFactor * qp->m_baseRtt);
    uint64_t idle = Simulator::Now().GetNanoSeconds() - m_lastActivity;
    if (idle >= timeout) SendRts(qp);
    else m_rtsEvent = Simulator::Schedule(NanoSeconds(timeout - idle),
        &RdmaCongestionControlEqds::CheckRts, this, qp);
}
void RdmaCongestionControlEqds::ReceivePull(Ptr<RdmaQueuePair> qp, const EqdsHeader& h) {
    if (h.pull > qp->m_eqdsPull) m_lastActivity = Simulator::Now().GetNanoSeconds();
    ApplyPull(qp, h.pull);
    NS_ABORT_MSG_IF(qp->m_eqdsCredit > m_window + qp->m_eqdsMtu,
                    "EQDS credit exceeds BDP window");
    m_rdmaHw->m_nic[m_rdmaHw->GetNicIdxOfQp(qp)].dev->TriggerTransmit();
}
void RdmaCongestionControlEqds::ApplyPull(Ptr<RdmaQueuePair> qp, uint64_t pull) {
    // Cumulative grants survive loss, reordering and duplicate control packets.
    if (pull > qp->m_eqdsPull) {
        qp->m_eqdsCredit += (pull - qp->m_eqdsPull) * qp->m_eqdsMtu;
        qp->m_eqdsPull = pull;
    }
    NS_ABORT_MSG_IF(qp->m_eqdsCredit + qp->m_eqdsConsumed !=
                    qp->m_eqdsPull * qp->m_eqdsMtu, "EQDS credit conservation");
}
void RdmaCongestionControlEqds::OnDataSent(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, uint32_t bytes, bool retransmission) {
    NS_ABORT_MSG_IF(bytes > qp->m_eqdsCredit, "EQDS sent without credit");
    qp->m_eqdsCredit -= bytes; qp->m_eqdsConsumed += bytes; ++m_dataCount;
    if (!retransmission) m_newSent += bytes;
    m_lastActivity = Simulator::Now().GetNanoSeconds();
    EqdsHeader h; h.target = Target(qp); h.pull = qp->m_eqdsPull;
    p->AddHeader(h);
    if (m_rdmaHw->m_printEqds)
        std::cout << "[EQDS_SEND] " << m_lastActivity << " src=" << qp->sip
                  << " dst=" << qp->dip
                  << " sport=" << qp->sport << " bytes=" << bytes
                  << " consumed=" << qp->m_eqdsConsumed << " pull=" << h.pull
                  << " credit=" << qp->m_eqdsCredit << " target=" << h.target << std::endl;
}
void RdmaCongestionControlEqds::OnFlowComplete(Ptr<RdmaQueuePair> qp) {
    Simulator::Cancel(m_rtsEvent);
    std::cout << "[EQDS_SUMMARY] src=" << qp->sip << " sport=" << qp->sport
              << " dst=" << qp->dip
              << " rts=" << m_rtsCount << " data=" << m_dataCount
              << " consumed=" << qp->m_eqdsConsumed << " pull=" << qp->m_eqdsPull
              << " credit=" << qp->m_eqdsCredit << " window=" << m_window << std::endl;
}

void EqdsReceiver::Demand(Ptr<RdmaHw> hw, uint32_t nic, const CustomHeader& ch,
                          const EqdsHeader& h, bool rts) {
    m_hw = hw; m_nic = nic;
    Key key(ch.sip, ch.dip, rts ? ch.ack.sport : ch.udp.sport,
            rts ? ch.ack.dport : ch.udp.dport, rts ? ch.ack.pg : ch.udp.pg);
    Sender& s = m_senders[key];
    s.target = std::max(s.target, h.target);
    // An RTS retry repeats the cumulative grant, never mints fresh credit.
    if (rts && h.pull < s.pull) SendPull(key, s);
    if (s.pull < s.target && !s.active) {
        s.active = true; m_active.push_back(key);
    }
    if (!m_active.empty() && !m_event.IsRunning()) {
        m_event = Simulator::Schedule(std::max(NanoSeconds(0), m_next - Simulator::Now()),
                                     &EqdsReceiver::Tick, this);
    }
}
void EqdsReceiver::SendPull(const Key& k, const Sender& s) {
    EqdsHeader h; h.kind = EqdsHeader::PULL; h.pull = s.pull; h.target = s.target;
    SendControl(m_hw, m_nic, std::get<1>(k), std::get<0>(k),
                std::get<3>(k), std::get<2>(k), std::get<4>(k), h);
    if (m_hw->m_printEqds)
        std::cout << "[EQDS_PULL] " << Simulator::Now().GetNanoSeconds()
                  << " nic=" << m_hw->m_node->GetId() << ":" << m_nic
                  << " src=" << Ipv4Address(std::get<0>(k)) << " sport=" << std::get<2>(k)
                  << " dst=" << Ipv4Address(std::get<1>(k))
                  << " pull=" << h.pull << " target=" << h.target << std::endl;
}
Time EqdsReceiver::CreditInterval(uint32_t wireBytes, uint64_t bitsPerSecond) {
    NS_ABORT_MSG_IF(bitsPerSecond == 0, "EQDS receiver has zero link rate");
    return NanoSeconds(static_cast<uint64_t>(std::ceil(8.0e9 * wireBytes / bitsPerSecond)));
}
void EqdsReceiver::Tick() {
    m_event = EventId();
    if (m_active.empty()) return;
    Key key = m_active.front(); m_active.pop_front();
    Sender& s = m_senders.at(key);
    ++s.pull;
    NS_ABORT_MSG_IF(s.pull > s.target, "EQDS grant exceeds demand");
    if (s.pull < s.target) m_active.push_back(key);
    else s.active = false;
    SendPull(key, s);
    uint32_t wireBytes = m_hw->m_mtu + 2 + 20 + CustomHeader::GetUdpHeaderSize() + 24;
    // Time::Seconds(double) truncates fractional ns in this ns-3 version.
    // Rounding 84.8 ns down to 84 ns overdrives a 100Gb/s receiver by 0.95%,
    // eventually creating queues and retransmissions even in clean incast.
    Time interval = CreditInterval(wireBytes, m_hw->m_nic[m_nic].dev->GetDataRate().GetBitRate());
    m_next = Simulator::Now() + std::max(NanoSeconds(1), interval);
    if (!m_active.empty()) m_event = Simulator::Schedule(m_next - Simulator::Now(),
                                                       &EqdsReceiver::Tick, this);
}
void EqdsReceiver::DoDispose() {
    Simulator::Cancel(m_event); m_active.clear(); m_senders.clear(); m_hw = nullptr;
    Object::DoDispose();
}
REGISTER_CC_ALGORITHM(CC_MODE_EQDS, RdmaCongestionControlEqds);
} // namespace ns3
