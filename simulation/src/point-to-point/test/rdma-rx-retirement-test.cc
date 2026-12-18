#include "ns3/rdma-hw.h"
#include "ns3/simulator.h"
#include "ns3/test.h"

namespace ns3 {

class RdmaRxRetirementTest : public TestCase {
  public:
    RdmaRxRetirementTest() : TestCase("Completed RX flows reject late packets without OOD state") {}

    void DoRun() override {
        for (uint32_t mode = 0; mode <= 1; ++mode) {
            Ptr<RdmaHw> hw = CreateObject<RdmaHw>();
            hw->m_rx_reliability_mode = mode;
            hw->m_ooo_recv_win = 1280;
            hw->m_mtu = 1000;
            const uint32_t sender = 0x0b000101, receiver = 0x0b000201;
            const uint16_t sport = 100, dport = 200, pg = 3;
            hw->m_rtTable[sender].push_back(0);
            hw->m_nic.resize(1);
            auto buffer = CreateObject<RdmaRxReliabilitySharedBuffer>();
            buffer->SetCapacityBytes(1200000);
            hw->m_nic[0].rxReliability = buffer;
            auto qp = hw->GetRxQp(receiver, sender, dport, sport, pg, true);
            NS_TEST_ASSERT_MSG_EQ(bool(qp), true, "Fresh flow must be admitted");
            NS_TEST_ASSERT_MSG_EQ(hw->GetRxQp(receiver, sender, dport, sport, pg, true), qp,
                                  "Active flow lookup must preserve its state");
            qp->m_rxBitmap.SetBit(1131000);
            if (mode) {
                NS_TEST_ASSERT_MSG_EQ(buffer->TryBuffer(qp, 1131000, 1000), true,
                                      "Reserve payload before retirement");
            }
            hw->DeleteRxQp(sender, pg, sport);
            hw->DeleteRxQp(sender, pg, sport); // completion cleanup is idempotent
            NS_TEST_ASSERT_MSG_EQ(buffer->GetUsedBytes(), 0, "Retirement releases RX buffer");
            NS_TEST_ASSERT_MSG_EQ(bool(hw->GetRxQp(receiver, sender, dport, sport, pg, true)),
                                  false, "Retired flow cannot restart at PSN zero");

            CustomHeader ch;
            ch.sip = sender;
            ch.dip = receiver;
            ch.udp.sport = sport;
            ch.udp.dport = dport;
            ch.udp.pg = pg;
            ch.udp.seq = 1131000;
            // The completion guard must run before parsing/handling late data
            // or probe headers, so no network setup is needed for this packet.
            NS_TEST_ASSERT_MSG_EQ(hw->ReceiveUdp(Create<Packet>(1000), ch), 0,
                                  "Late data is ignored");

            hw->m_cc_mode = CC_MODE_EQDS;
            NS_TEST_ASSERT_MSG_EQ(hw->ReceiveUdp(Create<Packet>(1000), ch), 0,
                                  "Late EQDS data is ignored before creating demand");
            CustomHeader control;
            control.sip = sender;
            control.dip = receiver;
            control.ack.sport = sport;
            control.ack.dport = dport;
            control.ack.pg = pg;
            control.m_tos = EqdsHeader::CONTROL_TOS;
            EqdsHeader eq;
            eq.kind = EqdsHeader::RTS;
            auto body = Create<Packet>();
            body->AddHeader(eq);
            auto packet = Create<Packet>(control.GetSerializedSize());
            packet->AddAtEnd(body);
            NS_TEST_ASSERT_MSG_EQ(hw->ReceiveAck(packet, control), 0, "Late RTS is ignored");
            NS_TEST_ASSERT_MSG_EQ(hw->m_rxQpMap.size(), 0, "Late packets leave no ghost RX QP");

            hw->m_oooStatEnable = true;
            Simulator::Schedule(Seconds(2.1), &RdmaHw::SampleOooStat, hw);
            Simulator::Stop(Seconds(2.100025));
            Simulator::Run();
            NS_TEST_ASSERT_MSG_EQ(hw->GetOooDegreeHist().empty(), true,
                                  "Completed flows must not contribute OOD samples");
            NS_TEST_ASSERT_MSG_EQ(hw->GetQpOooDegreeHist().empty(), true,
                                  "No residual per-flow OOD samples");
            NS_TEST_ASSERT_MSG_EQ(bool(hw->GetRxQp(receiver, sender, dport, sport + 1, pg, true)),
                                  true, "A new flow on the same host pair must still work");
            Simulator::Destroy();
        }
    }
};

class RdmaRxRetirementTestSuite : public TestSuite {
  public:
    RdmaRxRetirementTestSuite() : TestSuite("rdma-rx-retirement", UNIT) {
        AddTestCase(new RdmaRxRetirementTest);
    }
};
static RdmaRxRetirementTestSuite g_rdmaRxRetirementTestSuite;

} // namespace ns3
