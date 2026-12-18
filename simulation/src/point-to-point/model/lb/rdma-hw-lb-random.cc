#include "rdma-hw-lb-random.h"
#include "rdma-hw-lb-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/log.h>
#include <cstdlib>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaLoadBalancerRandom");
NS_OBJECT_ENSURE_REGISTERED(RdmaLoadBalancerRandom);

TypeId RdmaLoadBalancerRandom::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaLoadBalancerRandom")
        .SetParent<RdmaLoadBalancer>()
        .SetGroupName("PointToPoint");
    return tid;
}

void RdmaLoadBalancerRandom::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    m_rdmaHw = hw;
}

uint8_t RdmaLoadBalancerRandom::SelectPath(Ptr<RdmaQueuePair> qp) {
    // Choose a random eligible path if any path currently has window room.
    uint8_t candidates[16];
    uint8_t num_candidates = 0;
    for (uint8_t path_id = 0; path_id < qp->m_num_paths; ++path_id) {
        if (IsPathAvailable(qp, path_id)) {
            candidates[num_candidates++] = path_id;
        }
    }
    if (num_candidates == 0) {
        uint8_t path_count = qp->m_num_paths == 0 ? 1 : qp->m_num_paths;
        return rand() % path_count;
    }
    return candidates[rand() % num_candidates];
}

void RdmaLoadBalancerRandom::UpdatePathState(Ptr<RdmaQueuePair> qp,
                                              uint8_t path_id, uint64_t seq) {
    // No state tracking needed for random selection
}

bool RdmaLoadBalancerRandom::IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    return qp->IsPathAvailable(path_id);
}

uint32_t RdmaLoadBalancerRandom::GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    return qp->GetInflightOnPath(path_id);
}

REGISTER_LB_ALGORITHM(0, RdmaLoadBalancerRandom);

} // namespace ns3
