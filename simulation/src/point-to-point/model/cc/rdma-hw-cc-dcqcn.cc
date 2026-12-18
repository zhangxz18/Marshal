#include "rdma-hw-cc-dcqcn.h"
#include "rdma-hw-cc-factory.h"

#include <ns3/abort.h>
#include <ns3/custom-header.h>
#include <ns3/log.h>
#include <ns3/qbb-header.h>
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("RdmaCongestionControlDcqcn");
NS_OBJECT_ENSURE_REGISTERED(RdmaCongestionControlDcqcn);

TypeId
RdmaCongestionControlDcqcn::GetTypeId()
{
    static TypeId tid = TypeId("ns3::RdmaCongestionControlDcqcn")
        .SetParent<RdmaCongestionControl>()
        .SetGroupName("PointToPoint");
    return tid;
}

void
RdmaCongestionControlDcqcn::Initialize(Ptr<RdmaQueuePair> qp, Ptr<RdmaHw> hw)
{
    m_rdmaHw = hw;
    m_ccMode = CC_MODE_DCQCN;
    NS_ABORT_MSG_IF(qp->m_num_paths != 1,
                    "Legacy DCQCN requires one logical end-host path");
    // RdmaHw::AddQueuePair initializes Mlx()[0], line-rate pacing and the
    // fixed 1.05-BDP window before constructing this modular component.
}

void
RdmaCongestionControlDcqcn::HandleAck(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                       CustomHeader& ch, uint8_t path_id)
{
    (void)p;
    (void)path_id;
    if (ch.l3Prot != 0xFC) {
        return;
    }
    uint8_t ecn = (ch.ack.flags >> qbbHeader::FLAG_CNP) & 0x03;
    if (ecn != 0) {
        HandleCongestionNotification(qp);
    }
}

void
RdmaCongestionControlDcqcn::HandleCnp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                       CustomHeader& ch, uint8_t path_id)
{
    (void)p;
    (void)ch;
    (void)path_id;
    HandleCongestionNotification(qp);
}

void
RdmaCongestionControlDcqcn::HandleCongestionNotification(
    Ptr<RdmaQueuePair> qp)
{
    m_rdmaHw->cnp_received_mlx(qp);
}

void
RdmaCongestionControlDcqcn::UpdateRate(Ptr<RdmaQueuePair> qp,
                                        uint8_t path_id)
{
    (void)qp;
    (void)path_id;
    // Rate changes are driven by the existing DCQCN alpha/decrease/increase
    // timers scheduled by cnp_received_mlx().
}

DataRate
RdmaCongestionControlDcqcn::GetCurrentRate(Ptr<RdmaQueuePair> qp,
                                            uint8_t path_id)
{
    (void)path_id;
    return qp->m_rate;
}

REGISTER_CC_ALGORITHM(CC_MODE_DCQCN, RdmaCongestionControlDcqcn);

} // namespace ns3
