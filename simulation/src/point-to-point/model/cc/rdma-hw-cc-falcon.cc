#include "rdma-hw-cc-falcon.h"
#include "rdma-hw-cc-factory.h"
#include <algorithm>
#include <iostream>
#include <ns3/abort.h>
#include <cmath>
#include <ns3/custom-header.h>
#include <ns3/ipv4-address.h>
#include <ns3/log.h>
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>

namespace ns3 {

namespace {

constexpr double kFalconMinCwndBytes = 1000.0;
constexpr double kAckedBytes = 1000.0;
constexpr double kMinRateBps = 1e6;

void
ConfigureSwiftScales(double max_rate_bps, double max_cwnd_bytes,
                     double* fs_range, double* scale_alpha,
                     double* scale_beta)
{
    double base_target = 1000 * 8.0 / max_rate_bps * 1e9 * 2 + 2 * 2000;
    *fs_range = 5.0 * base_target;

    double safe_max_cwnd = std::max(max_cwnd_bytes, kFalconMinCwndBytes + 1.0);
    double denom = 1 / std::sqrt(kFalconMinCwndBytes) - 1 / std::sqrt(safe_max_cwnd);
    if (std::abs(denom) < 1e-9) {
        *scale_alpha = 0.0;
        *scale_beta = 0.0;
        return;
    }

    *scale_alpha = *fs_range / denom;
    *scale_beta = -*scale_alpha / std::sqrt(safe_max_cwnd);
}

double
UpdateSwiftWindow(double current_cwnd, double previous_cwnd, uint64_t delay,
                  uint64_t target_delay, bool can_decrease, double alpha,
                  double beta, double max_mdf, double max_cwnd_bytes)
{
    double new_cwnd = current_cwnd;
    if (delay < target_delay) {
        new_cwnd += alpha / std::max(1.0, current_cwnd) * kAckedBytes;
    } else if (can_decrease && delay > 0) {
        double decrease_factor = std::max(
            1.0 - beta * static_cast<double>(delay - target_delay) / delay,
            1.0 - max_mdf);
        new_cwnd *= decrease_factor;
    }

    (void)previous_cwnd;
    return std::min(std::max(new_cwnd, kFalconMinCwndBytes), max_cwnd_bytes);
}

} // namespace

NS_LOG_COMPONENT_DEFINE("RdmaCongestionControlFalcon");
NS_OBJECT_ENSURE_REGISTERED(RdmaCongestionControlFalcon);

TypeId
RdmaCongestionControlFalcon::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::RdmaCongestionControlFalcon")
            .SetParent<RdmaCongestionControl>()
            .SetGroupName("PointToPoint");
    return tid;
}

void
RdmaCongestionControlFalcon::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw)
{
    m_rdmaHw = hw;
    m_ccMode = CC_MODE_FALCON;

    uint32_t nic_idx = m_rdmaHw->GetNicIdxOfQp(qp);
    DataRate line_rate = m_rdmaHw->m_nic[nic_idx].dev->GetDataRate();
    double line_rate_bps = line_rate.GetBitRate();
    double max_cwnd_bytes = GetMaxCwndBytes(qp);
    double initial_shared_cwnd = std::max(
        kFalconMinCwndBytes, 1.05 * line_rate_bps * qp->m_baseRtt * 1e-9 / 8.0);
    initial_shared_cwnd = std::min(initial_shared_cwnd, max_cwnd_bytes);
    double initial_path_cwnd = std::max(
        kFalconMinCwndBytes,
        initial_shared_cwnd / std::max<uint8_t>(1, qp->m_num_paths));

    qp->m_rate = line_rate;
    qp->m_max_rate = line_rate;

    for (uint8_t path_id = 0; path_id < qp->m_num_paths; ++path_id) {
        qp->Falcon().m_path_cwnd[path_id] = initial_path_cwnd;
        qp->Falcon().m_path_prev_cwnd[path_id] = initial_path_cwnd;
        qp->Falcon().m_lastDecreaseTime[path_id] = 0;
        qp->Falcon().m_lastDecreaseSeq[path_id] = 0;
        ConfigureSwiftScales(line_rate_bps, max_cwnd_bytes,
                             &qp->Falcon().m_fs_range[path_id],
                             &qp->Falcon().m_scale_alpha[path_id],
                             &qp->Falcon().m_scale_beta[path_id]);
    }

    NS_ABORT_MSG_IF(hw->m_falcon_nic_cc && hw->m_rx_reliability_mode != 1,
                    "Falcon NIC CC requires finite shared RX buffer");
    NS_ABORT_MSG_IF(hw->m_falcon_plb_repath && qp->m_num_paths >= 16,
                    "Falcon PLB requires spare physical IDs: use fewer than 16 logical paths");
    qp->Falcon().m_ncwnd = hw->m_falcon_nic_max_packets * static_cast<double>(hw->m_mtu);
    qp->Falcon().m_min_ncwnd = qp->Falcon().m_ncwnd;
    PublishWindows(qp);
    uint64_t min_rtt = std::max<uint64_t>(1, GetMinRtt(qp));
    for (uint8_t path_id = 0; path_id < qp->m_num_paths; ++path_id) {
        qp->Falcon().m_target_delay[path_id] = CalculateTargetDelay(
            min_rtt, qp->Falcon().m_path_cwnd[path_id],
            qp->Falcon().m_scale_alpha[path_id],
            qp->Falcon().m_scale_beta[path_id],
            qp->Falcon().m_fs_range[path_id]);
    }
}

void
RdmaCongestionControlFalcon::HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                       CustomHeader& ch, uint8_t path_id)
{
    (void)p;
    if (path_id >= qp->m_num_paths) {
        return;
    }

    uint64_t now = Simulator::Now().GetTimeStep();
    uint64_t min_rtt = std::max<uint64_t>(1, GetMinRtt(qp));
    uint64_t delay = now >= ch.ack.ih.ts ? (now - ch.ack.ih.ts) : min_rtt;
    double max_cwnd_bytes = GetMaxCwndBytes(qp);

    if (m_rdmaHw->m_falcon_ooo_send_enabled && qp->m_ooo_enabled &&
        qp->m_ooo_send_mode == 1) {
        UpdateOooSendState(qp, path_id, delay, min_rtt);
    }

    qp->Falcon().m_path_prev_cwnd[path_id] = qp->Falcon().m_path_cwnd[path_id];
    qp->Falcon().m_target_delay[path_id] = CalculateTargetDelay(
        min_rtt, qp->Falcon().m_path_cwnd[path_id],
        qp->Falcon().m_scale_alpha[path_id],
        qp->Falcon().m_scale_beta[path_id],
        qp->Falcon().m_fs_range[path_id]);

    bool can_decrease_path =
        (now - qp->Falcon().m_lastDecreaseTime[path_id]) >= min_rtt;

    qp->Falcon().m_path_cwnd[path_id] = UpdateSwiftWindow(
        qp->Falcon().m_path_cwnd[path_id], qp->Falcon().m_path_prev_cwnd[path_id],
        delay, qp->Falcon().m_target_delay[path_id], can_decrease_path,
        m_rdmaHw->m_swift_alpha, m_rdmaHw->m_swift_beta,
        m_rdmaHw->m_swift_max_mdf, max_cwnd_bytes);

    if (qp->Falcon().m_path_cwnd[path_id] < qp->Falcon().m_path_prev_cwnd[path_id]) {
        qp->Falcon().m_lastDecreaseTime[path_id] = now;
        qp->Falcon().m_lastDecreaseSeq[path_id] = qp->snd_nxt;
    }

    if (m_rdmaHw->m_falcon_nic_cc) {
        FalconRxBufferTag feedback;
        if (p->PeekPacketTag(feedback)) {
            auto& state = qp->Falcon();
            state.m_rx_peak_bytes = std::max(state.m_rx_peak_bytes, feedback.bytes);
            if (feedback.bytes < m_rdmaHw->m_falcon_nic_target_bytes) {
                state.m_ncwnd += m_rdmaHw->m_falcon_nic_ai_packets * m_rdmaHw->m_mtu;
            } else if (now >= state.m_nic_last_decrease + std::max(min_rtt, delay)) {
                double fraction = static_cast<double>(feedback.bytes - m_rdmaHw->m_falcon_nic_target_bytes) /
                                  std::max<uint64_t>(1, feedback.bytes);
                state.m_ncwnd *= 1.0 - std::min(m_rdmaHw->m_falcon_nic_max_md,
                                                m_rdmaHw->m_falcon_nic_md * fraction);
                state.m_nic_last_decrease = now;
                ++state.m_nic_decreases;
            }
            state.m_ncwnd = std::max<double>(m_rdmaHw->m_mtu, std::min(state.m_ncwnd,
                m_rdmaHw->m_falcon_nic_max_packets * static_cast<double>(m_rdmaHw->m_mtu)));
            state.m_min_ncwnd = std::min(state.m_min_ncwnd, state.m_ncwnd);
        }
    }
    PublishWindows(qp);

    double conn_cwnd = m_rdmaHw->m_falcon_nic_cc ? qp->GetWin() : SumPathCwnds(qp);
    double new_rate = conn_cwnd * 8 * 1.048 / (min_rtt * 1e-9);
    new_rate = std::min(std::max(new_rate, kMinRateBps),
                        static_cast<double>(qp->m_max_rate.GetBitRate()));
    m_rdmaHw->ChangeRate(qp, DataRate(static_cast<uint64_t>(new_rate)));
}

void
RdmaCongestionControlFalcon::OnFlowComplete(Ptr<RdmaQueuePair> qp)
{
    if (m_rdmaHw->m_falcon_nic_cc || m_rdmaHw->m_falcon_plb_repath)
        std::cout << "[FALCON_SUMMARY] nic_decreases=" << qp->Falcon().m_nic_decreases
                  << " min_ncwnd_bytes=" << qp->Falcon().m_min_ncwnd
                  << " rx_peak_bytes=" << qp->Falcon().m_rx_peak_bytes
                  << " repaths=" << qp->FalconLb().m_repaths << std::endl;
}

void
RdmaCongestionControlFalcon::HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                       CustomHeader& ch, uint8_t path_id)
{
    (void)qp;
    (void)p;
    (void)ch;
    (void)path_id;
}

void
RdmaCongestionControlFalcon::UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id)
{
    (void)qp;
    (void)path_id;
}

DataRate
RdmaCongestionControlFalcon::GetCurrentRate(Ptr<RdmaQueuePair> qp,
                                            uint8_t path_id)
{
    (void)path_id;
    return qp->m_rate;
}

uint64_t
RdmaCongestionControlFalcon::GetMinRtt(Ptr<RdmaQueuePair> qp) const
{
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t min_rtt = m_rdmaHw->m_pairRtt[srcid][dstid];
    return min_rtt > 0 ? min_rtt : qp->m_baseRtt;
}

double
RdmaCongestionControlFalcon::GetMaxCwndBytes(Ptr<RdmaQueuePair> qp) const
{
    uint32_t nic_idx = m_rdmaHw->GetNicIdxOfQp(qp);
    double line_rate_bps = m_rdmaHw->m_nic[nic_idx].dev->GetDataRate().GetBitRate();
    return std::max(kFalconMinCwndBytes,
                    line_rate_bps * qp->m_baseRtt * 1e-9 / 8.0);
}

double
RdmaCongestionControlFalcon::SumPathCwnds(Ptr<RdmaQueuePair> qp) const
{
    double sum = 0.0;
    for (uint8_t path_id = 0; path_id < qp->m_num_paths; ++path_id) {
        sum += qp->Falcon().m_path_cwnd[path_id];
    }
    return std::max(sum, kFalconMinCwndBytes);
}

double
RdmaCongestionControlFalcon::CalculateTargetDelay(uint64_t min_rtt,
                                                  double cwnd_bytes,
                                                  double scale_alpha,
                                                  double scale_beta,
                                                  double fs_range) const
{
    double delay_offset = scale_alpha / std::sqrt(std::max(cwnd_bytes, 1.0)) +
                          scale_beta;
    delay_offset = std::max(0.0, std::min(delay_offset, fs_range));
    return min_rtt + delay_offset;
}

void
RdmaCongestionControlFalcon::PublishWindows(Ptr<RdmaQueuePair> qp)
{
    double window = SumPathCwnds(qp);
    if (m_rdmaHw->m_falcon_nic_cc) window = std::min(window, qp->Falcon().m_ncwnd);
    qp->SetWin(std::max(1u, static_cast<uint32_t>(window)));
    for (uint8_t path_id = 0; path_id < qp->m_num_paths; ++path_id) {
        qp->m_win_per_path[path_id] = std::max(
            1u, static_cast<uint32_t>(qp->Falcon().m_path_cwnd[path_id]));
    }
}

void
RdmaCongestionControlFalcon::UpdateOooSendState(Ptr<RdmaQueuePair> qp,
                                                uint8_t path_id,
                                                uint64_t delay,
                                                uint64_t min_rtt)
{
    double qdelay = (static_cast<double>(delay) - static_cast<double>(min_rtt)) * 1e-9;
    qp->m_ooo_dq_trace[path_id] = qdelay;
    qp->m_ooo_dq_ref[path_id] = qdelay;
    qp->m_ooo_dq_sampled[path_id] = true;
    qp->m_ooo_dq_good_rtts[path_id]++;

    double min_qdelay = qp->m_ooo_dq_ref[path_id];
    bool have_sample = false;
    for (uint8_t i = 0; i < qp->m_num_paths; i++) {
        if (!qp->m_ooo_dq_sampled[i]) {
            continue;
        }
        min_qdelay = have_sample ? std::min(min_qdelay, qp->m_ooo_dq_ref[i])
                                 : qp->m_ooo_dq_ref[i];
        have_sample = true;
    }
    for (uint8_t i = 0; i < qp->m_num_paths; i++) {
        if (qp->m_ooo_dq_sampled[i]) {
            qp->m_ooo_dq_min_trace[i] = min_qdelay;
        }
    }
}

REGISTER_CC_ALGORITHM(CC_MODE_FALCON, RdmaCongestionControlFalcon);

} // namespace ns3
