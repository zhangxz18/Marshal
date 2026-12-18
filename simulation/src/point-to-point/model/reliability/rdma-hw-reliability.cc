#include "rdma-hw-reliability.h"
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaReliability");

NS_OBJECT_ENSURE_REGISTERED(RdmaReliability);

TypeId
RdmaReliability::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaReliability")
        .SetParent<Object>()
        .SetGroupName("PointToPoint");
    return tid;
}

} // namespace ns3
