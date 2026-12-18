#include "switch-node.h"
#include <ns3/rdma-data-loss-tracker.h>
#include "ns3/boolean.h"
#include "ns3/double.h"
#include "ns3/flow-id-tag.h"
#include "ns3/int-header.h"
#include "ns3/ipv4-address.h"
#include "ns3/ipv4-header.h"
#include "ns3/ipv4.h"
#include "ns3/packet.h"
#include "ns3/pause-header.h"
#include "ns3/uinteger.h"
#include "ppp-header.h"
#include "qbb-net-device.h"
#include <cmath>
#include "ns3/common.h"

#define PRINT_QUEUE
// PRINT_UTIL / PRINT_QUEUE_PERIOD are now runtime-configurable (see config keys
// PRINT_UTIL, PRINT_QUEUE_PERIOD and their *_NODES variants). The enable state
// lives in the m_printUtil / m_printQueuePeriod members.
#define FPCC_REORDER_DEBUG 0
#define FPCC_PORT_TRACE_START_NS 2024000000
#define FPCC_PORT_TRACE_END_NS 2024010000

//#define PRINT_INCASTQUEUE
//#define PRINT_PFC
#define PRINT_UTIL_PERIOD_US 10
#define PRINT_QUEUE_PERIOD_US 10
#define PRINT_QUEUE_START_S 2.05
#define PRINT_QUEUE_END_S 2.20
#define OOO_MOTIVATION_PATH_MAP_START_NS 2050000000

namespace ns3 {
NS_OBJECT_ENSURE_REGISTERED(SwitchNode);

static bool IsOooDelayMotivationQueue(uint32_t nodeId, uint32_t nextHop) {
    return (nodeId == 0 && (nextHop == 2 || nextHop == 3)) ||
           (nodeId == 2 && nextHop == 1) ||
           (nodeId == 3 && nextHop == 1);
}

TypeId SwitchNode::GetTypeId(void) {
    static TypeId tid =
        TypeId("ns3::SwitchNode")
            .SetParent<Node>()
            .AddConstructor<SwitchNode>()
            .AddAttribute("PfcEnabled", "Enable PAUSE/RESUME generation and MMU pause state", BooleanValue(true),
                          MakeBooleanAccessor(&SwitchNode::m_pfcEnabled), MakeBooleanChecker())
            .AddAttribute("LossyIngressBytes", "Optional ingress per-priority total capacity including reserve, shared and headroom", UintegerValue(0),
                          MakeUintegerAccessor(&SwitchNode::m_lossyIngressBytes), MakeUintegerChecker<uint32_t>())
            .AddAttribute("EcnEnabled", "Enable ECN marking.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&SwitchNode::m_ecnEnabled),
                          MakeBooleanChecker())
            .AddAttribute("CcMode", "CC mode.", UintegerValue(0),
                          MakeUintegerAccessor(&SwitchNode::m_ccMode),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("AckHighPrio",
                          "Set high priority for ACK/NACK or not",
                          UintegerValue(1),
                          MakeUintegerAccessor(&SwitchNode::m_ackHighPrio),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("BwProbeRedEnabled",
                          "Enable hard tail-drop threshold for ssprobe BW-probe packets in queue 2.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&SwitchNode::m_bwProbeRedEnabled),
                          MakeBooleanChecker())
            .AddAttribute("BwProbeRedQueuePkts",
                          "Queue-2 threshold in packets for ssprobe BW-probe tail-drop.",
                          UintegerValue(10),
                          MakeUintegerAccessor(&SwitchNode::m_bwProbeRedQueuePkts),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("MaxRtt", "Max Rtt of the network",
                          UintegerValue(9000),
                          MakeUintegerAccessor(&SwitchNode::m_maxRtt),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("TcdEnabled",
                          "Enable Ternary Congestion Notification",
                          BooleanValue(false),
                          MakeBooleanAccessor(&SwitchNode::m_tcdEnabled),
                          MakeBooleanChecker())
            .AddAttribute("TON", "max(Ton)", UintegerValue(50),
                          MakeUintegerAccessor(&SwitchNode::m_maxton),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("RoutingMode",
                          "Routing mode: 0=ECMP (hash-per-flow), 1=per-packet random spraying",
                          UintegerValue(0),
                          MakeUintegerAccessor(&SwitchNode::m_routingMode),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("PrintUtil", "Enable periodic switch utilization debug printing.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&SwitchNode::m_printUtil),
                          MakeBooleanChecker())
            .AddAttribute("PrintQueuePeriod", "Enable periodic switch queue debug printing.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&SwitchNode::m_printQueuePeriod),
                          MakeBooleanChecker())
            .AddAttribute("PrintQueueArrival", "Enable per-packet switch queue debug printing.",
                          BooleanValue(true),
                          MakeBooleanAccessor(&SwitchNode::m_printQueueArrival),
                          MakeBooleanChecker())
            .AddAttribute("PrintPathMap",
                          "Print each observed flow/path-id to next-hop mapping once.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&SwitchNode::m_printPathMap),
                          MakeBooleanChecker())
            .AddAttribute("PrintQueuePeriodUs", "Periodic switch queue sampling interval in microseconds.",
                          UintegerValue(PRINT_QUEUE_PERIOD_US),
                          MakeUintegerAccessor(&SwitchNode::m_printQueuePeriodUs),
                          MakeUintegerChecker<uint32_t>(1));
    return tid;
}

SwitchNode::SwitchNode() {
    m_ecmpSeed = m_id;
    m_routingMode = 0;
    m_bwProbeRedEnabled = false;
    m_bwProbeRedQueuePkts = 10;
    m_printUtil = false;
    m_printQueuePeriod = false;
    m_printQueueArrival = true;
    m_printPathMap = false;
    m_printQueuePeriodUs = PRINT_QUEUE_PERIOD_US;
    m_arIndex = 0;
    m_node_type = 1;
    m_mmu = CreateObject<SwitchMmu>();
    for (uint32_t i = 0; i < pCnt; i++)
        for (uint32_t j = 0; j < pCnt; j++)
            for (uint32_t k = 0; k < qCnt; k++)
                m_bytes[i][j][k] = 0;
    for (uint32_t i = 0; i < pCnt; i++)
        m_txBytes[i] = 0;
    for (uint32_t i = 0; i < pCnt; i++)
        m_lastPktSize[i] = m_lastPktTs[i] = 0;
    for (uint32_t i = 0; i < pCnt; i++)
        m_u[i] = 0;

    for (uint32_t i = 0; i < pCnt; i++) {
        for (uint32_t j = 0; j < qCnt; j++) {
            m_lastRESUME_ts[i][j] = 0;
            m_period_ts[i][j] = 0;
            m_lastRESUME_qlen[i][j] = 0;
            m_pausednum[i][j] = 0;
            m_tcdState[i][j] =
                0; // 0: non-congestion; 1: checking qlen trend (previous is
                   // undetermined); 2: undetermined; 3 congestion
            m_queueC[i][j] = 0;
            m_ingqueueC[i][j] = 0;
        }
    }
    for (uint32_t i = 0; i < pCnt; i++) {
        m_txBytes_tmp[i] = 0;
        m_txDataBytes_tmp[i] = 0;
    }
}

void SwitchNode::StartDebugPrints() {
    // Node selection is handled by third.cc, which only sets m_printUtil /
    // m_printQueuePeriod on the configured node list.
    if (m_printUtil) {
        Simulator::Schedule(MicroSeconds(PRINT_UTIL_PERIOD_US), &SwitchNode::PrintUtil, this);
    }
    if (m_printQueuePeriod) {
        Simulator::Schedule(MicroSeconds(m_printQueuePeriodUs), &SwitchNode::PrintQueuePeriod, this);
    }
}

uint32_t SwitchNode::AdaptiveRouting(Ptr<const Packet> p, CustomHeader &ch) {
    (void)p;
    auto entry = m_rtTable.find(ch.dip);
    if (entry == m_rtTable.end() || entry->second.empty()) {
        return static_cast<uint32_t>(-1);
    }

    uint32_t qIndex;
    if (ch.GetIpv4IsBwProbe() && ch.l3Prot == 0x11) {
        qIndex = 2;
    } else if (ch.l3Prot == 0xFF || ch.l3Prot == 0xFE || ch.l3Prot == 0xFA ||
        (m_ackHighPrio && (ch.l3Prot == 0xFD || ch.l3Prot == 0xFC))) {
        qIndex = 0;
    } else {
        qIndex = (ch.l3Prot == 0x06 ? 1 : ch.udp.pg);
    }

    const std::vector<int>& nexthops = entry->second;
    uint32_t n = nexthops.size();
    uint32_t start = m_arIndex % n;
    uint32_t best = start;
    uint32_t bestQlen = m_mmu->GetEgressQlen(nexthops[start], qIndex);
    for (uint32_t k = 1; k < n; ++k) {
        uint32_t i = (start + k) % n;
        const uint32_t qlen = m_mmu->GetEgressQlen(nexthops[i], qIndex);
        if (qlen < bestQlen) {
            best = i;
            bestQlen = qlen;
        }
    }
    m_arIndex = best + 1;

    return nexthops[best];
}

int SwitchNode::GetOutDev(Ptr<const Packet> p, CustomHeader& ch) {
    // look up entries
    auto entry = m_rtTable.find(ch.dip);

    // no matching entry
    if (entry == m_rtTable.end())
        return -1;

    // entry found
    auto& nexthops = entry->second;

    uint32_t idx;
    if (m_routingMode == ROUTING_MODE_RPS) {
        // Per-packet random spraying: randomly pick one of the equal-cost paths
        idx = rand() % nexthops.size();
    } else if (m_routingMode == ROUTING_MODE_PKTRR) {
        // Per-packet round-robin: pick one of the equal-cost paths in a round-robin way
         // next index to use for each destination
        idx = m_rrIndex % nexthops.size();
        m_rrIndex = (m_rrIndex + 1) % 1024;
    } else if (m_routingMode == ROUTING_MODE_AR) {
        return static_cast<int>(AdaptiveRouting(p, ch));
    } else if (m_routingMode == ROUTING_MODE_ECMPwIPID) {
        // Multipath: include ipid (contains path_id) in hash for path diversity
        union {
            uint8_t u8[4 + 4 + 2 + 2 + 2];  // +2 for ipid (14 bytes total)
            uint32_t u32[4];
        } buf;
        buf.u32[0] = ch.sip;
        buf.u32[1] = ch.dip;
        if (ch.l3Prot == 0x6)  // TCP
            buf.u32[2] = ch.tcp.sport | ((uint32_t)ch.tcp.dport << 16);
        else if (ch.l3Prot == 0x11)  // UDP
            buf.u32[2] = ch.udp.sport | ((uint32_t)ch.udp.dport << 16);
        else if (ch.l3Prot == 0xFC || ch.l3Prot == 0xFD)  // ACK/NACK
            buf.u32[2] = ch.ack.sport | ((uint32_t)ch.ack.dport << 16);

        // NEW: Include ipid in hash (contains path_id for multipath)
        buf.u32[3] = ch.ipid & 0xF;
        // buf.u32[3] = ch.ipid;
        idx = EcmpHash(buf.u8, 14, m_ecmpSeed) % nexthops.size();  // 14 = 12 + 2 bytes
    } else {
        // ECMP:  signle path ECMP (default)
        union {
            uint8_t u8[4 + 4 + 2 + 2];  // +2 for ipid (14 bytes total)
            uint32_t u32[3];
        } buf;
        buf.u32[0] = ch.sip;
        buf.u32[1] = ch.dip;
        if (ch.l3Prot == 0x6)  // TCP
            buf.u32[2] = ch.tcp.sport | ((uint32_t)ch.tcp.dport << 16);
        else if (ch.l3Prot == 0x11)  // UDP
            buf.u32[2] = ch.udp.sport | ((uint32_t)ch.udp.dport << 16);
        else if (ch.l3Prot == 0xFC || ch.l3Prot == 0xFD)  // ACK/NACK
            buf.u32[2] = ch.ack.sport | ((uint32_t)ch.ack.dport << 16);


        idx = EcmpHash(buf.u8, 12, m_ecmpSeed) % nexthops.size();  // 14 = 12 + 2 bytes
    } 
    uint32_t outDev = nexthops[idx];
    uint64_t nowNs = Simulator::Now().GetTimeStep();
    if (m_printPathMap &&
        nowNs >= OOO_MOTIVATION_PATH_MAP_START_NS && GetId() == 0 &&
        ch.l3Prot == 0x11 && ch.udp.pg == 3) {
        uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
        uint16_t dstid = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
        uint8_t pathId = ch.ipid & 0xF;
        uint64_t mappingKey = ((uint64_t)srcid << 32) |
                              ((uint64_t)dstid << 16) |
                              (uint64_t)pathId;
        static std::unordered_map<uint64_t, bool> printed;
        if (!printed[mappingKey]) {
            printed[mappingKey] = true;
            std::cout << "[PATH_MAP] " << nowNs
                      << " Node" << GetId()
                      << " flow=" << srcid << "->" << dstid
                      << " path=" << (int)pathId
                      << " outPort=" << outDev
                      << " nextHop=" << GetNextHopNodeId(outDev)
                      << std::endl;
        }
    }
    return nexthops[idx];
}

void SwitchNode::CheckAndSendPfc(uint32_t inDev, uint32_t qIndex) {
    if (!m_pfcEnabled) return;
    Ptr<QbbNetDevice> device = DynamicCast<QbbNetDevice>(m_devices[inDev]);
    if (m_mmu->CheckShouldPause(inDev, qIndex)) {
        device->SendPfc(qIndex, 0);
        m_mmu->SetPause(inDev, qIndex);
#ifdef PRINT_PFC
        std::cout << Simulator::Now().GetMicroSeconds() << " PAUSE " << inDev
                  << " at " << GetId() << std::endl;
#endif
    }
}
void SwitchNode::CheckAndSendResume(uint32_t inDev, uint32_t qIndex) {
    if (!m_pfcEnabled) return;
    Ptr<QbbNetDevice> device = DynamicCast<QbbNetDevice>(m_devices[inDev]);
    if (m_mmu->CheckShouldResume(inDev, qIndex)) {
        device->SendPfc(qIndex, 1);
        m_mmu->SetResume(inDev, qIndex);
#ifdef PRINT_PFC
        std::cout << Simulator::Now().GetMicroSeconds() << " RESUME " << inDev
                  << " at " << GetId() << std::endl;
#endif
    }
}

void SwitchNode::RecordCongestionDrop(Ptr<Packet> p, CustomHeader& ch, uint32_t port, uint32_t queue) {
    auto& stats = m_lossyStats[{port, queue}];
    ++stats.drops;
    stats.dropBytes += p->GetSize();
    if (ch.l3Prot == 0x11 && !ch.GetIpv4IsBwProbe()) {
        ++stats.dataDrops;
        RdmaDataAttemptTag attempt;
        if (p->PeekPacketTag(attempt))
            RdmaDataLossTracker::MarkDrop(ch.sip, ch.dip, ch.udp.sport, ch.udp.dport,
                ch.udp.pg, ch.udp.seq, attempt.GetAttemptId(), RdmaDataLossTracker::SWITCH_DROP);
    } else if (ch.GetIpv4IsBwProbe()) ++stats.probeDrops;
}

void SwitchNode::PrintLossyStats() {
    if (!m_lossyIngressBytes) return;
    for (const auto& entry : m_lossyStats)
        std::cout << "[SWITCH_INGRESS_SUMMARY] node=" << GetId() << " port=" << entry.first.first
                  << " queue=" << entry.first.second << " limit_bytes=" << m_lossyIngressBytes
                  << " peak_bytes=" << entry.second.peak << " drops=" << entry.second.drops
                  << " drop_bytes=" << entry.second.dropBytes << " data_drops=" << entry.second.dataDrops
                  << " probe_drops=" << entry.second.probeDrops << std::endl;
}

void SwitchNode::SendToDev(Ptr<Packet> p, CustomHeader& ch) {
    int idx = GetOutDev(p, ch);
    if (idx >= 0) {
        NS_ASSERT_MSG(
            m_devices[idx]->IsLinkUp(),
            "The routing table look up should return link that is up");

        // determine the qIndex
        //
        // ack=0xFC nack=0xFD cnp=0xFF
        uint32_t qIndex;
        if (ch.GetIpv4IsBwProbe() && ch.l3Prot == 0x11) {
            qIndex = 2;
        } else if (ch.l3Prot == 0xFF || ch.l3Prot == 0xFE || ch.l3Prot == 0xFA ||
            (m_ackHighPrio &&
             (ch.l3Prot == 0xFD ||
              ch.l3Prot == 0xFC))) { // QCN or PFC or NACK or RFP, go highest priority
            qIndex = 0;
        } else {
            qIndex =
                (ch.l3Prot == 0x06 ? 1 : ch.udp.pg); // if TCP, put to queue 1
        }

        // admission control
        FlowIdTag t;
        p->PeekPacketTag(t);
        uint32_t inDev = t.GetFlowId();
        if (qIndex != 0) { // not highest priority
            if (ch.GetIpv4IsBwProbe() && qIndex == 2 &&
                m_bwProbeRedEnabled && m_bwProbeRedQueuePkts > 0 &&
                m_mmu->GetEgressQlen(idx, qIndex) + p->GetSize() >
                    m_bwProbeRedQueuePkts * p->GetSize()) {
                return; // Drop low-priority BW probe
            }
            if (m_mmu->CheckIngressAdmission(inDev, qIndex, p->GetSize()) &&
                m_mmu->CheckEgressAdmission(
                    idx, qIndex,
                    p->GetSize())) { // Admission control
                m_mmu->UpdateIngressAdmission(inDev, qIndex, p->GetSize());
                m_mmu->UpdateEgressAdmission(idx, qIndex, p->GetSize());
                if (m_lossyIngressBytes) {
                    auto& stats = m_lossyStats[{inDev, qIndex}];
                    stats.peak = std::max(stats.peak, m_mmu->GetIngressQlen(inDev, qIndex) + m_mmu->hdrm_bytes[inDev][qIndex]);
                }
                uint16_t dstid = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
                uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
#if FPCC_REORDER_DEBUG
                if (qIndex == 3 &&
                    Simulator::Now().GetTimeStep() >= FPCC_PORT_TRACE_START_NS &&
                    Simulator::Now().GetTimeStep() <= FPCC_PORT_TRACE_END_NS &&
                    GetId() == 0 &&
                    srcid >= 6 && srcid <= 9 &&
                    dstid >= 10 && dstid <= 13) {
                    std::cout << "[NODE0_PORT_TRACE] " << Simulator::Now().GetTimeStep()
                              << " Node" << GetId()
                              << " outPort=" << idx
                              << " nextHop=" << GetNextHopNodeId(idx)
                              << " src=" << srcid
                              << " dst=" << dstid
                              << " path=" << (ch.ipid & 0xF)
                              << " size=" << p->GetSize()
                              << " qlen=" << m_mmu->GetEgressQlen(idx, qIndex)
                              << std::endl;
                }
#endif
#ifdef PRINT_QUEUE
                if (srcid == 11) {
                    m_queueC[idx][qIndex] += p->GetSize();
                    m_ingqueueC[inDev][qIndex] += p->GetSize();
                }
                if (m_printQueuePeriod && m_printQueueArrival && qIndex > 1 &&
                    Simulator::Now().GetSeconds() > 2.00 &&
                    Simulator::Now().GetSeconds() < 2.1) {
                    if (GetId() >= 0 && GetId() <= 5) {
                        if (1) {
                            std::cout << "[PrintQueue] "<< Simulator::Now().GetTimeStep() << " Node" << GetId() << " EgressPort"
                                      << idx << " NextHop" << GetNextHopNodeId(idx) << " Qindex" << qIndex << " QueueSize: "
                                      << m_mmu->GetEgressQlen(idx, qIndex) << " (pkt src: node" << srcid << ", dst: node" << dstid << ")"
                                      << std::endl;
                        }
                    }
                }
#endif
#ifdef PRINT_INCASTQUEUE
                if (dstid == 101 && qIndex > 1) {
                    std::cout << GetId() << " Queue "
                              << Simulator::Now().GetTimeStep() << " "
                              << m_mmu->GetEgressQlen(idx, qIndex) << std::endl;
                }
#endif

            } else {
                if (m_lossyIngressBytes) RecordCongestionDrop(p, ch, inDev, qIndex);
                return; // Drop
            }
            CheckAndSendPfc(inDev, qIndex);
        }
        m_bytes[inDev][idx][qIndex] += p->GetSize();
        m_devices[idx]->SwitchSend(qIndex, p, ch);
    } else
        return; // Drop
}

uint32_t SwitchNode::EcmpHash(const uint8_t* key, size_t len, uint32_t seed) {
    uint32_t h = seed;
    if (len > 3) {
        const uint32_t* key_x4 = (const uint32_t*)key;
        size_t i = len >> 2;
        do {
            uint32_t k = *key_x4++;
            k *= 0xcc9e2d51;
            k = (k << 15) | (k >> 17);
            k *= 0x1b873593;
            h ^= k;
            h = (h << 13) | (h >> 19);
            h += (h << 2) + 0xe6546b64;
        } while (--i);
        key = (const uint8_t*)key_x4;
    }
    if (len & 3) {
        size_t i = len & 3;
        uint32_t k = 0;
        key = &key[i - 1];
        do {
            k <<= 8;
            k |= *key--;
        } while (--i);
        k *= 0xcc9e2d51;
        k = (k << 15) | (k >> 17);
        k *= 0x1b873593;
        h ^= k;
    }
    h ^= len;
    h ^= h >> 16;
    h *= 0x85ebca6b;
    h ^= h >> 13;
    h *= 0xc2b2ae35;
    h ^= h >> 16;
    return h;
}

void SwitchNode::SetEcmpSeed(uint32_t seed) { m_ecmpSeed = seed; }

void SwitchNode::AddTableEntry(Ipv4Address& dstAddr, uint32_t intf_idx) {
    uint32_t dip = dstAddr.Get();
    m_rtTable[dip].push_back(intf_idx);
}

void SwitchNode::ClearTable() { m_rtTable.clear(); }

// This function can only be called in switch mode
bool SwitchNode::SwitchReceiveFromDevice(Ptr<NetDevice> device,
                                         Ptr<Packet> packet, CustomHeader& ch) {
    
#ifdef PRINT_RTT
    if (ch.udp.seq % 1000000 == 0){

        std::cout << "[SWitchRTT] " << Simulator::Now().GetTimeStep() << " Node" << GetId() 
        << " Receive Packet with seq " << ch.udp.seq << " from src:" << Ipv4Address(ch.sip) << " to dst:" << Ipv4Address(ch.dip) << std::endl;
    }
#endif 
    SendToDev(packet, ch);
    return true;
}

void SwitchNode::SwitchNotifyDequeue(uint32_t ifIndex, uint32_t qIndex,
                                     Ptr<Packet> p) {
    FlowIdTag t;
    p->PeekPacketTag(t);
    if (qIndex != 0) {
        uint32_t inDev = t.GetFlowId();
        m_mmu->RemoveFromIngressAdmission(inDev, qIndex, p->GetSize());
        m_mmu->RemoveFromEgressAdmission(ifIndex, qIndex, p->GetSize());
        m_bytes[inDev][ifIndex][qIndex] -= p->GetSize();
        CustomHeader ch(CustomHeader::L2_Header | CustomHeader::L3_Header |
                        CustomHeader::L4_Header);
        p->PeekHeader(ch);
        uint16_t dstid = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
        uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
        // Accumulate tx bytes for periodic utilization sampling. Node selection
        // is handled in third.cc (m_printUtil is only set on configured nodes).
        // if (qIndex > 1 && (dstid == 7 || dstid == 8)) {
        if (m_printUtil && qIndex > 1) {
            m_txBytes_tmp[ifIndex] += p->GetSize();
            if (!ch.GetIpv4IsBwProbe()) {
                m_txDataBytes_tmp[ifIndex] += p->GetSize();
            }
        }
#ifdef PRINT_QUEUE
        // if (srcid == 11) {
        //     m_queueC[ifIndex][qIndex] -= p->GetSize();
        //     m_ingqueueC[inDev][qIndex] -= p->GetSize();
        // }
        // if (qIndex > 1 && Simulator::Now().GetSeconds() > 2.019 &&
        //     Simulator::Now().GetSeconds() < 2.027) {
        //     if (GetId() == 4) {
        //         if (dstid == 8) {
        //             std::cout << GetId() << " Queue "
        //                       << Simulator::Now().GetTimeStep() << " "
        //                       << m_mmu->GetEgressQlen(ifIndex, qIndex)
        //                       << std::endl;
        //         }
        //         if (srcid == 11 || srcid == 10) {
        //             // std::cout<<GetId()<<" IngQueue
        //             // "<<Simulator::Now().GetTimeStep()<<"
        //             // "<<m_mmu->GetIngressQlen(inDev,qIndex)<<std::endl;
        //         }
        //         if (srcid == 11) {
        //             // std::cout<<GetId()<<" IngQueueC
        //             // "<<Simulator::Now().GetTimeStep()<<"
        //             // "<<m_ingqueueC[inDev][qIndex]<<std::endl;
        //         }
        //     } else if (GetId() == 3) {
        //         // if(dstid == 7 || dstid == 8)
        //         //{
        //         // std::cout<<GetId()<<" Queue
        //         // "<<Simulator::Now().GetTimeStep()<<"
        //         // "<<m_mmu->GetEgressQlen(ifIndex,qIndex)<<std::endl;
        //         //}
        //     } else {
        //         // std::cout<<GetId()<<" Queue
        //         // "<<Simulator::Now().GetTimeStep()<<"
        //         // "<<m_mmu->GetEgressQlen(ifIndex,qIndex)<<std::endl;
        //     }
        //     if (srcid == 11) {
        //         std::cout << GetId() << " QueueC "
        //                   << Simulator::Now().GetTimeStep() << " "
        //                   << m_queueC[ifIndex][qIndex] << std::endl;
        //     }
        // }
#endif
#ifdef PRINT_INCASTQUEUE
        if (dstid == 101 && qIndex > 1) {
            std::cout << GetId() << " Queue " << Simulator::Now().GetTimeStep()
                      << " " << m_mmu->GetEgressQlen(ifIndex, qIndex)
                      << std::endl;
        }
#endif

        if (m_pausednum[ifIndex][qIndex] > p->GetSize()) {
            m_pausednum[ifIndex][qIndex] -= p->GetSize();
            if (Simulator::Now().GetSeconds() < 2.021 &&
                Simulator::Now().GetSeconds() > 2.02 &&
                (GetId() == 1 || GetId() == 2 || GetId() == 3)) {
                // std::cout<<Simulator::Now()<<" Update pausednum in switch
                // "<<GetId()<<" to "<< m_pausednum[ifIndex][qIndex]
                // <<std::endl;
            }
        } else if (m_pausednum[ifIndex][qIndex] > 0 &&
                   m_pausednum[ifIndex][qIndex] <= p->GetSize()) {
            m_pausednum[ifIndex][qIndex] = 0;
            if (Simulator::Now().GetSeconds() < 2.021 &&
                Simulator::Now().GetSeconds() > 2.02 &&
                (GetId() == 1 || GetId() == 2 || GetId() == 3)) {
                // std::cout<<Simulator::Now()<<" Update pausednum in switch
                // "<<GetId()<<" to "<< "0" <<std::endl;
            }
        }
        if (m_ecnEnabled && !m_tcdEnabled) {
            bool egressCongested = m_mmu->ShouldSendCN(ifIndex, qIndex);
            if (egressCongested) {
                PppHeader ppp;
                Ipv4Header h;
                p->RemoveHeader(ppp);
                p->RemoveHeader(h);
                h.SetEcn((Ipv4Header::EcnType)0x03);
                p->AddHeader(h);
                p->AddHeader(ppp);
            }
        } else if (m_ccMode == 13) // PCN  NP-ECN
        {
            bool egressCongested = m_mmu->ShouldSendCN(ifIndex, qIndex);
            if (egressCongested && m_pausednum[ifIndex][qIndex] == 0) {
                PppHeader ppp;
                Ipv4Header h;
                p->RemoveHeader(ppp);
                p->RemoveHeader(h);
                h.SetEcn((Ipv4Header::EcnType)0x03);
                p->AddHeader(h);
                p->AddHeader(ppp);
                // std::cout<<"PCN in switch!!"<<std::endl;

                uint16_t dstid =
                    ((Ipv4Address(h.GetDestination()).Get()) >> 8) & 0xffff;
                if (dstid == 7 && Simulator::Now().GetSeconds() < 2.021 &&
                    Simulator::Now().GetSeconds() > 2.02 &&
                    (GetId() == 1 || GetId() == 2 || GetId() == 3)) {
                    // std::cout<<Simulator::Now()<<" NP-ECN marks in switch
                    // "<<GetId()<<std::endl;
                }
            }
        } else if (m_tcdEnabled /*m_ccMode == 15*/) {
            bool egressCongested = m_mmu->ShouldSendCN(ifIndex, qIndex);
            double now = Simulator::Now().GetMicroSeconds();
            if (m_lastRESUME_ts[ifIndex][qIndex] &&
                (now - m_lastRESUME_ts[ifIndex][qIndex] <= m_maxton)) {
                m_tcdState[ifIndex][qIndex] = 2;
            } else {
                if (m_tcdState[ifIndex][qIndex] == 0 ||
                    m_tcdState[ifIndex][qIndex] == 3) {
                    if (egressCongested) {
                        m_tcdState[ifIndex][qIndex] = 3;
                    } else {
                        m_tcdState[ifIndex][qIndex] = 0;
                    }

                } else if (m_tcdState[ifIndex][qIndex] == 2) {
                    uint32_t qlen = m_mmu->GetEgressQlen(ifIndex, qIndex);
                    if (!egressCongested) {
                        m_tcdState[ifIndex][qIndex] = 0;
                    } else {
                        uint32_t preqlen = m_lastRESUME_qlen[ifIndex][qIndex];
                        if (qlen < preqlen) {
                            m_tcdState[ifIndex][qIndex] = 1; // queue decrease
                            m_period_ts[ifIndex][qIndex] = now;
                            m_lastRESUME_qlen[ifIndex][qIndex] = qlen;
                        } else {
                            m_tcdState[ifIndex][qIndex] = 3;
                        }
                    }
                } else // we are leaving the undetermined state. queue checking
                       // per T.
                {
                    if (now - m_period_ts[ifIndex][qIndex] >= m_maxton) {
                        uint32_t preqlen = m_lastRESUME_qlen[ifIndex][qIndex];
                        uint32_t qlen = m_mmu->GetEgressQlen(ifIndex, qIndex);
                        if ((qlen < preqlen) && egressCongested) {
                            m_tcdState[ifIndex][qIndex] = 1; // queue decrease
                            m_period_ts[ifIndex][qIndex] = now;
                            m_lastRESUME_qlen[ifIndex][qIndex] = qlen;
                        } else if ((qlen >= preqlen) && egressCongested) {
                            m_tcdState[ifIndex][qIndex] = 3;
                        } else {
                            m_tcdState[ifIndex][qIndex] = 0;
                        }
                    }
                }
            }

            if (m_tcdState[ifIndex][qIndex] == 2 ||
                m_tcdState[ifIndex][qIndex] == 3) {
                PppHeader ppp;
                Ipv4Header h;
                p->RemoveHeader(ppp);
                p->RemoveHeader(h);
                if (h.GetEcn() != 0x03 && m_tcdState[ifIndex][qIndex] == 2) {
                    // std::cout<<"HERE mark the undertermined!"<<std::endl;
                    h.SetEcn((Ipv4Header::EcnType)0x02);
                }
                if (m_tcdState[ifIndex][qIndex] == 3) {
                    h.SetEcn((Ipv4Header::EcnType)0x03);

                    if (GetId() == 3 && Simulator::Now().GetSeconds() > 2.02 &&
                        Simulator::Now().GetSeconds() < 2.021) {
                        // std::cout<<"MARK ECN elsewhere?"<<std::endl;
                    }
                }
                p->AddHeader(h);
                p->AddHeader(ppp);
            }
        }
        // CheckAndSendPfc(inDev, qIndex);
        CheckAndSendResume(inDev, qIndex);
    }
    if (1) {
        uint8_t* buf = p->GetBuffer();
        if (buf[PppHeader::GetStaticSize() + 9] == 0x11) { // udp packet
            IntHeader* ih = (IntHeader*)&buf[PppHeader::GetStaticSize() + 20 +
                                             8 + 6]; // ppp, ip, udp, SeqTs, INT
            Ptr<QbbNetDevice> dev =
                DynamicCast<QbbNetDevice>(m_devices[ifIndex]);
            if (m_ccMode == 3 || m_ccMode == CC_MODE_POSEIDON) { // HPCC
                ih->PushHop(Simulator::Now().GetTimeStep(), m_txBytes[ifIndex],
                            dev->GetQueue()->GetNBytesTotal(),
                            dev->GetDataRate().GetBitRate());
            } else if (m_ccMode == 10) { // HPCC-PINT
                uint64_t t = Simulator::Now().GetTimeStep();
                uint64_t dt = t - m_lastPktTs[ifIndex];
                if (dt > m_maxRtt)
                    dt = m_maxRtt;
                uint64_t B = dev->GetDataRate().GetBitRate() / 8; // Bps
                uint64_t qlen = dev->GetQueue()->GetNBytesTotal();
                double newU;

                /**************************
                 * approximate calc
                 *************************/
                int b = 20, m = 16, l = 20; // see log2apprx's paremeters
                int sft = logres_shift(b, l);
                double fct =
                    1 << sft; // (multiplication factor corresponding to sft)
                double log_T = log2(m_maxRtt) * fct; // log2(T)*fct
                double log_B = log2(B) * fct;        // log2(B)*fct
                double log_1e9 = log2(1e9) * fct;    // log2(1e9)*fct
                double qterm = 0;
                double byteTerm = 0;
                double uTerm = 0;
                if ((qlen >> 8) > 0) {
                    int log_dt = log2apprx(dt, b, m, l); // ~log2(dt)*fct
                    int log_qlen =
                        log2apprx(qlen >> 8, b, m, l); // ~log2(qlen / 256)*fct
                    qterm = pow(2, (log_dt + log_qlen + log_1e9 - log_B -
                                    2 * log_T) /
                                       fct) *
                            256;
                    // 2^((log2(dt)*fct+log2(qlen/256)*fct+log2(1e9)*fct-log2(B)*fct-2*log2(T)*fct)/fct)*256
                    // ~= dt*qlen*1e9/(B*T^2)
                }
                if (m_lastPktSize[ifIndex] > 0) {
                    int byte = m_lastPktSize[ifIndex];
                    int log_byte = log2apprx(byte, b, m, l);
                    byteTerm =
                        pow(2, (log_byte + log_1e9 - log_B - log_T) / fct);
                    // 2^((log2(byte)*fct+log2(1e9)*fct-log2(B)*fct-log2(T)*fct)/fct)
                    // ~= byte*1e9 / (B*T)
                }
                if (m_maxRtt > dt && m_u[ifIndex] > 0) {
                    int log_T_dt =
                        log2apprx(m_maxRtt - dt, b, m, l); // ~log2(T-dt)*fct
                    int log_u = log2apprx(int(round(m_u[ifIndex] * 8192)), b, m,
                                          l); // ~log2(u*512)*fct
                    uTerm = pow(2, (log_T_dt + log_u - log_T) / fct) / 8192;
                    // 2^((log2(T-dt)*fct+log2(u*512)*fct-log2(T)*fct)/fct)/512
                    // = (T-dt)*u/T
                }
                newU = qterm + byteTerm + uTerm;

#if 0
				/**************************
				 * accurate calc
				 *************************/
				double weight_ewma = double(dt) / m_maxRtt;
				double u;
				if (m_lastPktSize[ifIndex] == 0)
					u = 0;
				else{
					double txRate = m_lastPktSize[ifIndex] / double(dt); // B/ns
					u = (qlen / m_maxRtt + txRate) * 1e9 / B;
				}
				newU = m_u[ifIndex] * (1 - weight_ewma) + u * weight_ewma;
				printf(" %lf\n", newU);
#endif

                /************************
                 * update PINT header
                 ***********************/
                uint16_t power = Pint::encode_u(newU);
                if (power > ih->GetPower())
                    ih->SetPower(power);

                m_u[ifIndex] = newU;
            }
        }
    }
    m_txBytes[ifIndex] += p->GetSize();
    m_lastPktSize[ifIndex] = p->GetSize();
    m_lastPktTs[ifIndex] = Simulator::Now().GetTimeStep();
}

int SwitchNode::logres_shift(int b, int l) {
    static int data[] = {0, 0, 1, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4,
                         5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5};
    return l - data[b];
}

int SwitchNode::log2apprx(int x, int b, int m, int l) {
    int x0 = x;
    int msb = int(log2(x)) + 1;
    if (msb > m) {
        x = (x >> (msb - m) << (msb - m));
#if 0
		x += + (1 << (msb - m - 1));
#else
        int mask = (1 << (msb - m)) - 1;
        if ((x0 & mask) > (rand() & mask))
            x += 1 << (msb - m);
#endif
    }
    return int(log2(x) * (1 << logres_shift(b, l)));
}

void SwitchNode::SwitchNotifyRESUME(uint32_t ifIndex, uint32_t qIndex) {
    m_lastRESUME_ts[ifIndex][qIndex] = Simulator::Now().GetMicroSeconds();
    m_lastRESUME_qlen[ifIndex][qIndex] = m_mmu->GetEgressQlen(ifIndex, qIndex);

    m_pausednum[ifIndex][qIndex] = m_mmu->GetEgressQlen(ifIndex, qIndex);

    if (Simulator::Now().GetSeconds() < 2.021 &&
        Simulator::Now().GetSeconds() > 2.02 &&
        (GetId() == 1 || GetId() == 2 || GetId() == 3)) {
        // std::cout<<Simulator::Now()<<" Update pausednum in switch
        // "<<GetId()<<" to "<< m_pausednum[ifIndex][qIndex] <<std::endl;
    }
}

void SwitchNode::PrintUtil() {
    if (!m_printUtil) {
        return;
    }
    for (uint32_t i = 0; i < pCnt; i++) {
        if (m_txDataBytes_tmp[i] > 0) {
            double util = m_txDataBytes_tmp[i] * 8.0 /
                          (100 * PRINT_UTIL_PERIOD_US * 1e3) * 100;
            if (Simulator::Now().GetSeconds() > 2.0) {
                std::cout << "[PRINT_UTIL_DATA] " << Simulator::Now().GetNanoSeconds()
                          << " Node" << GetId() << " Port" << i << " util "
                          << util << std::endl;
            }
        }
        if (m_txBytes_tmp[i] > 0) {
        double util = m_txBytes_tmp[i] * 8.0 / (100 * PRINT_UTIL_PERIOD_US * 1e3) * 100;
            if (Simulator::Now().GetSeconds() > 2.0) {
                std::cout <<"[PRINT_UTIL] " << Simulator::Now().GetNanoSeconds() << " Node" << GetId() << " Port" << i << " util "
                        << util << std::endl;
            }
        }
        m_txBytes_tmp[i] = 0;
        m_txDataBytes_tmp[i] = 0;
    }
    if (m_printUtil) {
        Simulator::Schedule(MicroSeconds(PRINT_UTIL_PERIOD_US), &SwitchNode::PrintUtil, this);
    }
}

void SwitchNode::PrintQueue() {
    if (GetId() == 1 || GetId() == 2 || GetId() == 3 || GetId() == 4) {
        if (idxc < 100 && qIndexc < 100) {
            std::cout << GetId() << " QueueC " << Simulator::Now().GetTimeStep()
                      << " " << m_queueC[idxc][qIndexc] << std::endl;
        }
        Simulator::Schedule(MicroSeconds(2), &SwitchNode::PrintQueue, this);
    }
}

uint32_t SwitchNode::GetNextHopNodeId(uint32_t port) {
    Ptr<NetDevice> dev = m_devices[port];
    Ptr<Channel> ch = dev->GetChannel();
    // point-to-point channel has 2 devices; pick the one that isn't ours
    Ptr<NetDevice> remote = ch->GetDevice(0);
    if (remote == dev)
        remote = ch->GetDevice(1);
    return remote->GetNode()->GetId();
}

void SwitchNode::PrintQueuePeriod() {
    if (!m_printQueuePeriod) {
        return;
    }
    if (Simulator::Now().GetSeconds() >= PRINT_QUEUE_START_S &&
        Simulator::Now().GetSeconds() < PRINT_QUEUE_END_S) {
        for (uint32_t i = 1; i < m_devices.size(); i++) {
            uint32_t nextHop = GetNextHopNodeId(i);
            if (!IsOooDelayMotivationQueue(GetId(), nextHop)) {
                continue;
            }
            uint32_t q = 3;
            uint32_t qlen = m_mmu->GetEgressQlen(i, q);
            std::cout << "[PrintQueue] " << Simulator::Now().GetTimeStep()
                      << " Node" << GetId()
                      << " EgressPort" << i
                      << " NextHop" << nextHop
                      << " Qindex" << q
                      << " QueueSize: " << qlen
                      << std::endl;
        }
    }
    if (m_printQueuePeriod) {
        Simulator::Schedule(MicroSeconds(m_printQueuePeriodUs), &SwitchNode::PrintQueuePeriod, this);
    }
}

} /* namespace ns3 */
