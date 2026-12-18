#include "rdma-hw-lb-singlepath.h"
#include "rdma-hw-lb-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaLoadBalancerSinglePath");
NS_OBJECT_ENSURE_REGISTERED(RdmaLoadBalancerSinglePath);

TypeId RdmaLoadBalancerSinglePath::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaLoadBalancerSinglePath")
        .SetParent<RdmaLoadBalancer>()
        .SetGroupName("PointToPoint");
    return tid;
}

void RdmaLoadBalancerSinglePath::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw) {
    m_rdmaHw = hw;
}

uint8_t RdmaLoadBalancerSinglePath::SelectPath(Ptr<RdmaQueuePair> qp) {
    return 0;
}

void RdmaLoadBalancerSinglePath::UpdatePathState(Ptr<RdmaQueuePair> qp,
                                                  uint8_t path_id, uint64_t seq) {
    // No state tracking needed for single path
}

bool RdmaLoadBalancerSinglePath::IsPathAvailable(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    return (path_id == 0) && qp->IsPathAvailable(path_id);
}

uint32_t RdmaLoadBalancerSinglePath::GetPathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    return qp->GetOnTheFly();
}

// Single path is used when multipath_path_selection == 2 (or as fallback)
REGISTER_LB_ALGORITHM(2, RdmaLoadBalancerSinglePath);

} // namespace ns3
