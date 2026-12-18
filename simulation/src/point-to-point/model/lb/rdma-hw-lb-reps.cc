#include "rdma-hw-lb-reps.h"
#include "rdma-hw-lb-factory.h"
#include <ns3/log.h>
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/simulator.h>
#include <algorithm>
#include <cstdlib>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaLoadBalancerReps");
NS_OBJECT_ENSURE_REGISTERED(RdmaLoadBalancerReps);

TypeId
RdmaLoadBalancerReps::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::RdmaLoadBalancerReps")
            .SetParent<RdmaLoadBalancer>()
            .SetGroupName("PointToPoint");
    return tid;
}

void
RdmaLoadBalancerReps::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw)
{
    m_rdmaHw = hw;
    ResetState(qp);
}

uint8_t
RdmaLoadBalancerReps::SelectPath(Ptr<RdmaQueuePair> qp)
{
    // Preserve the per-QP SinglePathOnly contract even if REPS is installed
    // globally.  This also makes the load balancer safe when called directly.
    if (!qp->m_multipath_enabled || qp->m_num_paths <= 1) {
        return 0;
    }

    uint8_t ev = 0;
    if (qp->Reps().explore_counter > 0) {
        qp->Reps().explore_counter--;
        if ((qp->Reps().explore_counter % kBufferSize) == 0) {
            ev = GetRandomEv();
        }
    } else if (IsBufferEmpty(qp) ||
               (qp->Reps().number_of_valid_evs == 0 &&
                !qp->Reps().is_freezing_mode)) {
        ev = GetRandomEv();
    } else {
        ev = GetNextEv(qp);
    }
    return ev;
}

void
RdmaLoadBalancerReps::UpdatePathState(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                      uint64_t seq)
{
    (void)qp;
    (void)path_id;
    (void)seq;
}

bool
RdmaLoadBalancerReps::IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id)
{
    return qp->IsPathAvailable(path_id);
}

uint32_t
RdmaLoadBalancerReps::GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id)
{
    return qp->GetInflightOnPath(path_id);
}

void
RdmaLoadBalancerReps::OnAckReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                    CustomHeader& ch, uint8_t path_id,
                                    bool ecn_marked)
{
    (void)p;
    (void)ch;
    HandleAck(qp, path_id, ecn_marked);
}

void
RdmaLoadBalancerReps::OnNackReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                     CustomHeader& ch, uint8_t path_id)
{
    (void)p;
    (void)ch;
    (void)path_id;
    HandleFailureDetection(qp);
}

void
RdmaLoadBalancerReps::HandleAck(Ptr<RdmaQueuePair> qp, uint8_t ev,
                                bool ecn_marked)
{
    if (ecn_marked) {
        return;
    }

    if (!qp->Reps().is_valid[qp->Reps().head]) {
        qp->Reps().number_of_valid_evs++;
    }
    if (!qp->Reps().has_cached_ev[qp->Reps().head]) {
        qp->Reps().number_of_cached_evs++;
    }

    qp->Reps().cached_ev[qp->Reps().head] = ev;
    qp->Reps().has_cached_ev[qp->Reps().head] = true;
    qp->Reps().is_valid[qp->Reps().head] = true;
    qp->Reps().head = (qp->Reps().head + 1) % kBufferSize;

    uint64_t now = Simulator::Now().GetNanoSeconds();
    if (qp->Reps().is_freezing_mode &&
        now > qp->Reps().exit_freezing_mode) {
        qp->Reps().is_freezing_mode = false;
        qp->Reps().explore_counter = GetNumPktsCwnd(qp);
    }
}

void
RdmaLoadBalancerReps::HandleFailureDetection(Ptr<RdmaQueuePair> qp)
{
    if (qp->Reps().is_freezing_mode || qp->Reps().explore_counter != 0) {
        return;
    }

    qp->Reps().is_freezing_mode = true;
    qp->Reps().exit_freezing_mode =
        Simulator::Now().GetNanoSeconds() + qp->Reps().freeze_timeout_ns;
}

void
RdmaLoadBalancerReps::ResetState(Ptr<RdmaQueuePair> qp)
{
    qp->Reps().cached_ev.fill(0);
    qp->Reps().has_cached_ev.fill(false);
    qp->Reps().is_valid.fill(false);
    qp->Reps().head = 0;
    qp->Reps().number_of_valid_evs = 0;
    qp->Reps().number_of_cached_evs = 0;
    qp->Reps().explore_counter = 0;
    qp->Reps().is_freezing_mode = false;
    qp->Reps().exit_freezing_mode = 0;
    qp->Reps().freeze_timeout_ns = std::max<uint64_t>(1, 2 * qp->m_baseRtt);
}

bool
RdmaLoadBalancerReps::IsBufferEmpty(Ptr<RdmaQueuePair> qp) const
{
    return qp->Reps().number_of_cached_evs == 0;
}

uint8_t
RdmaLoadBalancerReps::GetRandomEv() const
{
    return std::rand() % kEvSpaceSize;
}

uint32_t
RdmaLoadBalancerReps::GetNumPktsCwnd(Ptr<RdmaQueuePair> qp) const
{
    uint64_t win_bytes = qp->GetWin();
    uint32_t mtu = std::max<uint32_t>(1, m_rdmaHw->m_mtu);
    if (win_bytes == 0) {
        return kBufferSize;
    }
    return static_cast<uint32_t>(
        std::max<uint64_t>(1, (win_bytes + mtu - 1) / mtu));
}

uint8_t
RdmaLoadBalancerReps::GetNextEv(Ptr<RdmaQueuePair> qp)
{
    uint8_t offset = 0;
    if (qp->Reps().number_of_valid_evs > 0) {
        offset = (qp->Reps().head + kBufferSize - qp->Reps().number_of_valid_evs) %
                 kBufferSize;
        qp->Reps().is_valid[offset] = false;
        qp->Reps().number_of_valid_evs--;
        return qp->Reps().cached_ev[offset];
    }

    offset = qp->Reps().head;
    for (uint8_t attempts = 0; attempts < kBufferSize; ++attempts) {
        if (qp->Reps().has_cached_ev[offset]) {
            qp->Reps().head = (offset + 1) % kBufferSize;
            return qp->Reps().cached_ev[offset];
        }
        offset = (offset + 1) % kBufferSize;
    }

    return GetRandomEv();
}

REGISTER_LB_ALGORITHM(LB_MODE_REPS, RdmaLoadBalancerReps);

} // namespace ns3
