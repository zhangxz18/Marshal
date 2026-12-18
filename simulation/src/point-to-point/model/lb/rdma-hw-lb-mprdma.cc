#include "rdma-hw-lb-mprdma.h"
#include "rdma-hw-lb-factory.h"
#include <ns3/rdma-hw.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/abort.h>
#include <ns3/log.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ns3/simulator.h>
#include <ns3/rdma-hw-reliability.h>
#include <iostream>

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
    // Initial window is sent without waiting for an ACK; subsequent bursts
    // have two credits and never accumulate credits from older ACKs.
    m_credit = std::max<uint64_t>(1, (qp->GetWin() + hw->m_mtu - 1) / hw->m_mtu);
    m_lastAckNs = Simulator::Now().GetNanoSeconds();
    m_nextProbeNs = m_lastAckNs;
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

    if (m_rdmaHw->m_mprdma_paper_scheduler && m_randomBurst)
        return std::rand() % qp->m_num_paths;

    NS_ABORT_MSG_IF(qp->Mprdma().m_last_ack_was_late,
                    "Late ACK should not reach MP-RDMA SelectPath");

    if (!m_rdmaHw->m_mprdma_paper_scheduler && ShouldProbeNewPath(qp)) {
        // change to random choose a path to probe, instead of round-robin, to avoid synchronization across flows
        uint8_t probe_path = std::rand() % qp->m_num_paths;
        return probe_path;
    }

    if (IsPathAvailable(qp, qp->Mprdma().m_last_acked_pathid)) {
        return RecoveryPath(qp, qp->Mprdma().m_last_acked_pathid);
    }

    NS_ABORT_MSG("ACK-clocking path is unavailable for MP-RDMA");
}

uint8_t RdmaLoadBalancerMprdma::RecoveryPath(Ptr<RdmaQueuePair> qp, uint8_t ackPath) {
    if (!m_rdmaHw->m_mprdma_paper_scheduler || qp->m_num_paths <= 1) return ackPath;
    if (m_randomBurst) return std::rand() % qp->m_num_paths;
    uint64_t now = Simulator::Now().GetNanoSeconds();
    if (now >= m_nextProbeNs) {
        m_nextProbeNs = now + std::max<uint64_t>(1, qp->m_baseRtt);
        ++m_probeOpportunities;
        if (ShouldProbeNewPath(qp)) {
            ++m_probePackets;
            return std::rand() % qp->m_num_paths;
        }
    }
    return ackPath;
}

bool RdmaLoadBalancerMprdma::CanSend(Ptr<RdmaQueuePair> qp) {
    if (!m_rdmaHw->m_mprdma_paper_scheduler) return true;
    if (m_credit) return true;
    ArmBurstTimer(qp);
    return false;
}

void RdmaLoadBalancerMprdma::GrantAckCredit(Ptr<RdmaQueuePair> qp) {
    if (!m_rdmaHw->m_mprdma_paper_scheduler) return;
    m_lastAckNs = Simulator::Now().GetNanoSeconds();
    Simulator::Cancel(m_burstTimer);
    m_randomBurst = false;
    m_credit = qp->Mprdma().m_last_ack_was_late ? 0 : 2;
    m_ackPackets = 0;
    ArmBurstTimer(qp);
}

void RdmaLoadBalancerMprdma::OnPacketSent(Ptr<RdmaQueuePair> qp) {
    if (!m_rdmaHw->m_mprdma_paper_scheduler) return;
    NS_ABORT_MSG_IF(!m_credit, "MP-RDMA sent without ACK/burst credit");
    --m_credit;
    if (qp->Mprdma().m_has_ack_clock && !m_randomBurst) {
        m_maxAckBurst = std::max(m_maxAckBurst, ++m_ackPackets);
        NS_ABORT_MSG_IF(m_ackPackets > 2, "MP-RDMA ACK burst exceeds two packets");
    }
    ArmBurstTimer(qp);
}

void RdmaLoadBalancerMprdma::ArmBurstTimer(Ptr<RdmaQueuePair> qp) {
    if (m_burstTimer.IsRunning() || qp->IsFinished()) return;
    // A finite timer is enough: later ACK/send/eligibility events rearm it.
    uint64_t halfRtt = std::max<uint64_t>(1, qp->m_baseRtt / 2);
    uint64_t now = Simulator::Now().GetNanoSeconds();
    uint64_t deadline = std::max(now + 1, m_lastAckNs + halfRtt);
    m_burstTimer = Simulator::Schedule(NanoSeconds(deadline - now),
        &RdmaLoadBalancerMprdma::BurstTimeout, this, qp);
}

void RdmaLoadBalancerMprdma::BurstTimeout(Ptr<RdmaQueuePair> qp) {
    m_burstTimer = EventId();
    if (qp->IsFinished()) return;
    m_randomBurst = true;
    m_credit = 2;
    ++m_burstTimeouts;
    m_lastAckNs = Simulator::Now().GetNanoSeconds();
    // Recovery timers can wake the QP separately; do not block them on a late ACK.
    qp->Mprdma().m_last_ack_was_late = false;
    m_rdmaHw->m_nic[m_rdmaHw->GetNicIdxOfQp(qp)].dev->TriggerTransmit();
}

void RdmaLoadBalancerMprdma::OnFlowComplete(Ptr<RdmaQueuePair> qp) {
    Simulator::Cancel(m_burstTimer);
    if (m_rdmaHw->m_mprdma_paper_scheduler)
        std::cout << "[MPRDMA_SCHED_SUMMARY] probe_opportunities=" << m_probeOpportunities
                  << " probe_packets=" << m_probePackets << " burst_timeouts=" << m_burstTimeouts
                  << " max_ack_burst=" << m_maxAckBurst << std::endl;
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
