#ifndef RDMA_HW_H
#define RDMA_HW_H

#include "pint.h"
#include "qbb-net-device.h"
#include <ns3/custom-header.h>
#include <ns3/node.h>
#include <ns3/random-variable-stream.h>
#include <ns3/rdma-queue-pair.h>
#include <ns3/rdma.h>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <string>
#include <ns3/common.h>

// Modular component factories (installed flat to build/ns3/)
#include <ns3/rdma-hw-cc-factory.h>
#include <ns3/rdma-hw-lb-factory.h>
#include <ns3/rdma-hw-rel-factory.h>
#include <ns3/rdma-hw-rx-rel-shared-buffer.h>
#include <ns3/rdma-hw-cc-eqds.h>

namespace ns3 {

struct RdmaInterfaceMgr {
    Ptr<QbbNetDevice> dev;
    Ptr<RdmaQueuePairGroup> qpGrp;
    Ptr<RdmaRxReliabilitySharedBuffer> rxReliability;
    Ptr<EqdsReceiver> eqdsReceiver;

    RdmaInterfaceMgr() : dev(NULL), qpGrp(NULL), rxReliability(NULL) {}
    RdmaInterfaceMgr(Ptr<QbbNetDevice> _dev)
        : dev(_dev), qpGrp(NULL), rxReliability(NULL) {}
};

class RdmaHw : public Object {
  public:
    static TypeId GetTypeId(void);
    RdmaHw();

    Ptr<Node> m_node;
    DataRate m_minRate; //< Min sending rate
    uint32_t m_mtu;
    uint32_t m_cc_mode;
    uint32_t m_eqdsWindowPackets = 0; // zero: derive one BDP
    double m_eqdsRtsRttFactor = 10.0;
    bool m_printEqds = false;
    bool m_printFpcc;
    bool m_printRate;
    bool m_printTput;
    bool m_printOoo;
    bool m_printOooArrival;
    bool m_printRetx;
    bool m_printOooSendSkip;
    uint32_t m_oooSendSkipTraceSrc;
    uint32_t m_oooSendSkipTraceDst;
    uint32_t m_mpPathRateTraceSrc;
    uint32_t m_mpPathRateTraceDst;
    bool m_printTotalOoo;             // sample total OOO degree across all rx QPs on this node
    uint32_t m_printTotalOooThreshold; // print only degree strictly above this value (0 = all)
    uint32_t m_printTotalOooIntervalUs; // sampling interval for PrintTotalOooNumber
    // NIC-level OOO/buffer aggregate statistics (no per-line print): each sample
    // tick records this node's NIC-level summed values into histograms; third.cc
    // merges all nodes and emits avg/p99 at end of simulation.
    bool m_oooStatEnable = false;
    uint32_t m_oooStatIntervalUs = 10;
    uint64_t m_oooStatStartNs = 0;
    std::map<uint32_t, uint64_t> m_oooDegreeHist; // value -> count
    std::map<uint32_t, uint64_t> m_oooBufferHist; // value -> count
    std::map<uint32_t, uint64_t> m_qpOooDegreeHist; // per-RX-QP reorder distance value -> count
    bool m_tcdEnabled; // add by yiran, for tcd supported cc
    double m_nack_interval;
    uint32_t m_chunk;
    uint32_t m_ack_interval;
    bool m_backto0;
    bool m_var_win, m_fast_react;
    bool m_rateBound;
    bool once;
    std::vector<RdmaInterfaceMgr>
        m_nic; // list of running nic controlled by this RdmaHw
    std::unordered_map<uint64_t, Ptr<RdmaQueuePair>>
        m_qpMap; // mapping from uint64_t to qp
    std::unordered_map<uint64_t, Ptr<RdmaRxQueuePair>>
        m_rxQpMap; // mapping from uint64_t to rx qp
    // Completion is reported by the sender after all data has been ACKed.
    // Keep retired keys for this simulation: late data/probes/RTS must not
    // recreate an empty receive bitmap. Flow ports are unique per host pair.
    std::unordered_set<uint64_t> m_completedRxQps;
    std::unordered_map<uint32_t, std::vector<int>>
        m_rtTable; // map from ip address (u32) to possible ECMP port (index of
                   // dev)

    // for normal distribution
    Ptr<NormalRandomVariable> offset;
    // double offsetnum;

    // qp complete callback
    typedef Callback<void, Ptr<RdmaQueuePair>> QpCompleteCallback;
    QpCompleteCallback m_qpCompleteCallback;
    typedef Callback<void, uint32_t, uint32_t, uint16_t, uint16_t, uint16_t,
                     uint64_t>
        JobSegmentCompleteCallback;
    JobSegmentCompleteCallback m_jobSegmentCompleteCallback;

    void SetNode(Ptr<Node> node);
    void Setup(QpCompleteCallback
                   cb); // setup shared data and callbacks with the QbbNetDevice
    static uint64_t GetQpKey(uint32_t dip, uint16_t sport,
                             uint16_t pg); // get the lookup key for m_qpMap
    Ptr<RdmaQueuePair> GetQp(uint32_t dip, uint16_t sport,
                             uint16_t pg); // get the qp
    uint32_t
    GetNicIdxOfQp(Ptr<RdmaQueuePair> qp); // get the NIC index of the qp
    void
    AddQueuePair(uint64_t size, uint16_t pg, Ipv4Address _sip, Ipv4Address _dip,
                 uint16_t _sport, uint16_t _dport, uint32_t win,
                 uint64_t baseRtt, bool singlePathOnly, uint64_t fixedRateBps,
                 uint64_t initialAllowedBytes,
                 Callback<void> notifyAppFinish); // add a new qp (new send)
    void DeleteQueuePair(Ptr<RdmaQueuePair> qp);
    void SetJobSegmentCompleteCallback(JobSegmentCompleteCallback cb);

    // Modular component factory methods (Phase 2)
    Ptr<RdmaCongestionControl> CreateCCAlgorithm(uint32_t ccMode);
    Ptr<RdmaLoadBalancer> CreateLoadBalancer(uint32_t lbMode);
    Ptr<RdmaReliability> CreateReliability(uint32_t relMode);

    Ptr<RdmaRxQueuePair> GetRxQp(uint32_t sip, uint32_t dip, uint16_t sport,
                                 uint16_t dport, uint16_t pg,
                                 bool create); // get a rxQp
    uint32_t
    GetNicIdxOfRxQp(Ptr<RdmaRxQueuePair> q); // get the NIC index of the rxQp
    void DeleteRxQp(uint32_t dip, uint16_t pg, uint16_t dport);

    int ReceiveUdp(Ptr<Packet> p, CustomHeader& ch);
    int ReceiveCnp(Ptr<Packet> p, CustomHeader& ch);
    int ReceiveAck(Ptr<Packet> p, CustomHeader& ch); // handle both ACK and NACK
    int ReceiveRfp(Ptr<Packet> p, CustomHeader& ch);
    int Receive(Ptr<Packet> p,
            CustomHeader& ch); // callback function that the QbbNetDevice should
                               // use when receive packets. Only NIC can call
                               // this function. And do not call this upon PFC

    void CheckandSendQCN(Ptr<RdmaRxQueuePair> q);
    int ReceiverCheckSeq(uint32_t seq, Ptr<RdmaRxQueuePair> q, uint32_t size);
    void AddHeader(Ptr<Packet> p, uint16_t protocolNumber);
    static uint16_t EtherToPpp(uint16_t protocol);

    void RecoverQueue(Ptr<RdmaQueuePair> qp);
    void QpComplete(Ptr<RdmaQueuePair> qp);
    void SetLinkDown(Ptr<QbbNetDevice> dev);

    // call this function after the NIC is setup
    void AddTableEntry(Ipv4Address& dstAddr, uint32_t intf_idx);
    void ClearTable();
    void RedistributeQp();

    Ptr<Packet>
    GetNxtPacket(Ptr<RdmaQueuePair> qp); // get next packet to send, inc snd_nxt
    Ptr<Packet> GetBwProbePacket(Ptr<RdmaQueuePair> qp, uint8_t path_id);
    bool CanSendBwProbeOnPath(Ptr<RdmaQueuePair> qp, uint8_t path_id) const;
    bool SelectBwProbePath(Ptr<RdmaQueuePair> qp, uint8_t& path_id);
    void PktSent(Ptr<RdmaQueuePair> qp, Ptr<Packet> pkt, Time interframeGap);
    void UpdateNextAvail(Ptr<RdmaQueuePair> qp, Time interframeGap,
                         uint32_t pkt_size);
    void ChangeRate(Ptr<RdmaQueuePair> qp, DataRate new_rate);
    /******************************
     * Mellanox's version of DCQCN
     *****************************/
    double m_g;              // feedback weight
    double m_rateOnFirstCNP; // the fraction of line rate to set on first CNP
    bool m_EcnClampTgtRate;
    double m_rpgTimeReset;
    double m_rateDecreaseInterval;
    uint32_t m_rpgThreshold;
    double m_alpha_resume_interval;
    DataRate m_rai;  //< Rate of additive increase
    DataRate m_rhai; //< Rate of hyper-additive increase

    // the Mellanox's version of alpha update:
    // every fixed time slot, update alpha.
    void UpdateAlphaMlx(Ptr<RdmaQueuePair> q);
    void ScheduleUpdateAlphaMlx(Ptr<RdmaQueuePair> q);

    // Mellanox's version of CNP receive
    void cnp_received_mlx(Ptr<RdmaQueuePair> q);
    void cnp_ue_received_mlx(Ptr<RdmaQueuePair> q);

    // Mellanox's version of rate decrease
    // It checks every m_rateDecreaseInterval if CNP arrived
    // (m_decrease_cnp_arrived). If so, decrease rate, and reset all rate
    // increase related things
    void CheckRateDecreaseMlx(Ptr<RdmaQueuePair> q);
    void ScheduleDecreaseRateMlx(Ptr<RdmaQueuePair> q, uint32_t delta);

    // Mellanox's version of rate increase
    void RateIncEventTimerMlx(Ptr<RdmaQueuePair> q);
    void RateIncEventMlx(Ptr<RdmaQueuePair> q);
    void FastRecoveryMlx(Ptr<RdmaQueuePair> q);
    void ActiveIncreaseMlx(Ptr<RdmaQueuePair> q);
    void HyperIncreaseMlx(Ptr<RdmaQueuePair> q);

    void CalculateCnpFraction(Ptr<RdmaQueuePair> q);

    /***********************
     * High Precision CC
     ***********************/
    double m_targetUtil;
    double m_utilHigh;
    uint32_t m_miThresh;
    bool m_multipleRate;
    bool m_sampleFeedback; // only react to feedback every RTT, or qlen > 0
    void HandleAckHp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader& ch);
    void UpdateRateHp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader& ch,
                      bool fast_react);
    void UpdateRateHpTest(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                          CustomHeader& ch, bool fast_react);
    void FastReactHp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader& ch);

    /**********************
     * TIMELY
     *********************/
    double m_tmly_alpha, m_tmly_beta;
    uint64_t m_tmly_TLow, m_tmly_THigh, m_tmly_minRtt;
    void HandleAckTimely(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                         CustomHeader& ch);
    void UpdateRateTimely(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                          CustomHeader& ch, bool us);
    void FastReactTimely(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                         CustomHeader& ch);

    /**********************
     * DCTCP
     *********************/
    DataRate m_dctcp_rai;
    void HandleAckDctcp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader& ch);

    /*********************
     * HPCC-PINT
     ********************/
    uint32_t pint_smpl_thresh;
    void SetPintSmplThresh(double p);
    void HandleAckHpPint(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                         CustomHeader& ch);
    void UpdateRateHpPint(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                          CustomHeader& ch, bool fast_react);

    /*******************
     * PCN
     * ****************/
    uint16_t m_pcn_interval;
    double m_pcn_wmin;
    double m_pcn_wmax;
    void CheckandSendPCN(Ptr<RdmaRxQueuePair> qp);
    // double w_max;
    //
    void PrintFlow(uint32_t sip, uint32_t dip, uint16_t sport, uint16_t dport,
                   uint16_t pg);
    void PrintCC(Ptr<RdmaQueuePair> qp);

    /******************
     * Mycc
     * ***************/
    uint16_t m_base_rtt; // us
    uint64_t m_owd_min;  // ns
    void HandleAckMycc(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader& ch);
    void CalculateACKRate(Ptr<RdmaQueuePair> qp);
    // void WaitACKRate(Ptr<RdmaQueuePair> qp);
    void ResumeSend(Ptr<RdmaQueuePair> qp);
    void ExtendPause(Ptr<RdmaQueuePair> qp, double p);

    void CalculateACKInflight(Ptr<RdmaQueuePair> qp);
    /*****************
    * FPCC
    ******************/
    // Rinj=Rarr-g(Nin-Nout-Rarr*min_rtt-delta)
    uint64_t m_fpcc_base_rtt; // rtt when no queue, ns
    double m_fpcc_queue_len_offset_ratio2BDP;    // q0/BDP, in bytes
    double m_fpcc_ratio_qlen2rate; // g
    uint64_t m_fpcc_least_rate; // a flow rate that cannot be lower than
    // uint64_t m_fpcc_update_interval; // us
    double m_fpcc_ratio_basertt2updateinterval; // update_interval = ratio * basertt
    double m_fpcc_momentum;
    uint32_t m_fpcc_nout_rq_size;
    bool m_fpcc_use_injection_rate; // decide whether to use injection rate as the based rate of new rate calculation
    FPCC_MODE m_fpcc_mode;  
    bool m_fpcc_use_fixed_queue_len;
    bool m_fpcc_lf_three_mode;
    bool m_fpcc_fast_increase; // enable FPCC aggressive fast-increase phase
    bool m_fpcc_slow_start; // start each FPCC path with q0-sized window/rate
    bool m_fpcc_ssprobe; // slow-start plus low-priority synthetic startup probes
    bool m_fpcc_probe_rampup; // replace aggressive fast-increase with low-priority BW probes
    bool m_fpcc_probe_ack_rate_split; // keep data/probe ACK-rate estimates separate
    bool m_fpcc_probe_persistent; // legacy config; PRU/ssprobe probe sending is now episode-gated, not window/budget-gated
    bool m_fpcc_disable_clear_all_past_long_tu; // force clear_all_past_pkt=false when Tu >= 0.75 base RTT
    std::map<uint32_t, std::map<uint32_t, uint64_t>> m_pairRtt; // in ns

    /******************
     * Multipath Configuration
     ******************/
    bool m_multipath_enabled;        // Enable multipath globally
    uint32_t m_multipath_num_paths;  // Default number of paths (0 = auto-detect from routing table)
    uint32_t m_multipath_path_selection; // 0 = random, 1 = round-robin
    uint32_t m_mp_window_mode;   // 0 = per-path, 1 = shared, 2 = both
    double m_delayps_max_delay_diff; // DelayPS max queueing delay increase, seconds

    // MP-RDMA specific configuration
    uint32_t m_mprdma_late_ack_delta_pkts; // late ACK threshold in packets

    void HandleAckFillPipeCC(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader& ch);
    void CalculateFPCCTargetRate(Ptr<RdmaQueuePair> qp, bool first_period);
    void CalculateFPCCTargetRateFastInc(Ptr<RdmaQueuePair> qp, bool first_period);
    void CalculateFPCCTargetCWND(Ptr<RdmaQueuePair> qp, bool first_period, FPCC_MODE mode, bool use_fixed_queue_len);
    void CalculateFPCCTargetCWND_MP(Ptr<RdmaQueuePair> qp, bool first_period, FPCC_MODE mode, bool use_fixed_queue_len);
    void UpdateFPCCRate(Ptr<RdmaQueuePair> qp, bool first_period);
    // Multipath FPCC handlers
    void HandleAckFillPipeCC_MP(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader& ch, uint8_t path_id);
    void UpdateFPCCRate_MP(Ptr<RdmaQueuePair> qp, uint8_t path_id, bool first_period);
    void CalculateFPCCTargetCWND_MP_PerPath(Ptr<RdmaQueuePair> qp, uint8_t path_id, bool first_period, FPCC_MODE mode, bool use_fixed_queue_len);
    uint64_t CalculatePathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id);
    void UpdateGlobalRate(Ptr<RdmaQueuePair> qp);

    void SendRfp(Ptr<RdmaRxQueuePair> qp);
    void SetPairRtt(uint32_t sid, uint32_t did, uint64_t rtt);
    bool ApplyIdealControllerWindows(Ptr<RdmaQueuePair> qp);
    void LoadIdealControllerWindowFile();
    static uint32_t NodeIdFromIp(Ipv4Address ip);
    static uint64_t IdealControllerKey(uint32_t src, uint32_t dst,
                                       uint8_t path_id);
    /*****************
     * For test
     * **************/
    bool need_early_stop;
    void UpdateRateArtificial(Ptr<RdmaQueuePair> qp);
    void SetEarlyStop(uint32_t dip, uint16_t sport, uint16_t pg, uint64_t early_stop_time);
    void DoEarlyStop(Ptr<RdmaQueuePair> qp);

    /**********************
     * PowerTCP and Delay-PowerTCP
     *********************/
    bool PowerTCPEnabled;
    bool PowerTCPdelay;
    void UpdateRatePower(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch, bool fast_react);
    void FastReactPower(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch);

    /***********************
	 * Poseidon
	 ***********************/
	double m_poseidon_para_m;
	double m_poseidon_min_rate;
	double m_poseidon_max_rate;
	void HandleAckPoseidon(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch);

    /***********************
	 * Swift
	 ***********************/
    double m_swift_alpha; // additive increment
    double m_swift_beta;  // multiplicative decrease factor
	double m_swift_max_mdf; // maximum multiplicative decrease factor
    double m_falcon_plb_target_delay_factor; // congestion if RTT exceeds this multiple of target delay
    bool m_falcon_ooo_send_enabled; // enable Falcon delay-based out-of-order sending
    void HandleAckSwift(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch);
	uint64_t CalculateSwiftTargetDelay(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch);

    /**********************
     * Out-of-Order Receiving
     *********************/
    uint32_t m_ooo_recv_win;    // receive window in packets (0/1 = disabled)
    uint32_t m_ooo_retx_mode;  // 0 = go-back-N, 1 = selective repeat, 2 = RTO + early retransmission
    uint32_t m_rx_reliability_mode; // 0 = legacy, 1 = NIC-shared byte buffer
    uint64_t m_reorder_buffer_size_bytes;
    uint32_t m_early_retx_threshold_pkts;
    double m_early_retx_recency_rtt_factor;
    double m_rack_reo_wnd_rtt_factor;
    bool m_rack_ignore_retx_ack_samples;
    double m_tlp_pto_rtt_factor;
    bool m_recovery_stats;
    bool m_recovery_nack_enabled;
    double m_retx_rto_rtt_factor;
    double m_uet_loss_retx_factor;
    uint32_t m_uet_min_retx_pkts;
    bool m_uet_rto_backoff;
    bool m_uet_retx_cwnd_check;
    bool m_ar_retx_cwnd_check;
    bool m_ar_resource_nack_enabled;
    bool m_uet_resource_nack_enabled;
    bool m_mprdma_paper_scheduler;
    bool m_falcon_nic_cc;
    bool m_falcon_plb_repath;
    bool m_nscc_inferred_loss;
    uint32_t m_falcon_nic_target_bytes;
    uint32_t m_falcon_nic_max_packets;
    double m_falcon_nic_ai_packets;
    double m_falcon_nic_md;
    double m_falcon_nic_max_md;

    uint32_t m_mprdma_recovery_threshold_pkts;
    uint32_t m_ooo_send_mode;  // 0 = snd_nxt, 1 = FPCC queue-delay based
    double m_ooo_send_threshold; // max path queueing-delay gap before skipping, seconds
    uint32_t m_ooo_send_stable_rtt_count; // stable OOO delay samples before skip is allowed
    uint32_t m_ooo_send_max_skip_pkts; // maximum OOO-send skip in packets
    double m_ooo_send_dq_stable_abs_tol; // stable OOO-delay absolute tolerance in seconds
    bool m_path_probe_based_ooo_send; // use sparse timestamp probes for FPCC OOO send delay
    bool m_path_probe_use_forward_owd; // feed forward one-way delay back in path-probe ACKs
    bool m_ooo_send_candidate_backfill; // search below an occupied skip target before falling back to base
    std::string m_idealControllerWindowFile;
    bool m_idealControllerWindowLoaded = false;
    std::map<uint64_t, uint32_t> m_idealControllerPathWindows;
    std::map<uint64_t, uint64_t> m_idealControllerPathRates;
    uint64_t SelectOooSendSeq(Ptr<RdmaQueuePair> qp, uint8_t path_id);
    uint64_t FindNextUnsentSeq(Ptr<RdmaQueuePair> qp, uint64_t start_seq) const;

    /***********************
	 * Throughput Statistics
	 ***********************/
    void PrintThroughput(Ptr<RdmaQueuePair> qp); // print throughput statistics for a specific QP
    void PrintTotalOooNumber(); // periodically print summed OOO degree over all rx QPs on this node
    void SampleOooStat();       // periodically accumulate NIC-level OOO/buffer into histograms (no print)
    const std::map<uint32_t, uint64_t>& GetOooDegreeHist() const { return m_oooDegreeHist; }
    const std::map<uint32_t, uint64_t>& GetOooBufferHist() const { return m_oooBufferHist; }
    const std::map<uint32_t, uint64_t>& GetQpOooDegreeHist() const { return m_qpOooDegreeHist; }
};

} /* namespace ns3 */

#endif /* RDMA_HW_H */
