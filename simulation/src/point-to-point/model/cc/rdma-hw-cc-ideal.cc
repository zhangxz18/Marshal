#include "rdma-hw-cc-ideal.h"
#include "rdma-hw-cc-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/common.h>
#include <ns3/log.h>
#include <ns3/abort.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaCongestionControlIdeal");
NS_OBJECT_ENSURE_REGISTERED(RdmaCongestionControlIdeal);

TypeId
RdmaCongestionControlIdeal::GetTypeId()
{
    static TypeId tid =
        TypeId("ns3::RdmaCongestionControlIdeal")
            .SetParent<RdmaCongestionControl>()
            .SetGroupName("PointToPoint");
    return tid;
}

void
RdmaCongestionControlIdeal::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw)
{
    m_rdmaHw = hw;
    m_ccMode = CC_MODE_IDEAL;
    NS_ABORT_MSG_IF(!m_rdmaHw->ApplyIdealControllerWindows(qp),
                    "CC_MODE_IDEAL requires IDEAL_CONTROLLER_WINDOW_FILE");
}

void
RdmaCongestionControlIdeal::HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                      CustomHeader& ch, uint8_t path_id)
{
    (void)qp;
    (void)p;
    (void)ch;
    (void)path_id;
}

void
RdmaCongestionControlIdeal::HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                      CustomHeader& ch, uint8_t path_id)
{
    (void)qp;
    (void)p;
    (void)ch;
    (void)path_id;
}

void
RdmaCongestionControlIdeal::UpdateRate(Ptr<RdmaQueuePair> qp, uint8_t path_id)
{
    (void)qp;
    (void)path_id;
}

DataRate
RdmaCongestionControlIdeal::GetCurrentRate(Ptr<RdmaQueuePair> qp,
                                           uint8_t path_id)
{
    (void)path_id;
    return qp->m_rate;
}

REGISTER_CC_ALGORITHM(CC_MODE_IDEAL, RdmaCongestionControlIdeal);

} // namespace ns3
