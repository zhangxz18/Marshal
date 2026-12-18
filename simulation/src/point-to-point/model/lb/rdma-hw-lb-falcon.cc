#include "rdma-hw-lb-falcon.h"
#include "rdma-hw-lb-factory.h"
#include <algorithm>
#include <cstdlib>
#include <limits>
#include <ns3/custom-header.h>
#include <ns3/log.h>
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>

namespace ns3 {

namespace {

constexpr uint32_t kCongestionRatioDenominator = 8;

} // namespace

NS_LOG_COMPONENT_DEFINE("RdmaLoadBalancerFalcon");
NS_OBJECT_ENSURE_REGISTERED(RdmaLoadBalancerFalcon);

TypeId
RdmaLoadBalancerFalcon::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::RdmaLoadBalancerFalcon")
            .SetParent<RdmaLoadBalancer>()
            .SetGroupName("PointToPoint");
    return tid;
}

void
RdmaLoadBalancerFalcon::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw)
{
    m_rdmaHw = hw;
    if (hw->m_falcon_plb_repath) qp->FalconLb().m_logical_path.clear();
    qp->FalconLb().m_repath_round_threshold = 3;
    for (uint8_t path_id = 0; path_id < qp->m_num_paths; ++path_id) {
        qp->FalconLb().m_total_delivered[path_id] = 0;
        qp->FalconLb().m_next_round_delivered[path_id] = 0;
        qp->FalconLb().m_round_delivered[path_id] = 0;
        qp->FalconLb().m_round_congested[path_id] = 0;
        qp->FalconLb().m_congested_rounds[path_id] = 0;
        qp->FalconLb().m_physical_path[path_id] = path_id;
        qp->FalconLb().m_logical_path[path_id] = path_id;
        qp->FalconLb().m_last_repath_time[path_id] = 0;
    }
}

uint8_t
RdmaLoadBalancerFalcon::SelectPath(Ptr<RdmaQueuePair> qp)
{
    uint8_t best_path = 0;
    int64_t best_score = std::numeric_limits<int64_t>::min();
    bool found = false;

    for (uint8_t path_id = 0; path_id < qp->m_num_paths; ++path_id) {
        if (!IsPathAvailable(qp, path_id)) {
            continue;
        }

        int64_t score = GetRemainingWindow(qp, path_id);
        if (!found || score > best_score) {
            best_score = score;
            best_path = path_id;
            found = true;
        }
    }

    return best_path;
}

void
RdmaLoadBalancerFalcon::UpdatePathState(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                        uint64_t seq)
{
    (void)qp;
    (void)path_id;
    (void)seq;
}

bool
RdmaLoadBalancerFalcon::IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id)
{
    return qp->IsPathAvailable(path_id);
}

uint32_t
RdmaLoadBalancerFalcon::GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id)
{
    return qp->GetInflightOnPath(path_id);
}

void
RdmaLoadBalancerFalcon::OnAckReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                      CustomHeader& ch, uint8_t path_id,
                                      bool ecn_marked)
{
    (void)p;
    (void)ecn_marked;
    if (path_id >= qp->m_num_paths) {
        return;
    }

    uint64_t now = Simulator::Now().GetNanoSeconds();
    uint64_t delay =
        now >= ch.ack.ih.ts ? (now - ch.ack.ih.ts) : qp->m_baseRtt;

    UpdateCongestionRounds(qp, path_id, IsCongested(qp, path_id, delay));

    if (qp->FalconLb().m_congested_rounds[path_id] >=
        qp->FalconLb().m_repath_round_threshold) {
        RepathPath(qp, path_id, now);
    }
}

void
RdmaLoadBalancerFalcon::OnNackReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                       CustomHeader& ch, uint8_t path_id)
{
    (void)qp;
    (void)p;
    (void)ch;
    (void)path_id;
}

bool
RdmaLoadBalancerFalcon::IsCongested(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                    uint64_t rtt_ns) const
{
    if (path_id >= qp->m_num_paths || qp->Falcon().m_target_delay[path_id] == 0) {
        return false;
    }

    double threshold = m_rdmaHw->m_falcon_plb_target_delay_factor *
                       static_cast<double>(qp->Falcon().m_target_delay[path_id]);
    return static_cast<double>(rtt_ns) > threshold;
}

uint64_t
RdmaLoadBalancerFalcon::GetRoundLengthPackets(Ptr<RdmaQueuePair> qp,
                                              uint8_t path_id) const
{
    uint64_t inflight_bytes = qp->GetInflightOnPath(path_id);
    uint64_t mtu = std::max<uint32_t>(1, m_rdmaHw->m_mtu);
    uint64_t inflight_packets = (inflight_bytes + mtu - 1) / mtu;
    return std::max<uint64_t>(1, inflight_packets);
}

uint8_t
RdmaLoadBalancerFalcon::PickRepathPhysicalPath(Ptr<RdmaQueuePair> qp,
                                               uint8_t logical_path_id) const
{
    if (qp->m_num_paths <= 1 || logical_path_id >= qp->m_num_paths) {
        return logical_path_id;
    }

    if (m_rdmaHw->m_falcon_plb_repath) {
        uint8_t start = std::rand() % 16;
        for (uint8_t attempt = 0; attempt < 16; ++attempt) {
            uint8_t candidate = (start + attempt) % 16;
            if (!qp->FalconLb().m_logical_path.count(candidate)) return candidate;
        }
        return qp->FalconLb().m_physical_path[logical_path_id];
    }
    uint8_t current_physical = qp->FalconLb().m_physical_path[logical_path_id];
    uint8_t start_offset = std::rand() % ( 5 * (qp->m_num_paths - 1));
    for (uint8_t attempt = 0; attempt < qp->m_num_paths - 1; ++attempt) {
        uint8_t candidate =
            (current_physical + start_offset + attempt) % qp->m_num_paths;
        std::map<uint32_t, uint8_t>::const_iterator it =
            qp->FalconLb().m_logical_path.find(candidate);
        if (it == qp->FalconLb().m_logical_path.end()) {
            return candidate;
        }
    }
    return current_physical;
}

void
RdmaLoadBalancerFalcon::UpdateCongestionRounds(Ptr<RdmaQueuePair> qp,
                                               uint8_t path_id,
                                               bool is_congested)
{
    qp->FalconLb().m_total_delivered[path_id] += 1;
    qp->FalconLb().m_round_delivered[path_id] += 1;
    if (is_congested) {
        qp->FalconLb().m_round_congested[path_id] += 1;
    }

    if (qp->FalconLb().m_next_round_delivered[path_id] == 0) {
        qp->FalconLb().m_next_round_delivered[path_id] =
            qp->FalconLb().m_total_delivered[path_id] +
            GetRoundLengthPackets(qp, path_id);
    }

    if (qp->FalconLb().m_total_delivered[path_id] <
        qp->FalconLb().m_next_round_delivered[path_id]) {
        return;
    }

    bool round_is_congested =
        qp->FalconLb().m_round_delivered[path_id] > 0 &&
        static_cast<uint64_t>(qp->FalconLb().m_round_congested[path_id]) *
                kCongestionRatioDenominator >=
            static_cast<uint64_t>(qp->FalconLb().m_round_delivered[path_id]);

    if (round_is_congested) {
        qp->FalconLb().m_congested_rounds[path_id] = std::min<uint8_t>(
            255, qp->FalconLb().m_congested_rounds[path_id] + 1);
    } else {
        qp->FalconLb().m_congested_rounds[path_id] = 0;
    }

    qp->FalconLb().m_round_delivered[path_id] = 0;
    qp->FalconLb().m_round_congested[path_id] = 0;
    qp->FalconLb().m_next_round_delivered[path_id] =
        qp->FalconLb().m_total_delivered[path_id] +
        GetRoundLengthPackets(qp, path_id);
}

int64_t
RdmaLoadBalancerFalcon::GetRemainingWindow(Ptr<RdmaQueuePair> qp,
                                           uint8_t path_id) const
{
    uint64_t path_window = qp->GetPathWindow(path_id);
    uint64_t inflight = qp->GetInflightOnPath(path_id);
    if (path_window == 0) {
        return std::numeric_limits<int64_t>::max() / 4 -
               static_cast<int64_t>(inflight);
    }
    return static_cast<int64_t>(path_window) - static_cast<int64_t>(inflight);
}

void
RdmaLoadBalancerFalcon::RepathPath(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                   uint64_t now_ns)
{
    qp->FalconLb().m_last_repath_time[path_id] = now_ns;
    uint8_t new_physical = PickRepathPhysicalPath(qp, path_id);
    if (new_physical != qp->FalconLb().m_physical_path[path_id])
        ++qp->FalconLb().m_repaths;
    qp->FalconLb().m_logical_path.erase(qp->FalconLb().m_physical_path[path_id]);
    qp->FalconLb().m_physical_path[path_id] = new_physical;
    qp->FalconLb().m_logical_path[new_physical] = path_id;

    qp->FalconLb().m_congested_rounds[path_id] = 0;
    qp->FalconLb().m_round_delivered[path_id] = 0;
    qp->FalconLb().m_round_congested[path_id] = 0;
    qp->FalconLb().m_next_round_delivered[path_id] =
        qp->FalconLb().m_total_delivered[path_id] +
        GetRoundLengthPackets(qp, path_id);
}

REGISTER_LB_ALGORITHM(LB_MODE_FALCON, RdmaLoadBalancerFalcon);

} // namespace ns3
