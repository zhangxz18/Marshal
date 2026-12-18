#include "rdma-hw-lb-mprdma.h"
#include "rdma-hw-lb-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/abort.h>
#include <ns3/log.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace ns3 {

namespace {

bool
ShouldProbeNewPath(Ptr<RdmaQueuePair> qp)
{
    double probe_prob = 0.01;
    double dice = static_cast<double>(std::rand()) / std::max(1, RAND_MAX);
    return qp->m_num_paths > 1 && dice < probe_prob;
}

} // namespace

NS_LOG_COMPONENT_DEFINE("RdmaLoadBalancerMprdma");
NS_OBJECT_ENSURE_REGISTERED(RdmaLoadBalancerMprdma);

TypeId RdmaLoadBalancerMprdma::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaLoadBalancerMprdma")
        .SetParent<RdmaLoadBalancer>()
        .SetGroupName("PointToPoint");
    return tid;
}

void RdmaLoadBalancerMprdma::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    m_rdmaHw = hw;
}

uint8_t RdmaLoadBalancerMprdma::SelectPath(Ptr<RdmaQueuePair> qp) {
    if (qp->m_num_paths <= 1) {
        return 0;
    }

    if (!qp->Mprdma().m_has_ack_clock) {
        for (uint8_t attempt = 0; attempt < qp->m_num_paths; ++attempt) {
            uint8_t path_id = qp->Mprdma().m_bootstrap_path % qp->m_num_paths;
            qp->Mprdma().m_bootstrap_path =
                (qp->Mprdma().m_bootstrap_path + 1) % qp->m_num_paths;
            if (IsPathAvailable(qp, path_id)) {
                return path_id;
            }
        }
        return qp->Mprdma().m_bootstrap_path % qp->m_num_paths;
    }

    NS_ABORT_MSG_IF(qp->Mprdma().m_last_ack_was_late,
                    "Late ACK should not reach MP-RDMA SelectPath");

    if (ShouldProbeNewPath(qp)) {
        // change to random choose a path to probe, instead of round-robin, to avoid synchronization across flows
        uint8_t probe_path = std::rand() % qp->m_num_paths;
        return probe_path;
    }

    if (IsPathAvailable(qp, qp->Mprdma().m_last_acked_pathid)) {
        return qp->Mprdma().m_last_acked_pathid;
    }

    NS_ABORT_MSG("ACK-clocking path is unavailable for MP-RDMA");
}

void RdmaLoadBalancerMprdma::UpdatePathState(Ptr<RdmaQueuePair> qp,
                                              uint8_t path_id, uint64_t seq) {
    // ACK-clocking state is tracked in qp->mprdma by the CC module.
}


bool RdmaLoadBalancerMprdma::IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    if (qp->UsesSharedWindow()) {
        uint64_t shared_window = qp->GetWin();
        return shared_window == 0 || qp->GetTotalInflight() < shared_window;
    }

    NS_ABORT_MSG_IF(!qp->UsesSharedWindow(),
                    "MP-RDMA only supports shared window");
    return false;
}

uint32_t RdmaLoadBalancerMprdma::GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    return qp->GetInflightOnPath(path_id);
}


// Register this LB algorithm with ID (choose an unused ID, e.g., 10)
REGISTER_LB_ALGORITHM(LB_MODE_MPRDMA, RdmaLoadBalancerMprdma);

} // namespace ns3
