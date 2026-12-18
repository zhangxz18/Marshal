#include "rdma-hw-lb-deficit.h"
#include "rdma-hw-lb-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/log.h>
#include <algorithm>
#include <cstring>
#include <limits>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaLoadBalancerDeficit");
NS_OBJECT_ENSURE_REGISTERED(RdmaLoadBalancerDeficit);

TypeId
RdmaLoadBalancerDeficit::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::RdmaLoadBalancerDeficit")
            .SetParent<RdmaLoadBalancer>()
            .SetGroupName("PointToPoint");
    return tid;
}

void
RdmaLoadBalancerDeficit::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw)
{
    m_rdmaHw = hw;
    m_numPaths = qp->m_num_paths;
    std::memset(m_deficit, 0, sizeof(m_deficit));
}

uint8_t
RdmaLoadBalancerDeficit::SelectPath(Ptr<RdmaQueuePair> qp)
{
    if (m_numPaths <= 1) {
        return 0;
    }

    uint64_t open_window[16] = {0};
    uint64_t total_open = 0;
    bool has_available_path = false;
    uint8_t fallback_path = 0;
    int64_t fallback_open = std::numeric_limits<int64_t>::min();

    for (uint8_t path_id = 0; path_id < m_numPaths; ++path_id) {
        if (!IsPathAvailable(qp, path_id)) {
            continue;
        }

        has_available_path = true;
        uint64_t path_window = qp->GetPathWindow(path_id);
        uint64_t inflight = qp->GetInflightOnPath(path_id);
        int64_t remain = static_cast<int64_t>(path_window) -
                         static_cast<int64_t>(inflight);

        if (remain > fallback_open) {
            fallback_open = remain;
            fallback_path = path_id;
        }

        if (remain > 0) {
            open_window[path_id] = static_cast<uint64_t>(remain);
            total_open += open_window[path_id];
        }
    }

    if (!has_available_path) {
        return 0;
    }

    if (total_open == 0) {
        return fallback_path;
    }

    uint8_t best_path = fallback_path;
    double best_deficit = -std::numeric_limits<double>::infinity();
    for (uint8_t path_id = 0; path_id < m_numPaths; ++path_id) {
        if (open_window[path_id] == 0) {
            continue;
        }

        m_deficit[path_id] +=
            static_cast<double>(open_window[path_id]) /
            static_cast<double>(total_open);

        if (m_deficit[path_id] > best_deficit) {
            best_deficit = m_deficit[path_id];
            best_path = path_id;
        }
    }

    m_deficit[best_path] -= 1.0;
    return best_path;
}

void
RdmaLoadBalancerDeficit::UpdatePathState(Ptr<RdmaQueuePair> qp,
                                         uint8_t path_id,
                                         uint64_t seq)
{
    (void)qp;
    (void)path_id;
    (void)seq;
}

bool
RdmaLoadBalancerDeficit::IsPathAvailable(Ptr<RdmaQueuePair> qp,
                                         uint8_t path_id)
{
    return qp->IsPathAvailable(path_id);
}

uint32_t
RdmaLoadBalancerDeficit::GetPathInflight(Ptr<RdmaQueuePair> qp,
                                         uint8_t path_id)
{
    return qp->GetInflightOnPath(path_id);
}

REGISTER_LB_ALGORITHM(LB_MODE_DEFICIT, RdmaLoadBalancerDeficit);

} // namespace ns3
