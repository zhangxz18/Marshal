#include "rdma-hw-cc-mprdma.h"
#include "rdma-hw-cc-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/custom-header.h>
#include <ns3/simulator.h>
#include <ns3/ipv4-address.h>
#include <ns3/log.h>
#include <algorithm>
#include <ns3/qbb-header.h>
#include <ns3/rdma-hw-reliability.h>

namespace ns3 {

namespace {

static const uint32_t MPRDMA_PACKET_BYTES = 1000;

void
SyncMprdmaWindows(Ptr<RdmaQueuePair> qp)
{
    uint32_t total_window_bytes =
        std::max(1u, static_cast<uint32_t>(std::max(1.0, qp->Mprdma().m_cwnd) * MPRDMA_PACKET_BYTES));
    qp->SetWin(total_window_bytes);
    return;
}

} // namespace

NS_LOG_COMPONENT_DEFINE("RdmaCongestionControlMprdma");
NS_OBJECT_ENSURE_REGISTERED(RdmaCongestionControlMprdma);

TypeId RdmaCongestionControlMprdma::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaCongestionControlMprdma")
        .SetParent<RdmaCongestionControl>()
        .SetGroupName("PointToPoint");
    return tid;
}

void RdmaCongestionControlMprdma::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    m_rdmaHw = hw;
    m_ccMode = CC_MODE_MPRDMA;
    SyncMprdmaWindows(qp);
}

void RdmaCongestionControlMprdma::HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                             CustomHeader& ch, uint8_t path_id) {
    uint8_t cnp = (ch.ack.flags >> qbbHeader::FLAG_CNP) & 3;
    uint64_t ack_seq = ch.ack.seq;
    uint64_t late_delta_bytes =
        static_cast<uint64_t>(qp->Mprdma().m_late_ack_delta_pkts) * MPRDMA_PACKET_BYTES;
    uint64_t snd_ool =
        (qp->Mprdma().m_snd_ooh > late_delta_bytes) ? (qp->Mprdma().m_snd_ooh - late_delta_bytes) : 0;
    bool late_ack = qp->Mprdma().m_has_ack_clock && (ack_seq < snd_ool);
    // Optional recovery adaptation: without an echoed ReTx bit, conservatively
    // exempt ACKs of any PSN that has been retransmitted locally. Old modes
    // retain exactly the original pruning behavior.
    if (qp->m_ooo_retx_mode == REL_MPRDMA_RECOVERY && qp->m_reliability &&
        qp->m_reliability->WasRetransmitted(ack_seq)) late_ack = false;

    qp->Mprdma().m_last_acked_pathid = path_id;
    qp->Mprdma().m_last_ack_was_late = late_ack;
    if (late_ack) {
        qp->Mprdma().m_last_late_pathid = path_id;
    }
    qp->Mprdma().m_has_ack_clock = true;
    qp->Mprdma().m_snd_ooh = std::max(qp->Mprdma().m_snd_ooh, ack_seq);

    if (cnp != 0) {
        qp->Mprdma().m_cwnd = std::max(1.0, qp->Mprdma().m_cwnd - 0.5);
    } else {
        qp->Mprdma().m_cwnd += 1.0 / std::max(1.0, qp->Mprdma().m_cwnd);
    }

    if (late_ack) {
        qp->Mprdma().m_cwnd = std::max(1.0, qp->Mprdma().m_cwnd - 1.0);
    }

    SyncMprdmaWindows(qp);
    double new_rate = qp->Mprdma().m_cwnd * 8 * 1.048 *MPRDMA_PACKET_BYTES / (qp->m_baseRtt * 1e-9);
    uint32_t nic_idx = m_rdmaHw->GetNicIdxOfQp(qp);
    uint64_t line_rate = m_rdmaHw->m_nic[nic_idx].dev->GetDataRate().GetBitRate();
    new_rate = new_rate > 1e6 ? (new_rate > line_rate ? line_rate : new_rate) : 1e6;
    // mp-rdma doesn't pacing
    // m_rdmaHw->ChangeRate(qp, new_rate);
    if (m_rdmaHw->m_printRate) {
        std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_rdmaHw->m_node->GetId()
        << " QP " << *qp << " Update rate to " << new_rate*1e-9 << "Gbps" << std::endl;
    }
}

void RdmaCongestionControlMprdma::HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                             CustomHeader& ch, uint8_t path_id) {
    // not cnp, ignore
}

void RdmaCongestionControlMprdma::UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    // no periodic update, only update on ACKs
}

DataRate RdmaCongestionControlMprdma::GetCurrentRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    return qp->m_rate;
}
// Register this CC algorithm with ID (choose an unused ID, e.g., 10)
REGISTER_CC_ALGORITHM(CC_MODE_MPRDMA, RdmaCongestionControlMprdma);

} // namespace ns3
