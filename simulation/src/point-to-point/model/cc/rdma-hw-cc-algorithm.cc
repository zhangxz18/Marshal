#include "rdma-hw-cc-algorithm.h"
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaCongestionControl");

NS_OBJECT_ENSURE_REGISTERED(RdmaCongestionControl);

TypeId
RdmaCongestionControl::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaCongestionControl")
        .SetParent<Object>()
        .SetGroupName("PointToPoint");
    return tid;
}

} // namespace ns3
