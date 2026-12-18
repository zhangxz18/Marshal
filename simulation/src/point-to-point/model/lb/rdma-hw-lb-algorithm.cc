#include <ns3/rdma-hw.h>
#include "rdma-hw-lb-algorithm.h"
#include <ns3/log.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaLoadBalancer");

NS_OBJECT_ENSURE_REGISTERED(RdmaLoadBalancer);

TypeId
RdmaLoadBalancer::GetTypeId() {
    static TypeId tid = TypeId("ns3::RdmaLoadBalancer")
        .SetParent<Object>()
        .SetGroupName("PointToPoint");
    return tid;
}

void
RdmaLoadBalancer::OnAckReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                CustomHeader& ch, uint8_t path_id,
                                bool ecn_marked)
{
    (void)qp;
    (void)p;
    (void)ch;
    (void)path_id;
    (void)ecn_marked;
}

void
RdmaLoadBalancer::OnNackReceived(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                 CustomHeader& ch, uint8_t path_id)
{
    (void)qp;
    (void)p;
    (void)ch;
    (void)path_id;
}

} // namespace ns3
