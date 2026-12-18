#include "rdma-hw-cc-fpcc.h"
#include "rdma-hw-cc-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/custom-header.h>
#include <ns3/simulator.h>
#include <ns3/ipv4-address.h>
#include <ns3/log.h>
#include <algorithm>
#include <cmath>

// FPCC constants (same as in rdma-hw.cc)
#define FPCC_USE_FIXED_QUEUE_LEN
#define FIXED_QUEUE_LEN (1048 * 8 * 3)
#define EWMA_ALPHA 0.2
#define EWMA_BETA 0.1
#define FPCC_MAX_STAGE 5
#define FPCC_OOO_PROBE_EWMA_ALPHA 0.2

// PRINT_FPCC is now runtime-configurable via the config key PRINT_FPCC (and
// PRINT_FPCC_NODES); the enable state lives in m_rdmaHw->m_printFpcc.
#define FPCC_REORDER_DEBUG 0
#define FPCC_OOO_SEND_DEBUG 0
#define OOO_DEBUG_START_NS 2024000000
#define OOO_DEBUG_END_NS 2025000000

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaCongestionControlFpcc");
NS_OBJECT_ENSURE_REGISTERED(RdmaCongestionControlFpcc);

TypeId RdmaCongestionControlFpcc::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaCongestionControlFpcc")
        .SetParent<RdmaCongestionControl>()
        .SetGroupName("PointToPoint");
    return tid;
}

void RdmaCongestionControlFpcc::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    m_rdmaHw = hw;
    m_ccMode = CC_MODE_FILLPIPE;
}

void RdmaCongestionControlFpcc::HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                           CustomHeader& ch, uint8_t path_id) {
    // Moved from RdmaHw::HandleAckFillPipeCC_MP
    // Per-path ACK handling for multipath FPCC
    bool restarted_from_app_limit = false;
    if (path_id < 16 && qp->m_fpcc_app_wait_new_ack[path_id]) {
        if (ch.GetIpv4IsBwProbe() || ch.ack.seq < qp->m_fpcc_app_psn_stop) {
            return;
        }
        uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
        uint16_t dstid = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
        uint64_t minrtt = m_rdmaHw->m_pairRtt[srcid][dstid];
        qp->m_fpcc_app_wait_new_ack[path_id] = false;
        qp->Fpcc().first_ack_arrived[path_id] = true;
        qp->Fpcc().m_total_acked_pre[path_id] =
            qp->Fpcc().m_total_acked[path_id];
        qp->m_bw_probe_acked_pre_pkts[path_id] =
            qp->m_bw_probe_acked_pkts[path_id];
        qp->Fpcc().snd_nxt_rq[path_id].Clear();
        qp->Fpcc().snd_nxt_rq[path_id].Enqueue(
            qp->Fpcc().m_total_sent[path_id]);
        Simulator::Cancel(qp->Fpcc().m_eventCalculateFPCCTargetRate[path_id]);
        qp->Fpcc().m_eventCalculateFPCCTargetRate[path_id] =
            Simulator::Schedule(
                NanoSeconds(m_rdmaHw->m_fpcc_ratio_basertt2updateinterval *
                            minrtt),
                &RdmaCongestionControlFpcc::DoUpdateRate, this, qp, path_id,
                true);
        restarted_from_app_limit = true;
    }

    if (!restarted_from_app_limit &&
        !qp->Fpcc().first_ack_arrived[path_id]) {
        uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
        uint16_t dstid = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
        uint64_t minrtt = m_rdmaHw->m_pairRtt[srcid][dstid];
        qp->Fpcc().first_ack_arrived[path_id] = true;
        // Schedule per-path rate update
        qp->Fpcc().m_eventCalculateFPCCTargetRate[path_id] = Simulator::Schedule(
            NanoSeconds(m_rdmaHw->m_fpcc_ratio_basertt2updateinterval * minrtt),
            &RdmaCongestionControlFpcc::DoUpdateRate, this, qp, path_id, true);
        qp->Fpcc().snd_nxt_rq[path_id].Enqueue(qp->Fpcc().m_total_sent[path_id]);
    }
    // Update per-path timestamps
    if (qp->Fpcc().first_acked_ts[path_id] == 0) {
        qp->Fpcc().first_acked_ts[path_id] = Simulator::Now().GetNanoSeconds();
    }
    qp->Fpcc().last_acked_ts[path_id] = Simulator::Now().GetNanoSeconds();

    if (m_rdmaHw->m_path_probe_based_ooo_send && qp->m_ooo_enabled &&
        qp->m_ooo_send_mode == 1 && ch.GetIpv4IsPathProbe()) {
        uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
        uint16_t dstid = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
        uint64_t minrtt = m_rdmaHw->m_pairRtt[srcid][dstid];
        uint64_t now = Simulator::Now().GetTimeStep();
        uint64_t delay = 0;
        uint64_t baseline = minrtt;
        if (m_rdmaHw->m_path_probe_use_forward_owd) {
            delay = ch.ack.ih.ts;
            baseline = minrtt / 2;
        } else {
            delay = now >= ch.ack.ih.ts ? (now - ch.ack.ih.ts) : minrtt;
        }
        UpdateOooSendProbeState(qp, path_id, delay, baseline);
    }
}

void RdmaCongestionControlFpcc::HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                           CustomHeader& ch, uint8_t path_id) {
    // FPCC does not use CNP signals
}

void RdmaCongestionControlFpcc::UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    // Rate updates for FPCC are timer-driven (via Simulator::Schedule in HandleAck)
}

DataRate RdmaCongestionControlFpcc::GetCurrentRate(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    return qp->Fpcc().m_targetRate[path_id];
}

void RdmaCongestionControlFpcc::DoUpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                              bool first_period) {
    // Moved from RdmaHw::UpdateFPCCRate_MP
    if (qp->m_fpcc_app_limited ||
        (path_id < 16 && qp->m_fpcc_app_wait_new_ack[path_id])) {
        return;
    }
    if (path_id < 16) {
        qp->m_fpcc_rate_control_started[path_id] = true;
        qp->m_bw_probe_data_credit_pkts[path_id] = 0; // todo: why this???
    }
    DoCalculateTargetCWND(qp, path_id, first_period,
                          m_rdmaHw->m_fpcc_mode, m_rdmaHw->m_fpcc_use_fixed_queue_len);

    // Reschedule for this path
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_rdmaHw->m_pairRtt[srcid][dstid];
    qp->Fpcc().m_eventCalculateFPCCTargetRate[path_id] = Simulator::Schedule(
        NanoSeconds(m_rdmaHw->m_fpcc_ratio_basertt2updateinterval * minrtt),
        &RdmaCongestionControlFpcc::DoUpdateRate, this, qp, path_id, false);
}

void RdmaCongestionControlFpcc::UpdateOooSendState(Ptr<RdmaQueuePair> qp,
                                                   uint8_t path_id,
                                                   double queueing_data) {
    double qdelay = 0.0;
    bool valid_qdelay =
        qp->Fpcc().m_eject_rate[path_id] > 0.0 && queueing_data > 0.0;
    if (valid_qdelay) {
        qdelay = queueing_data / qp->Fpcc().m_eject_rate[path_id];
    }
    if (valid_qdelay) {
        if (!qp->m_ooo_dq_sampled[path_id]) {
            qp->m_ooo_dq_ref[path_id] = qdelay;
            qp->m_ooo_dq_good_rtts[path_id] = 1;
        } else {
            double prev_ewma = qp->m_ooo_dq_ref[path_id];
            if (qdelay - prev_ewma >= m_rdmaHw->m_ooo_send_dq_stable_abs_tol) {
                qp->m_ooo_dq_good_rtts[path_id] = 0;
            } else {
                qp->m_ooo_dq_good_rtts[path_id]++;
            }
            qp->m_ooo_dq_ref[path_id] =
                0.8 * qp->m_ooo_dq_ref[path_id] + 0.2 * qdelay;
        }
        qp->m_ooo_dq_trace[path_id] = qdelay;
        qp->m_ooo_dq_sampled[path_id] = true;
    } else {
        // qp->m_ooo_dq_good_rtts[path_id] = 0;
        // qp->m_ooo_dq_ref[path_id] = 0.0;
        // qp->m_ooo_dq_sampled[path_id] = false;
    }

    double min_qdelay = qp->m_ooo_dq_ref[path_id];
    bool have_sample = false;
    uint8_t valid_samples = 0;
    for (uint8_t i = 0; i < qp->m_num_paths; i++) {
        if (!qp->m_ooo_dq_sampled[i]) {
            continue;
        }
        valid_samples++;
        min_qdelay = have_sample ? std::min(min_qdelay, qp->m_ooo_dq_ref[i])
                                 : qp->m_ooo_dq_ref[i];
        have_sample = true;
    }
    for (uint8_t i = 0; i < qp->m_num_paths; i++) {
        if (qp->m_ooo_dq_sampled[i]) {
            qp->m_ooo_dq_min_trace[i] = min_qdelay;
        }
    }

#if FPCC_OOO_SEND_DEBUG
    if (Simulator::Now().GetTimeStep() >= OOO_DEBUG_START_NS &&
        Simulator::Now().GetTimeStep() <= OOO_DEBUG_END_NS) {
        uint16_t flow_srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        std::cout << "[OOO_DQ_UPDATE] " << Simulator::Now().GetTimeStep()
                  << " Node" << m_rdmaHw->m_node->GetId()
                  << " flow=" << flow_srcid << "->" << flow_dstid
                  << " path=" << (int)path_id
                  << " qdelayNs=" << qdelay * 1e9
                  << " minNs=" << min_qdelay * 1e9
                  << " gapNs=" << (qdelay - min_qdelay) * 1e9
                  << " thresholdNs=" << m_rdmaHw->m_ooo_send_threshold * 1e9
                  << " validSamples=" << (int)valid_samples
                  << " stable=" << qp->m_ooo_dq_good_rtts[path_id]
                  << std::endl;
    }
#endif
}

void RdmaCongestionControlFpcc::UpdateOooSendProbeState(Ptr<RdmaQueuePair> qp,
                                                        uint8_t path_id,
                                                        uint64_t delay,
                                                        uint64_t min_rtt) {
    double qdelay = 0.0;
    if (delay > min_rtt) {
        qdelay = (static_cast<double>(delay) - static_cast<double>(min_rtt)) * 1e-9;
    }

    if (!qp->Fpcc().m_probe_delay_sampled[path_id]) {
        qp->Fpcc().m_probe_delay_ewma[path_id] = qdelay;
        qp->m_ooo_dq_good_rtts[path_id] = 1;
        qp->Fpcc().m_probe_delay_sampled[path_id] = true;
    } else {
        double prev_ewma = qp->Fpcc().m_probe_delay_ewma[path_id];
        if (std::abs(qdelay - prev_ewma) <=
            m_rdmaHw->m_ooo_send_dq_stable_abs_tol) {
            qp->m_ooo_dq_good_rtts[path_id]++;
        } else {
            qp->m_ooo_dq_good_rtts[path_id] = 0;
        }
        qp->Fpcc().m_probe_delay_ewma[path_id] =
            (1.0 - FPCC_OOO_PROBE_EWMA_ALPHA) * prev_ewma +
            FPCC_OOO_PROBE_EWMA_ALPHA * qdelay;
    }

    qp->Fpcc().m_probe_delay_trace[path_id] = qdelay;
    qp->m_ooo_dq_trace[path_id] = qdelay;
    qp->m_ooo_dq_ref[path_id] = qp->Fpcc().m_probe_delay_ewma[path_id];
    qp->m_ooo_dq_sampled[path_id] = true;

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

void RdmaCongestionControlFpcc::DoCalculateTargetCWND(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                                       bool first_period, FPCC_MODE mode,
                                                       bool use_fixed_queue_len) {
    // Moved from RdmaHw::CalculateFPCCTargetCWND_MP_PerPath
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_rdmaHw->m_pairRtt[srcid][dstid];
    uint32_t nic_idx = m_rdmaHw->GetNicIdxOfQp(qp);
    uint64_t line_rate = m_rdmaHw->m_nic[nic_idx].dev->GetDataRate().GetBitRate();
    uint64_t mybdp = line_rate * minrtt * 1e-9;
    double past_inject_rate = qp->Fpcc().m_targetRate[path_id].GetBitRate();
    double target_queue_time = m_rdmaHw->m_fpcc_queue_len_offset_ratio2BDP * m_rdmaHw->m_fpcc_base_rtt * 1e-9;
    uint64_t update_interval_ns = std::max<uint64_t>(
        1, (uint64_t)std::floor(m_rdmaHw->m_fpcc_ratio_basertt2updateinterval *
                                 (double)std::max<uint64_t>(1, minrtt)));
    double interval = update_interval_ns * 1e-9;
    uint64_t now_ns = Simulator::Now().GetTimeStep();
    if (qp->Fpcc().m_pru_probe_active[path_id] &&
        qp->Fpcc().m_pru_probe_end_ts[path_id] > 0 &&
        now_ns > qp->Fpcc().m_pru_probe_end_ts[path_id]) {
        qp->Fpcc().m_pru_probe_active[path_id] = false;
        qp->Fpcc().m_pru_probe_start_ts[path_id] = 0;
        qp->Fpcc().m_pru_probe_send_end_ts[path_id] = 0;
        qp->Fpcc().m_pru_probe_end_ts[path_id] = 0;
        qp->Fpcc().m_bw_probe_episode_type[path_id] = FPCC_BW_PROBE_NONE;
        qp->m_bw_probe_path_end_ts[path_id] = 0;
        qp->Fpcc().m_inc_stage[path_id] = 0;
    }
    bool bw_probe_episode_active =
        qp->Fpcc().m_pru_probe_active[path_id] &&
        qp->Fpcc().m_pru_probe_end_ts[path_id] > 0 &&
        now_ns <= qp->Fpcc().m_pru_probe_end_ts[path_id];
    bool bw_probe_send_phase_active =
        qp->Fpcc().m_pru_probe_active[path_id] &&
        qp->Fpcc().m_pru_probe_send_end_ts[path_id] > 0 &&
        now_ns <= qp->Fpcc().m_pru_probe_send_end_ts[path_id];
    bool in_bw_probe_direct_phase =
        qp->Fpcc().m_pru_probe_active[path_id] &&
        qp->Fpcc().m_pru_probe_start_ts[path_id] > 0 &&
        now_ns > qp->Fpcc().m_pru_probe_start_ts[path_id] &&
        qp->Fpcc().m_pru_probe_end_ts[path_id] > 0 &&
        now_ns <= qp->Fpcc().m_pru_probe_end_ts[path_id];
    // Per-path inflight calculation (OOO-aware by default)
    uint64_t inflight_data = m_rdmaHw->CalculatePathInflight(qp, path_id);

    // Per-path eject rate.  Synthetic BW probes contribute only to ACK-rate
    // sampling, not to sent/inflight/queueing accounting. This follows the
    // startup ssprobe behavior: once probe ACKs arrive, they naturally enter
    // the FPCC ACK-rate estimate through the per-period ACK delta.
    uint64_t data_acked_delta = qp->Fpcc().m_total_acked[path_id] -
                                qp->Fpcc().m_total_acked_pre[path_id];
    uint64_t bw_probe_acked_delta =
        qp->m_bw_probe_acked_pkts[path_id] - qp->m_bw_probe_acked_pre_pkts[path_id];
    bool pru_probe_ack_update =
        !first_period && in_bw_probe_direct_phase && bw_probe_acked_delta > 0;
    double data_eject_rate_sample =
        data_acked_delta * 1000.0 * 8 * 1.048 / interval;
    double probe_eject_rate_sample =
        bw_probe_acked_delta * 1000.0 * 8 * 1.048 / interval;
    double new_eject_rate = m_rdmaHw->m_fpcc_probe_ack_rate_split ?
        data_eject_rate_sample : data_eject_rate_sample + probe_eject_rate_sample;

    double snd_nxt_1rttbefore;
    if (first_period) {
        qp->Fpcc().m_eject_rate[path_id] = new_eject_rate;
        if (m_rdmaHw->m_fpcc_probe_ack_rate_split &&
            bw_probe_acked_delta > 0) {
            qp->Fpcc().m_probe_eject_rate[path_id] = probe_eject_rate_sample;
            qp->Fpcc().m_probe_eject_rate_initialized[path_id] = true;
        }
        if (use_fixed_queue_len) {
            qp->Fpcc().m_current_queue_offset[path_id] = FIXED_QUEUE_LEN;
        } else {
            qp->Fpcc().m_current_queue_offset[path_id] = FIXED_QUEUE_LEN;
        }
        qp->Fpcc().snd_nxt_rq[path_id].Enqueue(qp->Fpcc().m_total_sent[path_id]);
    } else {
        // EWMA update
        qp->Fpcc().m_eject_rate[path_id] = EWMA_ALPHA * new_eject_rate +
                                          (1 - EWMA_ALPHA) * qp->Fpcc().m_eject_rate[path_id];
        if (m_rdmaHw->m_fpcc_probe_ack_rate_split) {
            bool update_probe_rate =
                bw_probe_acked_delta > 0 ||
                (qp->Fpcc().m_probe_eject_rate_initialized[path_id] &&
                 bw_probe_episode_active);
            if (update_probe_rate) {
                if (!qp->Fpcc().m_probe_eject_rate_initialized[path_id]) {
                    qp->Fpcc().m_probe_eject_rate[path_id] = probe_eject_rate_sample;
                    qp->Fpcc().m_probe_eject_rate_initialized[path_id] = true;
                } else {
                    qp->Fpcc().m_probe_eject_rate[path_id] =
                        EWMA_ALPHA * probe_eject_rate_sample +
                        (1 - EWMA_ALPHA) *
                            qp->Fpcc().m_probe_eject_rate[path_id];
                }
            } else if (qp->Fpcc().m_probe_eject_rate_initialized[path_id]) {
                qp->Fpcc().m_probe_eject_rate[path_id] =
                    (1 - EWMA_ALPHA) *
                        qp->Fpcc().m_probe_eject_rate[path_id];
                if (qp->Fpcc().m_probe_eject_rate[path_id] < 1e6) {
                    qp->Fpcc().m_probe_eject_rate[path_id] = 0.0;
                    qp->Fpcc().m_probe_eject_rate_initialized[path_id] = false;
                }
            }
        }
        snd_nxt_1rttbefore = qp->Fpcc().snd_nxt_rq[path_id].GetSndNxt1RTTBeforeAndWriteNew(qp->Fpcc().m_total_sent[path_id]);
    }

    // Calculate per-path capacity and queueing
    double effective_eject_rate = qp->Fpcc().m_eject_rate[path_id];
    if (m_rdmaHw->m_fpcc_probe_ack_rate_split) {
        effective_eject_rate += qp->Fpcc().m_probe_eject_rate[path_id];
    }
    double avg_link_capacity = effective_eject_rate * minrtt * 1e-9;
    double queueing_data = (double)inflight_data - avg_link_capacity;
    double new_cwnd;
    double new_rate;
#if FPCC_REORDER_DEBUG
    double exceed_data_for_debug = 0;
    uint64_t prev_path_win = qp->m_win_per_path[path_id];
#endif
    // Check if all past packets cleared on this path (for aggressive increase)
    bool suppress_clear_all_past =
        m_rdmaHw->m_fpcc_disable_clear_all_past_long_tu &&
        m_rdmaHw->m_fpcc_ratio_basertt2updateinterval >= 0.75;
    bool clear_all_past_pkt = !suppress_clear_all_past && !first_period &&
        (snd_nxt_1rttbefore <= qp->Fpcc().m_total_acked[path_id]);

    if (clear_all_past_pkt) {
        qp->Fpcc().m_inc_stage[path_id]++;
    } else {
        qp->Fpcc().m_inc_stage[path_id] = 0;
    }

    auto refill_bw_probe_budget = [&](const char* reason) {
        if (!qp->Fpcc().m_pru_probe_active[path_id] ||
            qp->Fpcc().m_pru_probe_send_end_ts[path_id] == 0 ||
            now_ns > qp->Fpcc().m_pru_probe_send_end_ts[path_id]) {
            return;
        }
        double per_path_bdp_bits =
            (double)line_rate / std::max<uint8_t>(1, qp->m_num_paths) *
            std::max<uint64_t>(1, minrtt) * 1e-9;
        double pkt_bits =
            std::max<uint32_t>(1, m_rdmaHw->m_mtu) * 8.0 * 1.048;
        double real_inflight_bits =
            (double)qp->GetInflightOnPath(path_id) * 8.0 * 1.048;
        double probe_budget_bits =
            std::max(0.0, per_path_bdp_bits - real_inflight_bits);
        uint32_t probe_pkts =
            (uint32_t)std::ceil(probe_budget_bits / pkt_bits);
        qp->m_bw_probe_enabled = true;
        qp->m_bw_probe_end_ts =
            std::max(qp->m_bw_probe_end_ts,
                     qp->Fpcc().m_pru_probe_send_end_ts[path_id]);
        qp->m_bw_probe_path_end_ts[path_id] =
            qp->Fpcc().m_pru_probe_send_end_ts[path_id];
        qp->m_bw_probe_budget_pkts[path_id] =
            std::max(qp->m_bw_probe_budget_pkts[path_id],
                     qp->m_bw_probe_sent_pkts[path_id] + probe_pkts);
        if (m_rdmaHw->m_printFpcc) {
            std::cout << "[BW_PROBE_BUDGET] " << now_ns
                      << " Node" << m_rdmaHw->m_node->GetId()
                      << " flow=" << Ipv4Address(qp->sip) << "->"
                      << Ipv4Address(qp->dip)
                      << " path=" << (int)path_id
                      << " type="
                      << (qp->Fpcc().m_bw_probe_episode_type[path_id] ==
                                  FPCC_BW_PROBE_SSPROBE
                              ? "ssprobe"
                              : "pru")
                      << " reason=" << reason
                      << " realInflightBits=" << real_inflight_bits
                      << " probeInflightBits=0"
                      << " perPathBdpBits=" << per_path_bdp_bits
                      << " addProbePkts=" << probe_pkts
                      << " probeSent=" << qp->m_bw_probe_sent_pkts[path_id]
                      << " probeAcked=" << qp->m_bw_probe_acked_pkts[path_id]
                      << " probeBudgetPkts="
                      << qp->m_bw_probe_budget_pkts[path_id]
                      << " sendEnd="
                      << qp->Fpcc().m_pru_probe_send_end_ts[path_id]
                      << std::endl;
        }
    };

    if (bw_probe_send_phase_active) {
        refill_bw_probe_budget("active_update");
    }

    bool trigger_probe_rampup =
        m_rdmaHw->m_fpcc_probe_rampup &&
        qp->Fpcc().m_inc_stage[path_id] >= FPCC_MAX_STAGE &&
        !qp->Fpcc().m_pru_probe_active[path_id];

    if (trigger_probe_rampup) {
        uint64_t probe_send_end_ts = now_ns + 3 * update_interval_ns;
        uint64_t pru_episode_end_ts = now_ns + 6 * update_interval_ns;
        qp->Fpcc().m_pru_probe_active[path_id] = true;
        qp->Fpcc().m_pru_probe_start_ts[path_id] = now_ns;
        qp->Fpcc().m_pru_probe_send_end_ts[path_id] = probe_send_end_ts;
        qp->Fpcc().m_pru_probe_end_ts[path_id] = pru_episode_end_ts;
        qp->Fpcc().m_bw_probe_episode_type[path_id] = FPCC_BW_PROBE_PRU;
        qp->m_bw_probe_enabled = true;
        qp->m_bw_probe_end_ts = std::max(qp->m_bw_probe_end_ts, probe_send_end_ts);
        qp->m_bw_probe_path_end_ts[path_id] = probe_send_end_ts;
        qp->m_bw_probe_budget_pkts[path_id] =
            qp->m_bw_probe_sent_pkts[path_id];
        if (m_rdmaHw->m_fpcc_probe_ack_rate_split) {
            qp->Fpcc().m_probe_eject_rate[path_id] = 0.0;
            qp->Fpcc().m_probe_eject_rate_initialized[path_id] = false;
        }
        refill_bw_probe_budget("trigger");
        if (m_rdmaHw->m_printFpcc) {
            std::cout << "[PRU_TRIGGER] " << now_ns
                      << " Node" << m_rdmaHw->m_node->GetId()
                      << " flow=" << Ipv4Address(qp->sip) << "->"
                      << Ipv4Address(qp->dip)
                      << " path=" << (int)path_id
                      << " reason=inc_stage_reached_threshold"
                      << " incStage=" << qp->Fpcc().m_inc_stage[path_id]
                      << " threshold=" << FPCC_MAX_STAGE
                      << " clearAllPast=" << clear_all_past_pkt
                      << " sent1rttBefore=" << snd_nxt_1rttbefore
                      << " totalAcked=" << qp->Fpcc().m_total_acked[path_id]
                      << " probeSent=" << qp->m_bw_probe_sent_pkts[path_id]
                      << " probeAcked=" << qp->m_bw_probe_acked_pkts[path_id]
                      << " updateIntervalNs=" << update_interval_ns
                      << " probeSendEnd=" << probe_send_end_ts
                      << " episodeEnd=" << pru_episode_end_ts
                      << std::endl;
        }
    }

    if (!m_rdmaHw->m_fpcc_probe_rampup &&
        m_rdmaHw->m_fpcc_fast_increase &&
        qp->Fpcc().m_inc_stage[path_id] >= FPCC_MAX_STAGE) {
        // Aggressive increase phase
        qp->Fpcc().m_current_queue_offset[path_id] += FIXED_QUEUE_LEN;
        if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE) {
            new_cwnd = qp->Fpcc().w_inc_rate[path_id] * mybdp +
                       (1 - qp->Fpcc().w_inc_rate[path_id]) * qp->Fpcc().m_eject_rate[path_id] * minrtt * 1e-9;
        } else if (mode == FPCC_RATE_MODE) {
            new_rate = qp->Fpcc().w_inc_rate[path_id] * line_rate +
                       (1 - qp->Fpcc().w_inc_rate[path_id]) * qp->Fpcc().m_eject_rate[path_id];
        }
        qp->Fpcc().w_inc_rate[path_id] = (1.5 - qp->Fpcc().w_inc_rate[path_id]) * qp->Fpcc().w_inc_rate[path_id];
    } else {
        // Normal phase
        qp->Fpcc().w_inc_rate[path_id] = 1.0 / 128;
        if (use_fixed_queue_len) {
            qp->Fpcc().m_current_queue_offset[path_id] = FIXED_QUEUE_LEN;
        } else {
            if (queueing_data <= target_queue_time * qp->Fpcc().m_eject_rate[path_id]) {
                qp->Fpcc().m_current_queue_offset[path_id] = std::min((double)FIXED_QUEUE_LEN,
                    qp->Fpcc().m_current_queue_offset[path_id] + 0.25 * FIXED_QUEUE_LEN);
            } else {
                qp->Fpcc().m_current_queue_offset[path_id] *=
                    (target_queue_time * qp->Fpcc().m_eject_rate[path_id] / queueing_data);
            }
        }
        double exceed_data = queueing_data - qp->Fpcc().m_current_queue_offset[path_id];

#if FPCC_REORDER_DEBUG
        exceed_data_for_debug = exceed_data;
#endif

        if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE) {
            bool use_direct_cwnd =
                in_bw_probe_direct_phase ||
                (m_rdmaHw->m_fpcc_lf_three_mode &&
                 queueing_data >= 3 * FIXED_QUEUE_LEN);
            if (use_direct_cwnd) {
                new_cwnd = avg_link_capacity +
                           qp->Fpcc().m_current_queue_offset[path_id];
            } else {
                new_cwnd = m_rdmaHw->m_fpcc_ratio_basertt2updateinterval *
                           (avg_link_capacity + qp->Fpcc().m_current_queue_offset[path_id]) +
                           (1 - m_rdmaHw->m_fpcc_ratio_basertt2updateinterval) * inflight_data;
            }
        } else if (mode == FPCC_RATE_MODE) {
            if (m_rdmaHw->m_fpcc_lf_three_mode) {
                if (queueing_data >= 3 * FIXED_QUEUE_LEN || queueing_data >= 0.4 * avg_link_capacity) {
                    new_rate = qp->Fpcc().m_eject_rate[path_id] -
                               m_rdmaHw->m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
                } else {
                    // rate mode doesn't have 3 modes
                    new_rate = qp->Fpcc().m_eject_rate[path_id] -
                               m_rdmaHw->m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
                }
            } else {
                new_rate = qp->Fpcc().m_eject_rate[path_id] -
                           m_rdmaHw->m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
            }
        }
    }

    // Apply mode-specific updates
    if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE) {
        new_cwnd = new_cwnd / 1.048 / 8 + qp->Fpcc().m_unused_cwnd[path_id];
        // qp->Fpcc().m_unused_cwnd[path_id] = (int)new_cwnd % 1000 * m_rdmaHw->m_fpcc_ratio_basertt2updateinterval;
        qp->Fpcc().m_unused_cwnd[path_id] = 0;
        qp->m_win_per_path[path_id] = (uint32_t)new_cwnd;
        if (mode == FPCC_CWND_RATE_MODE) {
            new_rate = new_cwnd * 8 * 1.048 / (minrtt * 1e-9);
            qp->Fpcc().m_targetRate[path_id] = new_rate > m_rdmaHw->m_fpcc_least_rate ?
                (new_rate > line_rate ? line_rate : new_rate) : m_rdmaHw->m_fpcc_least_rate;
        }
    } else if (mode == FPCC_RATE_MODE) {
        qp->Fpcc().m_targetRate[path_id] = new_rate > m_rdmaHw->m_fpcc_least_rate ?
            (new_rate > line_rate ? line_rate : new_rate) : m_rdmaHw->m_fpcc_least_rate;
    }

    m_rdmaHw->UpdateGlobalRate(qp);
    uint64_t total_win = 0;
    for (uint8_t i = 0; i < qp->m_num_paths; i++) {
        total_win += qp->m_win_per_path[i];
    }
    qp->m_win = total_win;
    if (qp->m_ooo_enabled && qp->m_ooo_send_mode == 1 &&
        !m_rdmaHw->m_path_probe_based_ooo_send) {
        UpdateOooSendState(qp, path_id, queueing_data);
    }
    if (m_rdmaHw->m_path_probe_based_ooo_send) {
        qp->Fpcc().m_path_probe_pending[path_id] = true;
    }
#if FPCC_REORDER_DEBUG
    if (Simulator::Now().GetTimeStep() >= 2027000000 &&
        Simulator::Now().GetTimeStep() <= 2027080000) {
        uint16_t flow_srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        uint64_t path_inflight_payload = qp->GetInflightOnPath(path_id);
        double pipe_payload = avg_link_capacity / 8.0 / 1.048;
        bool low_queue_branch = (queueing_data < 3 * FIXED_QUEUE_LEN);
        double qdelay_ns = qp->Fpcc().m_eject_rate[path_id] > 0 ?
            queueing_data / qp->Fpcc().m_eject_rate[path_id] * 1e9 : 0;
        std::cout << "[FPCC_RESIDUAL] " << Simulator::Now().GetTimeStep()
                  << " Node" << m_rdmaHw->m_node->GetId()
                  << " flow=" << flow_srcid << "->" << flow_dstid
                  << " path=" << (int)path_id
                  << " branch=" << (low_queue_branch ? "low" : "high")
                  << " qdataB=" << queueing_data / 8.0
                  << " q0B=" << qp->Fpcc().m_current_queue_offset[path_id] / 8.0
                  << " exceedB=" << exceed_data_for_debug / 8.0
                  << " wireInflightB=" << inflight_data / 8.0
                  << " pipeB=" << pipe_payload
                  << " payloadInflightB=" << path_inflight_payload
                  << " prevWinB=" << prev_path_win
                  << " newWinB=" << qp->m_win_per_path[path_id]
                  << " floorPkts=" << std::floor(new_cwnd / 1000.0)
                  << " ceilPkts=" << std::ceil(new_cwnd / 1000.0)
                  << " avgReGbps=" << qp->Fpcc().m_eject_rate[path_id] * 1e-9
                  << " realReGbps=" << new_eject_rate * 1e-9
                  << " totalSent=" << qp->Fpcc().m_total_sent[path_id]
                  << " totalAcked=" << qp->Fpcc().m_total_acked[path_id]
                  << std::endl;
        std::cout << "[FPCC_QDELAY] " << Simulator::Now().GetTimeStep()
                  << " Node" << m_rdmaHw->m_node->GetId()
                  << " flow=" << flow_srcid << "->" << flow_dstid
                  << " path=" << (int)path_id
                  << " qdataB=" << queueing_data / 8.0
                  << " ejectGbps=" << qp->Fpcc().m_eject_rate[path_id] * 1e-9
                  << " qdelayNs=" << qdelay_ns
                  << " q0B=" << qp->Fpcc().m_current_queue_offset[path_id] / 8.0
                  << " newWinB=" << qp->m_win_per_path[path_id]
                  << " payloadInflightB=" << path_inflight_payload
                  << std::endl;
    }
#endif
    if (m_rdmaHw->m_printFpcc) {
        std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_rdmaHw->m_node->GetId()
        << " Path " << (int)path_id << " Update FPCC: " << *qp
        << " inflight" << inflight_data << " total_sent=" << qp->Fpcc().m_total_sent[path_id] << " total_acked=" << qp->Fpcc().m_total_acked[path_id] << " total_acked_pre=" << qp->Fpcc().m_total_acked_pre[path_id] << " sent_1rtt_before=" << snd_nxt_1rttbefore
        << " data_ack_delta=" << data_acked_delta
        << " bw_probe_ack_delta=" << bw_probe_acked_delta
        << " pru_probe_ack_update=" << pru_probe_ack_update
        << " avg_Re=" << qp->Fpcc().m_eject_rate[path_id]*1e-9 << "Gbps"
        << " probe_Re=" << qp->Fpcc().m_probe_eject_rate[path_id]*1e-9 << "Gbps"
        << " effective_Re=" << effective_eject_rate*1e-9 << "Gbps"
        << " real_Re= " << new_eject_rate*1e-9 << "Gbps"
        << " minrtt=" << minrtt << "ns"
        << " queueing_data=" << (int)queueing_data << "bit"
        << " expected_q0=" << qp->Fpcc().m_current_queue_offset[path_id] << "bit"
        << " m_inc_stage=" << qp->Fpcc().m_inc_stage[path_id]
        << " w_inc_rate=" << qp->Fpcc().w_inc_rate[path_id]
        << " new_cwnd=" << new_cwnd << "bytes"
        << " new_path_rate= " << qp->Fpcc().m_targetRate[path_id].GetBitRate()*1e-9 << "Gbps"
        << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps for " << *qp << std::endl;
    }
    if (qp->Fpcc().m_pru_probe_active[path_id] &&
        qp->Fpcc().m_pru_probe_end_ts[path_id] > 0 &&
        now_ns >= qp->Fpcc().m_pru_probe_end_ts[path_id]) {
        qp->Fpcc().m_pru_probe_active[path_id] = false;
        qp->Fpcc().m_pru_probe_start_ts[path_id] = 0;
        qp->Fpcc().m_pru_probe_send_end_ts[path_id] = 0;
        qp->Fpcc().m_pru_probe_end_ts[path_id] = 0;
        qp->Fpcc().m_bw_probe_episode_type[path_id] = FPCC_BW_PROBE_NONE;
        qp->m_bw_probe_path_end_ts[path_id] = 0;
        qp->Fpcc().m_inc_stage[path_id] = 0;
    }
    // Update pre-state for next period
    qp->Fpcc().m_total_acked_pre[path_id] = qp->Fpcc().m_total_acked[path_id];
    qp->m_bw_probe_acked_pre_pkts[path_id] = qp->m_bw_probe_acked_pkts[path_id];
 
}

REGISTER_CC_ALGORITHM(CC_MODE_FILLPIPE, RdmaCongestionControlFpcc);

} // namespace ns3
