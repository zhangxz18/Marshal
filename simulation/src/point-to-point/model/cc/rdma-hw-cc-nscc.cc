#include "rdma-hw-cc-nscc.h"
#include "rdma-hw-cc-factory.h"
#include <algorithm>
#include <iostream>
#include <cmath>
#include <ns3/custom-header.h>
#include <ns3/ipv4-address.h>
#include <ns3/log.h>
#include <ns3/qbb-header.h>
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>

namespace ns3 {

namespace {

constexpr double kEwma = 0.125;
constexpr double kGamma = 0.8;
constexpr double kMaxMdJump = 0.5;
constexpr double kBaseBdpBytes = 150000.0;
constexpr double kReferenceDelayNs = 12000.0;
constexpr uint8_t kQaGate = 3;
constexpr uint64_t kMinRateBps = 1000000;

} // namespace

NS_LOG_COMPONENT_DEFINE("RdmaCongestionControlNscc");
NS_OBJECT_ENSURE_REGISTERED(RdmaCongestionControlNscc);

TypeId
RdmaCongestionControlNscc::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::RdmaCongestionControlNscc")
            .SetParent<RdmaCongestionControl>()
            .SetGroupName("PointToPoint");
    return tid;
}

void
RdmaCongestionControlNscc::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw)
{
    m_rdmaHw = hw;
    m_ccMode = CC_MODE_NSCC;

    uint32_t nic_idx = m_rdmaHw->GetNicIdxOfQp(qp);
    qp->m_rate = m_rdmaHw->m_nic[nic_idx].dev->GetDataRate();
    qp->m_max_rate = qp->m_rate;

    uint64_t now = Simulator::Now().GetNanoSeconds();
    uint64_t base_rtt = std::max<uint64_t>(1, GetMinRtt(qp));
    uint64_t target_qdelay = std::max<uint64_t>(1, m_rdmaHw->m_fpcc_base_rtt);
    double bdp_bytes = GetBdpBytes(qp, base_rtt);

    qp->m_mp_window_mode = MP_WINDOW_MODE_SHARED;
    qp->Nscc().m_base_rtt = base_rtt;
    qp->Nscc().m_target_qdelay = target_qdelay;
    qp->Nscc().m_qa_threshold = 4 * qp->Nscc().m_target_qdelay;
    qp->Nscc().m_max_wnd = std::max<double>(GetMtuBytes(), 1.5 * bdp_bytes);
    qp->Nscc().m_cwnd = qp->Nscc().m_max_wnd;
    qp->Nscc().m_avg_delay = 0.0;
    qp->Nscc().m_inc_bytes = 0.0;
    qp->Nscc().m_achieved_bytes = 0;
    qp->Nscc().m_received_bytes = 0;
    qp->Nscc().m_fi_count = 0;
    qp->Nscc().m_bytes_to_ignore = 0;
    qp->Nscc().m_bytes_ignored = 0;
    qp->Nscc().m_last_adjust_time = now;
    qp->Nscc().m_last_dec_time = now;
    qp->Nscc().m_qa_endtime = now + base_rtt + qp->Nscc().m_target_qdelay;
    qp->Nscc().m_trigger_qa = false;
    qp->Nscc().m_increase = false;
    for (uint8_t path_id = 0; path_id < 16; ++path_id) {
        qp->m_win_per_path[path_id] = 0;
    }

    PublishRateAndWindow(qp);
}

void
RdmaCongestionControlNscc::HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                     CustomHeader& ch, uint8_t path_id)
{
    (void)p;
    (void)path_id;

    if (ch.l3Prot != 0xFC) {
        return;
    }

    uint64_t now = Simulator::Now().GetNanoSeconds();
    uint64_t rtt_sample = qp->Nscc().m_base_rtt;
    if (ch.ack.ih.ts > 0 && now >= ch.ack.ih.ts) {
        rtt_sample = now - ch.ack.ih.ts;
    }
    UpdateBaseRtt(qp, rtt_sample);

    uint64_t base_rtt = std::max<uint64_t>(1, qp->Nscc().m_base_rtt);
    uint64_t delay = rtt_sample > base_rtt ? rtt_sample - base_rtt : 0;
    qp->Nscc().m_avg_delay =
        qp->Nscc().m_avg_delay * (1.0 - kEwma) + kEwma * delay;

    uint32_t newly_rcvd_bytes =
        qp->m_sndBitmap.GetBit(ch.ack.seq) ? 0 : GetMtuBytes();
    qp->Nscc().m_bytes_ignored += newly_rcvd_bytes;
    qp->Nscc().m_received_bytes += newly_rcvd_bytes;
    qp->Nscc().m_achieved_bytes += newly_rcvd_bytes;

    bool ecn = ((ch.ack.flags >> qbbHeader::FLAG_CNP) & 3) != 0;
    if (QuickAdapt(qp, ecn, delay, now)) {
        PublishRateAndWindow(qp);
        return;
    }

    if (!ecn && delay >= qp->Nscc().m_target_qdelay) {
        FairIncrease(qp, newly_rcvd_bytes);
    } else if (!ecn && delay < qp->Nscc().m_target_qdelay) {
        ProportionalIncrease(qp, newly_rcvd_bytes, delay);
    } else if (ecn && delay >= qp->Nscc().m_target_qdelay) {
        MultiplicativeDecrease(qp, now);
    }

    FulfillAdjustment(qp, now);
    PublishRateAndWindow(qp);
}

void
RdmaCongestionControlNscc::OnInferredLoss(Ptr<RdmaQueuePair> qp, uint32_t bytes)
{
    if (!m_rdmaHw->m_nscc_inferred_loss) return;
    qp->Nscc().m_cwnd = std::max<double>(GetMtuBytes(), qp->Nscc().m_cwnd - bytes);
    qp->Nscc().m_bytes_ignored += bytes;
    ++qp->Nscc().m_inferred_losses;
    // Reliability removes this attempt from m_ooo_sent_seq before calling us.
    PublishRateAndWindow(qp);
}

void
RdmaCongestionControlNscc::OnFlowComplete(Ptr<RdmaQueuePair> qp)
{
    if (m_rdmaHw->m_nscc_inferred_loss)
        std::cout << "[NSCC_LOSS_SUMMARY] inferred_losses=" << qp->Nscc().m_inferred_losses << std::endl;
}

void
RdmaCongestionControlNscc::HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                     CustomHeader& ch, uint8_t path_id)
{
    (void)qp;
    (void)p;
    (void)ch;
    (void)path_id;
}

void
RdmaCongestionControlNscc::UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id)
{
    (void)path_id;
    PublishRateAndWindow(qp);
}

DataRate
RdmaCongestionControlNscc::GetCurrentRate(Ptr<RdmaQueuePair> qp,
                                          uint8_t path_id)
{
    (void)path_id;
    return qp->m_rate;
}

uint64_t
RdmaCongestionControlNscc::GetMinRtt(Ptr<RdmaQueuePair> qp) const
{
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t min_rtt = m_rdmaHw->m_pairRtt[srcid][dstid];
    return min_rtt > 0 ? min_rtt : qp->m_baseRtt;
}

uint32_t
RdmaCongestionControlNscc::GetMtuBytes() const
{
    return std::max<uint32_t>(1, m_rdmaHw->m_mtu);
}

double
RdmaCongestionControlNscc::GetBdpBytes(Ptr<RdmaQueuePair> qp,
                                       uint64_t base_rtt) const
{
    return qp->m_max_rate.GetBitRate() * base_rtt * 1e-9 / 8.0;
}

void
RdmaCongestionControlNscc::UpdateBaseRtt(Ptr<RdmaQueuePair> qp,
                                         uint64_t rtt_sample)
{
    if (rtt_sample == 0 || rtt_sample >= qp->Nscc().m_base_rtt) {
        return;
    }
    qp->Nscc().m_base_rtt = rtt_sample;
    qp->Nscc().m_max_wnd =
        std::max<double>(GetMtuBytes(), 1.5 * GetBdpBytes(qp, rtt_sample));
}

bool
RdmaCongestionControlNscc::QuickAdapt(Ptr<RdmaQueuePair> qp, bool ecn,
                                      uint64_t delay, uint64_t now)
{
    bool qa_done_or_ignore = false;
    if (qp->Nscc().m_bytes_ignored < qp->Nscc().m_bytes_to_ignore && ecn) {
        qa_done_or_ignore = true;
    } else if (now >= qp->Nscc().m_qa_endtime) {
        bool should_adapt =
            qp->Nscc().m_qa_endtime != 0 &&
            (qp->Nscc().m_trigger_qa || delay > qp->Nscc().m_qa_threshold) &&
            qp->Nscc().m_achieved_bytes <
                static_cast<uint64_t>(qp->Nscc().m_max_wnd) >> kQaGate;

        if (should_adapt) {
            qp->Nscc().m_cwnd =
                std::max<double>(GetMtuBytes(), qp->Nscc().m_achieved_bytes);
            qp->Nscc().m_bytes_to_ignore = qp->GetTotalInflight();
            qp->Nscc().m_bytes_ignored = 0;
            qp->Nscc().m_trigger_qa = false;
            qa_done_or_ignore = true;
        }

        qp->Nscc().m_achieved_bytes = 0;
        qp->Nscc().m_qa_endtime =
            now + qp->Nscc().m_base_rtt + qp->Nscc().m_target_qdelay;
    }

    if (qa_done_or_ignore) {
        qp->Nscc().m_inc_bytes = 0.0;
        qp->Nscc().m_received_bytes = 0;
    }
    ClampCwnd(qp);
    return qa_done_or_ignore;
}

bool
RdmaCongestionControlNscc::FastIncrease(Ptr<RdmaQueuePair> qp,
                                        uint32_t newly_rcvd_bytes,
                                        uint64_t delay)
{
    uint64_t near_base = std::max<uint64_t>(1, qp->Nscc().m_base_rtt / 8);
    double scaling_a = qp->Nscc().m_max_wnd / 1.5 / kBaseBdpBytes;
    double fi_scale = 0.25 * scaling_a;

    if (delay <= near_base) {
        qp->Nscc().m_fi_count += newly_rcvd_bytes;
        if (qp->Nscc().m_fi_count > qp->Nscc().m_cwnd || qp->Nscc().m_increase) {
            qp->Nscc().m_cwnd += newly_rcvd_bytes * fi_scale;
            qp->Nscc().m_increase = true;
            ClampCwnd(qp);
            return true;
        }
    } else {
        qp->Nscc().m_fi_count = 0;
        qp->Nscc().m_increase = false;
    }
    return false;
}

void
RdmaCongestionControlNscc::FairIncrease(Ptr<RdmaQueuePair> qp,
                                        uint32_t newly_rcvd_bytes)
{
    double scaling_a = qp->Nscc().m_max_wnd / 1.5 / kBaseBdpBytes;
    double fi = 5.0 * GetMtuBytes() * scaling_a;
    qp->Nscc().m_inc_bytes += fi * newly_rcvd_bytes;
}

void
RdmaCongestionControlNscc::ProportionalIncrease(Ptr<RdmaQueuePair> qp,
                                                uint32_t newly_rcvd_bytes,
                                                uint64_t delay)
{
    if (FastIncrease(qp, newly_rcvd_bytes, delay)) {
        return;
    }

    double scaling_a = qp->Nscc().m_max_wnd / 1.5 / kBaseBdpBytes;
    double scaling_b = qp->Nscc().m_target_qdelay / kReferenceDelayNs;
    double alpha = 4.0 * scaling_a * scaling_b * GetMtuBytes() /
                   std::max<uint64_t>(1, qp->Nscc().m_target_qdelay);
    uint64_t gap = qp->Nscc().m_target_qdelay - delay;
    qp->Nscc().m_inc_bytes += alpha * newly_rcvd_bytes * gap;
}

void
RdmaCongestionControlNscc::MultiplicativeDecrease(Ptr<RdmaQueuePair> qp,
                                                  uint64_t now)
{
    qp->Nscc().m_increase = false;
    qp->Nscc().m_fi_count = 0;
    if (qp->Nscc().m_avg_delay <= qp->Nscc().m_target_qdelay ||
        now - qp->Nscc().m_last_dec_time <= qp->Nscc().m_base_rtt) {
        return;
    }

    double decrease = std::max(
        1.0 - kGamma *
                  (qp->Nscc().m_avg_delay - qp->Nscc().m_target_qdelay) /
                  std::max(qp->Nscc().m_avg_delay, 1.0),
        kMaxMdJump);
    qp->Nscc().m_cwnd *= decrease;
    qp->Nscc().m_last_dec_time = now;
    ClampCwnd(qp);
}

void
RdmaCongestionControlNscc::FulfillAdjustment(Ptr<RdmaQueuePair> qp,
                                             uint64_t now)
{
    uint64_t adjust_period = std::max<uint64_t>(1, qp->Nscc().m_base_rtt);
    uint64_t adjust_bytes = 8 * GetMtuBytes();
    if (now - qp->Nscc().m_last_adjust_time < adjust_period &&
        qp->Nscc().m_received_bytes <= adjust_bytes) {
        return;
    }

    qp->Nscc().m_cwnd +=
        qp->Nscc().m_inc_bytes / std::max(qp->Nscc().m_cwnd, 1.0);
    if (now - qp->Nscc().m_last_adjust_time >= adjust_period) {
        double scaling_a = qp->Nscc().m_max_wnd / 1.5 / kBaseBdpBytes;
        qp->Nscc().m_cwnd += 0.15 * GetMtuBytes() * scaling_a;
        qp->Nscc().m_last_adjust_time = now;
    }

    qp->Nscc().m_inc_bytes = 0.0;
    qp->Nscc().m_received_bytes = 0;
    ClampCwnd(qp);
}

void
RdmaCongestionControlNscc::ClampCwnd(Ptr<RdmaQueuePair> qp)
{
    qp->Nscc().m_cwnd = std::min(
        std::max(qp->Nscc().m_cwnd, static_cast<double>(GetMtuBytes())),
        qp->Nscc().m_max_wnd);
}

void
RdmaCongestionControlNscc::PublishRateAndWindow(Ptr<RdmaQueuePair> qp)
{
    ClampCwnd(qp);
    uint32_t cwnd_bytes = std::max<uint32_t>(
        GetMtuBytes(), static_cast<uint32_t>(qp->Nscc().m_cwnd));
    qp->SetWin(cwnd_bytes);

    double rate_bps =
        cwnd_bytes * 8.0 / (std::max<uint64_t>(1, qp->Nscc().m_base_rtt) * 1e-9);
    rate_bps = std::min(std::max(rate_bps, static_cast<double>(kMinRateBps)),
                        static_cast<double>(qp->m_max_rate.GetBitRate()));
    DataRate new_rate(static_cast<uint64_t>(rate_bps));
    if (qp->lastPktSize == 0) {
        qp->m_rate = new_rate;
    } else {
        m_rdmaHw->ChangeRate(qp, new_rate);
    }
}

REGISTER_CC_ALGORITHM(CC_MODE_NSCC, RdmaCongestionControlNscc);

} // namespace ns3
