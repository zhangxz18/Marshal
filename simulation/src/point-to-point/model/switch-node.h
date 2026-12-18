#ifndef SWITCH_NODE_H
#define SWITCH_NODE_H

#include <unordered_map>
#include <map>
#include <ns3/node.h>
#include "qbb-net-device.h"
#include "switch-mmu.h"
#include "pint.h"

namespace ns3 {

class Packet;

class SwitchNode : public Node{
	static const uint32_t pCnt = 257;	// Number of ports used
	static const uint32_t qCnt = 8;	// Number of queues/priorities used
	uint32_t m_ecmpSeed;
	uint32_t m_routingMode; // 0 = ECMP (hash-per-flow, default), 1 = per-packet random spraying
	std::unordered_map<uint32_t, std::vector<int> > m_rtTable; // map from ip address (u32) to possible ECMP port (index of dev)

	// monitor of PFC
	uint32_t m_bytes[pCnt][pCnt][qCnt]; // m_bytes[inDev][outDev][qidx] is the bytes from inDev enqueued for outDev at qidx
	
	uint64_t m_txBytes[pCnt]; // counter of tx bytes

	uint64_t m_txBytes_tmp[pCnt];  // for utilization calculation
	uint64_t m_txDataBytes_tmp[pCnt];  // utilization excluding low-priority BW probes

	uint32_t m_lastPktSize[pCnt];
	uint64_t m_lastPktTs[pCnt]; // ns
	double m_u[pCnt];
	double m_lastRESUME_ts[pCnt][qCnt];//for TCD, record timestamps of the end of latest OFF period
	double m_period_ts[pCnt][qCnt];//for TCD, record timestamps 
	uint32_t m_lastRESUME_qlen[pCnt][qCnt];//for TCD, record qlen of the end of latest OFF period
	uint8_t m_tcdState[pCnt][qCnt]; //TCD 
	uint32_t m_pausednum[pCnt][qCnt];//for PCN


	uint32_t m_queueC[pCnt][qCnt]; // the queue length contributed by the congested flow(11->8 for burst topology)
	uint32_t m_ingqueueC[pCnt][qCnt];
	uint32_t idxc;
        uint32_t qIndexc;
	uint32_t m_rrIndex; // for per-packet round-robin
	uint32_t m_arIndex; // for adaptive routing round-robin on ties

protected:
    bool m_pfcEnabled;
    uint32_t m_lossyIngressBytes;
    struct QueueStats { uint64_t drops = 0, dropBytes = 0, dataDrops = 0, probeDrops = 0; uint32_t peak = 0; };
    std::map<std::pair<uint32_t, uint32_t>, QueueStats> m_lossyStats;
    void RecordCongestionDrop(Ptr<Packet> p, CustomHeader& ch, uint32_t port, uint32_t queue);
	bool m_ecnEnabled;
	bool m_tcdEnabled; //TCD
	uint32_t m_maxton; //TCD
	uint32_t m_ccMode;
	uint64_t m_maxRtt;

	uint32_t m_ackHighPrio; // set high priority for ACK/NACK
	bool m_bwProbeRedEnabled;
	uint32_t m_bwProbeRedQueuePkts;
	bool m_printUtil;
	bool m_printQueuePeriod;
	bool m_printQueueArrival;
	bool m_printPathMap;
	uint32_t m_printQueuePeriodUs;

private:
	int GetOutDev(Ptr<const Packet>, CustomHeader &ch);
	uint32_t AdaptiveRouting(Ptr<const Packet> p, CustomHeader &ch);
	void SendToDev(Ptr<Packet>p, CustomHeader &ch);
	static uint32_t EcmpHash(const uint8_t* key, size_t len, uint32_t seed);
	void CheckAndSendPfc(uint32_t inDev, uint32_t qIndex);
	void CheckAndSendResume(uint32_t inDev, uint32_t qIndex);
public:
	Ptr<SwitchMmu> m_mmu;

	static TypeId GetTypeId (void);
	SwitchNode();
	void SetEcmpSeed(uint32_t seed);
	void AddTableEntry(Ipv4Address &dstAddr, uint32_t intf_idx);
	void ClearTable();
	bool SwitchReceiveFromDevice(Ptr<NetDevice> device, Ptr<Packet> packet, CustomHeader &ch);
	void SwitchNotifyDequeue(uint32_t ifIndex, uint32_t qIndex, Ptr<Packet> p);
	void SwitchNotifyRESUME(uint32_t ifIndex, uint32_t qIndex);//for TCD
    void PrintLossyStats();
	void PrintUtil();
	void PrintQueue();
	void PrintQueuePeriod();
	void StartDebugPrints();
	uint32_t GetNextHopNodeId(uint32_t port);

	// for approximate calc in PINT
	int logres_shift(int b, int l);
	int log2apprx(int x, int b, int m, int l); // given x of at most b bits, use most significant m bits of x, calc the result in l bits
};

} /* namespace ns3 */

#endif /* SWITCH_NODE_H */
