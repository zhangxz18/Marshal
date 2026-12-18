#include "reliability/rdma-hw-rel-uet-ooo.h"
#include "reliability/rdma-hw-rel-rack-tlp.h"
#include "rdma-hw.h"
#include <ns3/rdma-hw-cc-falcon.h>
#include <ns3/rdma-hw-lb-mprdma.h>
#include "cn-header.h"
#include "lb/rdma-hw-lb-reps.h"
#include "reliability/rdma-data-loss-tracker.h"
#include "ns3/boolean.h"
#include "ns3/custom-header.h"
#include "ns3/data-rate.h"
#include "ns3/double.h"
#include "ns3/ipv4-address.h"
#include "ns3/pointer.h"
#include "ns3/ppp-header.h"
#include "ns3/rf-header.h"
#include "ns3/string.h"
#include "ns3/uinteger.h"
#include "ppp-header.h"
#include "qbb-header.h"
#include "ns3/log.h"
#include <algorithm>
#include <cstdint>
#include <ns3/ipv4-header.h>
#include <ns3/seq-ts-header.h>
#include <ns3/simulator.h>
#include <ns3/udp-header.h>
#include "ns3/abort.h"
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

// cc_mode
// 1 dcqcn
// 3 hpcc
// 7 timely
// 8 dctcp
// 10 hpcc+pint
// 13 pcn
// 15 myCC
// note : tcd enabled
//
// #define PRINT_THROUGHPUT
// #define PRINT_CC
// #define PRINT_FRAC
//#define PRINT_ARRIVE
// #define PRINT_INFLIGHT
// #define PRINT_RFP
// PRINT_TPUT / PRINT_OOO / PRINT_RATE / PRINT_FPCC are now runtime-configurable
// (see config keys PRINT_TPUT, PRINT_OOO, PRINT_RATE, PRINT_FPCC and their
// *_NODES variants). The enable state lives in the m_print* members.
// #define PRINT_HPCC_QLEN
// #define PRINT_DCQCN_CNP
// #define PRINT_TIMLY_RTT
// # define PRINT_ACC_RATE_AND_HALT
// #define SLOW_START_TEST
#define FPCC_REORDER_DEBUG 0
#define OOO_SEND_DEBUG 0
#define OOO_SEND_TRACE 0
#define OOO_RECV_DETAIL_TRACE 0
#define FPCC_PATH_RTT_TRACE 0
#define PRINT_MP_PATH_RATE 1
#define OOO_MOTIVATION_TRACE 1
#define OOO_MOTIVATION_TRACE_SRC 6
#define OOO_MOTIVATION_TRACE_DST 10
#define OOO_MOTIVATION_TRACE_START_NS 2050000000
#define OOO_MOTIVATION_TRACE_END_NS 2100000000
#define OOO_DEBUG_START_NS 2024000000
#define OOO_DEBUG_END_NS 2025000000

// #define FPCC_RFP_ON
# define FPCC_USE_FIXED_QUEUE_LEN
# define FIXED_QUEUE_LEN 1048 * 8 * 3
#define EWMA_ALPHA 0.2
#define EWMA_BETA 0.1
#define MIN_QUEUE_LEN_BIT 5 * 1048 * 8
#define PRINT_THROUGHPUT_PERIOD_US 20
#define OOO_PRINT_INTERVAL_NS 20000 // 20us

// in bps
#define FPCC_MIN_RATE 1e6
#define FPCC_MAX_STAGE 5

#define SWIFT_MIN_CWND 1000.0

NS_LOG_COMPONENT_DEFINE("RdmaHw");

namespace ns3 {

TypeId RdmaHw::GetTypeId(void) {
    static TypeId tid =
        TypeId("ns3::RdmaHw")
            .SetParent<Object>()
            .AddAttribute("MinRate", "Minimum rate of a throttled flow",
                          DataRateValue(DataRate("100Mb/s")),
                          MakeDataRateAccessor(&RdmaHw::m_minRate),
                          MakeDataRateChecker())
            .AddAttribute("Mtu", "Mtu.", UintegerValue(1000),
                          MakeUintegerAccessor(&RdmaHw::m_mtu),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("CcMode", "which mode of DCQCN is running",
                          UintegerValue(0),
                          MakeUintegerAccessor(&RdmaHw::m_cc_mode),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("PrintFpcc", "Enable FPCC debug printing.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_printFpcc),
                          MakeBooleanChecker())
            .AddAttribute("PrintRate", "Enable rate-change debug printing.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_printRate),
                          MakeBooleanChecker())
            .AddAttribute("PrintTput", "Enable periodic per-QP throughput debug printing.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_printTput),
                          MakeBooleanChecker())
            .AddAttribute("PrintOoo", "Enable out-of-order receiver debug printing.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_printOoo),
                          MakeBooleanChecker())
            .AddAttribute("PrintOooArrival",
                          "Enable per-packet OOO arrival debug printing.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_printOooArrival),
                          MakeBooleanChecker())
            .AddAttribute("PrintRetx",
                          "Print packet-level early/RTO/NACK retransmission events.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_printRetx),
                          MakeBooleanChecker())
            .AddAttribute("PrintOooSendSkip",
                          "Print each actual OOO-send sequence skip; disabled by default.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_printOooSendSkip),
                          MakeBooleanChecker())
            .AddAttribute("OooSendSkipTraceSrc",
                          "Source node ID for OOO-send skip tracing; UINT32_MAX traces every source.",
                          UintegerValue(std::numeric_limits<uint32_t>::max()),
                          MakeUintegerAccessor(&RdmaHw::m_oooSendSkipTraceSrc),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("OooSendSkipTraceDst",
                          "Destination node ID for OOO-send skip tracing; UINT32_MAX traces every destination.",
                          UintegerValue(std::numeric_limits<uint32_t>::max()),
                          MakeUintegerAccessor(&RdmaHw::m_oooSendSkipTraceDst),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("MpPathRateTraceSrc",
                          "Source node ID for periodic multipath-rate tracing; "
                          "UINT32_MAX traces every source.",
                          UintegerValue(OOO_MOTIVATION_TRACE_SRC),
                          MakeUintegerAccessor(&RdmaHw::m_mpPathRateTraceSrc),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("MpPathRateTraceDst",
                          "Destination node ID for periodic multipath-rate tracing; "
                          "UINT32_MAX traces every destination.",
                          UintegerValue(OOO_MOTIVATION_TRACE_DST),
                          MakeUintegerAccessor(&RdmaHw::m_mpPathRateTraceDst),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("PrintTotalOooNumber",
                          "Enable periodic sampling of the summed OOO degree "
                          "across all rx QPs on this node.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_printTotalOoo),
                          MakeBooleanChecker())
            .AddAttribute("PrintTotalOooNumberIntervalUs",
                          "Sampling interval (us) for PrintTotalOooNumber.",
                          UintegerValue(10),
                          MakeUintegerAccessor(&RdmaHw::m_printTotalOooIntervalUs),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("PrintTotalOooThreshold",
                          "Only print total OOO degree strictly above this threshold; "
                          "zero prints every active receiver sample.",
                          UintegerValue(0),
                          MakeUintegerAccessor(&RdmaHw::m_printTotalOooThreshold),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("OooStatEnable",
                          "Accumulate NIC-level OOO degree / buffer occupancy "
                          "into histograms (avg/p99 emitted at sim end, no print).",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_oooStatEnable),
                          MakeBooleanChecker())
            .AddAttribute("OooStatIntervalUs",
                          "Sampling interval (us) for OOO/buffer stat accumulation.",
                          UintegerValue(10),
                          MakeUintegerAccessor(&RdmaHw::m_oooStatIntervalUs),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("OooStatStartNs",
                          "Optional start timestamp (ns) for OOO/buffer stat accumulation (0 = >2.0s default).",
                          UintegerValue(0),
                          MakeUintegerAccessor(&RdmaHw::m_oooStatStartNs),
                          MakeUintegerChecker<uint64_t>())
            .AddAttribute("NACK Generation Interval",
                          "The NACK Generation interval", DoubleValue(500.0),
                          MakeDoubleAccessor(&RdmaHw::m_nack_interval),
                          MakeDoubleChecker<double>())
            .AddAttribute(
                "L2ChunkSize",
                "Layer 2 chunk size. Disable chunk mode if equals to 0.",
                UintegerValue(0), MakeUintegerAccessor(&RdmaHw::m_chunk),
                MakeUintegerChecker<uint32_t>())
            .AddAttribute("L2AckInterval",
                          "Layer 2 Ack intervals. Disable ack if equals to 0.",
                          UintegerValue(0),
                          MakeUintegerAccessor(&RdmaHw::m_ack_interval),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute(
                "L2BackToZero", "Layer 2 go back to zero transmission.",
                BooleanValue(false), MakeBooleanAccessor(&RdmaHw::m_backto0),
                MakeBooleanChecker())
            .AddAttribute("EwmaGain",
                          "Control gain parameter which determines the level "
                          "of rate decrease",
                          DoubleValue(1.0 / 16),
                          MakeDoubleAccessor(&RdmaHw::m_g),
                          MakeDoubleChecker<double>())
            .AddAttribute("RateOnFirstCnp", "the fraction of rate on first CNP",
                          DoubleValue(1.0),
                          MakeDoubleAccessor(&RdmaHw::m_rateOnFirstCNP),
                          MakeDoubleChecker<double>())
            .AddAttribute("ClampTargetRate", "Clamp target rate.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_EcnClampTgtRate),
                          MakeBooleanChecker())
            .AddAttribute("RPTimer",
                          "The rate increase timer at RP in microseconds",
                          DoubleValue(1500.0),
                          MakeDoubleAccessor(&RdmaHw::m_rpgTimeReset),
                          MakeDoubleChecker<double>())
            .AddAttribute("RateDecreaseInterval",
                          "The interval of rate decrease check",
                          DoubleValue(4.0),
                          MakeDoubleAccessor(&RdmaHw::m_rateDecreaseInterval),
                          MakeDoubleChecker<double>())
            .AddAttribute("FastRecoveryTimes", "The rate increase timer at RP",
                          UintegerValue(5),
                          MakeUintegerAccessor(&RdmaHw::m_rpgThreshold),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("AlphaResumInterval",
                          "The interval of resuming alpha", DoubleValue(55.0),
                          MakeDoubleAccessor(&RdmaHw::m_alpha_resume_interval),
                          MakeDoubleChecker<double>())
            .AddAttribute("RateAI", "Rate increment unit in AI period",
                          DataRateValue(DataRate("5Mb/s")),
                          MakeDataRateAccessor(&RdmaHw::m_rai),
                          MakeDataRateChecker())
            .AddAttribute(
                "RateHAI", "Rate increment unit in hyperactive AI period",
                DataRateValue(DataRate("50Mb/s")),
                MakeDataRateAccessor(&RdmaHw::m_rhai), MakeDataRateChecker())
            .AddAttribute("VarWin", "Use variable window size or not",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_var_win),
                          MakeBooleanChecker())
            .AddAttribute("FastReact", "Fast React to congestion feedback",
                          BooleanValue(true),
                          MakeBooleanAccessor(&RdmaHw::m_fast_react),
                          MakeBooleanChecker())
            .AddAttribute(
                "MiThresh", "Threshold of number of consecutive AI before MI",
                UintegerValue(5), MakeUintegerAccessor(&RdmaHw::m_miThresh),
                MakeUintegerChecker<uint32_t>())
            .AddAttribute("TargetUtil",
                          "The Target Utilization of the bottleneck bandwidth, "
                          "by default 95%",
                          DoubleValue(0.95),
                          MakeDoubleAccessor(&RdmaHw::m_targetUtil),
                          MakeDoubleChecker<double>())
            .AddAttribute("UtilHigh",
                          "The upper bound of Target Utilization of the "
                          "bottleneck bandwidth, by default 98%",
                          DoubleValue(0.98),
                          MakeDoubleAccessor(&RdmaHw::m_utilHigh),
                          MakeDoubleChecker<double>())
            .AddAttribute(
                "RateBound", "Bound packet sending by rate, for test only",
                BooleanValue(true), MakeBooleanAccessor(&RdmaHw::m_rateBound),
                MakeBooleanChecker())
            .AddAttribute("MultiRate", "Maintain multiple rates in HPCC",
                          BooleanValue(true),
                          MakeBooleanAccessor(&RdmaHw::m_multipleRate),
                          MakeBooleanChecker())
            .AddAttribute("SampleFeedback", "Whether sample feedback or not",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_sampleFeedback),
                          MakeBooleanChecker())
            .AddAttribute("TimelyAlpha", "Alpha of TIMELY",
                          DoubleValue(0.875), // 0.875
                          MakeDoubleAccessor(&RdmaHw::m_tmly_alpha),
                          MakeDoubleChecker<double>())
            .AddAttribute("TimelyBeta", "Beta of TIMELY", DoubleValue(0.8),
                          MakeDoubleAccessor(&RdmaHw::m_tmly_beta),
                          MakeDoubleChecker<double>())
            .AddAttribute("TimelyTLow", "TLow of TIMELY (ns)",
                          UintegerValue(25000),
                          MakeUintegerAccessor(&RdmaHw::m_tmly_TLow),
                          MakeUintegerChecker<uint64_t>())
            .AddAttribute("TimelyTHigh", "THigh of TIMELY (ns)",
                          UintegerValue(500000),
                          MakeUintegerAccessor(&RdmaHw::m_tmly_THigh),
                          MakeUintegerChecker<uint64_t>())
            .AddAttribute("TimelyMinRtt", "MinRtt of TIMELY (ns)",
                          UintegerValue(8000), // 12000 for large-scale  8000
                                               // for micro 16000 for deadlock
                          MakeUintegerAccessor(&RdmaHw::m_tmly_minRtt),
                          MakeUintegerChecker<uint64_t>())
            .AddAttribute("DctcpRateAI",
                          "DCTCP's Rate increment unit in AI period",
                          DataRateValue(DataRate("1000Mb/s")),
                          MakeDataRateAccessor(&RdmaHw::m_dctcp_rai),
                          MakeDataRateChecker())
            .AddAttribute("PintSmplThresh",
                          "PINT's sampling threshold in rand()%65536",
                          UintegerValue(65536),
                          MakeUintegerAccessor(&RdmaHw::pint_smpl_thresh),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("PcnInterval", "Interval of generating CNP in PCN",
                          UintegerValue(50000),
                          MakeUintegerAccessor(&RdmaHw::m_pcn_interval),
                          MakeUintegerChecker<uint16_t>())
            .AddAttribute("Pcn_wmin", "w_min in PCN", DoubleValue(1.0 / 128),
                          MakeDoubleAccessor(&RdmaHw::m_pcn_wmin),
                          MakeDoubleChecker<double>())
            .AddAttribute("Pcn_wmax", "w_max in PCN", DoubleValue(1.0 / 2),
                          MakeDoubleAccessor(&RdmaHw::m_pcn_wmax),
                          MakeDoubleChecker<double>())
            .AddAttribute("FPCCSlowStart",
                          "Start FPCC paths with q0-sized per-path window and "
                          "matching per-path rate instead of line-rate startup.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_fpcc_slow_start),
                          MakeBooleanChecker())
            .AddAttribute("FPCCSSProbe",
                          "Start FPCC with q0 slow-start data plus low-priority "
                          "synthetic BW probes up to one BDP per path.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_fpcc_ssprobe),
                          MakeBooleanChecker())
            .AddAttribute("FPCCProbeRampup",
                          "Replace FPCC aggressive fast-increase with low-priority "
                          "synthetic BW probes.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_fpcc_probe_rampup),
                          MakeBooleanChecker())
            .AddAttribute("FPCCProbeAckRateSplit",
                          "Maintain separate data and BW-probe ACK-rate EWMAs; "
                          "probe ACKs are not mixed into the data ACK-rate.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_fpcc_probe_ack_rate_split),
                          MakeBooleanChecker())
            .AddAttribute("FPCCProbePersistent",
                          "During a PRU send phase, keep refilling BW-probe budget "
                          "up to one per-path BDP instead of using a single budget.",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_fpcc_probe_persistent),
                          MakeBooleanChecker())
            .AddAttribute("FPCCDisableClearAllPastLongTu",
                          "Force clear_all_past_pkt to false when the FPCC update "
                          "interval is at least 0.75 base RTT.",
                          BooleanValue(false),
                          MakeBooleanAccessor(
                              &RdmaHw::m_fpcc_disable_clear_all_past_long_tu),
                          MakeBooleanChecker())
            .AddAttribute(
                "Cal_Interval", "Interval of calculating ACK receiving rate",
                UintegerValue(
                    20400), // 12160 for incast topology  20400 for burst
                            // topology 12240 for fat-tree topology
                MakeUintegerAccessor(&RdmaHw::m_base_rtt),
                MakeUintegerChecker<uint16_t>())
            .AddAttribute("OWD_MIN", "Minimum of OWD", UintegerValue(6420),
                          MakeUintegerAccessor(&RdmaHw::m_owd_min),
                          MakeUintegerChecker<uint64_t>())
            .AddAttribute(
                "TcdEnabled", "Enable Ternary Congestion Notification",
                BooleanValue(false), MakeBooleanAccessor(&RdmaHw::m_tcdEnabled),
                MakeBooleanChecker())
            .AddAttribute(
                "FPCCQueueLengthOffset", "FPCC Queue Length Offset delta", DoubleValue(0.1),
                MakeDoubleAccessor(&RdmaHw::m_fpcc_queue_len_offset_ratio2BDP),
                MakeDoubleChecker<double>())
            .AddAttribute(
                "FPCCRatioQLen2Rate", "the ratio between queue length and rate in fpcc", UintegerValue(1),
                MakeDoubleAccessor(&RdmaHw::m_fpcc_ratio_qlen2rate),
                MakeDoubleChecker<double>())
            .AddAttribute(
                "FPCCRatioBasertt2UpdateInterval", "the ratio between basertt and update interval in fpcc", DoubleValue(0.2),
                MakeDoubleAccessor(&RdmaHw::m_fpcc_ratio_basertt2updateinterval),
                MakeDoubleChecker<double>())
            .AddAttribute(
                "FPCCBaseRTT", "the base RTT in fpcc", UintegerValue(20400), // 12160 for incast topology  20400 for burst topology  12240 for fat-tree topology
                MakeUintegerAccessor(&RdmaHw::m_fpcc_base_rtt),
                MakeUintegerChecker<uint64_t>())
            .AddAttribute(
                "FPCCMomentum", "the momentum in fpcc", DoubleValue(0.),
                MakeDoubleAccessor(&RdmaHw::m_fpcc_momentum),
                MakeDoubleChecker<double>())
            .AddAttribute(
                "FPCCNoutRingSize", "the size of nout ring in fpcc", UintegerValue(5),
                MakeUintegerAccessor(&RdmaHw::m_fpcc_nout_rq_size),
                MakeUintegerChecker<uint32_t>())
            .AddAttribute(
                "FPCCUseInjectionRate", "whether to use injection rate as the based rate of new rate calculation in fpcc", BooleanValue(false),
                MakeBooleanAccessor(&RdmaHw::m_fpcc_use_injection_rate),
                MakeBooleanChecker())
            .AddAttribute(
                "FPCCMode", "the mode of fpcc", UintegerValue(2),
                MakeUintegerAccessor(&RdmaHw::m_fpcc_mode),
                MakeUintegerChecker<uint32_t>())
            .AddAttribute(
                "FPCCUseFixedQueueLen", "whether to use fixed queue len in fpcc", BooleanValue(true),
                MakeBooleanAccessor(&RdmaHw::m_fpcc_use_fixed_queue_len),
                MakeBooleanChecker())
            .AddAttribute(
                "NeedEarlyStop", "whether to need early stop", BooleanValue(false),
                MakeBooleanAccessor(&RdmaHw::need_early_stop),
                MakeBooleanChecker())
            .AddAttribute(
                "PowerTCPEnabled", "whether to enable PowerTCP", BooleanValue(false),
                MakeBooleanAccessor(&RdmaHw::PowerTCPEnabled),
                MakeBooleanChecker())
            .AddAttribute("PoseidonParaM",
                    "Parameter M for Poseidon",
                    DoubleValue(0.25),
                    MakeDoubleAccessor(&RdmaHw::m_poseidon_para_m),
                    MakeDoubleChecker<double>())
            .AddAttribute("PoseidonMinRate",
                    "The min rate in bps for Poseidon",
                    DoubleValue(0.1 * 1000000000.0),
                    MakeDoubleAccessor(&RdmaHw::m_poseidon_min_rate),
                    MakeDoubleChecker<double>())
            .AddAttribute("PoseidonMaxRate",
                    "The max rate in bps for Poseidon",
                    DoubleValue(100.0 * 1000000000.0),
                    MakeDoubleAccessor(&RdmaHw::m_poseidon_max_rate),
                    MakeDoubleChecker<double>())
            .AddAttribute(
                "FPCCLFThreeMode", "whether to use three modes in fpcc", BooleanValue(true),
                MakeBooleanAccessor(&RdmaHw::m_fpcc_lf_three_mode),
                MakeBooleanChecker())
            .AddAttribute(
                "FPCCFastIncrease",
                "Enable FPCC aggressive fast-increase phase after consecutive clear RTTs",
                BooleanValue(true),
                MakeBooleanAccessor(&RdmaHw::m_fpcc_fast_increase),
                MakeBooleanChecker())
            .AddAttribute("SwiftAI", "the alpha increase in swift", DoubleValue(1000),
                          MakeDoubleAccessor(&RdmaHw::m_swift_alpha),
                          MakeDoubleChecker<double>())
            .AddAttribute("SwiftBeta", "the beta in swift", DoubleValue(1),
                          MakeDoubleAccessor(&RdmaHw::m_swift_beta),
                          MakeDoubleChecker<double>())
            .AddAttribute("SwiftMaxMdf", "the max multiplicative decrease factor in swift", DoubleValue(0.5),
                          MakeDoubleAccessor(&RdmaHw::m_swift_max_mdf),
                          MakeDoubleChecker<double>())
            .AddAttribute("FalconPlbTargetDelayFactor",
                          "Falcon PLB treats an ACK as congested when RTT exceeds this multiple of the Swift target delay",
                          DoubleValue(1.0),
                          MakeDoubleAccessor(&RdmaHw::m_falcon_plb_target_delay_factor),
                          MakeDoubleChecker<double>(0.0))
            .AddAttribute("FalconOooSendEnabled",
                          "Enable Falcon delay-based out-of-order sending with OOOSendMode=1",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_falcon_ooo_send_enabled),
                          MakeBooleanChecker())
            .AddAttribute("OOORecvWin",
                          "Out-of-order receive window in packets (0 or 1 = disabled)",
                          UintegerValue(0),
                          MakeUintegerAccessor(&RdmaHw::m_ooo_recv_win),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("OOORetxMode",
                          "Retransmission mode: 0=GBN, 1=SR, 2=ER, 3=flow RACK-TLP, 4=path RACK-TLP, 5=RTO, 6=ECMP SR, 7=MP-RDMA recovery, 8=UET OOO",
                          UintegerValue(0),
                          MakeUintegerAccessor(&RdmaHw::m_ooo_retx_mode),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("RxReliabilityMode",
                          "Receiver reliability: 0=legacy receive window, 1=NIC-shared finite reorder buffer",
                          UintegerValue(0),
                          MakeUintegerAccessor(&RdmaHw::m_rx_reliability_mode),
                          MakeUintegerChecker<uint32_t>(0, 1))
            .AddAttribute("ReorderBufferSizeBytes",
                          "Per-NIC reorder-buffer capacity in RDMA payload bytes",
                          UintegerValue(1200000),
                          MakeUintegerAccessor(&RdmaHw::m_reorder_buffer_size_bytes),
                          MakeUintegerChecker<uint64_t>())
            .AddAttribute("EarlyRetxThresholdPkts",
                          "ACK(j) marks unacknowledged i lost when (j-i)/MTU is greater than this threshold",
                          UintegerValue(32),
                          MakeUintegerAccessor(&RdmaHw::m_early_retx_threshold_pkts),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("EarlyRetxRecencyRttFactor",
                          "Minimum time since the last retransmission before repeat early retransmission, in base RTTs; first retransmission is exempt",
                          DoubleValue(3.0),
                          MakeDoubleAccessor(&RdmaHw::m_early_retx_recency_rtt_factor),
                          MakeDoubleChecker<double>(0.0))
            .AddAttribute("RackReoWndRttFactor", "RACK reordering allowance as a fraction of minimum RTT",
                          DoubleValue(0.25), MakeDoubleAccessor(&RdmaHw::m_rack_reo_wnd_rtt_factor),
                          MakeDoubleChecker<double>(0.0))
            .AddAttribute("RackIgnoreRetxAckSamples", "Exclude ACKs of retransmitted packets from RACK timing and delivery evidence; still acknowledge normally",
                          BooleanValue(false), MakeBooleanAccessor(&RdmaHw::m_rack_ignore_retx_ack_samples),
                          MakeBooleanChecker())
            .AddAttribute("TlpPtoRttFactor", "TLP inactivity interval in smoothed RTTs",
                          DoubleValue(2.0), MakeDoubleAccessor(&RdmaHw::m_tlp_pto_rtt_factor),
                          MakeDoubleChecker<double>(1.0))
            .AddAttribute("RecoveryStats", "Emit first-retransmission timing for truly lost originals",
                          BooleanValue(false), MakeBooleanAccessor(&RdmaHw::m_recovery_stats),
                          MakeBooleanChecker())
            .AddAttribute("RecoveryNackEnabled", "Allow NACK recovery in packet timer reliability modes",
                          BooleanValue(true), MakeBooleanAccessor(&RdmaHw::m_recovery_nack_enabled),
                          MakeBooleanChecker())
            .AddAttribute("RetxRtoRttFactor",
                          "Per-packet retransmission timeout in base RTTs",
                          DoubleValue(100.0),
                          MakeDoubleAccessor(&RdmaHw::m_retx_rto_rtt_factor),
                          MakeDoubleChecker<double>(0.0))
            .AddAttribute("OOOSendMode",
                          "Out-of-order send function: 0=snd_nxt, 1=FPCC queue-delay based",
                          UintegerValue(0),
                          MakeUintegerAccessor(&RdmaHw::m_ooo_send_mode),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("UetLossRetxFactor", "OOO loss threshold in current congestion windows",
                          DoubleValue(1.5), MakeDoubleAccessor(&RdmaHw::m_uet_loss_retx_factor),
                          MakeDoubleChecker<double>(0.001))
            .AddAttribute("UetMinRetxPkts", "Minimum UET OOO loss threshold in packets",
                          UintegerValue(5), MakeUintegerAccessor(&RdmaHw::m_uet_min_retx_pkts),
                          MakeUintegerChecker<uint32_t>(1))
            .AddAttribute("MprdmaPaperScheduler", "MprdmaPaperScheduler (optional lossy transport adaptation)", BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_mprdma_paper_scheduler), MakeBooleanChecker())
            .AddAttribute("FalconNicCc", "FalconNicCc (optional lossy transport adaptation)", BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_falcon_nic_cc), MakeBooleanChecker())
            .AddAttribute("FalconPlbRepath", "FalconPlbRepath (optional lossy transport adaptation)", BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_falcon_plb_repath), MakeBooleanChecker())
            .AddAttribute("NsccInferredLoss", "NsccInferredLoss (optional lossy transport adaptation)", BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_nscc_inferred_loss), MakeBooleanChecker())
            .AddAttribute("FalconNicTargetBytes", "FalconNicTargetBytes", UintegerValue(600000),
                          MakeUintegerAccessor(&RdmaHw::m_falcon_nic_target_bytes), MakeUintegerChecker<uint32_t>(1))
            .AddAttribute("FalconNicMaxPackets", "FalconNicMaxPackets", UintegerValue(256),
                          MakeUintegerAccessor(&RdmaHw::m_falcon_nic_max_packets), MakeUintegerChecker<uint32_t>(1))
            .AddAttribute("FalconNicAiPackets", "FalconNicAiPackets", DoubleValue(1.0),
                          MakeDoubleAccessor(&RdmaHw::m_falcon_nic_ai_packets), MakeDoubleChecker<double>(0.0))
            .AddAttribute("FalconNicMd", "FalconNicMd", DoubleValue(0.8),
                          MakeDoubleAccessor(&RdmaHw::m_falcon_nic_md), MakeDoubleChecker<double>(0.0))
            .AddAttribute("FalconNicMaxMd", "FalconNicMaxMd", DoubleValue(0.5),
                          MakeDoubleAccessor(&RdmaHw::m_falcon_nic_max_md), MakeDoubleChecker<double>(0.0))
            .AddAttribute("ArResourceNackEnabled", "Recover AR receiver-buffer drops via attempt-qualified NACK",
                          BooleanValue(false), MakeBooleanAccessor(&RdmaHw::m_ar_resource_nack_enabled),
                          MakeBooleanChecker())
            .AddAttribute("UetResourceNackEnabled", "Recover UET receiver-buffer drops via resource NACK",
                          BooleanValue(true), MakeBooleanAccessor(&RdmaHw::m_uet_resource_nack_enabled),
                          MakeBooleanChecker())
            .AddAttribute("ArRetxCwndCheck", "Require inflight below cwnd for RTO-only retransmission",
                          BooleanValue(false), MakeBooleanAccessor(&RdmaHw::m_ar_retx_cwnd_check),
                          MakeBooleanChecker())
            .AddAttribute("UetRetxCwndCheck", "Require inflight below cwnd before UET retransmission",
                          BooleanValue(false), MakeBooleanAccessor(&RdmaHw::m_uet_retx_cwnd_check),
                          MakeBooleanChecker())
            .AddAttribute("UetRtoBackoff", "Double per-packet timeout after retransmission, capped at 8 seconds",
                          BooleanValue(true), MakeBooleanAccessor(&RdmaHw::m_uet_rto_backoff),
                          MakeBooleanChecker())
            .AddAttribute("MprdmaRecoveryThresholdPkts", "ACK PSN gap strictly above this starts recovery",
                          UintegerValue(64), MakeUintegerAccessor(&RdmaHw::m_mprdma_recovery_threshold_pkts),
                          MakeUintegerChecker<uint32_t>(1))
            .AddAttribute("OOOSendThreshold",
                          "FPCC OOO send threshold on queueing-delay gap in seconds",
                          DoubleValue(0.000001),
                          MakeDoubleAccessor(&RdmaHw::m_ooo_send_threshold),
                          MakeDoubleChecker<double>(0.0))
            .AddAttribute("OOOSendStableRttCount",
                          "Number of stable OOO-delay samples required before OOO send can skip.",
                          UintegerValue(4),
                          MakeUintegerAccessor(&RdmaHw::m_ooo_send_stable_rtt_count),
                          MakeUintegerChecker<uint32_t>())
            .AddAttribute("OOOSendMaxSkipPkts",
                          "Maximum number of packets that OOO send may skip.",
                          UintegerValue(100),
                          MakeUintegerAccessor(&RdmaHw::m_ooo_send_max_skip_pkts),
                          MakeUintegerChecker<uint32_t>(1))
            .AddAttribute("OOOSendDqStableAbsTol",
                          "Absolute queueing-delay tolerance for OOO-send stable samples, in seconds.",
                          DoubleValue(0.000001),
                          MakeDoubleAccessor(&RdmaHw::m_ooo_send_dq_stable_abs_tol),
                          MakeDoubleChecker<double>(0.0))
            .AddAttribute("PathProbeBasedOooSend",
                          "Use sparse timestamp probes to measure FPCC path delay for OOO send",
                          BooleanValue(false),
                          MakeBooleanAccessor(&RdmaHw::m_path_probe_based_ooo_send),
                          MakeBooleanChecker())
            .AddAttribute("PathProbeUseForwardOwd",
                          "Use synchronized-clock forward one-way delay instead of RTT in path-probe OOO-send feedback",
                          BooleanValue(true),
                          MakeBooleanAccessor(&RdmaHw::m_path_probe_use_forward_owd),
                          MakeBooleanChecker())
            .AddAttribute("OOOSendCandidateBackfill",
                          "Search backward below an occupied OOO-send skip target before falling back to the base sequence",
                          BooleanValue(true),
                          MakeBooleanAccessor(&RdmaHw::m_ooo_send_candidate_backfill),
                          MakeBooleanChecker())
            .AddAttribute("IdealControllerWindowFile",
                          "Readable table for ideal-controller per-flow per-path windows",
                          StringValue(""),
                          MakeStringAccessor(&RdmaHw::m_idealControllerWindowFile),
                          MakeStringChecker())
            .AddAttribute(
                "MultipathEnabled", "Enable multipath transport", BooleanValue(false),
                MakeBooleanAccessor(&RdmaHw::m_multipath_enabled),
                MakeBooleanChecker())
            .AddAttribute(
                "MultipathNumPaths", "Number of paths per flow (0 = auto-detect from routing table)", UintegerValue(0),
                MakeUintegerAccessor(&RdmaHw::m_multipath_num_paths),
                MakeUintegerChecker<uint32_t>())
            .AddAttribute(
                "MultipathPathSelection", "Path selection algorithm (0 = random, 1 = round-robin, 51 = mprdma, 52 = reps, 61 = falcon)", UintegerValue(0),
                MakeUintegerAccessor(&RdmaHw::m_multipath_path_selection),
                MakeUintegerChecker<uint32_t>())
            .AddAttribute(
                "MprdmaSharedWindow", "Multipath window mode (0 = per-path, 1 = shared, 2 = both)",
                UintegerValue(MP_WINDOW_MODE_PER_PATH),
                MakeUintegerAccessor(&RdmaHw::m_mp_window_mode),
                MakeUintegerChecker<uint32_t>())
            .AddAttribute(
                "MprdmaLateAckDeltaPkts", "Late ACK threshold delta for MP-RDMA in packets",
                UintegerValue(4),
                MakeUintegerAccessor(&RdmaHw::m_mprdma_late_ack_delta_pkts),
                MakeUintegerChecker<uint32_t>())
            .AddAttribute("MaxDelayDiff",
                          "DelayPS maximum allowed queueing delay increase over the previous packet path, in seconds",
                          DoubleValue(std::numeric_limits<double>::max()),
                          MakeDoubleAccessor(&RdmaHw::m_delayps_max_delay_diff),
                          MakeDoubleChecker<double>(0.0))
            ;
    return tid;
}

RdmaHw::RdmaHw()
    : m_printFpcc(false),
      m_printRate(false),
      m_printTput(false),
      m_printOoo(false),
      m_printOooArrival(false),
      m_printRetx(false),
      m_printOooSendSkip(false),
      m_oooSendSkipTraceSrc(std::numeric_limits<uint32_t>::max()),
      m_oooSendSkipTraceDst(std::numeric_limits<uint32_t>::max()),
      m_mpPathRateTraceSrc(OOO_MOTIVATION_TRACE_SRC),
      m_mpPathRateTraceDst(OOO_MOTIVATION_TRACE_DST),
      m_falcon_ooo_send_enabled(false),
      m_rx_reliability_mode(0),
      m_reorder_buffer_size_bytes(1200000),
      m_early_retx_threshold_pkts(32),
      m_early_retx_recency_rtt_factor(3.0),
      m_retx_rto_rtt_factor(100.0),
      m_ooo_send_stable_rtt_count(4),
      m_ooo_send_max_skip_pkts(100),
      m_ooo_send_dq_stable_abs_tol(0.000001),
      m_fpcc_fast_increase(true),
      m_fpcc_slow_start(false),
      m_fpcc_ssprobe(false),
      m_fpcc_probe_rampup(false),
      m_fpcc_probe_ack_rate_split(false),
      m_fpcc_probe_persistent(false),
      m_fpcc_disable_clear_all_past_long_tu(false),
      m_path_probe_based_ooo_send(false),
      m_path_probe_use_forward_owd(true),
      m_ooo_send_candidate_backfill(true) {}

void RdmaHw::SetNode(Ptr<Node> node) { m_node = node; }
void RdmaHw::Setup(QpCompleteCallback cb) {
    NS_ABORT_MSG_IF(m_rx_reliability_mode == 1 && m_ooo_recv_win <= 1,
                    "RxReliabilityMode=1 requires OOORecvWin > 1");
    NS_ABORT_MSG_IF(IsPacketTimerReliability(m_ooo_retx_mode) &&
                        m_ooo_recv_win <= 1,
                    "Timer reliability requires OOORecvWin > 1 for per-packet ACKs");
    for (uint32_t i = 0; i < m_nic.size(); i++) {
        Ptr<QbbNetDevice> dev = m_nic[i].dev;
        if (dev == NULL)
            continue;
        if (m_rx_reliability_mode == 1) {
            m_nic[i].rxReliability =
                CreateObject<RdmaRxReliabilitySharedBuffer>();
            m_nic[i].rxReliability->SetCapacityBytes(
                m_reorder_buffer_size_bytes);
        }
        // share data with NIC
        dev->m_rdmaEQ->m_qpGrp = m_nic[i].qpGrp;
        // setup callback
        dev->m_rdmaReceiveCb = MakeCallback(&RdmaHw::Receive, this);
        dev->m_rdmaLinkDownCb = MakeCallback(&RdmaHw::SetLinkDown, this);
        dev->m_rdmaPktSent = MakeCallback(&RdmaHw::PktSent, this);
        // config NIC
        dev->m_rdmaEQ->m_rdmaGetNxtPkt =
            MakeCallback(&RdmaHw::GetNxtPacket, this);
    }
    // setup qp complete callback
    m_qpCompleteCallback = cb;

    // for random offset
    offset = CreateObject<NormalRandomVariable>();
    offset->SetAttribute("Mean", DoubleValue(200));
    // offset->SetAttribute ("Variance", DoubleValue (100));
    once = false;
    m_fpcc_least_rate = FPCC_MIN_RATE;
    PowerTCPdelay = false;

    // start periodic total-OOO sampling on this node (as receiver) if enabled
    if (m_printTotalOoo) {
        Simulator::Schedule(MicroSeconds(m_printTotalOooIntervalUs),
                            &RdmaHw::PrintTotalOooNumber, this);
    }
    // start NIC-level OOO/buffer aggregate-stat sampling if enabled
    if (m_oooStatEnable) {
        Simulator::Schedule(MicroSeconds(m_oooStatIntervalUs),
                            &RdmaHw::SampleOooStat, this);
    }
}

uint32_t RdmaHw::GetNicIdxOfQp(Ptr<RdmaQueuePair> qp) {
    auto& v = m_rtTable[qp->dip.Get()];
    if (v.size() > 0) {
        return v[qp->GetHash() % v.size()];
    } else {
        NS_ASSERT_MSG(false, "We assume at least one NIC is alive");
    }
}
uint64_t RdmaHw::GetQpKey(uint32_t dip, uint16_t sport, uint16_t pg) {
    return ((uint64_t)dip << 32) | ((uint64_t)sport << 16) | (uint64_t)pg;
}
Ptr<RdmaQueuePair> RdmaHw::GetQp(uint32_t dip, uint16_t sport, uint16_t pg) {
    uint64_t key = GetQpKey(dip, sport, pg);
    auto it = m_qpMap.find(key);
    if (it != m_qpMap.end())
        return it->second;
    return NULL;
}
void RdmaHw::AddQueuePair(uint64_t size, uint16_t pg, Ipv4Address sip,
                          Ipv4Address dip, uint16_t sport, uint16_t dport,
                          uint32_t win, uint64_t baseRtt,
                          bool singlePathOnly, uint64_t fixedRateBps,
                          uint64_t initialAllowedBytes,
                          Callback<void> notifyAppFinish) {
    // create qp
    Ptr<RdmaQueuePair> qp =
        CreateObject<RdmaQueuePair>(pg, sip, dip, sport, dport);
    qp->SetSize(size);
    qp->SetWin(win);
    qp->SetBaseRtt(baseRtt);
    qp->SetJobAllowedBytes(initialAllowedBytes);
    qp->SetVarWin(m_var_win);
    qp->SetAppNotifyCallback(notifyAppFinish);
    qp->SetEarlyStop(false);
    qp->m_fixed_rate_enabled = fixedRateBps > 0;

    // add qp
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    m_nic[nic_idx].qpGrp->AddQp(qp);
    uint64_t key = GetQpKey(dip.Get(), sport, pg);
    m_qpMap[key] = qp;

	qp->powerEnabled = PowerTCPEnabled;
    qp->m_cc_mode = m_cc_mode;

    // Multipath support initialization
    qp->m_multipath_enabled = m_multipath_enabled && !singlePathOnly;

    // OOO sender support
    qp->m_ooo_enabled = (m_ooo_recv_win > 1);
    qp->m_ooo_retx_mode = m_ooo_retx_mode;
    qp->m_ooo_send_mode = m_ooo_send_mode;
    if (qp->m_ooo_enabled) {
        qp->m_sndBitmap.Init(0, m_ooo_recv_win);
    }

    // Determine number of paths
    if (!qp->m_multipath_enabled) {
        qp->m_num_paths = 1;
    } else if (m_multipath_num_paths > 0) {
        // Use configured value
        qp->m_num_paths = std::min((uint32_t)16, m_multipath_num_paths);
    } else {
        // Auto-detect from routing table
        // auto rtEntry = m_rtTable.find(dip.Get());
        // if (rtEntry != m_rtTable.end() && rtEntry->second.size() > 1) {
        //     qp->m_num_paths = std::min((size_t)16, rtEntry->second.size());
        // } else {
        //     qp->m_num_paths = 1;  // Single path
        // }
        qp->m_num_paths = 1;
    }

    // Initialize per-path ipid counters and round-robin
    qp->m_rr_counter = 0;
    for (uint8_t i = 0; i < 16; i++) {
        qp->m_ipid_per_path[i] = 0;
        qp->m_win_per_path[i] = 0;  // Will be set by CC init
    }
    qp->m_mp_window_mode = static_cast<uint8_t>(
        std::min<uint32_t>(m_mp_window_mode, MP_WINDOW_MODE_BOTH));
    if (m_cc_mode == CC_MODE_MPRDMA ||
        m_multipath_path_selection == LB_MODE_MPRDMA) {
        qp->Mprdma().m_late_ack_delta_pkts = m_mprdma_late_ack_delta_pkts;
        qp->Mprdma().m_last_acked_pathid = 0;
        qp->Mprdma().m_last_late_pathid = 0;
        qp->Mprdma().m_snd_ooh = 0;
        qp->Mprdma().m_has_ack_clock = false;
        qp->Mprdma().m_last_ack_was_late = false;
        qp->Mprdma().m_bootstrap_path = 0;
    }

    // set init variables
    DataRate m_bps = m_nic[nic_idx].dev->GetDataRate();
    qp->m_rate = m_bps;
    qp->m_max_rate = m_bps;
    if (m_cc_mode == CC_MODE_DCQCN) {
        qp->Mlx().m_first_ack = false;
        qp->m_win = 1.05 * m_bps.GetBitRate() * qp->m_baseRtt  * 1e-9 / 8;
#ifdef PRINT_DCQCN_CNP
        qp->Mlx().m_temp_recv_ack = 0;
        qp->Mlx().m_temp_recv_cnp = 0;
        qp->Mlx().m_total_recv_ack = 0;
#endif
        // Initialize per-path DCQCN state
        for (uint8_t i = 0; i < qp->m_num_paths; i++) {
            qp->Mlx().m_targetRate[i] = m_bps;
            qp->Mlx().m_alpha[i] = 1.0;
            qp->Mlx().m_first_cnp[i] = true;
            qp->Mlx().m_alpha_cnp_arrived[i] = false;
            qp->Mlx().m_decrease_cnp_arrived[i] = false;
            qp->Mlx().m_rpTimeStage[i] = 0;
            // Timers will be scheduled on first CNP
        }
    } else if (m_cc_mode == 3) {
        // Legacy global state
        if (m_multipleRate) {
            for (uint32_t i = 0; i < IntHeader::maxHop; i++)
                qp->Hp().hopState[i].Rc = m_bps;
        }
        // Initialize per-path HPCC state
        for (uint8_t i = 0; i < qp->m_num_paths; i++) {
            qp->Hp().m_curRate[i] = m_bps;
            qp->Hp().m_lastUpdateSeq[i] = 0;
            qp->Hp().m_incStage[i] = 0;
            qp->Hp().m_lastGap[i] = 0;
            // Initialize per-hop state for this path
            for (uint32_t j = 0; j < IntHeader::maxHop; j++) {
                qp->Hp().hop[i][j] = IntHop();
                qp->Hp().keep[i][j] = 0;
            }
        }
    } else if (m_cc_mode == 7) {
        qp->Tmly().m_curRate = m_bps;
        qp->Tmly().last_print_rtt_time = 0;
    } else if (m_cc_mode == 10) {
        qp->HpccPint().m_curRate = m_bps;
    } else if (m_cc_mode == 15) {
        // qp->Mcc().m_curRate = m_bps;
        qp->Mcc().m_prevRate = m_bps;
    } else if (m_cc_mode == CC_MODE_FILLPIPE){
        // Legacy global state
        qp->m_rate = m_bps;
        // qp->Fpcc().inject_rate_2_period_ago[0] = m_bps.GetBitRate();
        // qp->Fpcc().inject_rate_2_period_ago[1] = m_bps.GetBitRate();
        // qp->Fpcc().inflight_data_2_period_ago[0] = 0;
        // qp->Fpcc().inflight_data_2_period_ago[1] = 0;
        // qp->Fpcc().inflight_data_2_period_ago[2] = 0;

        uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        qp->m_win = 1.05 * m_bps.GetBitRate() * qp->m_baseRtt  * 1e-9 / 8;
        double fpcc_init_win_per_path = qp->m_win / qp->m_num_paths;
        DataRate fpcc_init_rate_per_path = m_bps / qp->m_num_paths;
        bool fpcc_start_with_q0 = m_fpcc_slow_start || m_fpcc_ssprobe;
        if (fpcc_start_with_q0) {
            // FIXED_QUEUE_LEN is a bit-count queue target used by FPCC. Convert
            // it to the same payload-byte window unit used by m_win_per_path,
            // and set the initial per-path rate so this window drains in one
            // base RTT. Timer-driven FPCC updates are unchanged after the first
            // ACK/RTT.
            fpcc_init_win_per_path = std::max(1.0, (double)FIXED_QUEUE_LEN / 8.0 / 1.048);
            double rtt_s = std::max(1.0, (double)qp->m_baseRtt) * 1e-9;
            uint64_t slow_rate_bps =
                std::max<uint64_t>(1, (uint64_t)((double)FIXED_QUEUE_LEN / rtt_s));
            fpcc_init_rate_per_path = DataRate(slow_rate_bps);
            qp->m_win = (uint32_t)(fpcc_init_win_per_path * qp->m_num_paths);
            qp->m_rate = DataRate(slow_rate_bps * qp->m_num_paths);
        }
        // Initialize per-path FPCC state
        for (uint8_t i = 0; i < qp->m_num_paths; i++) {
            qp->Fpcc().m_targetRate[i] = fpcc_init_rate_per_path;
            qp->Fpcc().first_ack_arrived[i] = false;
            qp->Fpcc().m_eject_rate[i] = 0;
            qp->Fpcc().m_eject_rate_slow[i] = 0;
            qp->Fpcc().m_probe_eject_rate[i] = 0;
            qp->Fpcc().m_probe_eject_rate_initialized[i] = false;
            qp->Fpcc().m_current_queue_offset[i] =
                fpcc_start_with_q0 ? FIXED_QUEUE_LEN : 0;
            qp->Fpcc().m_inc_stage[i] = 0;
            qp->Fpcc().w_inc_rate[i] = (double)1 / 128;
            qp->Fpcc().m_unused_cwnd[i] = 0;
            qp->Fpcc().m_total_sent[i] = 0;
            qp->Fpcc().m_total_acked[i] = 0;
            qp->Fpcc().m_total_acked_pre[i] = 0;
            qp->Fpcc().first_acked_ts[i] = 0;
            qp->Fpcc().last_acked_ts[i] = 0;
            qp->Fpcc().m_path_probe_pending[i] = true;
            qp->Fpcc().m_probe_delay_ewma[i] = 0.0;
            qp->Fpcc().m_probe_delay_trace[i] = 0.0;
            qp->Fpcc().m_probe_delay_sampled[i] = false;
            qp->Fpcc().m_pru_probe_active[i] = false;
            qp->Fpcc().m_pru_probe_start_ts[i] = 0;
            qp->Fpcc().m_pru_probe_send_end_ts[i] = 0;
            qp->Fpcc().m_pru_probe_end_ts[i] = 0;
            qp->Fpcc().m_bw_probe_episode_type[i] = FPCC_BW_PROBE_NONE;
            qp->Fpcc().nout_rq[i].SetMaxSize(m_fpcc_nout_rq_size);
            qp->Fpcc().snd_nxt_rq[i].SetMaxSize(2);
            qp->m_win_per_path[i] = (uint32_t)fpcc_init_win_per_path;
        }

        if (m_fpcc_ssprobe) {
            qp->m_bw_probe_enabled = true;
            qp->m_bw_probe_start_ts = qp->startTime.GetTimeStep();
            uint64_t ssprobe_base_rtt = std::max<uint64_t>(1, qp->m_baseRtt);
            uint64_t update_interval_ns = std::max<uint64_t>(
                1, (uint64_t)std::floor(m_fpcc_ratio_basertt2updateinterval *
                                         (double)ssprobe_base_rtt));
            uint64_t ssprobe_send_end_ts =
                qp->m_bw_probe_start_ts + 3 * update_interval_ns;
            uint64_t ssprobe_episode_end_ts =
                qp->m_bw_probe_start_ts + 6 * update_interval_ns;
            qp->m_bw_probe_end_ts = ssprobe_send_end_ts;
            double per_path_bdp_bits =
                (double)m_bps.GetBitRate() / std::max<uint8_t>(1, qp->m_num_paths) *
                ssprobe_base_rtt * 1e-9;
            double pkt_bits = std::max<uint32_t>(1, m_mtu) * 8.0 * 1.048;
            for (uint8_t i = 0; i < qp->m_num_paths && i < 16; i++) {
                double real_inflight_bits =
                    (double)qp->m_win_per_path[i] * 8.0 * 1.048;
                double probe_budget_bits =
                    std::max(0.0, per_path_bdp_bits - real_inflight_bits);
                uint32_t probe_pkts =
                    (uint32_t)std::ceil(probe_budget_bits / pkt_bits);
                qp->m_bw_probe_budget_pkts[i] = probe_pkts;
                qp->m_bw_probe_sent_pkts[i] = 0;
                qp->m_bw_probe_acked_pkts[i] = 0;
                qp->m_bw_probe_acked_pre_pkts[i] = 0;
                qp->m_bw_probe_path_end_ts[i] = ssprobe_send_end_ts;
                qp->m_bw_probe_data_credit_pkts[i] = 0;
                qp->m_fpcc_rate_control_started[i] = false;
                qp->Fpcc().m_pru_probe_active[i] = true;
                qp->Fpcc().m_pru_probe_start_ts[i] = qp->m_bw_probe_start_ts;
                qp->Fpcc().m_pru_probe_send_end_ts[i] = ssprobe_send_end_ts;
                qp->Fpcc().m_pru_probe_end_ts[i] = ssprobe_episode_end_ts;
                qp->Fpcc().m_bw_probe_episode_type[i] = FPCC_BW_PROBE_SSPROBE;
                qp->Fpcc().m_probe_eject_rate[i] = 0.0;
                qp->Fpcc().m_probe_eject_rate_initialized[i] = false;
            }
            if (m_printFpcc) {
                std::cout << "[SSPROBE_TRIGGER] " << Simulator::Now().GetTimeStep()
                          << " Node" << m_node->GetId()
                          << " flow=" << Ipv4Address(qp->sip) << "->"
                          << Ipv4Address(qp->dip)
                          << " start=" << qp->m_bw_probe_start_ts
                          << " sendEnd=" << ssprobe_send_end_ts
                          << " episodeEnd=" << ssprobe_episode_end_ts
                          << " baseRttNs=" << ssprobe_base_rtt
                          << " updateIntervalNs=" << update_interval_ns
                          << " numPaths=" << (int)qp->m_num_paths
                          << " probeBudgetPktsPerPath="
                          << (qp->m_num_paths > 0 ? qp->m_bw_probe_budget_pkts[0] : 0)
                          << " reason=startup_ssprobe"
                          << std::endl;
            }
        }

//         double srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
//         double dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
//         qp->m_win = 1.05 * m_bps.GetBitRate() * m_pairRtt[srcid][dstid] * 1e-9 / 8;
        if (m_printFpcc) {
            std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
            << " Add FPCC QP for " << *qp << std::endl;
        }
    } else if (m_cc_mode == CC_MODE_MPRDMA) {
        qp->m_rate = m_bps;
        double init_cwnd_pkts = std::max(
            1.0,
            m_bps.GetBitRate() * qp->m_baseRtt * 1e-9 / 8.0 / 1000.0);
        qp->Mprdma().m_cwnd = init_cwnd_pkts;
        qp->m_win = std::max(1u, static_cast<uint32_t>(init_cwnd_pkts * 1000.0));
        if (qp->m_mp_window_mode != MP_WINDOW_MODE_SHARED) {
            NS_ABORT_MSG("Isolated window not supported for MP-RDMA");
        }
    } else if (m_cc_mode == CC_MODE_POSEIDON) {
		qp->Poseidon().m_curRate= m_bps / 100.0;
    } else if (m_cc_mode == CC_MODE_SWIFT) {
        qp->m_rate = m_bps;
        qp->m_max_rate = m_bps;
        uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        qp->m_win = 1.05 * m_bps.GetBitRate() * qp->m_baseRtt  * 1e-9 / 8;
        qp->Swift().m_cwnd = qp->m_win;
        qp->Swift().m_prev_cwnd = qp->m_win;
        qp->Swift().m_lastDecreaseSeq = 0;
        qp->Swift().m_lastDecreaseTime = 0;
        qp->Swift().m_target_delay = m_base_rtt;

        uint64_t base_target = 1000 * 8.0 / qp->m_max_rate.GetBitRate() * 1e9 * 2 + 2 * 2000;
        qp->Swift().m_fs_range = 5.0 * base_target;
        double fs_max_cwnd = qp->m_max_rate.GetBitRate() * qp->m_baseRtt  * 1e-9 / 8.0;
        qp->Swift().m_scale_alpha = qp->Swift().m_fs_range / (1/sqrt(SWIFT_MIN_CWND) - 1/sqrt(fs_max_cwnd));
        qp->Swift().m_scale_beta = - qp->Swift().m_scale_alpha / sqrt(fs_max_cwnd);
    } else if (m_cc_mode == CC_MODE_FALCON) {
        qp->m_rate = m_bps;
        qp->m_max_rate = m_bps;
    }

    // Create and initialize modular components (Phase 2)
    // These return nullptr until concrete implementations are registered (Phase 3)
    qp->m_ccAlgorithm = CreateCCAlgorithm(m_cc_mode);
    if (qp->m_ccAlgorithm) {
        qp->m_ccAlgorithm->Initialize(qp, Ptr<RdmaHw>(this));
    }
    if (qp->m_fixed_rate_enabled) {
        DataRate fixedRate(fixedRateBps);
        qp->m_rate = fixedRate;
        qp->m_max_rate = fixedRate;
        qp->m_win = 0;
        for (uint8_t i = 0; i < qp->m_num_paths; i++) {
            qp->m_win_per_path[i] = 0;
            qp->Fpcc().m_targetRate[i] = fixedRate / qp->m_num_paths;
        }
    }
    qp->m_multipath_path_selection = m_multipath_path_selection;
    qp->m_loadBalancer = CreateLoadBalancer(m_multipath_path_selection);
    if (qp->m_loadBalancer) {
        qp->m_loadBalancer->Initialize(qp, Ptr<RdmaHw>(this));
    }
    qp->m_reliability = CreateReliability(m_ooo_retx_mode);
    if (qp->m_reliability) {
        qp->m_reliability->Initialize(qp, Ptr<RdmaHw>(this));
    }

    // Notify Nic
    m_nic[nic_idx].dev->NewQp(qp);

#ifdef SLOW_START_TEST
    qp->m_rate = m_bps * 0.1;
    qp->Mlx().m_targetRate[0] = m_bps * 0.1;
    // qp->m_max_rate = m_bps * 0.5;
#endif

    // rate limiting
    if (m_node->GetId() == 10 || m_node->GetId() == 11 ||
        m_node->GetId() == 20) {
        // qp->m_rate = m_bps * 0.5;
        // qp->m_max_rate = m_bps * 0.5;
        if (m_node->GetId() == 11 ||
            m_node->GetId() == 30 /* || m_node->GetId() == 20*/) {
            // Simulator::Schedule(Seconds(0.005022),&RdmaHw::UpdateRateArtificial,this,qp);
        }
    }
#ifdef PRINT_CC
    if (m_node->GetId() == 11 /*&& m_node ->GetId() >= 1*/) {
        // Simulator::Schedule(Seconds(0.000012),&RdmaHw::PrintCC,this,qp);
        Simulator::Schedule(Seconds(0.000002), &RdmaHw::PrintCC, this, qp);
    }
#endif
    qp->m_tmp_txBytes = 0;
    // schedule throughput printing for this QP
    if (m_printTput) {
        Simulator::Schedule(MicroSeconds(PRINT_THROUGHPUT_PERIOD_US), &RdmaHw::PrintThroughput, this, qp);
    }
}

void RdmaHw::SetJobSegmentCompleteCallback(JobSegmentCompleteCallback cb) {
    m_jobSegmentCompleteCallback = cb;
}

void RdmaHw::DeleteQueuePair(Ptr<RdmaQueuePair> qp) {
    // remove qp from the m_qpMap
    uint64_t key = GetQpKey(qp->dip.Get(), qp->sport, qp->m_pg);
    m_qpMap.erase(key);
}

Ptr<RdmaRxQueuePair> RdmaHw::GetRxQp(uint32_t sip, uint32_t dip, uint16_t sport,
                                     uint16_t dport, uint16_t pg, bool create) {
    uint64_t key =
        ((uint64_t)dip << 32) | ((uint64_t)pg << 16) | (uint64_t)dport;
    if (m_completedRxQps.count(key)) {
        return NULL;
    }
    auto it = m_rxQpMap.find(key);
    if (it != m_rxQpMap.end())
        return it->second;
    if (create) {
        // create new rx qp
        Ptr<RdmaRxQueuePair> q = CreateObject<RdmaRxQueuePair>();
        // init the qp
        q->sip = sip;
        q->dip = dip;
        q->sport = sport;
        q->dport = dport;
        q->m_ecn_source.qIndex = pg;
        q->flag = false;
        q->m_ecn_source.totaltmp = 0;

        // OOO receiving support
        q->m_ooo_recv_win = m_ooo_recv_win;
        q->m_ooo_enabled = (m_ooo_recv_win > 1);
        if (q->m_ooo_enabled) {
            q->m_rxBitmap.Init(0, m_ooo_recv_win);
        }

        // store in map
        m_rxQpMap[key] = q;

        if (m_cc_mode == 13) // for PCN
        {
            q->m_ecn_source.last_time = Simulator::Now().GetTimeStep();
            q->m_ecn_source.arrival_time =
                m_pcn_interval; // inter-arrival time, initialized as 50000ns
            // CheckandSendPCN(q);
            q->m_eventSendPCN = Simulator::Schedule(
                NanoSeconds(m_pcn_interval), &RdmaHw::CheckandSendPCN, this, q);
        }

#ifdef PRINT_THROUGHPUT
        uint16_t srcid = ((Ipv4Address(dip).Get()) >> 8) & 0xffff;
        if( srcid == 11 ||srcid == 10 /*|| srcid == 5 || srcid == 6  || srcid == 61 || srcid == 1 || srcid == 20 || srcid == 21 */)
		{
            Simulator::Schedule(MicroSeconds(100), &RdmaHw::PrintFlow, this,
                                sip, dip, sport, dport, pg);
        }
#endif

        return q;
    }
    return NULL;
}
uint32_t RdmaHw::GetNicIdxOfRxQp(Ptr<RdmaRxQueuePair> q) {
    auto& v = m_rtTable[q->dip];
    if (v.size() > 0) {
        return v[q->GetHash() % v.size()];
    } else {
        NS_ASSERT_MSG(false, "We assume at least one NIC is alive");
    }
}
void RdmaHw::DeleteRxQp(uint32_t dip, uint16_t pg, uint16_t dport) {
    uint64_t key =
        ((uint64_t)dip << 32) | ((uint64_t)pg << 16) | (uint64_t)dport;
    m_completedRxQps.insert(key);
    auto it = m_rxQpMap.find(key);
    if (it != m_rxQpMap.end()) {
        Ptr<RdmaRxQueuePair> rxQp = it->second;
        Simulator::Cancel(rxQp->m_eventSendPCN);
        if (m_rx_reliability_mode == 1) {
            uint32_t nicIdx = GetNicIdxOfRxQp(rxQp);
            if (nicIdx < m_nic.size() && m_nic[nicIdx].rxReliability) {
                m_nic[nicIdx].rxReliability->RemoveQueuePair(rxQp);
            }
        }
    }
    m_rxQpMap.erase(key);
}

void RdmaHw::PrintFlow(uint32_t dip, uint32_t sip, uint16_t dport,
                       uint16_t sport, uint16_t pg) {
    uint16_t dstid = ((Ipv4Address(dip).Get()) >> 8) & 0xffff;
    uint16_t srcid = ((Ipv4Address(sip).Get()) >> 8) & 0xffff;
    Ptr<RdmaRxQueuePair> rxQp = GetRxQp(dip, sip, dport, sport, pg, false);
    if (rxQp == NULL) {
        std::cout << "No found queue pair in PrintFlow!" << std::endl;
        return;
    }

    double rec_rate = 0;
    rec_rate = 1048.0 * 8.0 * rxQp->m_ecn_source.totaltmp * 1e-3 /
               (100.0); // Gbps. note here time period!!!
    uint16_t ecn0 = rxQp->m_ecn_source.totaltmp - rxQp->m_ecn_source.ecn2 -
                    rxQp->m_ecn_source.ecn3;
    std::cout /*<<Simulator::Now().GetSeconds()*/ << Simulator::Now()
                                                         .GetNanoSeconds()
                                                  << " " << srcid << " "
                                                  << dstid << " " << rec_rate
                                                  << " "
                                                  << rxQp->m_ecn_source.totaltmp
                                                  << " " << ecn0 << " "
                                                  << rxQp->m_ecn_source.ecn2
                                                  << " "
                                                  << rxQp->m_ecn_source.ecn3
                                                  << std::endl;
    rxQp->m_ecn_source.totaltmp = 0;
    rxQp->m_ecn_source.ecn2 = 0;
    rxQp->m_ecn_source.ecn3 = 0;
    Simulator::Schedule(MicroSeconds(100), &RdmaHw::PrintFlow, this, dip, sip,
                        dport, sport, pg);
}
void RdmaHw::PrintCC(Ptr<RdmaQueuePair> Qp) {
    if (Qp == NULL) {
        std::cout << "No found queue pair in PrintCC!" << std::endl;
        return;
    }
    uint16_t dstid = ((Qp->dip.Get()) >> 8) & 0xffff;
    uint16_t srcid = ((Qp->sip.Get()) >> 8) & 0xffff;
    // std::cout<<Simulator::Now().GetSeconds()<<" "<<m_node->GetId()<<"
    // "<<dstid<<" "<<Qp->m_rate.GetBitRate()*1e-9<<std::endl;
    if (Simulator::Now().GetSeconds() > 2.02 &&
        Simulator::Now().GetSeconds() < 2.023) {
        std::cout << srcid << " " << Simulator::Now().GetNanoSeconds() << " "
                  << Qp->snd_nxt << " " << Qp->snd_una << " "
                  << (Qp->snd_nxt - Qp->snd_una) * 1.048 << std::endl;
    }
    Simulator::Schedule(MicroSeconds(1), &RdmaHw::PrintCC, this, Qp); // 5
                                                                      //}
}

void RdmaHw::CheckandSendPCN(Ptr<RdmaRxQueuePair> rxQp) {
    // Ptr<RdmaRxQueuePair> rxQp = GetRxQp(dip, sip,dport, sport, pg, false);
    if (rxQp == NULL) {
        std::cout << "NULL rxQp in CheckandSendPCN!" << std::endl;
        return;
    }
    if (rxQp->m_ecn_source.total > 0) {
        uint32_t rec_rate = 0;
        double r = 0;
        uint8_t ecn = 0;
        uint32_t totaltmp = rxQp->m_ecn_source.total;
        if (rxQp->m_ecn_source.total > 1) {
            r = 1048 * 8.0 * rxQp->m_ecn_source.total /
                (m_pcn_interval * 1e-3); // Mbps
            rec_rate = uint32_t(floor(r));
            // std::cout<<" !!! "<<r<<" "<<rec_rate<<std::endl;
        } else {
            rec_rate = 1048 * 8.0 / (rxQp->m_ecn_source.arrival_time / 1000);
        }
        if (m_node->GetId() == 7) {
            // std::cout<<Simulator::Now().GetSeconds()<<" "<<m_node->GetId()<<"
            // rec_rate:"<<rec_rate<<" ecnnum: "<<rxQp->m_ecn_source.qfb<<"
            // totaltmp: "<<totaltmp<<std::endl;
        }
        ecn = (rxQp->m_ecn_source.qfb) < (rxQp->m_ecn_source.total * 0.95)
                  ? 0x0
                  : 0x03;
        rxQp->m_ecn_source.qfb = 0;
        rxQp->m_ecn_source.total = 0;
        rxQp->m_ecn_source.last_time = Simulator::Now().GetTimeStep();

        qbbHeader seqh;
        seqh.SetSeq(rxQp->ReceiverNextExpectedSeq);
        seqh.SetPG(rxQp->m_ecn_source.qIndex);
        seqh.SetSport(rxQp->sport);
        seqh.SetDport(rxQp->dport);
        // seqh.SetIntHeader(ch.udp.ih);
        // seqh.SetCnp();
        Ptr<Packet> newp = Create<Packet>(
            std::max(60 - 14 - 20 - (int)seqh.GetSerializedSize(), 0));
        newp->AddHeader(seqh);

        if (m_node->GetId() == 7) {
            // std::cout<<Simulator::Now().GetSeconds()<<" "<<m_node->GetId()<<"
            // rec_rate:"<<rec_rate<<" ecn: "<<ecn+0<<" totaltmp:
            // "<<totaltmp+0<<std::endl;
        }
        // add cnp const uint16_t fid, uint8_t qIndex, uint8_t ecnbits, uint16_t
        // qfb, uint16_t total
        CnHeader cnp;
        cnp.SetFlow(rxQp->dport); // corresponds to source port
        cnp.SetQindex(rxQp->m_ecn_source.qIndex);
        cnp.SetECNBits(ecn);
        cnp.SetQfb(rec_rate);
        cnp.SetTotal(totaltmp);
        newp->AddHeader(cnp);

        if (m_node->GetId() == 7) {
            // std::cout<<Simulator::Now().GetSeconds()<<" "<<m_node->GetId()<<"
            // rec_rate:"<<cnp.GetQfb()<<" ecn: "<<cnp.GetECNBits()+0<<"
            // totaltmp: "<<cnp.GetTotal() <<std::endl;
        }

        Ipv4Header head; // Prepare IPv4 header
        head.SetDestination(Ipv4Address(rxQp->dip));
        head.SetSource(Ipv4Address(rxQp->sip));
        head.SetProtocol(0xFF); // ack=0xFC nack=0xFD cnp=0xFF
        head.SetTtl(64);
        head.SetPayloadSize(newp->GetSize());
        head.SetIdentification(rxQp->m_ipid++);

        newp->AddHeader(head);
        AddHeader(newp, 0x800); // Attach PPP header
        // send
        uint32_t nic_idx = GetNicIdxOfRxQp(rxQp);
        m_nic[nic_idx].dev->RdmaEnqueueHighPrioQ(newp);
        m_nic[nic_idx].dev->TriggerTransmit();
    }

    rxQp->m_eventSendPCN = Simulator::Schedule(
        NanoSeconds(m_pcn_interval), &RdmaHw::CheckandSendPCN, this, rxQp);
}

void RdmaHw::SendRfp(Ptr<RdmaRxQueuePair> rxQp) {
    if (rxQp == NULL) {
        std::cout << "NULL rxQp in sendrfp!" << std::endl;
        return;
    }
#ifdef PRINT_RFP
    std::cout << "[RFP] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
    << " Send RFP for flow " << rxQp->sip << "->" << rxQp->dip << ":" << rxQp->dport << " with r_nout_temp: " << rxQp->fpcc_receiver.r_nout_temp << " and r_pps_temp: " << rxQp->fpcc_receiver.r_pps_temp << std::endl;
#endif
    uint32_t srcid = ((Ipv4Address(rxQp->sip).Get()) >> 8) & 0xffff;
    uint32_t dstid = ((Ipv4Address(rxQp->dip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    RfHeader rf;
    rf.SetFlow(rxQp->dport);
    rf.SetQIndex(rxQp->m_ecn_source.qIndex);
    rf.SetDeltaNout(rxQp->fpcc_receiver.r_nout_temp);
    rf.SetPps(rxQp->fpcc_receiver.r_pps_temp);
    // seqh.SetIntHeader(ch.udp.ih);
    // seqh.SetCnp();
    Ptr<Packet> newp = Create<Packet>(14 + 20 + 11);
    newp->AddHeader(rf);

    Ipv4Header head; // Prepare IPv4 header
    head.SetDestination(Ipv4Address(rxQp->dip));
    head.SetSource(Ipv4Address(rxQp->sip));
    head.SetProtocol(0xFA); // ack=0xFC nack=0xFD cnp=0xFF rfp=0xFA
    head.SetTtl(64);
    head.SetPayloadSize(newp->GetSize());
    head.SetIdentification(rxQp->m_ipid++);

    newp->AddHeader(head);
    AddHeader(newp, 0x800); // Attach PPP header
    // send
    uint32_t nic_idx = GetNicIdxOfRxQp(rxQp);
    m_nic[nic_idx].dev->RdmaEnqueueHighPrioQ(newp);
    m_nic[nic_idx].dev->TriggerTransmit();

    rxQp->fpcc_receiver.r_nout_temp = 0;
    rxQp->fpcc_receiver.r_pps_temp = 0;

    rxQp->m_eventSendRfp = Simulator::Schedule(
        NanoSeconds(m_fpcc_ratio_basertt2updateinterval * minrtt), &RdmaHw::SendRfp, this, rxQp);

}

int RdmaHw::ReceiveUdp(Ptr<Packet> p, CustomHeader& ch) {
    Ptr<RdmaRxQueuePair> rxQp =
        GetRxQp(ch.dip, ch.sip, ch.udp.dport, ch.udp.sport, ch.udp.pg, true);
    if (!rxQp) {
        // The sender has already received all data ACKs. No re-ACK is
        // needed, and this late packet must not allocate receive state.
        return 0;
    }
    uint8_t ecnbits = ch.GetIpv4EcnBits();
    bool is_last = ch.GetIpv4IsLast();

    uint32_t payload_size = p->GetSize() - ch.GetSerializedSize();

    if (m_cc_mode == CC_MODE_EQDS) {
        Ptr<Packet> copy = p->Copy();
        copy->RemoveAtStart(ch.GetSerializedSize());
        EqdsHeader eq;
        NS_ABORT_MSG_IF(copy->GetSize() < eq.GetSerializedSize(), "Short EQDS data header");
        copy->RemoveHeader(eq);
        NS_ABORT_MSG_IF(eq.kind != EqdsHeader::DATA, "Invalid EQDS data kind");
        payload_size -= eq.GetSerializedSize();
        uint32_t nic = GetNicIdxOfRxQp(rxQp);
        if (!m_nic[nic].eqdsReceiver) m_nic[nic].eqdsReceiver = CreateObject<EqdsReceiver>();
        m_nic[nic].eqdsReceiver->Demand(Ptr<RdmaHw>(this), nic, ch, eq, false);
    }

    if (ch.GetIpv4IsBwProbe()) {
        qbbHeader seqh;
        seqh.SetSeq(0);
        seqh.SetPG(ch.udp.pg);
        seqh.SetSport(ch.udp.dport);
        seqh.SetDport(ch.udp.sport);
        seqh.SetIntHeader(ch.udp.ih);

        Ptr<Packet> newp = Create<Packet>(
            std::max(60 - 14 - 20 - (int)seqh.GetSerializedSize(), 0));
        newp->AddHeader(seqh);

        Ipv4Header head;
        head.SetDestination(Ipv4Address(ch.sip));
        head.SetSource(Ipv4Address(ch.dip));
        head.SetProtocol(0xFC);
        head.SetTtl(64);
        head.SetTos(CustomHeader::IPV4_BW_PROBE);
        head.SetPayloadSize(newp->GetSize());
        head.SetIdentification(ch.ipid);

        newp->AddHeader(head);
        AddHeader(newp, 0x800);
        uint32_t nic_idx = GetNicIdxOfRxQp(rxQp);
        m_nic[nic_idx].dev->RdmaEnqueueHighPrioQ(newp);
        m_nic[nic_idx].dev->TriggerTransmit();
        return 0;
    }
    if (ecnbits != 0) {
        rxQp->m_ecn_source.ecnbits |= ecnbits;
        rxQp->m_ecn_source.qfb++;
    }
    rxQp->m_ecn_source.total++;
    uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
#if FPCC_REORDER_DEBUG
    if (Simulator::Now().GetTimeStep() >= 2027000000 &&
        Simulator::Now().GetTimeStep() <= 2027080000 &&
        ch.udp.pg == 3) {
        std::cout << "[PATH_DELAY_RX] " << Simulator::Now().GetTimeStep()
                  << " Node" << m_node->GetId()
                  << " flow=" << srcid << "->" << dstid
                  << " path=" << (ch.ipid & 0xF)
                  << " seq=" << ch.udp.seq
                  << std::endl;
    }
#endif
#ifdef PRINT_ARRIVE
    // uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
    // if (srcid == 8 || srcid == 11 || srcid == 10) {
    //     if (Simulator::Now().GetSeconds() > 2.02 &&
    //         Simulator::Now().GetSeconds() < 2.023) {
    //         std::cout << "[Arrive]" << srcid << " " << Simulator::Now().GetNanoSeconds()
    //                   << " 1" << std::endl;
    //         // std::cout<<srcid<<" "<<Simulator::Now().GetNanoSeconds()<<"
    //         // "<<ecnbits+0<<std::endl;
    //     }
    //     if (srcid == 10 && ecnbits == 3) {
    //         // ecnbits = 0;
    //     }
    // }
#endif
    // if(Simulator::Now().GetSeconds() > 2.02 && srcid == 11){
    rxQp->m_ecn_source.totaltmp++;
    // if(rxQp->flag == false){
    // Simulator::Schedule(MicroSeconds(150),&RdmaHw::PrintFlow,this,ch.dip,ch.sip,ch.udp.dport,ch.udp.sport,ch.udp.pg);
    // rxQp->flag = true;
    //}
    //}
    rxQp->m_milestone_rx = m_ack_interval;
    bool sendcnp = false;

    if (ecnbits == 3) {
        rxQp->m_ecn_source.ecn3++;
    }
    if (ecnbits == 2) {
        rxQp->m_ecn_source.ecn2++;
    }
    // std::cout<<p->GetSize()<<" "<<ch.GetSerializedSize()<<std::endl;
    if (m_cc_mode == 13) // PCN
    {
        double new_at =
            Simulator::Now().GetTimeStep() - rxQp->m_ecn_source.last_time;
        double w = 0.5;
        if (new_at < 10000000) // 10ms
        {
            // moving average of inter-arrival time
            rxQp->m_ecn_source.arrival_time =
                rxQp->m_ecn_source.arrival_time * w + new_at * (1 - w);
        } else {
            // 50000ns
            rxQp->m_ecn_source.arrival_time = m_pcn_interval;
        }
        rxQp->m_ecn_source.last_time = Simulator::Now().GetTimeStep();
    }

    if (m_cc_mode == CC_MODE_FILLPIPE) {
#ifdef FPCC_RFP_ON
        if (rxQp->fpcc_receiver.waiting_first_pkt) {
#ifdef PRINT_RFP
            std::cout << "[RFP] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
            << " Receive first packet and trigger RFP for flow " << rxQp->sip << "->" << rxQp->dip << ":" << rxQp->dport << std::endl;
#endif
            rxQp->fpcc_receiver.waiting_first_pkt = false;
            rxQp->m_eventSendRfp = Simulator::Schedule(
                NanoSeconds(m_fpcc_ratio_basertt2updateinterval * minrtt), &RdmaHw::SendRfp, this, rxQp);
        }
        rxQp->fpcc_receiver.r_nout_temp += payload_size;
        rxQp->fpcc_receiver.r_pps_temp++;
        if (is_last && m_cc_mode == CC_MODE_FILLPIPE) {
#ifdef PRINT_RFP
            std::cout << "[RFP] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
            << " Cancel RFP for flow " << rxQp->sip << "->" << rxQp->dip << ":" << rxQp->dport << std::endl;
#endif
            rxQp->fpcc_receiver.r_nout_temp = 0;
            rxQp->fpcc_receiver.r_pps_temp = 0;
            if (rxQp->m_eventSendRfp.IsRunning()) {
                Simulator::Cancel(rxQp->m_eventSendRfp);
            }
        }
#endif
    }

#if OOO_MOTIVATION_TRACE
    uint64_t traceNow = Simulator::Now().GetTimeStep();
    uint16_t traceSrc = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
    uint16_t traceDst = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
    uint32_t traceExpected = rxQp->ReceiverNextExpectedSeq;
    if (m_printOooArrival &&
        traceNow >= OOO_MOTIVATION_TRACE_START_NS &&
        traceNow <= OOO_MOTIVATION_TRACE_END_NS &&
        traceSrc == OOO_MOTIVATION_TRACE_SRC &&
        traceDst == OOO_MOTIVATION_TRACE_DST &&
        ch.udp.seq > traceExpected) {
        uint8_t tracePath = ch.ipid & 0xF;
        uint64_t owd = traceNow >= ch.udp.ih.ts ? traceNow - ch.udp.ih.ts : 0;
        std::cout << "[OOO_ARRIVAL] " << traceNow
                  << " Node" << m_node->GetId()
                  << " flow=" << traceSrc << "->" << traceDst
                  << " path=" << (int)tracePath
                  << " seq=" << ch.udp.seq
                  << " expected=" << traceExpected
                  << " distance_pkts=" << (ch.udp.seq - traceExpected) / payload_size
                  << " owd_ns=" << owd
                  << " ipid_seq=" << (ch.ipid >> 4)
                  << std::endl;
    }
#endif

    int x = ReceiverCheckSeq(ch.udp.seq, rxQp, payload_size);
    if (x == 2 && IsPacketTimerReliability(m_ooo_retx_mode)) {
        RdmaDataAttemptTag attemptTag;
        uint32_t attemptId = 0;
        if (p->PeekPacketTag(attemptTag)) {
            attemptId = attemptTag.GetAttemptId();
        }
        RdmaDataLossTracker::MarkDrop(
            ch.sip, ch.dip, ch.udp.sport, ch.udp.dport, ch.udp.pg,
            ch.udp.seq, attemptId, RdmaDataLossTracker::RECEIVER_DROP);
    }
#ifdef PRINT_RTT
    if (ch.udp.seq % 1000000 == 0) {
        std::cout << "[RDMAHWRTT] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " Receive Packet with seq " << ch.udp.seq <<  " from src:" << Ipv4Address(ch.sip) << " to dst:" << Ipv4Address(ch.dip) << std::endl;
    }
#endif
    if (x == 1 || x == 2) { // generate ACK or NACK
        qbbHeader seqh;
        if (m_rx_reliability_mode == 1 && x == 2) {
            // Finite-buffer reliability NAKs the packet that was dropped,
            // rather than the cumulative expected sequence.
            seqh.SetSeq(ch.udp.seq);
        } else if (rxQp->m_ooo_enabled && x == 1) {
            // OOO ACK: carry the received packet's PSN
            seqh.SetSeq(rxQp->m_lastReceivedSeq);
        } else {
            // Legacy ACK or NACK: carry cumulative ReceiverNextExpectedSeq
            seqh.SetSeq(rxQp->ReceiverNextExpectedSeq);
        }
        seqh.SetPG(ch.udp.pg);
        seqh.SetSport(ch.udp.dport);
        seqh.SetDport(ch.udp.sport);
        if (m_cc_mode == 15) // OWD
        {
            double offsetnum = offset->GetValue();
            offsetnum = 0;
            // ch.udp.ih.ts = Simulator::Now().GetTimeStep() + offsetnum -
            // ch.udp.ih.ts; std::cout<<Simulator::Now().GetTimeStep()<<"
            // "<<ch.udp.ih.ts<<std::endl;
        }
        IntHeader feedbackHeader = ch.udp.ih;
        if (ch.GetIpv4IsPathProbe() && m_path_probe_use_forward_owd) {
            uint64_t now = Simulator::Now().GetTimeStep();
            feedbackHeader.ts =
                now >= ch.udp.ih.ts ? now - ch.udp.ih.ts : 0;
        }
        seqh.SetIntHeader(feedbackHeader);
        if (ch.GetIpv4IsPathProbe()) {
            seqh.SetForceTs(true);
        }

        if (ecnbits) {
            // if(m_cc_mode != 15)
            //{
            // seqh.SetCnp();
            //}
            // else
            //{
            seqh.SetCnp_TCD(ecnbits);
            //}
        }

        Ptr<Packet> newp = Create<Packet>(
            std::max(60 - 14 - 20 - (int)seqh.GetSerializedSize(), 0));
        newp->AddHeader(seqh);
        if (x == 2 && ((m_ooo_retx_mode == 8 && m_uet_resource_nack_enabled) ||
            (m_ooo_retx_mode == 5 && m_ar_resource_nack_enabled)) && m_rx_reliability_mode == 1) {
            UetResourceNackTag resource;
            uint64_t distance = (ch.udp.seq - rxQp->ReceiverNextExpectedSeq) / std::max(1u, m_mtu);
            resource.code = distance >= rxQp->m_ooo_recv_win ? 0x0b : 0x07;
            RdmaDataAttemptTag attempt;
            if (p->PeekPacketTag(attempt)) resource.attempt = attempt.GetAttemptId();
            newp->AddPacketTag(resource);
        }


        Ipv4Header head; // Prepare IPv4 header
        head.SetDestination(Ipv4Address(ch.sip));
        head.SetSource(Ipv4Address(ch.dip));
        head.SetProtocol(x == 1 ? 0xFC : 0xFD); // ack=0xFC nack=0xFD
        head.SetTtl(64);
        if (ch.GetIpv4IsPathProbe()) {
            head.SetTos(CustomHeader::IPV4_PATH_PROBE);
        }
        head.SetPayloadSize(newp->GetSize());
        // head.SetIdentification(rxQp->m_ipid++);
        head.SetIdentification(ch.ipid); // Use the timestamp as IP ID for better debugging and visualization

        newp->AddHeader(head);
        AddHeader(newp, 0x800); // Attach PPP header
        // NIC occupancy is sampled when generating this ACK, and travels with it.
        if (m_cc_mode == CC_MODE_FALCON && m_falcon_nic_cc && x == 1) {
            FalconRxBufferTag feedback;
            feedback.bytes = m_nic[GetNicIdxOfRxQp(rxQp)].rxReliability->GetUsedBytes();
            newp->AddPacketTag(feedback);
        }
        // send
        uint32_t nic_idx = GetNicIdxOfRxQp(rxQp);
        m_nic[nic_idx].dev->RdmaEnqueueHighPrioQ(newp);
        m_nic[nic_idx].dev->TriggerTransmit();
    }
    return 0;
}

int RdmaHw::ReceiveCnp(Ptr<Packet> p, CustomHeader& ch) {
    // QCN on NIC
    // This is a Congestion signal
    // Then, extract data from the congestion packet.
    // We assume, without verify, the packet is destinated to me
    uint32_t qIndex = ch.cnp.qIndex;
    if (qIndex == 1) { // DCTCP
        std::cout << "TCP--ignore\n";
        return 0;
    }
    uint16_t udpport = ch.cnp.fid; // corresponds to the sport
    uint8_t ecnbits = ch.cnp.ecnBits;
    uint32_t qfb = ch.cnp.qfb + 0;
    uint32_t total = ch.cnp.total + 0;

    uint32_t i;
    // get qp
    Ptr<RdmaQueuePair> qp = GetQp(ch.sip, udpport, qIndex);
    // std::cout << Ipv4Address(ch.sip)<<" "<<udpport<<" "<<qIndex<<std::endl;
    if (qp == NULL) {
        if (m_cc_mode != 13) {
            std::cout << "ERROR: QCN NIC cannot find the flow\n";
        } else {
            return 0;
        }
    }

    // get nic
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    Ptr<QbbNetDevice> dev = m_nic[nic_idx].dev;

    if (qp->m_rate == 0) // lazy initialization
    {
        qp->m_rate = dev->GetDataRate();
        if (m_cc_mode == CC_MODE_DCQCN) {
            qp->Mlx().m_targetRate[0] = dev->GetDataRate();  // Legacy path 0
        } else if (m_cc_mode == 3) {
            qp->Hp().m_curRate[0] = dev->GetDataRate();  // Legacy path 0
            if (m_multipleRate) {
                for (uint32_t i = 0; i < IntHeader::maxHop; i++)
                    qp->Hp().hopState[i].Rc = dev->GetDataRate();
            }
        } else if (m_cc_mode == 7) {
            qp->Tmly().m_curRate = dev->GetDataRate();
        } else if (m_cc_mode == 10) {
            qp->HpccPint().m_curRate = dev->GetDataRate();
        } else if (m_cc_mode == 15) {
            // qp->Mcc().m_curRate = dev->GetDataRate();
        }
    }
    // For PCN
    if (m_cc_mode == 13) {
        double cur_rate = qp->m_rate.GetBitRate() * 1e-6; // Mbps
        double fb_rate = qfb;
        double ratio = fb_rate / cur_rate;
        // std::cout<<Simulator::Now().GetTimeStep()<<" ReceiveCnp!
        // "<<Ipv4Address(ch.sip)<<" "<<ratio<<" "<<qp->m_rate.GetBitRate() *
        // 1e-9<<" "<<ecnbits+0<<" "<<total+0<<" qfb: "<<qfb<<std::endl;
        if (total) {
            if (ecnbits) {
                // if(qp->Pcn().m_weight < 1){
                // DataRate t(qfb*1e6);
                qp->m_rate =
                    qp->m_rate * std::min(1.0, ratio * (1 - m_pcn_wmin));

                // qp->m_rate = qp->m_rate * std::min(1.0,ratio * 0.7);
                // qp->m_rate = DataRate("10Gbps");
                // qp->m_rate = qp->m_rate / 10;
                qp->Pcn().m_weight = m_pcn_wmin; // m_pcn_wmin
                // std::cout<<Simulator::Now().GetTimeStep()<<"
                // "<<Ipv4Address(ch.sip)<<" "<<ratio<<"
                // "<<qp->m_rate.GetBitRate() * 1e-9<<" "<<ecnbits+0<<std::endl;
                if (m_node->GetId() > 22) {
                    uint32_t nic_idx = GetNicIdxOfQp(qp);
                    Ptr<QbbNetDevice> dev = m_nic[nic_idx].dev;
                    // dev->m_paused[3] = true;
                }
                if (m_node->GetId() > 0) {
                    // std::cout<<Simulator::Now().GetTimeStep()<<"
                    // ReceiveCnpDe! "<<Ipv4Address(ch.sip)<<" "<<ratio<<"
                    // "<<qp->m_rate.GetBitRate() * 1e-9<<"
                    // "<<ecnbits+0<<std::endl;
                }
            } else {
                qp->m_rate = qp->m_rate * (1 - qp->Pcn().m_weight) +
                             dev->GetDataRate() * qp->Pcn().m_weight;
                qp->Pcn().m_weight = qp->Pcn().m_weight * (1 - qp->Pcn().m_weight) +
                                   m_pcn_wmax * qp->Pcn().m_weight;
                // std::cout<<Simulator::Now().GetTimeStep()<<" ReceiveCnpIn!
                // "<<Ipv4Address(ch.sip)<<" "<<qp->m_rate.GetBitRate() * 1e-9<<"
                // "<<ecnbits+0<<std::endl;
            }
        }
    }
    return 0;
}

int RdmaHw::ReceiveAck(Ptr<Packet> p, CustomHeader& ch) {
    if (m_cc_mode == CC_MODE_EQDS && (ch.m_tos & EqdsHeader::CONTROL_TOS)) {
        Ptr<Packet> copy = p->Copy();
        copy->RemoveAtStart(ch.GetSerializedSize());
        EqdsHeader eq;
        NS_ABORT_MSG_IF(copy->GetSize() < eq.GetSerializedSize(), "Short EQDS control header");
        copy->RemoveHeader(eq);
        if (eq.kind == EqdsHeader::RTS) {
            Ptr<RdmaRxQueuePair> rx = GetRxQp(ch.dip, ch.sip, ch.ack.dport,
                                            ch.ack.sport, ch.ack.pg, true);
            if (!rx) {
                return 0;
            }
            uint32_t nic = GetNicIdxOfRxQp(rx);
            if (!m_nic[nic].eqdsReceiver) m_nic[nic].eqdsReceiver = CreateObject<EqdsReceiver>();
            m_nic[nic].eqdsReceiver->Demand(Ptr<RdmaHw>(this), nic, ch, eq, true);
        } else {
            NS_ABORT_MSG_IF(eq.kind != EqdsHeader::PULL, "Invalid EQDS control kind");
            Ptr<RdmaQueuePair> qp = GetQp(ch.sip, ch.ack.dport, ch.ack.pg);
            if (qp && !qp->IsFinished())
                StaticCast<RdmaCongestionControlEqds>(qp->m_ccAlgorithm)->ReceivePull(qp, eq);
        }
        return 0;
    }
    uint16_t qIndex = ch.ack.pg;
    uint16_t port = ch.ack.dport;
    uint32_t seq = ch.ack.seq;
    // uint8_t cnp = (ch.ack.flags >> qbbHeader::FLAG_CNP) & 1; //only CE
    // dcqcn+tcd
    uint8_t cnp = (ch.ack.flags >> qbbHeader::FLAG_CNP) & 3; //
    uint8_t ue = (ch.ack.flags >> qbbHeader::FLAG_CNP) & 3;
    if (/*cnp == 2*/ m_node->GetId() == 10 &&
        Simulator::Now().GetSeconds() > 2.02) {
        // std::cout <<Simulator::Now().GetMicroSeconds()<<" node: " <<
        // m_node->GetId() << " receive "<<ue+0<<std::endl;
    }
    int i;
    Ptr<RdmaQueuePair> qp = GetQp(ch.sip, port, qIndex);
    if (qp == NULL) {
        return 0;
    }

    // Multipath: extract path_id from ipid (lower 4 bits).
    uint8_t path_id = 0;
    path_id = ch.ipid & 0xF;
    if (qp->m_multipath_path_selection == LB_MODE_FALCON &&
        qp->m_multipath_enabled) {
        path_id = qp->m_sndBitmap.GetPathId(seq);
    }
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    Ptr<QbbNetDevice> dev = m_nic[nic_idx].dev;
    if (ch.GetIpv4IsBwProbe()) {
        bool ignore_fpcc_ack =
            qp->ShouldIgnoreAckForFpcc(seq, true, path_id);
        if (path_id < qp->m_num_paths && path_id < 16) {
            qp->m_bw_probe_acked_pkts[path_id]++;
            if (ignore_fpcc_ack) {
                qp->AccountIgnoredFpccBwProbeAck(path_id);
            }
        }
        if (qp->m_ccAlgorithm && !qp->m_fixed_rate_enabled &&
            !ignore_fpcc_ack) {
            qp->m_ccAlgorithm->HandleAck(qp, p, ch, path_id);
        }
        if (path_id < qp->m_num_paths && path_id < 16 &&
            qp->HasFpcc() && !ignore_fpcc_ack &&
            qp->Fpcc().first_ack_arrived[path_id] &&
            !qp->m_fpcc_rate_control_started[path_id]) {
            qp->m_bw_probe_data_credit_pkts[path_id]++;
            qp->m_win_per_path[path_id] += m_mtu;
            qp->m_win += m_mtu;
        }
        dev->TriggerTransmit();
        return 0;
    }
#if FPCC_PATH_RTT_TRACE
    if (ch.l3Prot == 0xFC &&
        Simulator::Now().GetTimeStep() >= OOO_DEBUG_START_NS &&
        Simulator::Now().GetTimeStep() <= OOO_DEBUG_END_NS &&
        qp->m_pg == 3) {
        uint16_t flow_srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        if (flow_srcid == 8 && flow_dstid == 12) {
            std::cout << "[FPCC_ACK_TS] " << Simulator::Now().GetTimeStep()
                      << " Node" << m_node->GetId()
                      << " flow=" << flow_srcid << "->" << flow_dstid
                      << " path=" << (int)path_id
                      << " seq=" << seq
                      << std::endl;
        }
    }
#endif
#ifdef PRINT_ARRIVE
    uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
    if (srcid == 10 && m_node->GetId() == 6) {
        if (Simulator::Now().GetSeconds() > 2.02 &&
            Simulator::Now().GetSeconds() < 2.023) {
            std::cout << "[Arrive]" << srcid << " " << Simulator::Now().GetNanoSeconds()
                      << " Node" << m_node->GetId()  << " Path" << (int)path_id
                      << " receive " << (ch.l3Prot == 0xFC ? "ACK" : "NACK")
                      << " for psn " << seq << std::endl;
            // std::cout<<srcid<<" "<<Simulator::Now().GetNanoSeconds()<<"
            // "<<cnp+0<<std::endl;
        }
        if (cnp && Simulator::Now().GetSeconds() > 2.02) {
            // cnp = 0;
        }
    }
#endif

    bool ignore_fpcc_ack = qp->ShouldIgnoreAckForFpcc(seq, false, path_id);
    // An ACK generated for an RTO retransmission may acknowledge a packet that
    // was already accepted before its original ACK was lost. Reliability still
    // consumes it to stop the RTO, but CC/LB must not count the same data twice.
    bool reliability_duplicate_ack =
        (m_rx_reliability_mode == 1 || IsPacketTimerReliability(qp->m_ooo_retx_mode)) &&
        ch.l3Prot == 0xFC && qp->m_sndBitmap.GetBit(seq);

    if (m_ack_interval == 0)
        std::cout << "ERROR: shouldn't receive ack\n";
    else {
        if (qp->m_ooo_enabled) {
            // OOO mode: per-packet bitmap ACK (skip if reliability component handles it)
            if (ch.l3Prot == 0xFC && !qp->m_reliability) {
                // ACK: seq is the PSN of the received packet
                if (!qp->m_sndBitmap.GetBit(seq)) {
                    // Multipath: Increment per-path total_acked counter
                    if (qp->HasFpcc()) {
                        qp->AccountFpccDataAck(path_id, ignore_fpcc_ack);
                    }
                }
                qp->m_sndBitmap.SetBit(seq);
                uint64_t newBase = qp->m_sndBitmap.AdvanceBase();
                if (newBase > qp->snd_una) {
                    qp->snd_una = newBase;
                }
                qp->NoteFpccAckProgress();
            }
            // NACK handling below
        } else {
            // Legacy cumulative ACK
            if (!m_backto0) {
#ifdef PRINT_RTT
    if ((seq-1000) % 1000000 == 0)
        std::cout << "[RDMAHWRTT] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " Receive ACK with seq " << seq-1000 <<  " for " << *qp << std::endl;
#endif
                qp->Acknowledge(seq);
#ifdef PRINT_INFLIGHT
                uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
                if (srcid == 7 && m_node->GetId() == 10) {
                    if (Simulator::Now().GetSeconds() > 2.02 &&
                        Simulator::Now().GetSeconds() < 2.023) {
                        std::cout << srcid << " "
                                  << Simulator::Now().GetNanoSeconds() << " "
                                  << qp->snd_nxt << " " << qp->snd_una << " "
                                  << qp->snd_nxt - qp->snd_una << std::endl;
                    }
                }
#endif
            } else {
                uint32_t goback_seq = seq / m_chunk * m_chunk;
                qp->Acknowledge(goback_seq);
            }
        }
        if (qp->IsFinished()) {
            QpComplete(qp);
        }
    }
    if (ch.l3Prot == 0xFD && !qp->m_reliability) // NACK (legacy)
        RecoverQueue(qp);

//     if (m_cc_mode == 1) {
//         qp->m_ack_source.total++;
//         qp->m_ack_source.totaltmp++;
//         if (qp->m_ack_source.totaltmp == 1) {
//             qp->m_ack_source.first_time = Simulator::Now();
//         }
//         if (cnp) {
//             qp->m_ack_source.cetmp++;
//         }
//         if (qp->m_ack_source.total == 1 &&
//             (m_node->GetId() == 10 || m_node->GetId() == 11)) {
//             // std::cout<<"start!"<<std::endl;
//             // qp->Mcc().m_eventCalculateACK =
//             // Simulator::Schedule(/*NanoSeconds(m_base_rtt)*/MicroSeconds(30),&RdmaHw::CalculateACKInflight,this,qp);
//             qp->Mcc().nxt_delta = qp->snd_nxt - qp->snd_nxt_pre;
//             qp->snd_nxt_pre = qp->snd_nxt;
//             qp->snd_una_pre = qp->snd_una;
//         }
// #ifdef PRINT_DCQCN_CNP
//         if(m_node->GetId() == 11) {
//             if (qp->Mlx().m_total_recv_ack == 0) {
//                 qp->Mlx().m_calculate_cnp_fraction = Simulator::Schedule(MicroSeconds(10), &RdmaHw::CalculateCnpFraction, this, qp);
//             }
//             qp->Mlx().m_temp_recv_ack++;
//             qp->Mlx().m_total_recv_ack++;
//         }
// #endif
//     }
// #ifdef SLOW_START_TEST
//     if (m_cc_mode == 1) {
//         if (qp->Mlx().m_first_ack == false) {
//             // qp->Mlx().m_alpha = 0.1;
//             // ScheduleUpdateAlphaMlx(qp);
//             // qp->Mlx().m_first_ack = true;
//         }
//     }
// #endif
//     // handle cnp
//     if (cnp) {
//         if (m_cc_mode == 1) { // mlx version
//             cnp_received_mlx(qp);
// #ifdef PRINT_DCQCN_CNP
//         if(m_node->GetId() == 11) {
//             qp->Mlx().m_temp_recv_cnp++;
//         }
// #endif
//         }
//     }
//     if (m_tcdEnabled && ue == 2) {
//         if (m_cc_mode == 1) {
//             // cnp_ue_received_mlx(qp);
//         }
//     }

//     if (m_cc_mode == 3) {
//         HandleAckHp(qp, p, ch);
//     } else if (m_cc_mode == 7) {
//         HandleAckTimely(qp, p, ch);
//     } else if (m_cc_mode == 8) {
//         HandleAckDctcp(qp, p, ch);
//     } else if (m_cc_mode == 10) {
//         HandleAckHpPint(qp, p, ch);
//     } else if (m_cc_mode == 15) {
//         if (qp->m_ack_source.total > 0) {
//             double new_at =
//                 Simulator::Now().GetTimeStep() - qp->m_ack_source.last_time;
//             double w = 0.5;
//             if (new_at < 10000000) // 20ms
//             {
//                 // moving average of inter-arrival time
//                 qp->m_ack_source.arrival_time =
//                     qp->m_ack_source.arrival_time * w + new_at * (1 - w);
//             } else {
//                 // 50000ns
//                 qp->m_ack_source.arrival_time = m_base_rtt /** 1000 */;
//             }
//         }
//         qp->m_ack_source.last_time = Simulator::Now().GetTimeStep();
//         qp->ack_seq = seq;
//         HandleAckMycc(qp, p, ch);
//     } else if (m_cc_mode == CC_MODE_FILLPIPE && !qp->m_ccAlgorithm) {
// #ifndef FPCC_RFP_ON
//         HandleAckFillPipeCC_MP(qp, p, ch, path_id);
// #endif
//     } else if (m_cc_mode == CC_MODE_POSEIDON) {
//         HandleAckPoseidon(qp, p, ch);
//     } else if (m_cc_mode == CC_MODE_SWIFT) {
//         HandleAckSwift(qp, p, ch);
//     }
    if (qp->m_ccAlgorithm && !qp->m_fixed_rate_enabled &&
        !ignore_fpcc_ack && !reliability_duplicate_ack &&
        (ch.l3Prot == 0xFC || m_rx_reliability_mode == 0)) {
        qp->m_ccAlgorithm->HandleAck(qp, p, ch, path_id);
    }

    if (m_mprdma_paper_scheduler && qp->m_multipath_path_selection == LB_MODE_MPRDMA &&
        ch.l3Prot == 0xFC && !reliability_duplicate_ack && qp->m_loadBalancer) {
        StaticCast<RdmaLoadBalancerMprdma>(qp->m_loadBalancer)->GrantAckCredit(qp);
    }
    // Modular component delegation hooks
    if (qp->m_reliability) {
        if (ch.l3Prot == 0xFC) {
            qp->m_reliability->OnAckReceived(qp, seq, path_id);
            qp->NoteFpccAckProgress();
        } else if (ch.l3Prot == 0xFD) {
            if (m_ooo_retx_mode == 8 && m_uet_resource_nack_enabled) {
                UetResourceNackTag resource;
                if (p->PeekPacketTag(resource)) {
                    StaticCast<RdmaReliabilityUetOoo>(qp->m_reliability)->OnResourceNack(
                        qp, seq, path_id, resource.code, resource.attempt);
                }
            } else if (m_ooo_retx_mode == 5 && m_ar_resource_nack_enabled) {
                UetResourceNackTag resource;
                if (p->PeekPacketTag(resource) && resource.code == 0x07) {
                    StaticCast<RdmaReliabilityRtoOnly>(qp->m_reliability)->OnResourceNack(
                        qp, seq, path_id, resource.attempt);
                }
            } else {
                qp->m_reliability->OnNackReceived(qp, seq, path_id);
            }
        }
        // Check completion after reliability module has updated snd_una
        if (qp->IsFinished()) {
            QpComplete(qp);
            return 0;
        }
    }

    if (qp->m_loadBalancer && !qp->m_fixed_rate_enabled &&
        !reliability_duplicate_ack) {
        if (ch.l3Prot == 0xFC) {
            qp->m_loadBalancer->OnAckReceived(qp, p, ch, path_id, cnp != 0);
        } else if (ch.l3Prot == 0xFD && m_ooo_retx_mode != 8) {
            qp->m_loadBalancer->OnNackReceived(qp, p, ch, path_id);
        }
        qp->m_loadBalancer->UpdatePathState(qp, path_id, seq);
    }

    // ACK may advance the on-the-fly window, allowing more packets to send
    if (qp->m_cc_mode == CC_MODE_MPRDMA &&
        qp->m_multipath_path_selection == LB_MODE_MPRDMA) {
        // MP-RDMA throttles sending on a "late" (out-of-order) ACK by leaving
        // m_last_ack_was_late set, which makes IsWinBound() true until a
        // subsequent non-late ACK clears it. But if this late ACK drained the
        // last in-flight packet, the ACK clock stops: no further ACK will ever
        // arrive to clear the flag, so the flow deadlocks (winBound forever with
        // inflight==0, snd_una frozen mid-flow). When nothing is in flight there
        // is no reorder to throttle, so clear the flag and resume sending.
        if (qp->Mprdma().m_last_ack_was_late && qp->GetTotalInflight() == 0) {
            qp->Mprdma().m_last_ack_was_late = false;
        }
        if (!qp->Mprdma().m_last_ack_was_late)
            dev->TriggerTransmit();
    } else {
        dev->TriggerTransmit();
    }
    return 0;
}

/***********************************
 * Modular Component Factory Methods (Phase 2)
 * These use the singleton factory registries to create component instances.
 * Returns nullptr if no concrete implementation is registered for the given mode.
 ***********************************/
Ptr<RdmaCongestionControl> RdmaHw::CreateCCAlgorithm(uint32_t ccMode) {
    return RdmaCongestionControlFactory::GetInstance().Create(ccMode);
}

Ptr<RdmaLoadBalancer> RdmaHw::CreateLoadBalancer(uint32_t lbMode) {
    return RdmaLoadBalancerFactory::GetInstance().Create(lbMode);
}

Ptr<RdmaReliability> RdmaHw::CreateReliability(uint32_t relMode) {
    return RdmaReliabilityFactory::GetInstance().Create(relMode);
}

void RdmaHw::CalculateCnpFraction(Ptr<RdmaQueuePair> qp) {
    double cnp_fraction = (double)qp->Mlx().m_temp_recv_cnp / qp->Mlx().m_temp_recv_ack;
    qp->Mlx().m_temp_recv_cnp = 0;
    qp->Mlx().m_temp_recv_ack = 0;
    std::cout << "[RDMAHW_DCQCN] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
    << " cnp_fraction=" << cnp_fraction << std::endl;
    Simulator::Schedule(MicroSeconds(10), &RdmaHw::CalculateCnpFraction, this, qp);
}

int RdmaHw::ReceiveRfp(Ptr<Packet> p, CustomHeader& ch) {
    Ptr<RdmaQueuePair> qp = GetQp(ch.sip, ch.rfp.fid, ch.rfp.qIndex);
    if (qp == NULL) {
        return 0;
    }
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    uint64_t line_rate = m_nic[nic_idx].dev->GetDataRate().GetBitRate();
    uint64_t mybdp = line_rate * minrtt * 1e-9;
    double target_queue_time = m_fpcc_queue_len_offset_ratio2BDP * minrtt * 1e-9;
    double past_inject_rate = qp->Fpcc().m_targetRate[0].GetBitRate();  // Legacy path 0
    // *1.048 because packets' average payload size is 1000, and the header size is 48. The snd_una only calculates the payload.
    double new_eject_rate = ch.rfp.delta_nout * 8 * 1.048 / (m_fpcc_ratio_basertt2updateinterval * minrtt * 1e-9);
    if (qp->Fpcc().N_out_now == 0) {
        qp->Fpcc().m_eject_rate[0] = new_eject_rate;  // Legacy path 0
        qp->Fpcc().m_current_queue_offset[0] = m_fpcc_queue_len_offset_ratio2BDP * mybdp;  // Legacy path 0
    } else{
        qp->Fpcc().m_eject_rate[0] = EWMA_ALPHA * new_eject_rate + (1 - EWMA_ALPHA) * qp->Fpcc().m_eject_rate[0];  // Legacy path 0
    }
    qp->Fpcc().N_out_now += ch.rfp.delta_nout;
    uint64_t inflight_data = (qp->snd_nxt - qp->Fpcc().N_out_now) * 8 * 1.048;
    double queueing_data = (double)inflight_data - qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9;  // Legacy path 0
    if (queueing_data <= target_queue_time * qp->Fpcc().m_eject_rate[0]) {  // Legacy path 0
        qp->Fpcc().m_current_queue_offset[0] += 5 * 1048 * 8;  // Legacy path 0
    } else {
        qp->Fpcc().m_current_queue_offset[0] *= (target_queue_time * qp->Fpcc().m_eject_rate[0] / queueing_data);  // Legacy path 0
    }
    double exceed_data = (double)inflight_data - qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9 - qp->Fpcc().m_current_queue_offset[0];  // Legacy path 0
    double delta_rate = m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
    double new_rate;
    if (m_fpcc_use_injection_rate){
        new_rate = past_inject_rate - delta_rate;
    } else {
        new_rate = qp->Fpcc().m_eject_rate[0] - delta_rate;  // Legacy path 0
    }
    qp->Fpcc().m_delta_rate = delta_rate;
    qp->Fpcc().m_targetRate[0] = new_rate > m_fpcc_least_rate ? (new_rate > line_rate ? line_rate : new_rate) : m_fpcc_least_rate;  // Legacy path 0
    ChangeRate(qp, qp->Fpcc().m_targetRate[0]);  // Legacy path 0
    if (m_printFpcc) {
        std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " snd_nxt=" << qp->snd_nxt << " snd_una=" << qp->snd_una << " snd_una_pre=" << qp->snd_una_pre << " base_rtt=" << minrtt
        << " expected_q0=" << qp->Fpcc().m_current_queue_offset[0] << "bit"  // Legacy path 0
        << " avg_Re=" << qp->Fpcc().m_eject_rate[0]*1e-9 << "Gbps"  // Legacy path 0
        << " real_Re= " << new_eject_rate*1e-9 << "Gbps"
        << " inflight_data=" << inflight_data << "bit"
        << " exceed_data= " << exceed_data << "bit"
        << " delta_rate=" << delta_rate * 1e-9 << "Gbps"
        << " TargetRate=" << qp->Fpcc().m_targetRate[0].GetBitRate()*1e-9 << "Gbps"  // Legacy path 0
        << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps for " << *qp << std::endl;
    }
    qp->snd_una_pre = qp->snd_una;
    qp->Fpcc().inject_rate_2_period_ago[0] = qp->Fpcc().inject_rate_2_period_ago[1];
    qp->Fpcc().inject_rate_2_period_ago[1] = past_inject_rate;
    qp->Fpcc().inflight_data_2_period_ago[0] = qp->Fpcc().inflight_data_2_period_ago[1];
    qp->Fpcc().inflight_data_2_period_ago[1] = qp->Fpcc().inflight_data_2_period_ago[2];
    qp->Fpcc().inflight_data_2_period_ago[2] = inflight_data;
    return 0;
}

int RdmaHw::Receive(Ptr<Packet> p, CustomHeader& ch) {
    if (ch.l3Prot == 0x11) { // UDP
        ReceiveUdp(p, ch);
    } else if (ch.l3Prot == 0xFF) { // CNP
        ReceiveCnp(p, ch);
    } else if (ch.l3Prot == 0xFD) { // NACK
        ReceiveAck(p, ch);
    } else if (ch.l3Prot == 0xFC) { // ACK
        ReceiveAck(p, ch);
    } else if (ch.l3Prot == 0xFA) { // RFP
        ReceiveRfp(p, ch);
    }
    return 0;
}

int RdmaHw::ReceiverCheckSeq(uint32_t seq, Ptr<RdmaRxQueuePair> q,
                             uint32_t size) {
    uint32_t expected = q->ReceiverNextExpectedSeq;

    if (!q->m_ooo_enabled) {
        // Legacy in-order path
        if (seq == expected) {
            q->ReceiverNextExpectedSeq = expected + size;
            if (!m_jobSegmentCompleteCallback.IsNull() &&
                q->ReceiverNextExpectedSeq > expected) {
                uint32_t srcid =
                    ((Ipv4Address(q->dip).Get()) >> 8) & 0xffff;
                uint32_t dstid =
                    ((Ipv4Address(q->sip).Get()) >> 8) & 0xffff;
                m_jobSegmentCompleteCallback(
                    srcid, dstid, q->dport, q->sport, q->m_ecn_source.qIndex,
                    q->ReceiverNextExpectedSeq);
            }
            if (q->ReceiverNextExpectedSeq >= q->m_milestone_rx) {
                q->m_milestone_rx += m_ack_interval;
                return 1; // Generate ACK
            } else if (q->ReceiverNextExpectedSeq % m_chunk == 0) {
                return 1;
            } else {
                return 5;
            }
        } else if (seq > expected) {
            // Generate NACK
            if (Simulator::Now() >= q->m_nackTimer || q->m_lastNACK != expected) {
                q->m_nackTimer = Simulator::Now() + MicroSeconds(m_nack_interval);
                q->m_lastNACK = expected;
                if (m_backto0) {
                    q->ReceiverNextExpectedSeq =
                        q->ReceiverNextExpectedSeq / m_chunk * m_chunk;
                }
                return 2;
            } else
                return 4;
        } else {
            // Duplicate.
            return 3;
        }
    }

    // === OOO receiving path ===

    // 1. Duplicate: seq already consumed (before expected)
    if (seq < expected) {
        if (m_rx_reliability_mode == 1 || IsPacketTimerReliability(m_ooo_retx_mode)) {
            // The data ACK may have been lost. Re-ACK the retransmitted PSN so
            // sender-side RTO recovery can terminate.
            q->m_lastReceivedSeq = seq;
            return 1;
        }
        return 3;
    }

    // 2. Check if within receive window.
    // The OOO receive window and m_rxBitmap are quantized in fixed MTU units
    // (m_mtu bytes per packet), so the reorder distance must be measured in MTUs.
    // Using the just-received packet's payload size as the divisor is wrong for
    // the final (tail) packet, whose payload can be much smaller than the MTU:
    // that inflates the computed distance and can spuriously reject an in-window
    // tail packet, which (with no sender RTO) hangs the flow forever.
    uint32_t mtu = std::max<uint32_t>(1, m_mtu);
    uint32_t pktDistance = (seq - expected) / mtu;
    if (pktDistance >= q->m_ooo_recv_win) {
        // Beyond receive window -> NACK
        if (m_rx_reliability_mode == 1) {
            // The finite-buffer mode reports every dropped packet and NAKs
            // that packet's own sequence number in ReceiveUdp().
            return 2;
        }
        if (Simulator::Now() >= q->m_nackTimer || q->m_lastNACK != expected) {
            q->m_nackTimer = Simulator::Now() + MicroSeconds(m_nack_interval);
            q->m_lastNACK = expected;
            return 2; // NACK
        } else {
            return 4; // NACK suppressed
        }
    }

    // 3. Within window - check bitmap for duplicate OOO packet
    if (seq > expected && q->m_rxBitmap.GetBit(seq)) {
        if (m_rx_reliability_mode == 1 || IsPacketTimerReliability(m_ooo_retx_mode)) {
            q->m_lastReceivedSeq = seq;
            return 1;
        }
        return 3; // Duplicate OOO packet
    }

    // 4. In finite-buffer mode, only out-of-order payload consumes the
    // physical NIC reorder buffer. The expected packet is always admitted,
    // even when the buffer is full. Each rejected OOO arrival immediately
    // generates a packet-specific NAK (no NAK suppression).
    Ptr<RdmaRxReliabilitySharedBuffer> sharedBuffer;
    if (m_rx_reliability_mode == 1) {
        uint32_t nicIdx = GetNicIdxOfRxQp(q);
        NS_ASSERT_MSG(nicIdx < m_nic.size() && m_nic[nicIdx].rxReliability,
                      "Shared RX reliability is not initialized for the NIC");
        sharedBuffer = m_nic[nicIdx].rxReliability;
        if (seq > expected && !sharedBuffer->TryBuffer(q, seq, size)) {
            return 2;
        }
    }

    // 5. Accept packet: mark in bitmap
    q->m_rxBitmap.SetBit(seq);
    q->m_lastReceivedSeq = seq;

    // 6. Try to advance ReceiverNextExpectedSeq
    uint64_t newBase = q->m_rxBitmap.AdvanceBase();
    q->ReceiverNextExpectedSeq = (uint32_t)newBase;
    if (sharedBuffer && newBase > expected) {
        sharedBuffer->ReleaseDelivered(q, newBase);
    }
    if (!m_jobSegmentCompleteCallback.IsNull() && newBase > expected) {
        uint32_t srcid = ((Ipv4Address(q->dip).Get()) >> 8) & 0xffff;
        uint32_t dstid = ((Ipv4Address(q->sip).Get()) >> 8) & 0xffff;
        m_jobSegmentCompleteCallback(srcid, dstid, q->dport, q->sport,
                                     q->m_ecn_source.qIndex, newBase);
    }

#if OOO_RECV_DETAIL_TRACE
    if (Simulator::Now().GetTimeStep() >= OOO_DEBUG_START_NS &&
        Simulator::Now().GetTimeStep() <= OOO_DEBUG_END_NS &&
        m_node->GetId() == 12) {
        uint16_t flow_srcid = ((Ipv4Address(q->dip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(q->sip).Get()) >> 8) & 0xffff;
        if (flow_srcid == 8 && flow_dstid == 12) {
            std::cout << "[OOO_RECV_DETAIL] " << Simulator::Now().GetTimeStep()
                      << " Node" << m_node->GetId()
                      << " flow=" << flow_srcid << "->" << flow_dstid
                      << " seq=" << seq
                      << " expectedBefore=" << expected
                      << " expectedAfter=" << q->ReceiverNextExpectedSeq
                      << " distance=" << pktDistance
                      << " degree=" << q->m_rxBitmap.GetHighestSetBitIndex()
                      << std::endl;
        }
    }
#endif

    if (m_printOoo) {
        uint32_t oooDegree = q->m_rxBitmap.GetHighestSetBitIndex();
        uint32_t bufferedPkts = q->m_rxBitmap.CountSetBits();
        q->m_oooDegreeSum += oooDegree;
        q->m_oooDegreeSamples++;
        if (oooDegree > q->m_oooMaxDegree) {
            q->m_oooMaxDegree = oooDegree;
        }
        if (bufferedPkts > q->m_oooMaxBufferPkts) {
            q->m_oooMaxBufferPkts = bufferedPkts;
        }
        uint64_t now = Simulator::Now().GetNanoSeconds();
        if (now - q->m_oooLastPrintTime >= OOO_PRINT_INTERVAL_NS) {
            double avgOooDegree =
                q->m_oooDegreeSamples == 0
                    ? 0.0
                    : (double)q->m_oooDegreeSum / q->m_oooDegreeSamples;
            std::cout << "[RECV_OOO] " << Simulator::Now().GetTimeStep()
                      << " Node" << m_node->GetId()
                      << " OOO: QP (sip, sport, qpgroup, dip, dport): ("
                      << Ipv4Address(q->sip) << ", " << q->sport << ", "
                      << q->m_ecn_source.qIndex << ", " << Ipv4Address(q->dip)
                      << ", " << q->dport << ") max_ooo_degree="
                      << q->m_oooMaxDegree << "pkts"
                      << " max_recv_buffer=" << q->m_oooMaxBufferPkts
                      << "pkts"
                      << " avg_ooo_degree=" << avgOooDegree << "pkts"
                      << " ooo_degree_samples=" << q->m_oooDegreeSamples
                      << std::endl;
            q->m_oooMaxDegree = 0;
            q->m_oooMaxBufferPkts = 0;
            q->m_oooDegreeSum = 0;
            q->m_oooDegreeSamples = 0;
            q->m_oooLastPrintTime = now;
        }
    }

    // 6. OOO mode: always generate ACK for every accepted packet
    return 1;
}
void RdmaHw::AddHeader(Ptr<Packet> p, uint16_t protocolNumber) {
    PppHeader ppp;
    ppp.SetProtocol(EtherToPpp(protocolNumber));
    p->AddHeader(ppp);
}
uint16_t RdmaHw::EtherToPpp(uint16_t proto) {
    switch (proto) {
    case 0x0800:
        return 0x0021; // IPv4
    case 0x86DD:
        return 0x0057; // IPv6
    default:
        NS_ASSERT_MSG(false, "PPP Protocol number not defined!");
    }
    return 0;
}

void RdmaHw::RecoverQueue(Ptr<RdmaQueuePair> qp) { qp->snd_nxt = qp->snd_una; }

void RdmaHw::QpComplete(Ptr<RdmaQueuePair> qp) {
    NS_ASSERT(!m_qpCompleteCallback.IsNull());
    if (qp->m_reliability) {
        qp->m_reliability->OnFlowComplete(qp);
        if (qp->m_loadBalancer) qp->m_loadBalancer->OnFlowComplete(qp);
    }
    if (qp->m_ccAlgorithm) {
        qp->m_ccAlgorithm->OnFlowComplete(qp);
    }
    if (m_cc_mode == CC_MODE_DCQCN) {
        // Cancel per-path timers
        for (uint8_t i = 0; i < qp->m_num_paths; i++) {
            Simulator::Cancel(qp->Mlx().m_eventUpdateAlpha[i]);
            Simulator::Cancel(qp->Mlx().m_eventDecreaseRate[i]);
            Simulator::Cancel(qp->Mlx().m_rpTimer[i]);
        }
    }

    if (m_cc_mode == 15) {
        Simulator::Cancel(qp->Mcc().m_eventCalculateACK);
        Simulator::Cancel(qp->Mcc().m_eventResumeSend);
    }

    if (m_cc_mode == CC_MODE_FILLPIPE){
		// std::cout << Simulator::Now().GetTimeStep() << "FillPipeCC " << *qp <<" Complete" << std::endl;
        // Cancel per-path FPCC timers
        for (uint8_t i = 0; i < qp->m_num_paths; i++) {
            Simulator::Cancel(qp->Fpcc().m_eventCalculateFPCCTargetRate[i]);
        }
    }

    if (qp->GetEarlyStop() && qp->EarlyStop().m_early_stop_event.IsRunning()) {
        Simulator::Cancel(qp->EarlyStop().m_early_stop_event);
    }

    // This callback will log info
    // It may also delete the rxQp on the receiver
    m_qpCompleteCallback(qp);

    qp->m_notifyAppFinish();

    // delete the qp
    DeleteQueuePair(qp);
}

void RdmaHw::SetLinkDown(Ptr<QbbNetDevice> dev) {
    printf("RdmaHw: node:%u a link down\n", m_node->GetId());
}

void RdmaHw::AddTableEntry(Ipv4Address& dstAddr, uint32_t intf_idx) {
    uint32_t dip = dstAddr.Get();
    m_rtTable[dip].push_back(intf_idx);
}

void RdmaHw::SetPairRtt(uint32_t sid, uint32_t did, uint64_t rtt) {
    m_pairRtt[sid][did] = rtt;
}

uint32_t RdmaHw::NodeIdFromIp(Ipv4Address ip) {
    uint32_t raw = ip.Get();
    uint32_t hi = (raw >> 16) & 0xff;
    uint32_t lo = (raw >> 8) & 0xff;
    return hi * 256 + lo;
}

uint64_t RdmaHw::IdealControllerKey(uint32_t src, uint32_t dst,
                                    uint8_t path_id) {
    return ((uint64_t)src << 32) | ((uint64_t)dst << 16) |
           (uint64_t)path_id;
}

void RdmaHw::LoadIdealControllerWindowFile() {
    if (m_idealControllerWindowLoaded) {
        return;
    }
    m_idealControllerWindowLoaded = true;
    m_idealControllerPathWindows.clear();
    m_idealControllerPathRates.clear();

    if (m_idealControllerWindowFile.empty()) {
        return;
    }

    std::ifstream in(m_idealControllerWindowFile.c_str());
    NS_ABORT_MSG_IF(!in.is_open(),
                    "Cannot open IDEAL_CONTROLLER_WINDOW_FILE: "
                        << m_idealControllerWindowFile);

    std::string line;
    uint32_t line_no = 0;
    while (std::getline(in, line)) {
        line_no++;
        size_t first = line.find_first_not_of(" \t\r\n");
        if (first == std::string::npos || line[first] == '#') {
            continue;
        }
        size_t comment = line.find('#');
        if (comment != std::string::npos) {
            line = line.substr(0, comment);
        }

        std::istringstream iss(line);
        std::vector<uint64_t> fields;
        uint64_t value = 0;
        while (iss >> value) {
            fields.push_back(value);
        }
        NS_ABORT_MSG_IF(fields.size() < 4,
                        "Bad ideal-controller line "
                            << line_no << " in "
                            << m_idealControllerWindowFile
                            << ": expected src dst path_id ... window_bytes [rate_bps]");

        uint32_t src = (uint32_t)fields[0];
        uint32_t dst = (uint32_t)fields[1];
        uint8_t path_id = (uint8_t)fields[2];
        uint32_t win = (uint32_t)((fields.size() >= 9) ? fields[8] : fields.back());
        m_idealControllerPathWindows[IdealControllerKey(src, dst, path_id)] =
            win;
        if (fields.size() >= 10) {
            m_idealControllerPathRates[IdealControllerKey(src, dst, path_id)] =
                fields[9];
        }
    }
    NS_ABORT_MSG_IF(m_idealControllerPathWindows.empty(),
                    "Empty IDEAL_CONTROLLER_WINDOW_FILE: "
                        << m_idealControllerWindowFile);
}

bool RdmaHw::ApplyIdealControllerWindows(Ptr<RdmaQueuePair> qp) {
    LoadIdealControllerWindowFile();
    if (m_idealControllerPathWindows.empty()) {
        return false;
    }

    uint32_t src = NodeIdFromIp(qp->sip);
    uint32_t dst = NodeIdFromIp(qp->dip);
    uint64_t total_win = 0;
    uint64_t total_rate_bps = 0;
    for (uint8_t path_id = 0; path_id < qp->m_num_paths; path_id++) {
        auto it = m_idealControllerPathWindows.find(
            IdealControllerKey(src, dst, path_id));
        NS_ABORT_MSG_IF(it == m_idealControllerPathWindows.end(),
                        "Missing ideal-controller window for flow "
                            << src << "->" << dst
                            << " path " << (uint32_t)path_id
                            << " in " << m_idealControllerWindowFile);
        qp->m_win_per_path[path_id] = it->second;
        total_win += it->second;

        auto rate_it = m_idealControllerPathRates.find(
            IdealControllerKey(src, dst, path_id));
        if (rate_it != m_idealControllerPathRates.end()) {
            total_rate_bps += rate_it->second;
        }
    }
    qp->m_win = (uint32_t)std::max<uint64_t>(1, total_win);
    qp->m_mp_window_mode = MP_WINDOW_MODE_PER_PATH;
    if (total_rate_bps > 0) {
        qp->m_rate = DataRate(total_rate_bps);
    }

    if (m_printRate) {
        std::cout << "[IDEAL_CONTROLLER] " << Simulator::Now().GetTimeStep()
                  << " Node" << m_node->GetId()
                  << " flow=" << src << "->" << dst
                  << " totalWinB=" << qp->m_win
                  << " rateGbps=" << qp->m_rate.GetBitRate() * 1e-9;
        for (uint8_t path_id = 0; path_id < qp->m_num_paths; path_id++) {
            std::cout << " p" << (uint32_t)path_id
                      << "=" << qp->m_win_per_path[path_id];
        }
        std::cout << std::endl;
    }
    return true;
}

void RdmaHw::ClearTable() { m_rtTable.clear(); }

void RdmaHw::RedistributeQp() {
    // clear old qpGrp
    for (uint32_t i = 0; i < m_nic.size(); i++) {
        if (m_nic[i].dev == NULL)
            continue;
        m_nic[i].qpGrp->Clear();
    }

    // redistribute qp
    for (auto& it : m_qpMap) {
        Ptr<RdmaQueuePair> qp = it.second;
        uint32_t nic_idx = GetNicIdxOfQp(qp);
        m_nic[nic_idx].qpGrp->AddQp(qp);
        // Notify Nic
        m_nic[nic_idx].dev->ReassignedQp(qp);
    }
}

uint64_t RdmaHw::FindNextUnsentSeq(Ptr<RdmaQueuePair> qp, uint64_t start_seq) const {
    uint64_t seq = start_seq - (start_seq % m_mtu);
    uint64_t send_limit = qp->GetSendLimit();
    while (seq < send_limit) {
        if (qp->m_ooo_sent_seq.find(seq) == qp->m_ooo_sent_seq.end() &&
            !qp->m_sndBitmap.GetBit(seq)) {
            return seq;
        }
        seq += m_mtu;
    }
    return send_limit;
}

uint64_t RdmaHw::SelectOooSendSeq(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    uint64_t base_seq = FindNextUnsentSeq(qp, qp->snd_nxt);
#if OOO_SEND_TRACE
    auto traceOooSend = [&](const char* reason, uint64_t selected,
                            uint64_t skip_pkts) {
        if (Simulator::Now().GetTimeStep() < OOO_DEBUG_START_NS ||
            Simulator::Now().GetTimeStep() > OOO_DEBUG_END_NS ||
            qp->m_pg != 3) {
            return;
        }
        uint16_t flow_srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        if (flow_srcid != 7 || flow_dstid != 11) {
            return;
        }
        double path_delay = path_id < 16 ? qp->m_ooo_dq_trace[path_id] : 0.0;
        double min_delay = path_id < 16 ? qp->m_ooo_dq_min_trace[path_id] : 0.0;
        double delay_gap = path_delay - min_delay;
        std::cout << "[OOO_SEND_TRACE] " << Simulator::Now().GetTimeStep()
                  << " Node" << m_node->GetId()
                  << " flow=" << flow_srcid << "->" << flow_dstid
                  << " path=" << (int)path_id
                  << " reason=" << reason
                  << " baseSeq=" << base_seq
                  << " selectedSeq=" << selected
                  << " skipPkts=" << skip_pkts
                  << " sampled=" << (path_id < 16 ? qp->m_ooo_dq_sampled[path_id] : false)
                  << " stable=" << (path_id < 16 ? qp->m_ooo_dq_good_rtts[path_id] : 0)
                  << " qdelayNs=" << path_delay * 1e9
                  << " minNs=" << min_delay * 1e9
                  << " gapNs=" << delay_gap * 1e9
                  << " thresholdNs=" << m_ooo_send_threshold * 1e9
                  << " pathInflightB=" << (path_id < qp->m_num_paths ? qp->GetInflightOnPath(path_id) : 0)
                  << " pathWinB=" << (path_id < qp->m_num_paths ? qp->GetPathWindow(path_id) : 0)
                  << std::endl;
    };
#endif
    bool has_delay_source =
        qp->HasFpcc() || (m_falcon_ooo_send_enabled && qp->HasFalcon());
    if (!qp->m_ooo_enabled || qp->m_ooo_send_mode == 0 ||
        qp->m_ooo_retx_mode == 0 || !has_delay_source ||
        path_id >= qp->m_num_paths || base_seq >= qp->GetSendLimit()) {
#if OOO_SEND_TRACE
        traceOooSend("disabled", base_seq, 0);
#endif
        return base_seq;
    }

    if (!qp->m_ooo_dq_sampled[path_id]) {
#if OOO_SEND_TRACE
        traceOooSend("path_not_sampled", base_seq, 0);
#endif
        return base_seq;
    }
    if (m_path_probe_based_ooo_send &&
        qp->m_ooo_dq_good_rtts[path_id] < m_ooo_send_stable_rtt_count) {
#if OOO_SEND_TRACE
        traceOooSend("path_not_stable", base_seq, 0);
#endif
        return base_seq;
    }

    double path_delay = qp->m_ooo_dq_ref[path_id];
    double min_delay = qp->m_ooo_dq_min_trace[path_id];
    double delay_gap = path_delay - min_delay;
    if (delay_gap <= m_ooo_send_threshold) {
#if OOO_SEND_TRACE
        traceOooSend("gap_below_threshold", base_seq, 0);
#endif
        return base_seq;
    }

//     bool faster_path_available = false;
//     for (uint8_t i = 0; i < qp->m_num_paths; i++) {
//         if (i == path_id || qp->m_ooo_dq_trace[i] >= path_delay || !qp->IsPathAvailable(i)) {
//             continue;
//         }
//         int64_t remain = static_cast<int64_t>(qp->GetPathWindow(i)) -
//                          static_cast<int64_t>(qp->GetInflightOnPath(i));
//         if (remain > 0) {
//             faster_path_available = true;
//             break;
//         }
//     }
//     if (!faster_path_available) {
// #if OOO_SEND_TRACE
//         traceOooSend("no_faster_open_path", base_seq, 0);
// #endif
//         return base_seq;
//     }

    uint16_t srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = 0;
    auto srcIt = m_pairRtt.find(srcid);
    if (srcIt != m_pairRtt.end()) {
        auto dstIt = srcIt->second.find(dstid);
        if (dstIt != srcIt->second.end()) {
            minrtt = dstIt->second;
        }
    }
    if (minrtt == 0) {
        auto dstIt = m_pairRtt.find(dstid);
        if (dstIt != m_pairRtt.end()) {
            auto srcBackIt = dstIt->second.find(srcid);
            if (srcBackIt != dstIt->second.end()) {
                minrtt = srcBackIt->second;
            }
        }
    }
    if (minrtt == 0) {
        minrtt = qp->m_baseRtt > 0 ? qp->m_baseRtt : m_fpcc_base_rtt;
    }
    double skip_bytes = 0.0;
    uint64_t skip_pkts = 0;
    bool faster_sampled_path = false;
    for (uint8_t i = 0; i < qp->m_num_paths; i++) {
        if (i == path_id) {
            continue;
        }
        if (!qp->m_ooo_dq_sampled[i]) {
            continue;
        }
        if (m_path_probe_based_ooo_send &&
            qp->m_ooo_dq_good_rtts[i] < m_ooo_send_stable_rtt_count) {
            continue;
        }
        double dq_gap = path_delay - qp->m_ooo_dq_ref[i];
        if (dq_gap <= 0.0) {
            continue;
        }
        faster_sampled_path = true;
        skip_bytes +=
            (double)qp->m_win_per_path[i] /
            (minrtt * 1e-9 + qp->m_ooo_dq_ref[i]) * dq_gap;
    }
    if (!faster_sampled_path) {
#if OOO_SEND_TRACE
        traceOooSend("no_faster_sampled_path", base_seq, 0);
#endif
        return base_seq;
    }
    // Preserve fractional-packet contributions across logical paths.  When
    // several logical paths share one fast physical path, truncating every
    // term independently systematically underestimates the required skip.
    skip_pkts = (uint64_t)(skip_bytes / m_mtu);
    if (skip_pkts == 0) {
#if OOO_SEND_TRACE
        traceOooSend("skip_zero", base_seq, 0);
#endif
        return base_seq;
    }
    skip_pkts = std::min<uint64_t>(skip_pkts, m_ooo_send_max_skip_pkts);

    uint64_t candidate = base_seq + skip_pkts * m_mtu;
    uint64_t send_limit = qp->GetSendLimit();
    uint64_t max_seq =
        send_limit > 0 ? ((send_limit - 1) / m_mtu) * m_mtu : 0;
    if (m_ooo_recv_win > 1) {
        uint64_t win_max = qp->snd_una + (uint64_t)(m_ooo_recv_win - 1) * m_mtu;
        max_seq = std::min(max_seq, win_max);
    }
    if (candidate > max_seq) {
        candidate = max_seq;
    }

    uint64_t selected = base_seq;
    uint64_t search_max =
        std::min(max_seq, base_seq + (uint64_t)m_ooo_send_max_skip_pkts * m_mtu);
    for (uint64_t seq = candidate; seq <= search_max; seq += m_mtu) {
        if (qp->m_ooo_sent_seq.find(seq) == qp->m_ooo_sent_seq.end() &&
            !qp->m_sndBitmap.GetBit(seq)) {
            selected = seq;
            break;
        }
    }
    if (selected == base_seq && m_ooo_send_candidate_backfill &&
        candidate > base_seq) {
        for (uint64_t seq = candidate - m_mtu; seq > base_seq; seq -= m_mtu) {
            if (qp->m_ooo_sent_seq.find(seq) == qp->m_ooo_sent_seq.end() &&
                !qp->m_sndBitmap.GetBit(seq)) {
                selected = seq;
                break;
            }
        }
    }
    if (selected == base_seq) {
#if OOO_SEND_TRACE
        traceOooSend("no_candidate", base_seq, skip_pkts);
#endif
        return base_seq;
    }
#if OOO_SEND_TRACE
    traceOooSend("skip", selected, skip_pkts);
    if (Simulator::Now().GetTimeStep() >= OOO_DEBUG_START_NS &&
        Simulator::Now().GetTimeStep() <= OOO_DEBUG_END_NS &&
        qp->m_pg == 3) {
        uint16_t flow_srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        if (flow_srcid == 8 && flow_dstid == 12) {
            std::cout << "[OOO_PATH_STATE] " << Simulator::Now().GetTimeStep()
                      << " Node" << m_node->GetId()
                      << " flow=" << flow_srcid << "->" << flow_dstid
                      << " chosenPath=" << (int)path_id
                      << " baseSeq=" << base_seq
                      << " selectedSeq=" << selected
                      << " skipPkts=" << skip_pkts;
            for (uint8_t i = 0; i < qp->m_num_paths; i++) {
                uint64_t win = qp->GetPathWindow(i);
                uint64_t inflight = qp->GetInflightOnPath(i);
                int64_t remain = static_cast<int64_t>(win) - static_cast<int64_t>(inflight);
                std::cout << " p" << (int)i
                          << "{dqNs=" << qp->m_ooo_dq_trace[i] * 1e9
                          << ",remain=" << remain
                          << ",win=" << win
                          << ",inflight=" << inflight
                          << ",avail=" << qp->IsPathAvailable(i)
                          << "}";
            }
            std::cout << std::endl;
        }
    }
#endif
    if (m_printOooSendSkip) {
        uint16_t flow_srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        if ((m_oooSendSkipTraceSrc == std::numeric_limits<uint32_t>::max() ||
             flow_srcid == m_oooSendSkipTraceSrc) &&
            (m_oooSendSkipTraceDst == std::numeric_limits<uint32_t>::max() ||
             flow_dstid == m_oooSendSkipTraceDst)) {
            std::cout << "[OOO_SEND_SKIP] " << Simulator::Now().GetTimeStep()
                      << " Node" << m_node->GetId()
                      << " flow=" << flow_srcid << "->" << flow_dstid
                      << " path=" << (int)path_id
                      << " skipPkts=" << (selected - base_seq) / m_mtu
                      << " targetPkts=" << skip_pkts
                      << std::endl;
        }
    }
#if OOO_SEND_DEBUG
    if (selected != base_seq &&
        Simulator::Now().GetTimeStep() >= OOO_DEBUG_START_NS &&
        Simulator::Now().GetTimeStep() <= OOO_DEBUG_END_NS &&
        qp->m_pg == 3) {
        uint16_t flow_srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        std::cout << "[OOO_SEND_DECISION] " << Simulator::Now().GetTimeStep()
                  << " Node" << m_node->GetId()
                  << " flow=" << flow_srcid << "->" << flow_dstid
                  << " path=" << (int)path_id
                  << " baseSeq=" << base_seq
                  << " sendSeq=" << selected
                  << " skipPkts=" << (selected - base_seq) / m_mtu
                  << " targetPkts=" << skip_pkts
                  << " gapNs=" << delay_gap * 1e9
                  << " qdelayNs=" << path_delay * 1e9
                  << " minNs=" << min_delay * 1e9
                  << " stable=" << qp->m_ooo_dq_good_rtts[path_id]
                  << std::endl;
    }
#endif
    return selected;
}

Ptr<Packet> RdmaHw::GetNxtPacket(Ptr<RdmaQueuePair> qp) {
    if (qp->m_loadBalancer && !qp->m_loadBalancer->CanSend(qp)) return NULL;
    if (!qp->HasEqdsCredit()) return NULL;
    uint64_t send_limit = qp->GetSendLimit();
    bool has_pending_retransmission = qp->HasPendingRetransmission();
    if (!has_pending_retransmission && qp->m_reliability &&
        qp->m_reliability->BlocksNewData()) return NULL;
    // Skip already-ACKed packets during retransmission
    if (qp->m_reliability && !has_pending_retransmission) {
        while (qp->snd_nxt < send_limit &&
               !qp->m_reliability->ShouldRetransmit(qp, qp->snd_nxt)) {
            qp->snd_nxt += m_mtu;
        }
        if (qp->snd_nxt > send_limit) {
            qp->snd_nxt = send_limit;
        }
        if (qp->GetBytesLeft() == 0) {
            if (qp->IsFpccAppLimitedByJobGate()) {
                qp->EnterFpccApplicationLimited();
            }
            return NULL;
        }
    } else if (!qp->m_reliability && qp->m_ooo_enabled &&
               qp->m_ooo_retx_mode == 1) {
        // Legacy selective repeat
        while (qp->snd_nxt < send_limit &&
               qp->m_sndBitmap.GetBit(qp->snd_nxt)) {
            qp->snd_nxt += m_mtu;
        }
        if (qp->snd_nxt > send_limit) {
            qp->snd_nxt = send_limit;
        }
        if (qp->GetBytesLeft() == 0) {
            if (qp->IsFpccAppLimitedByJobGate()) {
                qp->EnterFpccApplicationLimited();
            }
            return NULL;
        }
    }

    // Normal data has priority over ssprobe BW-probe packets inside a QP.
    // Only fall back to a synthetic BW-probe when this QP cannot send a real
    // data packet now (window-bound or pacing-bound).  A probe-ACK data credit
    // is real data and bypasses the usual window/pacing wait.
    bool has_bw_probe_data_credit = qp->HasBwProbeDataCredit();
    bool normal_window_ready = has_pending_retransmission ||
                               !qp->IsWinBound() ||
                               has_bw_probe_data_credit;
    bool normal_pacing_ready =
        has_bw_probe_data_credit ||
        qp->m_nextAvail.GetTimeStep() <= Simulator::Now().GetTimeStep();
    if (!normal_window_ready || !normal_pacing_ready) {
        if ((m_fpcc_ssprobe || m_fpcc_probe_rampup) &&
            qp->HasBwProbeToSend()) {
            uint8_t bw_probe_path = 0;
            if (SelectBwProbePath(qp, bw_probe_path)) {
                return GetBwProbePacket(qp, bw_probe_path);
            }
        }
        return NULL;
    }

    // Multipath: Select path and encode in ipid
    uint8_t path_id = 0;
    uint64_t send_seq = 0;
    bool is_retransmission = false;
    Ipv4Header ipHeader;
    ipHeader.SetSource(qp->sip);
    ipHeader.SetDestination(qp->dip);
    ipHeader.SetProtocol(0x11);
    ipHeader.SetTtl(64);
    ipHeader.SetTos(0);
    // if (qp->m_multipath_enabled) {
        int bw_probe_credit_path = qp->GetBwProbeDataCreditPath();
        bool use_bw_probe_credit =
            !has_pending_retransmission && bw_probe_credit_path >= 0;
        // Path selection based on configured algorithm
        if (has_pending_retransmission) {
            if (!qp->m_reliability->TakePendingRetransmission(
                    qp, send_seq, path_id)) {
                return NULL;
            }
            is_retransmission = true;
            if (m_mprdma_paper_scheduler && qp->m_multipath_path_selection == LB_MODE_MPRDMA)
                path_id = StaticCast<RdmaLoadBalancerMprdma>(qp->m_loadBalancer)->RecoveryPath(qp, path_id);
            if (qp->m_cc_mode == CC_MODE_EQDS && qp->m_multipath_enabled)
                path_id = qp->m_loadBalancer->SelectPath(qp);
        } else if (use_bw_probe_credit) {
            path_id = (uint8_t)bw_probe_credit_path;
            qp->m_rr_counter = (path_id + 1) % qp->m_num_paths;
        } else if (!qp->m_multipath_enabled) {
            // SinglePathOnly is a per-QP override.  Do not let a globally
            // configured multipath load balancer (notably REPS, whose entropy
            // values span 0..15 independently of m_num_paths) turn this QP
            // back into a packet-spraying flow.
            path_id = 0;
        } else if (qp->m_loadBalancer) {
            path_id = qp->m_loadBalancer->SelectPath(qp);
        } else {
            // error handling: no load balancer instance for multipath QP
            NS_ABORT_MSG("Multipath QP has no load balancer instance");
        }
    // } else {
    //     // Legacy single-path
    //     ipHeader.SetIdentification(qp->m_ipid);
    // }

    if (!is_retransmission) {
        send_seq = SelectOooSendSeq(qp, path_id);
    }
    if (send_seq >= send_limit) {
        if (qp->IsFpccAppLimitedByJobGate()) {
            qp->EnterFpccApplicationLimited();
        }
        return NULL;
    }
    qp->m_last_pkt_was_bw_probe = false;
    qp->m_last_pkt_used_bw_probe_credit = use_bw_probe_credit;
    // OOO transport: never send a packet that would fall outside the receiver's
    // reorder window. The receiver rejects (and does NOT buffer) any packet whose
    // distance from its in-order expected sequence is >= m_ooo_recv_win packets.
    // The sender's snd_una is a conservative lower bound on the receiver's expected
    // sequence (ACKs only lag it), so bounding the send "spread"
    // (send_seq - snd_una) to the receive window guarantees the packet is
    // acceptable. Without this bound, the shared OOO window -- which subtracts
    // out-of-order-ACKed bytes from inflight -- lets snd_nxt race far ahead of a
    // stalled snd_una under heavy reordering. The overrun packets are rejected,
    // never retransmitted, and pile up as phantom inflight until inflight >= cwnd
    // and the flow deadlocks with snd_una frozen mid-flow.
    if (!is_retransmission && qp->m_ooo_enabled && m_ooo_recv_win > 0) {
        uint64_t window_bytes =
            (uint64_t)m_ooo_recv_win * std::max<uint32_t>(1, m_mtu);
        if (send_seq >= qp->snd_una + window_bytes) {
            // Would overrun the receiver's reorder window; hold until snd_una
            // advances (the oldest in-flight packet is delivered and ACKed).
            if ((m_fpcc_ssprobe || m_fpcc_probe_rampup) &&
                !has_bw_probe_data_credit &&
                qp->HasBwProbeToSend()) {
                uint8_t bw_probe_path = 0;
                if (SelectBwProbePath(qp, bw_probe_path)) {
                    return GetBwProbePacket(qp, bw_probe_path);
                }
            }
            return NULL;
        }
    }
    // Encode: upper 12 bits = seq, lower 4 bits = physical path_id
    uint16_t ipid_seq = qp->m_ipid_per_path[path_id]++;
    uint8_t physical_path_id = path_id;
    if (qp->m_multipath_path_selection == LB_MODE_FALCON) {
        physical_path_id = qp->FalconLb().m_physical_path[path_id];
    }
    uint16_t ipid = (ipid_seq << 4) | physical_path_id;
    ipHeader.SetIdentification(ipid);

    uint32_t payload_size = send_limit - send_seq;
    if (m_mtu < payload_size)
        payload_size = m_mtu;
    uint16_t traceTxSrc = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint16_t traceTxDst = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint64_t traceTxNow = Simulator::Now().GetNanoSeconds();
    if (PRINT_MP_PATH_RATE && m_printOoo && qp->m_multipath_enabled &&
        physical_path_id < 16 &&
        traceTxNow >= OOO_MOTIVATION_TRACE_START_NS &&
        traceTxNow <= OOO_MOTIVATION_TRACE_END_NS &&
        (m_mpPathRateTraceSrc == std::numeric_limits<uint32_t>::max() ||
         traceTxSrc == m_mpPathRateTraceSrc) &&
        (m_mpPathRateTraceDst == std::numeric_limits<uint32_t>::max() ||
         traceTxDst == m_mpPathRateTraceDst)) {
        qp->m_path_tx_bytes[physical_path_id] += payload_size;
        uint64_t now = traceTxNow;
        if (qp->m_path_tx_last_print_time == 0) {
            qp->m_path_tx_last_print_time = now;
            for (uint8_t i = 0; i < qp->m_num_paths && i < 16; i++) {
                qp->m_path_tx_last_bytes[i] = qp->m_path_tx_bytes[i];
            }
        }
        if (now - qp->m_path_tx_last_print_time >= OOO_PRINT_INTERVAL_NS) {
            std::cout << "[MP_PATH_RATE] " << Simulator::Now().GetTimeStep()
                      << " Node" << m_node->GetId()
                      << " QP (sip, sport, qpgroup, dip, dport): ("
                      << Ipv4Address(qp->sip) << ", " << qp->sport << ", "
                      << qp->m_pg << ", " << Ipv4Address(qp->dip)
                      << ", " << qp->dport << ")";
            double interval_s =
                (now - qp->m_path_tx_last_print_time) / 1000000000.0;
            if (interval_s > 0) {
                for (uint8_t i = 0; i < qp->m_num_paths && i < 16; i++) {
                    uint64_t delta =
                        qp->m_path_tx_bytes[i] - qp->m_path_tx_last_bytes[i];
                    double rate_gbps = delta * 8.0 / interval_s / 1e9;
                    std::cout << " p" << (int)i << "=" << rate_gbps
                              << "Gbps";
                    qp->m_path_tx_last_bytes[i] = qp->m_path_tx_bytes[i];
                }
                std::cout << " ccRate=" << qp->m_rate.GetBitRate() * 1e-9
                          << "Gbps totalWinB=" << qp->m_win;
                for (uint8_t i = 0; i < qp->m_num_paths && i < 16; i++) {
                    std::cout << " w" << (int)i << "="
                              << qp->m_win_per_path[i];
                }
            }
            std::cout << std::endl;
            qp->m_path_tx_last_print_time = now;
        }
    }
#if FPCC_PATH_RTT_TRACE
    if (Simulator::Now().GetTimeStep() >= OOO_DEBUG_START_NS &&
        Simulator::Now().GetTimeStep() <= OOO_DEBUG_END_NS &&
        qp->m_pg == 3) {
        uint16_t flow_srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        if (flow_srcid == 8 && flow_dstid == 12) {
            std::cout << "[FPCC_TX_TS] " << Simulator::Now().GetTimeStep()
                      << " Node" << m_node->GetId()
                      << " flow=" << flow_srcid << "->" << flow_dstid
                      << " path=" << (int)physical_path_id
                      << " logicalPath=" << (int)path_id
                      << " seq=" << send_seq
                      << std::endl;
        }
    }
#endif
#if FPCC_REORDER_DEBUG
    if (Simulator::Now().GetTimeStep() >= OOO_DEBUG_START_NS &&
        Simulator::Now().GetTimeStep() <= OOO_DEBUG_END_NS &&
        qp->m_pg == 3) {
        uint16_t flow_srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t flow_dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        std::cout << "[PATH_DELAY_TX] " << Simulator::Now().GetTimeStep()
                  << " Node" << m_node->GetId()
                  << " flow=" << flow_srcid << "->" << flow_dstid
                  << " path=" << (int)physical_path_id
                  << " logicalPath=" << (int)path_id
                  << " sndNxtAfterSelect=" << qp->snd_nxt
                  << " seq=" << send_seq
                  << " isSkip=" << (send_seq != qp->snd_nxt)
                  << std::endl;
    }
#endif
    Ptr<Packet> p = Create<Packet>(payload_size);
    if (qp->m_cc_mode == CC_MODE_EQDS)
        StaticCast<RdmaCongestionControlEqds>(qp->m_ccAlgorithm)->OnDataSent(qp, p, payload_size, is_retransmission);
    bool is_last = send_seq + payload_size >= qp->m_size;
    bool is_path_probe =
        m_path_probe_based_ooo_send && qp->HasFpcc() && qp->m_ooo_enabled &&
        qp->m_ooo_send_mode == 1 && path_id < qp->m_num_paths &&
        qp->Fpcc().m_path_probe_pending[path_id];
    // add SeqTsHeader
    SeqTsHeader seqTs;
    seqTs.SetSeq(send_seq);
    seqTs.SetPG(qp->m_pg);
    if (is_path_probe) {
        seqTs.SetForceTs(true);
        qp->Fpcc().m_path_probe_pending[path_id] = false;
        ipHeader.SetTos(CustomHeader::IPV4_PATH_PROBE);
    }
    p->AddHeader(seqTs);
    // add udp header
    UdpHeader udpHeader;
    udpHeader.SetDestinationPort(qp->dport);
    udpHeader.SetSourcePort(qp->sport);
    p->AddHeader(udpHeader);
    ipHeader.SetPayloadSize(p->GetSize());
    if (is_last && (m_cc_mode == CC_MODE_FILLPIPE || m_cc_mode == CC_MODE_FPCC_COMBINEW)) {
        ipHeader.SetLastPacket(true);
    }

    // Store path_id in bitmap for later retrieval
    // todo: check whether it for the physical path id and path id
    if (qp->m_reliability) {
        uint32_t attemptId =
            qp->m_reliability->OnPacketSent(qp, send_seq, path_id);
        if (IsPacketTimerReliability(qp->m_ooo_retx_mode)) {
            p->AddPacketTag(RdmaDataAttemptTag(attemptId));
        }
    } else {
        NS_ABORT_MSG("Multipath QP has no reliability instance");
    }
    if (qp->m_ooo_enabled) {
        qp->m_ooo_sent_seq.insert(send_seq);
    }

    if (qp->m_loadBalancer) qp->m_loadBalancer->OnPacketSent(qp);
    // Increment per-path sent counter (for FPCC clear_all_past_pkt)
    if (qp->HasFpcc()) {
        qp->Fpcc().m_total_sent[path_id]++;
    }
    if (use_bw_probe_credit && qp->m_bw_probe_data_credit_pkts[path_id] > 0) {
        qp->m_bw_probe_data_credit_pkts[path_id]--;
    }

    p->AddHeader(ipHeader);
    // add ppp header
    PppHeader ppp;
    ppp.SetProtocol(
        0x0021); // EtherToPpp(0x800), see point-to-point-net-device.cc
    p->AddHeader(ppp);
#ifdef PRINT_RTT
    if (send_seq % 1000000 == 0) {
        std::cout << "[RDMAHWRTT] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " GetNxtPackt packet with seq " << send_seq <<  " for " << *qp << std::endl;
    }
#endif
    // update state
    if (!qp->m_ooo_enabled) {
        qp->snd_nxt += payload_size;
    } else {
        while (qp->snd_nxt < send_limit &&
               (qp->m_ooo_sent_seq.find(qp->snd_nxt) != qp->m_ooo_sent_seq.end() ||
                qp->m_sndBitmap.GetBit(qp->snd_nxt))) {
            qp->snd_nxt += m_mtu;
        }
        if (qp->snd_nxt > send_limit) {
            qp->snd_nxt = send_limit;
        }
    }

    if (m_cc_mode == 15) {
        // qp->Mcc().sentbytes += 1048.0;
    }

    // return
    return p;
}

bool RdmaHw::CanSendBwProbeOnPath(Ptr<RdmaQueuePair> qp,
                                  uint8_t path_id) const {
    if (!qp->m_bw_probe_enabled || path_id >= qp->m_num_paths ||
        path_id >= 16) {
        return false;
    }
    uint64_t now = Simulator::Now().GetTimeStep();
    uint64_t path_end = qp->m_bw_probe_path_end_ts[path_id] > 0 ?
        qp->m_bw_probe_path_end_ts[path_id] : qp->m_bw_probe_end_ts;
    if (path_end > 0 && now > path_end) {
        return false;
    }

    uint8_t episode_type = qp->Fpcc().m_bw_probe_episode_type[path_id];
    if (episode_type != FPCC_BW_PROBE_SSPROBE &&
        episode_type != FPCC_BW_PROBE_PRU) {
        return false;
    }
    return qp->m_bw_probe_sent_pkts[path_id] <
           qp->m_bw_probe_budget_pkts[path_id];
}

bool RdmaHw::SelectBwProbePath(Ptr<RdmaQueuePair> qp, uint8_t& path_id) {
    if (!qp->HasBwProbeToSend()) {
        return false;
    }
    uint8_t n = std::min<uint8_t>(qp->m_num_paths, 16);
    for (uint8_t k = 0; k < n; k++) {
        uint8_t candidate = (qp->m_rr_counter + k) % n;
        if (CanSendBwProbeOnPath(qp, candidate)) {
            qp->m_rr_counter = (candidate + 1) % n;
            path_id = candidate;
            return true;
        }
    }
    return false;
}

Ptr<Packet> RdmaHw::GetBwProbePacket(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    Ipv4Header ipHeader;
    ipHeader.SetSource(qp->sip);
    ipHeader.SetDestination(qp->dip);
    ipHeader.SetProtocol(0x11);
    ipHeader.SetTtl(64);
    ipHeader.SetTos(CustomHeader::IPV4_BW_PROBE);

    uint8_t physical_path_id = path_id;
    if (qp->m_multipath_path_selection == LB_MODE_FALCON) {
        physical_path_id = qp->FalconLb().m_physical_path[path_id];
    }
    uint16_t ipid_seq = qp->m_ipid_per_path[path_id]++;
    uint16_t ipid = (ipid_seq << 4) | physical_path_id;
    ipHeader.SetIdentification(ipid);

    Ptr<Packet> p = Create<Packet>(m_mtu);
    SeqTsHeader seqTs;
    seqTs.SetSeq(0);
    seqTs.SetPG(qp->m_pg);
    p->AddHeader(seqTs);

    UdpHeader udpHeader;
    udpHeader.SetDestinationPort(qp->dport);
    udpHeader.SetSourcePort(qp->sport);
    p->AddHeader(udpHeader);

    ipHeader.SetPayloadSize(p->GetSize());
    p->AddHeader(ipHeader);
    PppHeader ppp;
    ppp.SetProtocol(0x0021);
    p->AddHeader(ppp);

    qp->m_bw_probe_sent_pkts[path_id]++;
    qp->m_last_pkt_was_bw_probe = true;
    return p;
}

void RdmaHw::PktSent(Ptr<RdmaQueuePair> qp, Ptr<Packet> pkt,
                     Time interframeGap) {
    qp->lastPktSize = pkt->GetSize();
    if (qp->m_last_pkt_was_bw_probe) {
        qp->m_last_pkt_was_bw_probe = false;
        return;
    }
    if (qp->m_last_pkt_used_bw_probe_credit) {
        qp->m_last_pkt_used_bw_probe_credit = false;
        qp->m_tmp_txBytes += pkt->GetSize();
        return;
    }
    UpdateNextAvail(qp, interframeGap, pkt->GetSize());

    // accumulate sent bytes for throughput statistics per QP
    qp->m_tmp_txBytes += pkt->GetSize();
}

void RdmaHw::UpdateNextAvail(Ptr<RdmaQueuePair> qp, Time interframeGap,
                             uint32_t pkt_size) {
    Time sendingTime;
    if (m_rateBound)
        sendingTime =
            interframeGap + Seconds(qp->m_rate.CalculateTxTime(pkt_size));
    else
        sendingTime =
            interframeGap + Seconds(qp->m_max_rate.CalculateTxTime(pkt_size));
    qp->m_nextAvail = Simulator::Now() + sendingTime;
}

void RdmaHw::ChangeRate(Ptr<RdmaQueuePair> qp, DataRate new_rate) {
    if (qp->m_fixed_rate_enabled) {
        return;
    }
#if 1
    Time sendingTime = Seconds(qp->m_rate.CalculateTxTime(qp->lastPktSize));
    Time new_sendintTime;
    if (new_rate > 0)
        new_sendintTime = Seconds(new_rate.CalculateTxTime(qp->lastPktSize));
    else
        new_sendintTime = Seconds(10 * m_base_rtt * 1e-6);
    qp->m_nextAvail = qp->m_nextAvail + new_sendintTime - sendingTime;
    // update nic's next avail event
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    m_nic[nic_idx].dev->UpdateNextAvail(qp->m_nextAvail);
#endif

    // change to new rate
    qp->m_rate = new_rate;
    if (m_printRate) {
        std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " QP " << *qp << " Update rate to " << new_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
    }
}

#define PRINT_LOG 0
/******************************
 * Mellanox's version of DCQCN
 *****************************/
void RdmaHw::UpdateAlphaMlx(Ptr<RdmaQueuePair> q) {
#if PRINT_LOG
// std::cout << Simulator::Now() << " alpha update:" << m_node->GetId() << ' '
// << q->Mlx().m_alpha << ' ' << (int)q->Mlx().m_alpha_cnp_arrived << '\n';
// printf("%lu alpha update: %08x %08x %u %u %.6lf->",
// Simulator::Now().GetTimeStep(), q->sip.Get(), q->dip.Get(), q->sport,
// q->dport, q->Mlx().m_alpha);
#endif
    if (q->Mlx().m_alpha_cnp_arrived[0]) {  // Legacy path 0
        q->Mlx().m_alpha[0] = (1 - m_g) * q->Mlx().m_alpha[0] + m_g; // binary feedback
    } else {
        q->Mlx().m_alpha[0] = (1 - m_g) * q->Mlx().m_alpha[0]; // binary feedback
    }
#if PRINT_LOG
// printf("%.6lf\n", q->Mlx().m_alpha[0]);
#endif
    q->Mlx().m_alpha_cnp_arrived[0] = false; // clear the CNP_arrived bit
    ScheduleUpdateAlphaMlx(q);
}
void RdmaHw::ScheduleUpdateAlphaMlx(Ptr<RdmaQueuePair> q) {
    q->Mlx().m_eventUpdateAlpha[0] =  // Legacy path 0
        Simulator::Schedule(MicroSeconds(m_alpha_resume_interval),
                            &RdmaHw::UpdateAlphaMlx, this, q);
}

void RdmaHw::cnp_received_mlx(Ptr<RdmaQueuePair> q) {
    q->Mlx().m_alpha_cnp_arrived[0] = true; // set CNP_arrived bit for alpha update (legacy path 0)
    q->Mlx().m_decrease_cnp_arrived[0] =
        true;                        // set CNP_arrived bit for rate decrease (legacy path 0)
    q->Mlx().m_cnp_ue_arrived = false; // ce has higher priority
    if (q->Mlx().m_first_cnp[0]) {  // Legacy path 0
        // init alpha
        if (m_tcdEnabled) {     // TCD_CC
            q->Mlx().m_alpha[0] = 1; // 1 (legacy path 0)
            // q->Mlx().m_alpha[0] = 1;
        } else {
            q->Mlx().m_alpha[0] = 1;  // Legacy path 0
        }
        q->Mlx().m_alpha_cnp_arrived[0] = false;  // Legacy path 0
        // schedule alpha update
        ScheduleUpdateAlphaMlx(q);
        // schedule rate decrease
        ScheduleDecreaseRateMlx(
            q, 1); // add 1 ns to make sure rate decrease is after alpha update
        // set rate on first CNP
        q->Mlx().m_targetRate[0] = q->m_rate = m_rateOnFirstCNP * q->m_rate;  // Legacy path 0
        q->Mlx().m_first_cnp[0] = false;  // Legacy path 0
    }
}

void RdmaHw::cnp_ue_received_mlx(Ptr<RdmaQueuePair> q) {
    q->Mlx().m_cnp_ue_arrived = true; // set CNP_arrived bit for alpha update
    // q->Mlx().m_decrease_cnp_arrived = true; // set CNP_arrived bit for rate
    // decrease
}

void RdmaHw::CheckRateDecreaseMlx(Ptr<RdmaQueuePair> q) {
    ScheduleDecreaseRateMlx(q, 0);
    if (q->Mlx().m_decrease_cnp_arrived[0]) {  // Legacy path 0
#if PRINT_LOG
        printf("%lu rate dec: %08x %08x %u %u (%0.3lf %.3lf)->",
               Simulator::Now().GetTimeStep(), q->sip.Get(), q->dip.Get(),
               q->sport, q->dport, q->Mlx().m_targetRate[0].GetBitRate() * 1e-9,  // Legacy path 0
               q->m_rate.GetBitRate() * 1e-9);
#endif
        bool clamp = true;
        if (!m_EcnClampTgtRate) {
            if (q->Mlx().m_rpTimeStage[0] == 0)  // Legacy path 0
                clamp = false;
        }
        if (clamp)
            q->Mlx().m_targetRate[0] = q->m_rate;  // Legacy path 0
        q->m_rate = std::max(m_minRate, q->m_rate * (1 - q->Mlx().m_alpha[0] / 2));  // Legacy path 0
        // reset rate increase related things
        q->Mlx().m_rpTimeStage[0] = 0;  // Legacy path 0
        q->Mlx().m_decrease_cnp_arrived[0] = false;  // Legacy path 0
        Simulator::Cancel(q->Mlx().m_rpTimer[0]);  // Legacy path 0
        q->Mlx().m_rpTimer[0] =  // Legacy path 0
            Simulator::Schedule(MicroSeconds(m_rpgTimeReset),
                                &RdmaHw::RateIncEventTimerMlx, this, q);
        if (m_printRate) {
            std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
            << " QP " << *q << " Update rate to " << q->m_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
        }
        // pause test
        // if (Simulator::Now().GetSeconds() >= 2.02004 && once == false &&
        //     (m_node->GetId() == 11 || m_node->GetId() == 11)) {
        //     // q->m_nextAvailBySP = Simulator::Now() +
        //     // MicroSeconds((uint64_t)(90)); std::cout << Simulator::Now() << "
        //     // delay 100us:" << '\n';
        //     once = true;
        //     uint32_t nic_idx = GetNicIdxOfQp(q);
        //     DataRate m_bps = m_nic[nic_idx].dev->GetDataRate();
        //     if (m_node->GetId() == 11) {
        //         // q->m_rate = m_bps * 0.08;//0.05 0.08
        //         // q->Mlx().m_targetRate = q->m_rate;
        //     }
        // }
    }
}
void RdmaHw::ScheduleDecreaseRateMlx(Ptr<RdmaQueuePair> q, uint32_t delta) {
    q->Mlx().m_eventDecreaseRate[0] = Simulator::Schedule(  // Legacy path 0
        MicroSeconds(m_rateDecreaseInterval) + NanoSeconds(delta),
        &RdmaHw::CheckRateDecreaseMlx, this, q);
}

void RdmaHw::RateIncEventTimerMlx(Ptr<RdmaQueuePair> q) {
    if (m_tcdEnabled && q->Mlx().m_cnp_ue_arrived) {
        return;
    }
    q->Mlx().m_rpTimer[0] = Simulator::Schedule(  // Legacy path 0
        MicroSeconds(m_rpgTimeReset), &RdmaHw::RateIncEventTimerMlx, this, q);
    RateIncEventMlx(q);
    q->Mlx().m_rpTimeStage[0]++;  // Legacy path 0
}
void RdmaHw::RateIncEventMlx(Ptr<RdmaQueuePair> q) {
    // check which increase phase: fast recovery, active increase, hyper
    // increase
    if (q->Mlx().m_rpTimeStage[0] < m_rpgThreshold) { // fast recovery (legacy path 0)
        FastRecoveryMlx(q);
    } else if (q->Mlx().m_rpTimeStage[0] == m_rpgThreshold) { // active increase (legacy path 0)
        ActiveIncreaseMlx(q);
    } else { // hyper increase
        HyperIncreaseMlx(q);
    }
}

void RdmaHw::FastRecoveryMlx(Ptr<RdmaQueuePair> q) {
#if PRINT_LOG
    printf("%lu fast recovery: %08x %08x %u %u (%0.3lf %.3lf)->",
           Simulator::Now().GetTimeStep(), q->sip.Get(), q->dip.Get(), q->sport,
           q->dport, q->Mlx().m_targetRate[0].GetBitRate() * 1e-9,  // Legacy path 0
           q->m_rate.GetBitRate() * 1e-9);
#endif
    q->m_rate = (q->m_rate / 2) + (q->Mlx().m_targetRate[0] / 2);  // Legacy path 0
    if (m_printRate) {
        std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " QP " << *q << " Update rate to " << q->m_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
    }
}
void RdmaHw::ActiveIncreaseMlx(Ptr<RdmaQueuePair> q) {
    // get NIC
    uint32_t nic_idx = GetNicIdxOfQp(q);
    Ptr<QbbNetDevice> dev = m_nic[nic_idx].dev;
    // increate rate
    q->Mlx().m_targetRate[0] += m_rai;  // Legacy path 0
    if (q->Mlx().m_targetRate[0] > dev->GetDataRate())  // Legacy path 0
        q->Mlx().m_targetRate[0] = dev->GetDataRate();  // Legacy path 0
    q->m_rate = (q->m_rate / 2) + (q->Mlx().m_targetRate[0] / 2);  // Legacy path 0
    if (m_printRate) {
        std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " QP " << *q << " Update rate to " << q->m_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
    }
}
void RdmaHw::HyperIncreaseMlx(Ptr<RdmaQueuePair> q) {
    // get NIC
    uint32_t nic_idx = GetNicIdxOfQp(q);
    Ptr<QbbNetDevice> dev = m_nic[nic_idx].dev;
    // increate rate
    q->Mlx().m_targetRate[0] += m_rhai;  // Legacy path 0
    if (q->Mlx().m_targetRate[0] > dev->GetDataRate())  // Legacy path 0
        q->Mlx().m_targetRate[0] = dev->GetDataRate();  // Legacy path 0
    q->m_rate = (q->m_rate / 2) + (q->Mlx().m_targetRate[0] / 2);  // Legacy path 0
    if (m_printRate) {
        std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " QP " << *q << " Update rate to " << q->m_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
    }
}

/***********************
 * High Precision CC
 ***********************/
void RdmaHw::HandleAckHp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                         CustomHeader& ch) {
    uint32_t ack_seq = ch.ack.seq;
    // update rate
    if (ack_seq > qp->Hp().m_lastUpdateSeq[0]) { // if full RTT feedback is ready, do full update (legacy path 0)
        if (PowerTCPEnabled) {
            UpdateRatePower(qp, p, ch, false);
        }
        else
            UpdateRateHp(qp, p, ch, false);
    } else { // do fast react
        if (PowerTCPEnabled)
            FastReactPower(qp, p, ch);
        else
            FastReactHp(qp, p, ch);
    }
}

/*********************
 * My CC
 ********************/

void RdmaHw::HandleAckMycc(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                           CustomHeader& ch) {

    if (qp->m_ack_source.total == 0) {
        // uint64_t rtt1 = Simulator::Now().GetTimeStep() - ch.ack.ih.ts;
        // uint64_t rtt1 = ch.ack.ih.ts;//OWD
        // qp->Mcc().rtt1 = rtt1;
        qp->Mcc().m_eventCalculateACK = Simulator::Schedule(
            NanoSeconds(m_base_rtt), &RdmaHw::CalculateACKRate, this, qp);
        // qp->m_ack_source.arrival_time = m_base_rtt;
        qp->m_ack_source.arrival_time =
            Simulator::Now().GetTimeStep() - qp->startTime.GetTimeStep();
        // std::cout<<"Here! "<<  qp->m_ack_source.arrival_time<<std::endl;
        qp->Mcc().m_resumetime = Time(0);

        qp->Mcc().m_owd_min = m_owd_min;

        qp->Mcc().nxt_delta = qp->snd_nxt - qp->snd_nxt_pre;
        qp->snd_nxt_pre = qp->snd_nxt;
        qp->snd_una_pre = qp->snd_una;

        qp->Mcc().ack_seq_pre = ch.ack.seq;

        if (m_node->GetId() >= 40) {
            // qp->Mcc().m_owd_min = 8200;
        }
    }
    uint8_t mark = (ch.ack.flags >> qbbHeader::FLAG_CNP) & 0x03;
    qp->m_ack_source.ecnbits = (qp->m_ack_source.ecnbits | mark) & 0x03;
    // uint64_t rtt = Simulator::Now().GetTimeStep() - ch.ack.ih.ts;
    // uint64_t rtt = ch.ack.ih.ts;
    // qp->Mcc().rtt2 = rtt;
    qp->m_ack_source.last_ack_time = Simulator::Now();
    // if(rtt < qp->Mcc().m_owd_min)
    //{
    // if(m_node->GetId() >= 40)
    //{
    // std::cout<<" Update owd_min from "<<qp->Mcc().m_owd_min<<" to
    // "<<rtt<<std::endl;
    //}
    // qp->Mcc().m_owd_min = rtt;
    //}

    if (mark == 0x03) {
        qp->m_ack_source.cetmp++;
    }
    qp->m_ack_source.total++;
    qp->m_ack_source.totaltmp++;
    if (qp->m_ack_source.totaltmp == 1) {
        qp->m_ack_source.first_time = Simulator::Now();
    }
}

/*********************
 * FPCC
 ********************/
void RdmaHw::HandleAckFillPipeCC(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch){
    uint32_t ack_seq = ch.ack.seq;
    if (!qp->Fpcc().first_ack_arrived){
// #ifdef PRINT_FPCC
// 		std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
//         << " Receive first ack for " << *qp << std::endl;
// #endif
        uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
        uint16_t dstid = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
        uint64_t minrtt = m_pairRtt[srcid][dstid];
        qp->Fpcc().first_ack_arrived[0] = true;  // Legacy path 0
        qp->Fpcc().m_eventCalculateFPCCTargetRate[0] = Simulator::Schedule(  // Legacy path 0
            NanoSeconds(m_fpcc_ratio_basertt2updateinterval * minrtt), &RdmaHw::UpdateFPCCRate, this, qp, true);
        qp->Fpcc().snd_nxt_rq[0].Enqueue(qp->snd_nxt);  // Legacy path 0
    }
    // else{
    //     double current_eject_rate = (ack_seq-qp->Fpcc().N_out_now) * 1.048 * 8 / (Simulator::Now().GetNanoSeconds() - qp->Fpcc().last_acked_ts[0]) * 1e9;
    //     if (qp->Fpcc().m_eject_rate[0] == 0){
    //         qp->Fpcc().m_eject_rate[0] = current_eject_rate;
    //     }
    //     else{
    //         qp->Fpcc().m_eject_rate[0] = EWMA_ALPHA * current_eject_rate + (1 - EWMA_ALPHA) * qp->Fpcc().m_eject_rate[0];
    //     }
    // }
    qp->Fpcc().N_out_now = ack_seq;
    // first packet in each period
    if (qp->Fpcc().first_acked_ts[0] == 0) {  // Legacy path 0
        qp->Fpcc().first_acked_ts[0] = Simulator::Now().GetNanoSeconds();  // Legacy path 0
    }
    qp->Fpcc().last_acked_ts[0] = Simulator::Now().GetNanoSeconds();  // Legacy path 0
}

// ============== Multipath FPCC Handlers ==============

void RdmaHw::HandleAckFillPipeCC_MP(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                                     CustomHeader &ch, uint8_t path_id){
    // Per-path ACK handling for multipath FPCC
    if (!qp->Fpcc().first_ack_arrived[path_id]){
        uint16_t srcid = ((Ipv4Address(ch.sip).Get()) >> 8) & 0xffff;
        uint16_t dstid = ((Ipv4Address(ch.dip).Get()) >> 8) & 0xffff;
        uint64_t minrtt = m_pairRtt[srcid][dstid];
        qp->Fpcc().first_ack_arrived[path_id] = true;
        // Schedule per-path rate update
        qp->Fpcc().m_eventCalculateFPCCTargetRate[path_id] = Simulator::Schedule(
            NanoSeconds(m_fpcc_ratio_basertt2updateinterval * minrtt),
            &RdmaHw::UpdateFPCCRate_MP, this, qp, path_id, true);
        qp->Fpcc().snd_nxt_rq[path_id].Enqueue(qp->Fpcc().m_total_sent[path_id]);
    }
    // Update per-path timestamps
    if (qp->Fpcc().first_acked_ts[path_id] == 0) {
        qp->Fpcc().first_acked_ts[path_id] = Simulator::Now().GetNanoSeconds();
    }
    qp->Fpcc().last_acked_ts[path_id] = Simulator::Now().GetNanoSeconds();
}

void RdmaHw::UpdateFPCCRate_MP(Ptr<RdmaQueuePair> qp, uint8_t path_id, bool first_period) {
    // Call per-path FPCC calculation
    CalculateFPCCTargetCWND_MP_PerPath(qp, path_id, first_period, m_fpcc_mode, m_fpcc_use_fixed_queue_len);

    // Reschedule for this path
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    qp->Fpcc().m_eventCalculateFPCCTargetRate[path_id] = Simulator::Schedule(
        NanoSeconds(m_fpcc_ratio_basertt2updateinterval * minrtt),
        &RdmaHw::UpdateFPCCRate_MP, this, qp, path_id, false);
}

uint64_t RdmaHw::CalculatePathInflight(Ptr<RdmaQueuePair> qp, uint8_t path_id) {
    if (qp->m_ooo_enabled) {
        uint64_t count = 0;
        for (uint64_t seq : qp->m_ooo_sent_seq) {
            if (qp->m_sndBitmap.GetPathId(seq) == path_id &&
                !qp->m_sndBitmap.GetBit(seq)) {
                count++;
            }
        }
        return count * 1000 * 8 * 1.048;
    }

    // Count packets in [snd_una, snd_nxt) that belong to this path and are not ACKed
    uint64_t count = 0;
    for (uint64_t seq = qp->snd_una; seq < qp->snd_nxt; seq += 1000) {
        if (qp->m_sndBitmap.GetPathId(seq) == path_id &&
            !qp->m_sndBitmap.GetBit(seq)) {
            count++;
        }
    }
    return count * 1000 * 8 * 1.048;  // Convert to bits with header overhead
}

void RdmaHw::UpdateGlobalRate(Ptr<RdmaQueuePair> qp) {
    // Aggregate all path rates
    uint64_t total_rate = 0;
    for (uint8_t i = 0; i < qp->m_num_paths; i++) {
        if (m_cc_mode == CC_MODE_DCQCN) {
            total_rate += qp->Mlx().m_targetRate[i].GetBitRate();
        } else if (m_cc_mode == 3) {
            total_rate += qp->Hp().m_curRate[i].GetBitRate();
        } else if (m_cc_mode == CC_MODE_FILLPIPE) {
            total_rate += qp->Fpcc().m_targetRate[i].GetBitRate();
        }
    }
    if (total_rate > 0) {
        ChangeRate(qp, DataRate(total_rate));
    }
}

void RdmaHw::CalculateFPCCTargetCWND_MP_PerPath(Ptr<RdmaQueuePair> qp, uint8_t path_id,
                                                 bool first_period, FPCC_MODE mode,
                                                 bool use_fixed_queue_len) {
    // Per-path FPCC congestion control calculation
    // Logic mirrors CalculateFPCCTargetCWND_MP, but uses per-path state
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    uint64_t line_rate = m_nic[nic_idx].dev->GetDataRate().GetBitRate();
    uint64_t mybdp = line_rate * minrtt * 1e-9;
    double past_inject_rate = qp->Fpcc().m_targetRate[path_id].GetBitRate();
    double target_queue_time = m_fpcc_queue_len_offset_ratio2BDP * m_fpcc_base_rtt * 1e-9;
    double interval = m_fpcc_ratio_basertt2updateinterval * minrtt * 1e-9;

    // Per-path inflight calculation (OOO-aware by default)
    uint64_t inflight_data = CalculatePathInflight(qp, path_id);

    // Per-path eject rate (from ACK counter)
    double new_eject_rate = (qp->Fpcc().m_total_acked[path_id] -
                             qp->Fpcc().m_total_acked_pre[path_id]) *
                            1000.0 * 8 * 1.048 / interval;

    double snd_nxt_1rttbefore;
    if (first_period) {
        qp->Fpcc().m_eject_rate[path_id] = new_eject_rate;
        qp->Fpcc().m_eject_rate_slow[path_id] = new_eject_rate;
        if (use_fixed_queue_len) {
            qp->Fpcc().m_current_queue_offset[path_id] = FIXED_QUEUE_LEN;
        } else {
            qp->Fpcc().m_current_queue_offset[path_id] = FIXED_QUEUE_LEN;
        }
        qp->Fpcc().snd_nxt_rq[path_id].Enqueue(qp->Fpcc().m_total_sent[path_id]);
    } else {
        // EWMA update
        qp->Fpcc().m_eject_rate[path_id] = EWMA_ALPHA * new_eject_rate +
                                          (1 - EWMA_ALPHA) * qp->Fpcc().m_eject_rate[path_id];
        qp->Fpcc().m_eject_rate_slow[path_id] = EWMA_BETA * new_eject_rate +
                                                (1 - EWMA_BETA) * qp->Fpcc().m_eject_rate_slow[path_id];
        snd_nxt_1rttbefore = qp->Fpcc().snd_nxt_rq[path_id].GetSndNxt1RTTBeforeAndWriteNew(qp->Fpcc().m_total_sent[path_id]);
    }

    // Calculate per-path capacity and queueing
    double avg_link_capacity = qp->Fpcc().m_eject_rate[path_id] * minrtt * 1e-9;
    double queueing_data = (double)inflight_data - avg_link_capacity;
    double new_cwnd;
    double new_rate;

    // Check if all past packets cleared on this path (for aggressive increase)
    bool clear_all_past_pkt = !first_period &&
        (snd_nxt_1rttbefore <= qp->Fpcc().m_total_acked[path_id]);

    if (clear_all_past_pkt) {
        qp->Fpcc().m_inc_stage[path_id]++;
    } else {
        qp->Fpcc().m_inc_stage[path_id] = 0;
    }

    if (qp->Fpcc().m_inc_stage[path_id] >= FPCC_MAX_STAGE) {
        // Aggressive increase phase
        qp->Fpcc().m_current_queue_offset[path_id] += FIXED_QUEUE_LEN;
        if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE) {
            new_cwnd = qp->Fpcc().w_inc_rate[path_id] * mybdp +
                       (1 - qp->Fpcc().w_inc_rate[path_id]) * qp->Fpcc().m_eject_rate[path_id] * minrtt * 1e-9;
        } else if (mode == FPCC_RATE_MODE) {
            new_rate = qp->Fpcc().w_inc_rate[path_id] * line_rate +
                       (1 - qp->Fpcc().w_inc_rate[path_id]) * qp->Fpcc().m_eject_rate[path_id];
        }
        qp->Fpcc().w_inc_rate[path_id] = (1.5 - qp->Fpcc().w_inc_rate[path_id]) * qp->Fpcc().w_inc_rate[path_id];
    } else {
        // Normal phase
        qp->Fpcc().w_inc_rate[path_id] = 1.0 / 128;
        if (use_fixed_queue_len) {
            qp->Fpcc().m_current_queue_offset[path_id] = FIXED_QUEUE_LEN;
        } else {
            if (queueing_data <= target_queue_time * qp->Fpcc().m_eject_rate[path_id]) {
                qp->Fpcc().m_current_queue_offset[path_id] = std::min((double)FIXED_QUEUE_LEN,
                    qp->Fpcc().m_current_queue_offset[path_id] + 0.25 * FIXED_QUEUE_LEN);
            } else {
                qp->Fpcc().m_current_queue_offset[path_id] *=
                    (target_queue_time * qp->Fpcc().m_eject_rate[path_id] / queueing_data);
            }
        }
        double exceed_data = queueing_data - qp->Fpcc().m_current_queue_offset[path_id];

        if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE) {
            if (m_fpcc_lf_three_mode) {
                if (queueing_data >= 3 * FIXED_QUEUE_LEN) {
                    new_cwnd = avg_link_capacity + qp->Fpcc().m_current_queue_offset[path_id];
                } else {
                    double current_cwnd = qp->m_win_per_path[path_id] * 8 * 1.048;
                    new_cwnd = m_fpcc_ratio_basertt2updateinterval *
                               (avg_link_capacity + qp->Fpcc().m_current_queue_offset[path_id]) +
                               (1 - m_fpcc_ratio_basertt2updateinterval) * inflight_data;
                }
            } else {
                new_cwnd = m_fpcc_ratio_basertt2updateinterval *
                           (avg_link_capacity + qp->Fpcc().m_current_queue_offset[path_id]) +
                           (1 - m_fpcc_ratio_basertt2updateinterval) * inflight_data;
            }
        } else if (mode == FPCC_RATE_MODE) {
            if (m_fpcc_lf_three_mode) {
                if (queueing_data >= 3 * FIXED_QUEUE_LEN || queueing_data >= 0.4 * avg_link_capacity) {
                    new_rate = qp->Fpcc().m_eject_rate[path_id] -
                               m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
                } else {
                    double hp = 1 * (qp->Fpcc().m_eject_rate_slow[path_id] - qp->Fpcc().m_eject_rate[path_id]);
                    if (hp < 0.002 * line_rate && hp > -0.002 * line_rate) {
                        hp = 0;
                    }
                    hp = std::min(std::max(hp, -0.005 * line_rate), 0.005 * line_rate);
                    hp = std::min(std::max(hp, -0.05 * qp->Fpcc().m_eject_rate[path_id]),
                                  0.05 * qp->Fpcc().m_eject_rate[path_id]);
                    new_rate = past_inject_rate + hp -
                               m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
                }
            } else {
                new_rate = qp->Fpcc().m_eject_rate[path_id] -
                           m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
            }
        }
    }

    // Apply mode-specific updates
    if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE) {
        new_cwnd = new_cwnd / 1.048 / 8 + qp->Fpcc().m_unused_cwnd[path_id];
        qp->Fpcc().m_unused_cwnd[path_id] = (int)new_cwnd % 1000 * m_fpcc_ratio_basertt2updateinterval;
        qp->m_win_per_path[path_id] = (uint32_t)new_cwnd;
        if (mode == FPCC_CWND_RATE_MODE) {
            new_rate = new_cwnd * 8 * 1.048 / (minrtt * 1e-9);
            qp->Fpcc().m_targetRate[path_id] = new_rate > m_fpcc_least_rate ?
                (new_rate > line_rate ? line_rate : new_rate) : m_fpcc_least_rate;
        }
    } else if (mode == FPCC_RATE_MODE) {
        qp->Fpcc().m_targetRate[path_id] = new_rate > m_fpcc_least_rate ?
            (new_rate > line_rate ? line_rate : new_rate) : m_fpcc_least_rate;
    }
    if (m_printFpcc) {
        std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " Path " << (int)path_id << " Update FPCC: " << *qp
        << " inflight" << inflight_data << " total_sent=" << qp->Fpcc().m_total_sent[path_id] << " total_acked=" << qp->Fpcc().m_total_acked[path_id] << " total_acked_pre=" << qp->Fpcc().m_total_acked_pre[path_id] << " sent_1rtt_before=" << snd_nxt_1rttbefore
        << " avg_Re=" << qp->Fpcc().m_eject_rate[path_id]*1e-9 << "Gbps"
        << " real_Re= " << new_eject_rate*1e-9 << "Gbps"
        << " minrtt=" << minrtt << "ns"
        << " queueing_data=" << (int)queueing_data << "bit"
        << " expected_q0=" << qp->Fpcc().m_current_queue_offset[path_id] << "bit"
        << " m_inc_stage=" << qp->Fpcc().m_inc_stage[path_id]
        << " w_inc_rate=" << qp->Fpcc().w_inc_rate[path_id]
        << " new_cwnd=" << new_cwnd << "bytes"
        << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps for " << *qp << std::endl;
    }

    // Update pre-state for next period
    qp->Fpcc().m_total_acked_pre[path_id] = qp->Fpcc().m_total_acked[path_id];

    // Update global rate (sum of all paths)
    UpdateGlobalRate(qp);
}

// ============== End Multipath FPCC Handlers ==============

void RdmaHw::CalculateFPCCTargetRateFastInc(Ptr<RdmaQueuePair> qp, bool first_period){
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    uint64_t line_rate = m_nic[nic_idx].dev->GetDataRate().GetBitRate();
    uint64_t mybdp = line_rate * minrtt * 1e-9;
    double target_queue_time = m_fpcc_queue_len_offset_ratio2BDP * minrtt * 1e-9;
    double past_inject_rate = qp->Fpcc().m_targetRate[0].GetBitRate();  // Legacy path 0
    // *1.048 because packets' average payload size is 1000, and the header size is 48. The snd_una only calculates the payload.
    uint64_t inflight_data = (qp->snd_nxt - qp->snd_una) * 8 * 1.048;
    double new_eject_rate = (qp->snd_una - qp->snd_una_pre) * 8 * 1.048 / (m_fpcc_ratio_basertt2updateinterval * minrtt * 1e-9);
    if (first_period) {
        qp->Fpcc().m_eject_rate[0] = new_eject_rate;  // Legacy path 0
        qp->Fpcc().m_current_queue_offset[0] = m_fpcc_queue_len_offset_ratio2BDP * mybdp;  // Legacy path 0
    } else{
        qp->Fpcc().m_eject_rate[0] = EWMA_ALPHA * new_eject_rate + (1 - EWMA_ALPHA) * qp->Fpcc().m_eject_rate[0];  // Legacy path 0
    }
    double queueing_data = (double)inflight_data - qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9;  // Legacy path 0
    double new_rate;
    if (queueing_data <= 0){
        new_rate = qp->Fpcc().w_inc_rate[0] * line_rate + (1 - qp->Fpcc().w_inc_rate[0]) * new_eject_rate ;  // Legacy path 0
        qp->Fpcc().w_inc_rate[0] = qp->Fpcc().w_inc_rate[0] * (1.5 - qp->Fpcc().w_inc_rate[0]);  // Legacy path 0
        qp->Fpcc().m_current_queue_offset[0] += 5 * 1048 * 8;  // Legacy path 0
    }
    else {
        qp->Fpcc().w_inc_rate[0] = (double)1 / 128;  // Legacy path 0
#ifdef FPCC_USE_FIXED_QUEUE_LEN
        qp->Fpcc().m_current_queue_offset[0] = FIXED_QUEUE_LEN;  // Legacy path 0
#else
        if (queueing_data <= target_queue_time * qp->Fpcc().m_eject_rate[0]) {  // Legacy path 0
            qp->Fpcc().m_current_queue_offset[0] += 5 * 1048 * 8;  // Legacy path 0
        } else {
            qp->Fpcc().m_current_queue_offset[0] *= (target_queue_time * qp->Fpcc().m_eject_rate[0] / queueing_data);  // Legacy path 0
        }
#endif
        double exceed_data = (double)inflight_data - qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9 - qp->Fpcc().m_current_queue_offset[0];  // Legacy path 0
        double delta_rate = m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
        if (m_fpcc_use_injection_rate){
            new_rate = past_inject_rate - delta_rate;
        } else {
            new_rate = qp->Fpcc().m_eject_rate[0] - delta_rate;  // Legacy path 0
        }
        qp->Fpcc().m_delta_rate = delta_rate;
    }
    qp->Fpcc().m_targetRate[0] = new_rate > m_fpcc_least_rate ? (new_rate > line_rate ? line_rate : new_rate) : m_fpcc_least_rate;  // Legacy path 0
    ChangeRate(qp, qp->Fpcc().m_targetRate[0]);  // Legacy path 0
    if (m_printFpcc) {
        std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " snd_nxt=" << qp->snd_nxt << " snd_una=" << qp->snd_una << " snd_una_pre=" << qp->snd_una_pre << " base_rtt=" << minrtt
        << " expected_q0=" << qp->Fpcc().m_current_queue_offset[0] << "bit"  // Legacy path 0
        << " avg_Re=" << qp->Fpcc().m_eject_rate[0]*1e-9 << "Gbps"  // Legacy path 0
        << " real_Re= " << new_eject_rate*1e-9 << "Gbps"
        << " inflight_data=" << inflight_data << "bit"
        << " queueing data=" << queueing_data << "bit"
        << " w_inc_rate=" << qp->Fpcc().w_inc_rate[0]  // Legacy path 0
        << " TargetRate=" << qp->Fpcc().m_targetRate[0].GetBitRate()*1e-9 << "Gbps"  // Legacy path 0
        << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps for " << *qp << std::endl;
    }
    qp->snd_una_pre = qp->snd_una;
    qp->Fpcc().inject_rate_2_period_ago[0] = qp->Fpcc().inject_rate_2_period_ago[1];
    qp->Fpcc().inject_rate_2_period_ago[1] = past_inject_rate;
    qp->Fpcc().inflight_data_2_period_ago[0] = qp->Fpcc().inflight_data_2_period_ago[1];
    qp->Fpcc().inflight_data_2_period_ago[1] = qp->Fpcc().inflight_data_2_period_ago[2];
    qp->Fpcc().inflight_data_2_period_ago[2] = inflight_data;
    // qp->Fpcc().first_acked_ts = 0;
    // qp->Fpcc().last_acked_ts = 0;
}

void RdmaHw::CalculateFPCCTargetRate(Ptr<RdmaQueuePair> qp, bool first_period){
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    uint64_t line_rate = m_nic[nic_idx].dev->GetDataRate().GetBitRate();
    uint64_t mybdp = line_rate * minrtt * 1e-9;
    double target_queue_time = m_fpcc_queue_len_offset_ratio2BDP * minrtt * 1e-9;
    double past_inject_rate = qp->Fpcc().m_targetRate[0].GetBitRate();  // Legacy path 0
    // *1.048 because packets' average payload size is 1000, and the header size is 48. The snd_una only calculates the payload.
    uint64_t inflight_data = (qp->snd_nxt - qp->snd_una) * 8 * 1.048;
    double new_eject_rate = (qp->snd_una - qp->snd_una_pre) * 8 * 1.048 / (m_fpcc_ratio_basertt2updateinterval * minrtt * 1e-9);
    if (first_period) {
        qp->Fpcc().m_eject_rate[0] = new_eject_rate;  // Legacy path 0
        qp->Fpcc().m_current_queue_offset[0] = m_fpcc_queue_len_offset_ratio2BDP * mybdp;  // Legacy path 0
    } else{
        qp->Fpcc().m_eject_rate[0] = EWMA_ALPHA * new_eject_rate + (1 - EWMA_ALPHA) * qp->Fpcc().m_eject_rate[0];  // Legacy path 0
    }
    // qp->Fpcc().nout_rq[0].AddNewNout((qp->snd_una - qp->snd_una_pre) * 8 * 1.048);
    // qp->Fpcc().m_eject_rate[0] = qp->Fpcc().nout_rq[0].CalculateAverage() / (m_fpcc_ratio_basertt2updateinterval * minrtt * 1e-9);

    double rate_ratio = qp->Fpcc().m_eject_rate[0] / line_rate;  // Legacy path 0
    // double expected_queue_len = (double)m_fpcc_queue_len_offset_ratio2BDP * mybdp * log(1 + rate_ratio) / log(2);
    // expected_queue_len = std::max(expected_queue_len, (double)MIN_QUEUE_LEN_BIT);
    double queueing_data = (double)inflight_data - qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9;  // Legacy path 0
    // if (qp->Fpcc().inflight_data_2_period_ago[0] + minrtt * qp->Fpcc().inject_rate_2_period_ago[0] * 1e-9 <= new_eject_rate * minrtt * 1e-9) {
    //     std::cout << "Here! " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()  << "trigger fast recovery" << std::endl;
    //     qp->Fpcc().m_current_queue_offset[0] = m_fpcc_queue_len_offset_ratio2BDP * mybdp;
    // }
    // else
#ifdef FPCC_USE_FIXED_QUEUE_LEN
    qp->Fpcc().m_current_queue_offset[0] = FIXED_QUEUE_LEN;  // Legacy path 0
#else
    if (queueing_data <= target_queue_time * qp->Fpcc().m_eject_rate[0]) {  // Legacy path 0
        qp->Fpcc().m_current_queue_offset[0] += 5 * 1048 * 8;  // Legacy path 0
    } else {
        qp->Fpcc().m_current_queue_offset[0] *= (target_queue_time * qp->Fpcc().m_eject_rate[0] / queueing_data);  // Legacy path 0
    }
#endif
    double exceed_data = (double)inflight_data - qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9 - qp->Fpcc().m_current_queue_offset[0];  // Legacy path 0
    double delta_rate = m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
    double new_rate;
    if (m_fpcc_use_injection_rate){
        new_rate = past_inject_rate - delta_rate;
    } else {
        new_rate = qp->Fpcc().m_eject_rate[0] - delta_rate;  // Legacy path 0
    }
    qp->Fpcc().m_delta_rate = delta_rate;
    qp->Fpcc().m_targetRate[0] = new_rate > m_fpcc_least_rate ? (new_rate > line_rate ? line_rate : new_rate) : m_fpcc_least_rate;  // Legacy path 0
    ChangeRate(qp, qp->Fpcc().m_targetRate[0]);  // Legacy path 0
    if (m_printFpcc) {
        std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " snd_nxt=" << qp->snd_nxt << " snd_una=" << qp->snd_una << " snd_una_pre=" << qp->snd_una_pre << " base_rtt=" << minrtt
        << " expected_q0=" << qp->Fpcc().m_current_queue_offset[0] << "bit"  // Legacy path 0
        << " avg_Re=" << qp->Fpcc().m_eject_rate[0]*1e-9 << "Gbps"  // Legacy path 0
        << " real_Re= " << new_eject_rate*1e-9 << "Gbps"
        << " inflight_data=" << inflight_data << "bit"
        << " exceed_data= " << exceed_data << "bit"
        << " delta_rate=" << delta_rate * 1e-9 << "Gbps"
        << " TargetRate=" << qp->Fpcc().m_targetRate[0].GetBitRate()*1e-9 << "Gbps"  // Legacy path 0
        << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps for " << *qp << std::endl;
    }
    qp->snd_una_pre = qp->snd_una;
    qp->Fpcc().inject_rate_2_period_ago[0] = qp->Fpcc().inject_rate_2_period_ago[1];
    qp->Fpcc().inject_rate_2_period_ago[1] = past_inject_rate;
    qp->Fpcc().inflight_data_2_period_ago[0] = qp->Fpcc().inflight_data_2_period_ago[1];
    qp->Fpcc().inflight_data_2_period_ago[1] = qp->Fpcc().inflight_data_2_period_ago[2];
    qp->Fpcc().inflight_data_2_period_ago[2] = inflight_data;
    // qp->Fpcc().first_acked_ts = 0;
    // qp->Fpcc().last_acked_ts = 0;
}

void RdmaHw::CalculateFPCCTargetCWND(Ptr<RdmaQueuePair> qp, bool first_period, FPCC_MODE mode, bool use_fixed_queue_len){
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    uint64_t line_rate = m_nic[nic_idx].dev->GetDataRate().GetBitRate();
    uint64_t mybdp = line_rate * minrtt * 1e-9;
    double past_inject_rate = qp->Fpcc().m_targetRate[0].GetBitRate();  // Legacy path 0
    double target_queue_time = m_fpcc_queue_len_offset_ratio2BDP * m_fpcc_base_rtt * 1e-9;
    // *1.048 because packets' average payload size is 1000, and the header size is 48. The snd_una only calculates the payload.
    uint64_t inflight_data = (qp->snd_nxt - qp->snd_una) * 8 * 1.048;
    double new_eject_rate = (qp->snd_una - qp->snd_una_pre) * 8 * 1.048 / (m_fpcc_ratio_basertt2updateinterval * minrtt * 1e-9);
    double snd_nxt_1rttbefore;
    if (first_period) {
        qp->Fpcc().m_eject_rate[0] = new_eject_rate;  // Legacy path 0
        qp->Fpcc().m_eject_rate_slow[0] = new_eject_rate;  // Legacy path 0
        if (use_fixed_queue_len){
            qp->Fpcc().m_current_queue_offset[0] = FIXED_QUEUE_LEN;  // Legacy path 0
        } else {
            // qp->Fpcc().m_current_queue_offset[0] = m_fpcc_queue_len_offset_ratio2BDP * mybdp;
            qp->Fpcc().m_current_queue_offset[0] = FIXED_QUEUE_LEN;  // Legacy path 0
        }
        qp->Fpcc().snd_nxt_rq[0].Enqueue(qp->snd_nxt);  // Legacy path 0
    } else{
        qp->Fpcc().m_eject_rate[0] = EWMA_ALPHA * new_eject_rate + (1 - EWMA_ALPHA) * qp->Fpcc().m_eject_rate[0];  // Legacy path 0
        qp->Fpcc().m_eject_rate_slow[0] = EWMA_BETA * new_eject_rate + (1 - EWMA_BETA) * qp->Fpcc().m_eject_rate_slow[0];  // Legacy path 0
        snd_nxt_1rttbefore = qp->Fpcc().snd_nxt_rq[0].GetSndNxt1RTTBeforeAndWriteNew(qp->snd_nxt);  // Legacy path 0
    }
    double avg_link_capcity = qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9;  // Legacy path 0
    double queueing_data = (double)inflight_data - (double)avg_link_capcity;
    double new_cwnd;
    double new_rate;
    bool clear_all_past_pkt = !first_period && (snd_nxt_1rttbefore <= qp->snd_una ||
        ( (snd_nxt_1rttbefore - qp->snd_una == 1000) && ( (qp->snd_una - qp->snd_una_pre) * 1.048 * 8 > 2 * FIXED_QUEUE_LEN ) ));
    if (clear_all_past_pkt) {
        qp->Fpcc().m_inc_stage[0] ++;  // Legacy path 0
    } else {
        qp->Fpcc().m_inc_stage[0] = 0;  // Legacy path 0
    }
    if (qp->Fpcc().m_inc_stage[0] >= FPCC_MAX_STAGE){  // Legacy path 0
        qp->Fpcc().m_current_queue_offset[0] += FIXED_QUEUE_LEN;  // Legacy path 0
        if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE){
            new_cwnd = qp->Fpcc().w_inc_rate[0] * mybdp + (1 - qp->Fpcc().w_inc_rate[0]) * qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9;  // Legacy path 0
        } else if (mode == FPCC_RATE_MODE) {
            new_rate = qp->Fpcc().w_inc_rate[0] * line_rate + (1 - qp->Fpcc().w_inc_rate[0]) * qp->Fpcc().m_eject_rate[0] ;  // Legacy path 0
        }
        qp->Fpcc().w_inc_rate[0] = (1.5 - qp->Fpcc().w_inc_rate[0]) * qp->Fpcc().w_inc_rate[0];  // Legacy path 0
    }
    else {
        qp->Fpcc().w_inc_rate[0] = 1. / 128;  // Legacy path 0
        if (use_fixed_queue_len){
            qp->Fpcc().m_current_queue_offset[0] = FIXED_QUEUE_LEN;  // Legacy path 0
        } else {
            if (queueing_data <= target_queue_time * qp->Fpcc().m_eject_rate[0]) {
                // if (qp->Fpcc().m_current_queue_offset < FIXED_QUEUE_LEN){
                //     qp->Fpcc().m_current_queue_offset += 0.25 * FIXED_QUEUE_LEN;
                // }
                qp->Fpcc().m_current_queue_offset[0] = std::min((double)FIXED_QUEUE_LEN, qp->Fpcc().m_current_queue_offset[0] + 0.25 * FIXED_QUEUE_LEN);
            } else {
                qp->Fpcc().m_current_queue_offset[0] *= (target_queue_time * qp->Fpcc().m_eject_rate[0] / queueing_data);
            }
        }
        double exceed_data = queueing_data - qp->Fpcc().m_current_queue_offset[0];
        if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE){
            // new_cwnd = avg_link_capcity + qp->Fpcc().m_current_queue_offset;
            if (m_fpcc_lf_three_mode){
                if (queueing_data >= 3 * FIXED_QUEUE_LEN){
                    // new_cwnd = m_fpcc_ratio_basertt2updateinterval * (avg_link_capcity + qp->Fpcc().m_current_queue_offset[0]) + (1-m_fpcc_ratio_basertt2updateinterval) * inflight_data;
                    new_cwnd = avg_link_capcity + qp->Fpcc().m_current_queue_offset[0];
                } else {
                    double current_cwnd = qp->GetWin() * 8 * 1.048;
                    // new_cwnd = current_cwnd - m_fpcc_ratio_basertt2updateinterval * m_fpcc_ratio_qlen2rate * exceed_data;
                    new_cwnd = m_fpcc_ratio_basertt2updateinterval * (avg_link_capcity + qp->Fpcc().m_current_queue_offset[0]) + (1-m_fpcc_ratio_basertt2updateinterval) * inflight_data;
                }
            } else {
                new_cwnd = m_fpcc_ratio_basertt2updateinterval * (avg_link_capcity + qp->Fpcc().m_current_queue_offset[0]) + (1-m_fpcc_ratio_basertt2updateinterval) * inflight_data;
            }
        } else if (mode == FPCC_RATE_MODE) {
            if (m_fpcc_lf_three_mode){
                // if (queueing_data >= 3 * FIXED_QUEUE_LEN && queueing_data >= 0.4 * avg_link_capcity){
                if (queueing_data >= 3 * FIXED_QUEUE_LEN || queueing_data >= 0.4 * avg_link_capcity){
                    new_rate = qp->Fpcc().m_eject_rate[0] - m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
                } else {
                    // double probe = 0;
                    // if (exceed_data > 0) {
                    //     probe = - qp->Fpcc().m_eject_rate[0] / line_rate * exceed_data / (minrtt * 1e-9);
                    //     probe = std::max(probe, -0.001 * line_rate);
                    // }
                    // else {
                    //     probe = - (line_rate - qp->Fpcc().m_eject_rate[0]) / line_rate * exceed_data / (minrtt * 1e-9);
                    //     probe = std::min(probe, 0.0001 * line_rate);
                    //     std::cout << "probe: " << probe << std::endl;
                    // }
                    double hp = 0;
                    hp =  1 * (qp->Fpcc().m_eject_rate_slow[0] - qp->Fpcc().m_eject_rate[0]);
                    if (hp < 0.002 * line_rate && hp > -0.002 * line_rate){
                        hp = 0;
                    }
                    hp = std::min(std::max(hp, -0.005 * line_rate), 0.005 * line_rate);
                    hp = std::min(std::max(hp, -0.05 * qp->Fpcc().m_eject_rate[0]), 0.05 * qp->Fpcc().m_eject_rate[0]);
                    new_rate = past_inject_rate + hp - m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
                }
            } else {
                new_rate = qp->Fpcc().m_eject_rate[0] - m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
            }
        }
    }
    if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE){
        new_cwnd = new_cwnd / 1.048 / 8 + qp->Fpcc().m_unused_cwnd[0];
        qp->Fpcc().m_unused_cwnd[0] = (int)new_cwnd % 1000 * m_fpcc_ratio_basertt2updateinterval;
        qp->SetWin(new_cwnd);
        if (mode == FPCC_CWND_RATE_MODE){
            new_rate = new_cwnd * 8 * 1.048 / (minrtt * 1e-9);
            qp->Fpcc().m_targetRate[0] = new_rate > m_fpcc_least_rate ? (new_rate > line_rate ? line_rate : new_rate) : m_fpcc_least_rate;
            ChangeRate(qp, qp->Fpcc().m_targetRate[0]);
        }
    } else if (mode == FPCC_RATE_MODE) {
        qp->Fpcc().m_targetRate[0] = new_rate > m_fpcc_least_rate ? (new_rate > line_rate ? line_rate : new_rate) : m_fpcc_least_rate;
        ChangeRate(qp, qp->Fpcc().m_targetRate[0]);
    }
    if (m_printFpcc) {
        std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " snd_nxt=" << qp->snd_nxt << " snd_una=" << qp->snd_una << " snd_una_pre=" << qp->snd_una_pre << " snd_nxt_1rttbefore=" << snd_nxt_1rttbefore
        << " avg_Re=" << qp->Fpcc().m_eject_rate[0]*1e-9 << "Gbps"
        << " real_Re= " << new_eject_rate*1e-9 << "Gbps"
        << " minrtt=" << minrtt << "ns"
        << " queueing_data=" << (int)queueing_data << "bit"
        << " expected_q0=" << qp->Fpcc().m_current_queue_offset[0] << "bit"
        << " m_inc_stage=" << qp->Fpcc().m_inc_stage[0]
        << " w_inc_rate=" << qp->Fpcc().w_inc_rate[0]
        << " new_cwnd=" << new_cwnd << "bytes"
        << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps for " << *qp << std::endl;
    }
    qp->snd_una_pre = qp->snd_una;
}

void RdmaHw::CalculateFPCCTargetCWND_MP(Ptr<RdmaQueuePair> qp, bool first_period, FPCC_MODE mode, bool use_fixed_queue_len){
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    uint32_t nic_idx = GetNicIdxOfQp(qp);
    uint64_t line_rate = m_nic[nic_idx].dev->GetDataRate().GetBitRate();
    uint64_t mybdp = line_rate * minrtt * 1e-9;
    double past_inject_rate = qp->Fpcc().m_targetRate[0].GetBitRate();
    double target_queue_time = m_fpcc_queue_len_offset_ratio2BDP * m_fpcc_base_rtt * 1e-9;
    double interval = m_fpcc_ratio_basertt2updateinterval * minrtt * 1e-9;

    // OOO-aware vs legacy calculation for inflight and eject rate
    uint64_t inflight_data;
    double new_eject_rate;
    if (qp->m_ooo_enabled) {
        // Bitmap-aware inflight: subtract OOO-ACKed packets between snd_una and snd_nxt
        uint32_t acked_ooo = qp->m_sndBitmap.CountSetBitsInRange(qp->snd_nxt);
        inflight_data = ((qp->snd_nxt - qp->snd_una) - (uint64_t)acked_ooo * 1000) * 8 * 1.048;
        // Counter-based eject rate: smooth even with OOO arrivals
        new_eject_rate = (qp->Fpcc().m_total_acked[0] - qp->Fpcc().m_total_acked_pre[0]) * 1000.0 * 8 * 1.048 / interval;
    } else {
        // Legacy: identical to CalculateFPCCTargetCWND
        inflight_data = (qp->snd_nxt - qp->snd_una) * 8 * 1.048;
        new_eject_rate = (qp->snd_una - qp->snd_una_pre) * 8 * 1.048 / interval;
    }

    double snd_nxt_1rttbefore;
    if (first_period) {
        qp->Fpcc().m_eject_rate[0] = new_eject_rate;
        qp->Fpcc().m_eject_rate_slow[0] = new_eject_rate;
        if (use_fixed_queue_len){
            qp->Fpcc().m_current_queue_offset[0] = FIXED_QUEUE_LEN;
        } else {
            qp->Fpcc().m_current_queue_offset[0] = FIXED_QUEUE_LEN;
        }
        qp->Fpcc().snd_nxt_rq[0].Enqueue(qp->snd_nxt);
    } else{
        qp->Fpcc().m_eject_rate[0] = EWMA_ALPHA * new_eject_rate + (1 - EWMA_ALPHA) * qp->Fpcc().m_eject_rate[0];
        qp->Fpcc().m_eject_rate_slow[0] = EWMA_BETA * new_eject_rate + (1 - EWMA_BETA) * qp->Fpcc().m_eject_rate_slow[0];
        snd_nxt_1rttbefore = qp->Fpcc().snd_nxt_rq[0].GetSndNxt1RTTBeforeAndWriteNew(qp->snd_nxt);
    }
    double avg_link_capcity = qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9;
    double queueing_data = (double)inflight_data - (double)avg_link_capcity;
    double new_cwnd;
    double new_rate;
    bool clear_all_past_pkt = !first_period && (snd_nxt_1rttbefore <= qp->snd_una ||
        ( (snd_nxt_1rttbefore - qp->snd_una == 1000) && ( (qp->snd_una - qp->snd_una_pre) * 1.048 * 8 > 2 * FIXED_QUEUE_LEN ) ));
    if (clear_all_past_pkt) {
        qp->Fpcc().m_inc_stage[0] ++;
    } else {
        qp->Fpcc().m_inc_stage[0] = 0;
    }
    if (qp->Fpcc().m_inc_stage[0] >= FPCC_MAX_STAGE){
        qp->Fpcc().m_current_queue_offset[0] += FIXED_QUEUE_LEN;
        if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE){
            new_cwnd = qp->Fpcc().w_inc_rate[0] * mybdp + (1 - qp->Fpcc().w_inc_rate[0]) * qp->Fpcc().m_eject_rate[0] * minrtt * 1e-9;
        } else if (mode == FPCC_RATE_MODE) {
            new_rate = qp->Fpcc().w_inc_rate[0] * line_rate + (1 - qp->Fpcc().w_inc_rate[0]) * qp->Fpcc().m_eject_rate[0] ;
        }
        qp->Fpcc().w_inc_rate[0] = (1.5 - qp->Fpcc().w_inc_rate[0]) * qp->Fpcc().w_inc_rate[0];
    }
    else {
        qp->Fpcc().w_inc_rate[0] = 1. / 128;
        if (use_fixed_queue_len){
            qp->Fpcc().m_current_queue_offset[0] = FIXED_QUEUE_LEN;
        } else {
            if (queueing_data <= target_queue_time * qp->Fpcc().m_eject_rate[0]) {
                qp->Fpcc().m_current_queue_offset[0] = std::min((double)FIXED_QUEUE_LEN, qp->Fpcc().m_current_queue_offset[0] + 0.25 * FIXED_QUEUE_LEN);
            } else {
                qp->Fpcc().m_current_queue_offset[0] *= (target_queue_time * qp->Fpcc().m_eject_rate[0] / queueing_data);
            }
        }
        double exceed_data = queueing_data - qp->Fpcc().m_current_queue_offset[0];
        if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE){
            if (m_fpcc_lf_three_mode){
                if (queueing_data >= 3 * FIXED_QUEUE_LEN){
                    new_cwnd = avg_link_capcity + qp->Fpcc().m_current_queue_offset[0];
                } else {
                    double current_cwnd = qp->GetWin() * 8 * 1.048;
                    new_cwnd = m_fpcc_ratio_basertt2updateinterval * (avg_link_capcity + qp->Fpcc().m_current_queue_offset[0]) + (1-m_fpcc_ratio_basertt2updateinterval) * inflight_data;
                }
            } else {
                new_cwnd = m_fpcc_ratio_basertt2updateinterval * (avg_link_capcity + qp->Fpcc().m_current_queue_offset[0]) + (1-m_fpcc_ratio_basertt2updateinterval) * inflight_data;
            }
        } else if (mode == FPCC_RATE_MODE) {
            if (m_fpcc_lf_three_mode){
                if (queueing_data >= 3 * FIXED_QUEUE_LEN || queueing_data >= 0.4 * avg_link_capcity){
                    new_rate = qp->Fpcc().m_eject_rate[0] - m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
                } else {
                    double hp = 0;
                    hp =  1 * (qp->Fpcc().m_eject_rate_slow[0] - qp->Fpcc().m_eject_rate[0]);
                    if (hp < 0.002 * line_rate && hp > -0.002 * line_rate){
                        hp = 0;
                    }
                    hp = std::min(std::max(hp, -0.005 * line_rate), 0.005 * line_rate);
                    hp = std::min(std::max(hp, -0.05 * qp->Fpcc().m_eject_rate[0]), 0.05 * qp->Fpcc().m_eject_rate[0]);
                    new_rate = past_inject_rate + hp - m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
                }
            } else {
                new_rate = qp->Fpcc().m_eject_rate[0] - m_fpcc_ratio_qlen2rate * exceed_data / (minrtt * 1e-9);
            }
        }
    }
    if (mode == FPCC_CWND_MODE || mode == FPCC_CWND_RATE_MODE){
        new_cwnd = new_cwnd / 1.048 / 8 + qp->Fpcc().m_unused_cwnd[0];
        qp->Fpcc().m_unused_cwnd[0] = (int)new_cwnd % 1000 * m_fpcc_ratio_basertt2updateinterval;
        qp->SetWin(new_cwnd);
        if (mode == FPCC_CWND_RATE_MODE){
            new_rate = new_cwnd * 8 * 1.048 / (minrtt * 1e-9);
            qp->Fpcc().m_targetRate[0] = new_rate > m_fpcc_least_rate ? (new_rate > line_rate ? line_rate : new_rate) : m_fpcc_least_rate;
            ChangeRate(qp, qp->Fpcc().m_targetRate[0]);
        }
    } else if (mode == FPCC_RATE_MODE) {
        qp->Fpcc().m_targetRate[0] = new_rate > m_fpcc_least_rate ? (new_rate > line_rate ? line_rate : new_rate) : m_fpcc_least_rate;
        ChangeRate(qp, qp->Fpcc().m_targetRate[0]);
    }
    if (m_printFpcc) {
        std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        << " snd_nxt=" << qp->snd_nxt << " snd_una=" << qp->snd_una << " snd_una_pre=" << qp->snd_una_pre << " snd_nxt_1rttbefore=" << snd_nxt_1rttbefore
        << " total acked=" << qp->Fpcc().m_total_acked[0] << " total_acked_pre=" << qp->Fpcc().m_total_acked_pre[0]
        << " avg_Re=" << qp->Fpcc().m_eject_rate[0]*1e-9 << "Gbps"
        << " real_Re= " << new_eject_rate*1e-9 << "Gbps"
        << " minrtt=" << minrtt << "ns"
        << " queueing_data=" << (int)queueing_data << "bit"
        << " expected_q0=" << qp->Fpcc().m_current_queue_offset[0] << "bit"
        << " m_inc_stage=" << qp->Fpcc().m_inc_stage[0]
        << " w_inc_rate=" << qp->Fpcc().w_inc_rate[0]
        << " new_cwnd=" << new_cwnd << "bytes"
        << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps for " << *qp << std::endl;
    }
    qp->snd_una_pre = qp->snd_una;
    if (qp->m_ooo_enabled) {
        qp->Fpcc().m_total_acked_pre[0] = qp->Fpcc().m_total_acked[0];
    }
}

void RdmaHw::UpdateFPCCRate(Ptr<RdmaQueuePair> qp, bool first_period){
    // if this flow doesn't use the target rate last period, don't need to update the target rate
    CalculateFPCCTargetCWND_MP(qp, first_period, m_fpcc_mode, m_fpcc_use_fixed_queue_len);
// #ifdef PRINT_FPCC
//     std::cout << "[RDMAHW] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
//     << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps for " << *qp << std::endl;
// #endif
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    qp->Fpcc().m_eventCalculateFPCCTargetRate[0] = Simulator::Schedule(
        NanoSeconds(m_fpcc_ratio_basertt2updateinterval * minrtt), &RdmaHw::UpdateFPCCRate, this, qp, false);
}

void RdmaHw::CalculateACKInflight(Ptr<RdmaQueuePair> qp) {
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint32_t totalnum = qp->m_ack_source.totaltmp;
    qp->Mcc().una_delta = qp->snd_una - qp->snd_una_pre;
    double fracce = 0;
    double rec_rate = 1048.0 * 8.0 * totalnum * 1e-3 / (30.0);
    std::cout << Simulator::Now().GetNanoSeconds() << " " << srcid << " "
              << dstid << " " << rec_rate << " " << totalnum << std::endl;
    if (totalnum == 0) {
        fracce = 0;
    } else {
        fracce = qp->m_ack_source.cetmp * 1.0 / totalnum;
    }
    if (m_node->GetId() == 11 || m_node->GetId() == 10) {
        if (Simulator::Now().GetSeconds() > 2.02 &&
            Simulator::Now().GetSeconds() < 2.023) {
            // std::cout<<m_node->GetId()<<"
            // "<<Simulator::Now().GetNanoSeconds()<<" sent:
            // "<<qp->Mcc().nxt_delta<<" acked: "<< qp->Mcc().una_delta<< " CEfrac:
            // "<<fracce<<std::endl; std::cout<<m_node->GetId()<<"
            // "<<Simulator::Now().GetNanoSeconds()<<" sent: "<<qp->snd_nxt<<"
            // acked: "<< qp->snd_una<< " CEfrac: "<<fracce<<std::endl;
            // std::cout<<Simulator::Now().GetNanoSeconds()<<" "<<srcid<<"
            // "<<dstid<<" "<<rec_rate<<" "<<totalnum<<std::endl;
        }
    }
    if (totalnum > 0) {
        qp->Mcc().nxt_delta = qp->snd_nxt - qp->snd_nxt_pre;
        qp->snd_nxt_pre = qp->snd_nxt;
        qp->snd_una_pre = qp->snd_una;
    } else {
        qp->Mcc().nxt_delta += (qp->snd_nxt - qp->snd_nxt_pre);
        qp->snd_nxt_pre = qp->snd_nxt;
    }
    qp->m_ack_source.totaltmp = 0;
    qp->m_ack_source.cetmp = 0;
    qp->Mcc().m_eventCalculateACK =
        Simulator::Schedule(/*NanoSeconds(m_base_rtt)*/ MicroSeconds(30),
                            &RdmaHw::CalculateACKInflight, this, qp);
}

void RdmaHw::CalculateACKRate(Ptr<RdmaQueuePair> qp) {
    uint32_t totalnum = qp->m_ack_source.totaltmp;
    uint32_t cenum = qp->m_ack_source.cetmp;
    double ACKrate = 0;
    qp->Mcc().una_delta = qp->snd_una - qp->snd_una_pre;
    qp->Mcc().ack_seq = qp->ack_seq;
    if (totalnum > 0) {
        if (totalnum > 1) {
            ACKrate = 1048 * totalnum * 8.0 / (1.0 * m_base_rtt * 1e-9); // bps
            // ACKrate =  (qp->Mcc().ack_seq - qp->Mcc().ack_seq_pre)*8.0 / (1.0 *
            // m_base_rtt *1e-9); ACKrate = qp->Mcc().una_delta * 8.0 / (1.0 *
            // m_base_rtt * 1e-9);
        } else {
            ACKrate = 1048 * 8.0 /
                      (qp->m_ack_source.arrival_time * 1e-9); // bps bit/ns
        }
// ACKrate = ACKrate * m_ack_interval;
#ifdef PRINT_FRAC
        uint16_t srcid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
        uint16_t dstid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
        if (srcid == 1) {
            std::cout << Simulator::Now().GetSeconds() << " " << srcid << " "
                      << dstid << " " << ACKrate * 1e-9 << " "
                      << 1.0 * cenum / totalnum << std::endl;
        }
#endif
        double m_rate = qp->m_rate.GetBitRate();
        double ratio = ACKrate / m_rate;
        double fraction = 0;
        if (totalnum > 0) {
            fraction = 1.0 * cenum / totalnum;
        }
        if (qp->m_ack_source.ecnbits == 3) {
            qp->Mcc().NOcon = 0;
            qp->Mcc().UEcon = 0;
            qp->Pcn().m_weight = m_pcn_wmin;
            uint64_t exceed = 0;
            uint64_t exceedrtt = 0;
            double fraction = 1.0 * cenum / totalnum;
            if (qp->Mcc().rtt2 > (qp->Mcc().m_owd_min + 0) &&
                qp->Mcc().rtt2 >= qp->Mcc().rtt1) {
                exceedrtt = qp->Mcc().rtt2 - qp->Mcc().m_owd_min - 0;
            }

            if (qp->Mcc().nxt_delta > 0 /*&& qp->Mcc().una_delta > 0*/ &&
                (qp->Mcc().nxt_delta) > (qp->Mcc().una_delta)) {
                // over sent packets bytes / current rate
                // (bytes*8/bps)*1e9  -> ns
                uint32_t nic_idx = GetNicIdxOfQp(qp);
                double line_rate =
                    m_nic[nic_idx].dev->GetDataRate().GetBitRate();
                exceed = (qp->Mcc().nxt_delta - qp->Mcc().una_delta) * 8.0 /
                         (line_rate * 1e-9);
                // std::cout<<Simulator::Now().GetMicroSeconds()<<"
                // "<<m_node->GetId()<<" nxt_delta: "<<qp->Mcc().nxt_delta<<"
                // una_delta: "<<qp->Mcc().una_delta<<" exceed: "<<exceed << "
                // exceedrtt: "<<exceedrtt<<std::endl;
            }
            uint32_t nic_idx = GetNicIdxOfQp(qp);
            uint64_t pausetime = 0;
            double line_rate = m_nic[nic_idx].dev->GetDataRate().GetBitRate();
            double norm = m_rate / line_rate;
            if (exceed > 0) {
                pausetime = exceed;
                // pausetime = exceedrtt;
            }
            if (qp->Mcc().m_sourcePaused == false) {
                // if((qp->m_ack_source.last_ack_time.GetTimeStep() >
                // qp->Mcc().m_resumetime.GetTimeStep()) &&
                // (qp->m_ack_source.last_ack_time.GetTimeStep() -
                // qp->Mcc().m_resumetime.GetTimeStep() > m_base_rtt)){
                if ((qp->snd_una > qp->Mcc().pause_nxt) ||
                    (qp->snd_una <= qp->Mcc().pause_nxt &&
                     (qp->m_ack_source.last_ack_time.GetTimeStep() >
                      qp->Mcc().m_resumetime.GetTimeStep()) &&
                     (qp->m_ack_source.last_ack_time.GetTimeStep() -
                      qp->Mcc().m_resumetime.GetTimeStep()) > m_base_rtt)) {
                    // if(qp->snd_una > qp->Mcc().resume_nxt){
                    if (fraction > 0.9) {
                        qp->Mcc().m_prevRate = qp->m_rate;
                        qp->Mcc().m_targetRate =
                            qp->m_rate * std::min(1.0, ratio);
                        qp->m_rate = qp->Mcc().m_targetRate;
                        if (m_node->GetId() == 40) {
                            // std::cout<<Simulator::Now().GetTimeStep()<<"
                            // "<<m_node->GetId()<<" nxt_delta:
                            // "<<qp->Mcc().nxt_delta<<" una_delta:
                            // "<<qp->Mcc().una_delta<<" exceed: "<<exceed << "
                            // m_rate: "<<qp->m_rate.GetBitRate()*1e-9<<"
                            // totalnum: "<<totalnum<<std::endl;
                        }
                    }
                    double r = 1.0 *
                               m_nic[GetNicIdxOfQp(qp)]
                                   .dev->GetDataRate()
                                   .GetBitRate() /
                               qp->Mcc().m_targetRate.GetBitRate();

                    if (pausetime > 0 && fraction > 0.9) {
                        pausetime =
                            pausetime *
                            r; // +
                               // inflight*8.0*(1-inflight_ratio)/(qp->Mcc().m_targetRate.GetBitRate()*1e-9);
                        pausetime = pausetime * 1.048;

                        if (m_node->GetId() >= 1 && m_node->GetId() <= 10) {
                            // std::cout<<Simulator::Now().GetTimeStep()<<"
                            // "<<m_node->GetId()<<" nxt_delta:
                            // "<<qp->Mcc().nxt_delta<<" una_delta:
                            // "<<qp->Mcc().una_delta<<" exceed: "<<exceed <<"
                            // pausetime: "<<pausetime<<std::endl;
                        }
                        qp->Mcc().m_sourcePaused = true;
                        qp->m_nextAvailBySP =
                            Simulator::Now() +
                            NanoSeconds((uint64_t)(pausetime)); // from now on,
                                                                // stop sending
                        qp->Mcc().m_rttonPause = qp->Mcc().rtt2;
                        qp->Mcc().m_stoptime = Simulator::Now();
                        qp->Mcc().m_PauseTo = qp->m_nextAvailBySP;
                        qp->Mcc().m_pausetime = (uint64_t)(pausetime);
                        qp->Mcc().pause_nxt = qp->snd_nxt;
                        qp->Mcc().m_eventResumeSend = Simulator::Schedule(
                            NanoSeconds((uint64_t)pausetime),
                            &RdmaHw::ResumeSend, this, qp);
#ifdef PRINT_ACC_RATE_AND_HALT
                        std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
                        << " QP " << *qp << " Update rate to " << 0 << "Gbps" << std::endl;
#endif

                    } else {
                    }
                }

            } else // I have already stopped
            {
                // std::cout<<Simulator::Now().GetTimeStep()<<"
                // "<<m_node->GetId()<<" have already stopped. pausetime now: "<<
                // pausetime << std::endl;
                pausetime = 0;
                double line_rate =
                    m_nic[GetNicIdxOfQp(qp)].dev->GetDataRate().GetBitRate();
                // double r = qp->Mcc().m_targetRate.GetBitRate()/line_rate;
                double r = qp->Mcc().m_targetRate.GetBitRate() /
                           qp->Mcc().m_prevRate.GetBitRate();
                if (qp->Mcc().nxt_delta > 0) {
                    // over sent packets bytes / current rate
                    pausetime = qp->Mcc().nxt_delta * (1.0 - r) * 8.0 /
                                (qp->Mcc().m_targetRate.GetBitRate() * 1e-9);
                }
                if (pausetime > 0) {
                    pausetime = pausetime * 1.048;
                    // double x = line_rate / qp->m_rate.GetBitRate();
                    // x = x - 1.0;
                    // pausetime = pausetime * x;
                    if (m_node->GetId() >= 1 && m_node->GetId() <= 10) {
                        // std::cout<<Simulator::Now().GetTimeStep()<<"
                        // "<<m_node->GetId()<<" have already stopped time: "<<
                        // qp->Mcc().m_pausetime <<" pausetime now: "<< pausetime
                        // << std::endl;
                    }
                }

                if (pausetime > 0 &&
                    ((qp->Mcc().m_stoptime.GetTimeStep() + pausetime) +
                     qp->Mcc().m_pausetime) > qp->m_nextAvailBySP.GetTimeStep()) {

                    qp->m_nextAvailBySP =
                        qp->Mcc().m_stoptime +
                        NanoSeconds((uint64_t)(pausetime)) +
                        NanoSeconds((uint64_t)(qp->Mcc().m_pausetime));
                    Time delta(0);
                    if (qp->m_nextAvailBySP > Simulator::Now()) {
                        delta = qp->m_nextAvailBySP - Simulator::Now();
                    }
                    qp->Mcc().m_rttonPause = qp->Mcc().rtt2;
                    qp->Mcc().m_PauseTo = qp->m_nextAvailBySP;
                    qp->Mcc().m_pausetime = pausetime + qp->Mcc().m_pausetime;

                    if (delta.GetTimeStep() > 0) {
                        if (qp->Mcc().m_eventResumeSend.IsRunning()) {
                            Simulator::Cancel(qp->Mcc().m_eventResumeSend);
                            qp->Mcc().m_sourcePaused = true;
                            qp->Mcc().m_eventResumeSend = Simulator::Schedule(
                                NanoSeconds(delta.GetTimeStep()),
                                &RdmaHw::ResumeSend, this, qp);
                        } else {
                            qp->Mcc().m_sourcePaused = true;
                            qp->Mcc().m_eventResumeSend = Simulator::Schedule(
                                NanoSeconds(delta.GetTimeStep()),
                                &RdmaHw::ResumeSend, this, qp);
                        }
                    }
                }
            }
        } else if (qp->m_ack_source.ecnbits == 0) {
            uint32_t nic_idx = GetNicIdxOfQp(qp);
            double m_rate = qp->m_rate.GetBitRate();
            double line_rate = m_nic[nic_idx].dev->GetDataRate().GetBitRate();
            double inc = (line_rate - m_rate) / line_rate * (line_rate / 25) *
                         (/*qp->Mcc().UEcon+*/ 1);
            // double inc = 200000000.0; 5G:20 200; 1G:100 1000; 2G;50
            // 500;8G:12.5 125 double inc = (line_rate + m_rate) / 2.0 -
            // m_rate;// yiran: aggressive rate increase
            if (qp->Mcc().NOcon < 2) {
                inc = (line_rate - m_rate) / line_rate * (line_rate / 250) *
                      (/*qp->Mcc().UEcon+*/ 1);
            }
            double ratio = (m_rate + inc) / m_rate;
            // double ratio = (line_rate) / m_rate;

            // qp->m_rate = qp->m_rate * (1-qp->Pcn().m_weight) +
            // m_nic[nic_idx].dev->GetDataRate() * qp->Pcn().m_weight;
            // qp->Pcn().m_weight = qp->Pcn().m_weight*(1-qp->Pcn().m_weight) +
            // m_pcn_wmax * qp->Pcn().m_weight;

            qp->m_rate =
                std::min(qp->m_rate * ratio, m_nic[nic_idx].dev->GetDataRate());
#ifdef PRINT_ACC_RATE_AND_HALT
            std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
            << " QP " << *qp << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
#endif
            qp->Mcc().NOcon++;
            if (m_node->GetId() == 2) {
                // std::cout<<Simulator::Now().GetTimeStep()<<"
                // "<<m_node->GetId()<<" nxt_delta: "<<qp->Mcc().nxt_delta<<"
                // una_delta: "<<qp->Mcc().una_delta<<" increase by:
                // "<<inc*1e-9<<std::endl;
            }
            qp->Mcc().UEcon = 0;
        } else if (qp->m_ack_source.ecnbits == 2) {
            uint32_t nic_idx = GetNicIdxOfQp(qp);
            qp->Mcc().NOcon = 0;
            if (qp->Mcc().UEcon >= 1) {
                double m_rate = qp->m_rate.GetBitRate();
                double ratio = 0.5;
                qp->m_rate = std::min(qp->m_rate * ratio,
                                      m_nic[nic_idx].dev->GetDataRate());
            }
            qp->Mcc().UEcon++;
#ifdef PRINT_ACC_RATE_AND_HALT
            std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
            << " QP " << *qp << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
#endif
        }

    } else {
        // std::cout<<Simulator::Now().GetSeconds()<<" "<<m_node->GetId()<<" NO
        // ACK received!"<<std::endl;
        if (qp->Mcc().m_sourcePaused == true) {
            double line_rate =
                m_nic[GetNicIdxOfQp(qp)].dev->GetDataRate().GetBitRate();
            double r = qp->Mcc().m_targetRate.GetBitRate() /
                       qp->Mcc().m_prevRate.GetBitRate();
            double pausetime = 0;
            if (qp->Mcc().nxt_delta > 0) {
                pausetime = 1.048 * qp->Mcc().nxt_delta * (1.0 - r) * 8.0 /
                            (qp->Mcc().m_targetRate.GetBitRate() * 1e-9);
            }
            // ExtendPause(qp,pausetime);
        }
    }
    qp->m_ack_source.ecnbits = 0;
    qp->m_ack_source.cetmp = 0;
    qp->Mcc().rtt1 = qp->Mcc().rtt2;
    qp->m_ack_source.totaltmp = 0;
    qp->Mcc().ack_seq_pre = qp->Mcc().ack_seq;
    // std::cout<<" rtt2: "<< qp->Mcc().rtt2<<std::endl;

    //
    if (totalnum > 0) {
        qp->Mcc().nxt_delta = qp->snd_nxt - qp->snd_nxt_pre;
        qp->snd_nxt_pre = qp->snd_nxt;
        qp->snd_una_pre = qp->snd_una;
    } else {
        qp->Mcc().nxt_delta += (qp->snd_nxt - qp->snd_nxt_pre);
        qp->snd_nxt_pre = qp->snd_nxt;
    }
    qp->Mcc().m_eventCalculateACK = Simulator::Schedule(
        NanoSeconds(m_base_rtt), &RdmaHw::CalculateACKRate, this, qp);
}

void RdmaHw::ResumeSend(Ptr<RdmaQueuePair> qp) {
    qp->Mcc().m_sourcePaused = false;
    qp->Mcc().m_resumetime = Simulator::Now();
    if (qp->m_nextAvail > qp->Mcc().m_resumetime) {
        // qp->Mcc().m_resumetime = qp->m_nextAvail;
    }
    qp->Mcc().resume_nxt = qp->snd_nxt;
    // uint32_t nic_idx = GetNicIdxOfQp(qp);
    // Ptr<QbbNetDevice> dev = m_nic[nic_idx].dev;
    // dev->m_paused[3] = false;
    if (m_node->GetId() == 40 && qp->sport == 10015) {
        // std::cout<<Simulator::Now().GetTimeStep()<<" "<<m_node->GetId()<<"
        // sport: "<<qp->sport<<" Resume_nxt:"<<qp->Mcc().resume_nxt<<std::endl;
    }
#ifdef PRINT_ACC_RATE_AND_HALT
    std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
    << " QP " << *qp << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
#endif
    // qp->m_rate = qp->Mcc().m_targetRate;
}

void RdmaHw::UpdateRateHp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                          CustomHeader& ch, bool fast_react) {
    uint32_t next_seq = qp->snd_nxt;
    bool print = !fast_react || true;
    if (qp->Hp().m_lastUpdateSeq == 0) { // first RTT
        qp->Hp().m_lastUpdateSeq[0] = next_seq;
        // store INT
        IntHeader& ih = ch.ack.ih;
        NS_ASSERT(ih.nhop <= IntHeader::maxHop);
        for (uint32_t i = 0; i < ih.nhop; i++)
            qp->Hp().hop[0][i] = ih.hop[i];
#if PRINT_LOG
        printf("%lu %s %08x %08x %u %u [%u,%u,%u]",
                Simulator::Now().GetTimeStep(),
                fast_react ? "fast" : "update", qp->sip.Get(), qp->dip.Get(),
                qp->sport, qp->dport, qp->Hp().m_lastUpdateSeq[0], ch.ack.seq,
                next_seq);
        for (uint32_t i = 0; i < ih.nhop; i++)
            printf(" %u %lu %lu", ih.hop[i].GetQlen(), ih.hop[i].GetBytes(),
                    ih.hop[i].GetTime());
        printf("\n");
#endif
    } else {
        // check packet INT
        IntHeader& ih = ch.ack.ih;
        if (ih.nhop <= IntHeader::maxHop) {
            double max_c = 0;
            bool inStable = false;
#if PRINT_LOG
            if (print)
                printf("%lu %s %08x %08x %u %u [%u,%u,%u]",
                       Simulator::Now().GetTimeStep(),
                       fast_react ? "fast" : "update", qp->sip.Get(),
                       qp->dip.Get(), qp->sport, qp->dport,
                       qp->Hp().m_lastUpdateSeq, ch.ack.seq, next_seq);
#endif
            // check each hop
            double U = 0;
            uint64_t dt = 0;
            bool updated[IntHeader::maxHop] = {false}, updated_any = false;
            NS_ASSERT(ih.nhop <= IntHeader::maxHop);
            for (uint32_t i = 0; i < ih.nhop; i++) {
                if (m_sampleFeedback) {
                    if (ih.hop[i].GetQlen() == 0 && fast_react)
                        continue;
                }
                updated[i] = updated_any = true;
#if PRINT_LOG
            printf(" %u(%u) %lu(%lu) %lu(%lu)", ih.hop[i].GetQlen(),
                    qp->Hp().hop[0][i].GetQlen(), ih.hop[i].GetBytes(),
                    qp->Hp().hop[0][i].GetBytes(), ih.hop[i].GetTime(),
                    qp->Hp().hop[0][i].GetTime());
#endif
#ifdef PRINT_HPCC_QLEN
            if (m_node->GetId() == 11 && i == 1)
            std::cout << "[PRINT_HPCC_QLEN] " << Simulator::Now().GetTimeStep() <<
            " Node" << m_node->GetId()  << " hop" << i << " Qlen: " << std::min(ih.hop[i].GetQlen(),
                                            qp->Hp().hop[0][i].GetQlen()) << std::endl;
#endif
                uint64_t tau = ih.hop[i].GetTimeDelta(qp->Hp().hop[0][i]);
                ;
                double duration = tau * 1e-9;
                double txRate =
                    (ih.hop[i].GetBytesDelta(qp->Hp().hop[0][i])) * 8 / duration;
                double u = txRate / ih.hop[i].GetLineRate() +
                           (double)std::min(ih.hop[i].GetQlen(),
                                            qp->Hp().hop[0][i].GetQlen()) *
                               qp->m_max_rate.GetBitRate() /
                               ih.hop[i].GetLineRate() / qp->m_win;
#if PRINT_LOG
                if (print)
                    printf(" %.3lf %.3lf", txRate, u);
#endif
                if (!m_multipleRate) {
                    // for aggregate (single R)
                    if (u > U) {
                        U = u;
                        dt = tau;
                    }
                } else {
                    // for per hop (per hop R)
                    if (tau > qp->m_baseRtt)
                        tau = qp->m_baseRtt;
                    qp->Hp().hopState[i].u =
                        (qp->Hp().hopState[i].u * (qp->m_baseRtt - tau) +
                         u * tau) /
                        double(qp->m_baseRtt);
                }
                qp->Hp().hop[0][i] = ih.hop[i];
            }

            DataRate new_rate;
            int32_t new_incStage;
            DataRate new_rate_per_hop[IntHeader::maxHop];
            int32_t new_incStage_per_hop[IntHeader::maxHop];
            if (!m_multipleRate) {
                // for aggregate (single R)
                if (updated_any) {
                    if (dt > qp->m_baseRtt)
                        dt = qp->m_baseRtt;
                    qp->Hp().u = (qp->Hp().u * (qp->m_baseRtt - dt) + U * dt) /
                               double(qp->m_baseRtt);
                    max_c = qp->Hp().u / m_targetUtil;

                    if (max_c >= 1 || qp->Hp().m_incStage[0] >= m_miThresh) {
                        new_rate = qp->Hp().m_curRate[0] / max_c + m_rai;
                        new_incStage = 0;
                    } else {
                        new_rate = qp->Hp().m_curRate[0] + m_rai;
                        new_incStage = qp->Hp().m_incStage[0] + 1;
                    }
                    if (new_rate < m_minRate)
                        new_rate = m_minRate;
                    if (new_rate > qp->m_max_rate)
                        new_rate = qp->m_max_rate;
#if PRINT_LOG
                    if (print)
                        printf(" u=%.6lf U=%.3lf dt=%u max_c=%.3lf", qp->Hp().u,
                               U, dt, max_c);
#endif
#if PRINT_LOG
                    if (print)
                        printf(" rate:%.3lf->%.3lf\n",
                               qp->Hp().m_curRate[0].GetBitRate() * 1e-9,
                               new_rate.GetBitRate() * 1e-9);
#endif
                }
            } else {
                // for per hop (per hop R)
                new_rate = qp->m_max_rate;
                for (uint32_t i = 0; i < ih.nhop; i++) {
                    if (updated[i]) {
                        double c = qp->Hp().hopState[i].u / m_targetUtil;
                        if (c >= 1 ||
                            qp->Hp().hopState[i].incStage >= m_miThresh) {
                            new_rate_per_hop[i] =
                                qp->Hp().hopState[i].Rc / c + m_rai;
                            new_incStage_per_hop[i] = 0;
                        } else {
                            new_rate_per_hop[i] = qp->Hp().hopState[i].Rc + m_rai;
                            new_incStage_per_hop[i] =
                                qp->Hp().hopState[i].incStage + 1;
                        }
                        // bound rate
                        if (new_rate_per_hop[i] < m_minRate)
                            new_rate_per_hop[i] = m_minRate;
                        if (new_rate_per_hop[i] > qp->m_max_rate)
                            new_rate_per_hop[i] = qp->m_max_rate;
                        // find min new_rate
                        if (new_rate_per_hop[i] < new_rate)
                            new_rate = new_rate_per_hop[i];
#if PRINT_LOG
                        if (print)
                            printf(" [%u]u=%.6lf c=%.3lf", i,
                                   qp->Hp().hopState[i].u, c);
#endif
#if PRINT_LOG
                        if (print)
                            printf(" %.3lf->%.3lf",
                                   qp->Hp().hopState[i].Rc.GetBitRate() * 1e-9,
                                   new_rate.GetBitRate() * 1e-9);
#endif
                    } else {
                        if (qp->Hp().hopState[i].Rc < new_rate)
                            new_rate = qp->Hp().hopState[i].Rc;
                    }
                }
#if PRINT_LOG
                printf("\n");
#endif
            }
            if (updated_any)
                ChangeRate(qp, new_rate);
            if (!fast_react) {
                if (updated_any) {
                    qp->Hp().m_curRate[0] = new_rate;
                    qp->Hp().m_incStage[0] = new_incStage;
                }
                if (m_multipleRate) {
                    // for per hop (per hop R)
                    for (uint32_t i = 0; i < ih.nhop; i++) {
                        if (updated[i]) {
                            qp->Hp().hopState[i].Rc = new_rate_per_hop[i];
                            qp->Hp().hopState[i].incStage =
                                new_incStage_per_hop[i];
                        }
                    }
                }
            }
        }
        if (!fast_react) {
            if (next_seq > qp->Hp().m_lastUpdateSeq[0])
                qp->Hp().m_lastUpdateSeq[0] = next_seq; //+ rand() % 2 * m_mtu;
        }
    }
}

void RdmaHw::FastReactHp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                         CustomHeader& ch) {
    if (m_fast_react)
        UpdateRateHp(qp, p, ch, true);
}

/**********************
 * TIMELY
 *********************/
void RdmaHw::HandleAckTimely(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                             CustomHeader& ch) {
    uint32_t ack_seq = ch.ack.seq;
    uint8_t ue = (ch.ack.flags >> qbbHeader::FLAG_CNP) & 2;
#ifdef PRINT_TIMLY_RTT
    if (m_node->GetId() == 11) {
    uint64_t rtt = Simulator::Now().GetTimeStep() - ch.ack.ih.ts;
        if (Simulator::Now().GetTimeStep() - qp->Tmly().last_print_rtt_time > 3000) {
            qp->Tmly().last_print_rtt_time = Simulator::Now().GetTimeStep();
            std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
            << " QP " << *qp << " rtt: " << rtt << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
        }
    }
#endif
    // update rate
    if (ack_seq >
        qp->Tmly()
            .m_lastUpdateSeq) { // if full RTT feedback is ready, do full update
        if (!m_tcdEnabled || (m_tcdEnabled && ue != 2)) {
            UpdateRateTimely(qp, p, ch, false);
        }
    } else { // do fast react
        if (!m_tcdEnabled || (m_tcdEnabled && ue != 2)) {
            FastReactTimely(qp, p, ch);
        }
    }
}
void RdmaHw::UpdateRateTimely(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                              CustomHeader& ch, bool us) {
    uint32_t next_seq = qp->snd_nxt;
    uint64_t rtt = Simulator::Now().GetTimeStep() - ch.ack.ih.ts;
    bool print = !us;
    if (qp->Tmly().m_lastUpdateSeq != 0) { // not first RTT
        int64_t new_rtt_diff = (int64_t)rtt - (int64_t)qp->Tmly().lastRtt;
        double rtt_diff =
            (1 - m_tmly_alpha) * qp->Tmly().rttDiff + m_tmly_alpha * new_rtt_diff;
        double gradient = rtt_diff / m_tmly_minRtt;
        bool inc = false;
        double c = 0;
#if PRINT_LOG
        if (print)
            printf(
                "%lu node:%u rtt:%lu rttDiff:%.0lf gradient:%.3lf rate:%.3lf",
                Simulator::Now().GetTimeStep(), m_node->GetId(), rtt, rtt_diff,
                gradient, qp->Tmly().m_curRate.GetBitRate() * 1e-9);
#endif
        if (rtt < m_tmly_TLow) {
            inc = true;
        } else if (rtt > m_tmly_THigh) {
            c = 1 - m_tmly_beta * (1 - (double)m_tmly_THigh / rtt);
            inc = false;
        } else if (gradient <= 0) {
            inc = true;
        } else {
            c = 1 - m_tmly_beta * gradient;
            if (c < 0)
                c = 0;
            inc = false;
        }
        if (inc) {
            if (qp->Tmly().m_incStage < 5) {
                qp->m_rate = qp->Tmly().m_curRate + m_rai;
            } else {
                qp->m_rate = qp->Tmly().m_curRate + m_rhai;
            }
            if (qp->m_rate > qp->m_max_rate)
                qp->m_rate = qp->m_max_rate;
            if (!us) {
                qp->Tmly().m_curRate = qp->m_rate;
                qp->Tmly().m_incStage++;
                qp->Tmly().rttDiff = rtt_diff;
            }
        } else {
            qp->m_rate = std::max(m_minRate, qp->Tmly().m_curRate * c);
            if (!us) {
                qp->Tmly().m_curRate = qp->m_rate;
                qp->Tmly().m_incStage = 0;
                qp->Tmly().rttDiff = rtt_diff;
            }
        }
        if (m_printRate) {
            std::cout << "[RDMAHW_RATE] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
            << " QP " << *qp << " rtt: " << rtt << " Update rate to " << qp->m_rate.GetBitRate()*1e-9 << "Gbps" << std::endl;
            qp->Tmly().last_print_rtt_time = Simulator::Now().GetTimeStep();
        }
    }
    if (!us && next_seq > qp->Tmly().m_lastUpdateSeq) {
        qp->Tmly().m_lastUpdateSeq = next_seq;
        // update
        qp->Tmly().lastRtt = rtt;
    }
}
void RdmaHw::FastReactTimely(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                             CustomHeader& ch) {}

/**********************
 * DCTCP
 *********************/
void RdmaHw::HandleAckDctcp(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                            CustomHeader& ch) {
    uint32_t ack_seq = ch.ack.seq;
    uint8_t cnp = (ch.ack.flags >> qbbHeader::FLAG_CNP) & 1;
    bool new_batch = false;

    // update alpha
    qp->Dctcp().m_ecnCnt += (cnp > 0);
    if (ack_seq > qp->Dctcp().m_lastUpdateSeq) { // if full RTT feedback is ready,
                                               // do alpha update
#if PRINT_LOG
        printf("%lu %s %08x %08x %u %u [%u,%u,%u] %.3lf->",
               Simulator::Now().GetTimeStep(), "alpha", qp->sip.Get(),
               qp->dip.Get(), qp->sport, qp->dport, qp->Dctcp().m_lastUpdateSeq,
               ch.ack.seq, qp->snd_nxt, qp->Dctcp().m_alpha);
#endif
        new_batch = true;
        if (qp->Dctcp().m_lastUpdateSeq == 0) { // first RTT
            qp->Dctcp().m_lastUpdateSeq = qp->snd_nxt;
            qp->Dctcp().m_batchSizeOfAlpha = qp->snd_nxt / m_mtu + 1;
        } else {
            double frac = std::min(1.0, double(qp->Dctcp().m_ecnCnt) /
                                            qp->Dctcp().m_batchSizeOfAlpha);
            qp->Dctcp().m_alpha = (1 - m_g) * qp->Dctcp().m_alpha + m_g * frac;
            qp->Dctcp().m_lastUpdateSeq = qp->snd_nxt;
            qp->Dctcp().m_ecnCnt = 0;
            qp->Dctcp().m_batchSizeOfAlpha = (qp->snd_nxt - ack_seq) / m_mtu + 1;
#if PRINT_LOG
            printf("%.3lf F:%.3lf", qp->Dctcp().m_alpha, frac);
#endif
        }
#if PRINT_LOG
        printf("\n");
#endif
    }

    // check cwr exit
    if (qp->Dctcp().m_caState == 1) {
        if (ack_seq > qp->Dctcp().m_highSeq)
            qp->Dctcp().m_caState = 0;
    }

    // check if need to reduce rate: ECN and not in CWR
    if (cnp && qp->Dctcp().m_caState == 0) {
#if PRINT_LOG
        printf("%lu %s %08x %08x %u %u %.3lf->", Simulator::Now().GetTimeStep(),
               "rate", qp->sip.Get(), qp->dip.Get(), qp->sport, qp->dport,
               qp->m_rate.GetBitRate() * 1e-9);
#endif
        qp->m_rate =
            std::max(m_minRate, qp->m_rate * (1 - qp->Dctcp().m_alpha / 2));
#if PRINT_LOG
        printf("%.3lf\n", qp->m_rate.GetBitRate() * 1e-9);
#endif
        qp->Dctcp().m_caState = 1;
        qp->Dctcp().m_highSeq = qp->snd_nxt;
    }

    // additive inc
    if (qp->Dctcp().m_caState == 0 && new_batch)
        qp->m_rate = std::min(qp->m_max_rate, qp->m_rate + m_dctcp_rai);
}

/*********************
 * HPCC-PINT
 ********************/
void RdmaHw::SetPintSmplThresh(double p) {
    pint_smpl_thresh = (uint32_t)(65536 * p);
}
void RdmaHw::HandleAckHpPint(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                             CustomHeader& ch) {
    uint32_t ack_seq = ch.ack.seq;
    if (rand() % 65536 >= pint_smpl_thresh)
        return;
    // update rate
    if (ack_seq >
        qp->HpccPint()
            .m_lastUpdateSeq) { // if full RTT feedback is ready, do full update
        UpdateRateHpPint(qp, p, ch, false);
    } else { // do fast react
        UpdateRateHpPint(qp, p, ch, true);
    }
}

void RdmaHw::UpdateRateHpPint(Ptr<RdmaQueuePair> qp, Ptr<Packet> p,
                              CustomHeader& ch, bool fast_react) {
    uint32_t next_seq = qp->snd_nxt;
    if (qp->HpccPint().m_lastUpdateSeq == 0) { // first RTT
        qp->HpccPint().m_lastUpdateSeq = next_seq;
    } else {
        // check packet INT
        IntHeader& ih = ch.ack.ih;
        double U = Pint::decode_u(ih.GetPower());

        DataRate new_rate;
        int32_t new_incStage;
        double max_c = U / m_targetUtil;

        if (max_c >= 1 || qp->HpccPint().m_incStage >= m_miThresh) {
            new_rate = qp->HpccPint().m_curRate / max_c + m_rai;
            new_incStage = 0;
        } else {
            new_rate = qp->HpccPint().m_curRate + m_rai;
            new_incStage = qp->HpccPint().m_incStage + 1;
        }
        if (new_rate < m_minRate)
            new_rate = m_minRate;
        if (new_rate > qp->m_max_rate)
            new_rate = qp->m_max_rate;
        ChangeRate(qp, new_rate);
        if (!fast_react) {
            qp->HpccPint().m_curRate = new_rate;
            qp->HpccPint().m_incStage = new_incStage;
        }
        if (!fast_react) {
            if (next_seq > qp->HpccPint().m_lastUpdateSeq)
                qp->HpccPint().m_lastUpdateSeq = next_seq; //+ rand() % 2 * m_mtu;
        }
    }
}

// 20G, decrease to 2G in 500us:  18G   10us decrease 0.36G  50us decrease 1.8G
// bursttopo100G: 50G, decrease to 6G in 500us:  44G   5us decrease 0.44G  50us
// decrease 4.4G bursttopo100G: 50G, decrease to 6G in 250us:  44G   5us decrease
// 0.88G  50us decrease 8.8G bursttopo100G: 50G, decrease to 6G in 100us:  44G
// 5us decrease 2.2G  50us decrease 22G
void RdmaHw::UpdateRateArtificial(Ptr<RdmaQueuePair> qp) {
    if (qp->m_rate.GetBitRate() * 1e-9 <= 6) {
        return;
    }
    double target = qp->m_rate.GetBitRate() * 1e-9 - 0.88;
    double cur = qp->m_rate.GetBitRate() * 1e-9;
    double ratio = target / cur;
    qp->m_rate = qp->m_rate * std::min(1.0, ratio);
    Simulator::Schedule(MicroSeconds(5), &RdmaHw::UpdateRateArtificial, this,
                        qp);
}
void RdmaHw::ExtendPause(Ptr<RdmaQueuePair> qp, double pausetime) {
    if (pausetime > 0 &&
        ((qp->Mcc().m_stoptime.GetTimeStep() + pausetime) + qp->Mcc().m_pausetime) >
            qp->m_nextAvailBySP.GetTimeStep()) {

        qp->m_nextAvailBySP = qp->Mcc().m_stoptime +
                              NanoSeconds((uint64_t)(pausetime)) +
                              NanoSeconds((uint64_t)(qp->Mcc().m_pausetime));
        Time delta(0);
        if (qp->m_nextAvailBySP > Simulator::Now()) {
            delta = qp->m_nextAvailBySP - Simulator::Now();
        }
        qp->Mcc().m_rttonPause = qp->Mcc().rtt2;
        qp->Mcc().m_PauseTo = qp->m_nextAvailBySP;
        qp->Mcc().m_pausetime = pausetime + qp->Mcc().m_pausetime;

        if (delta.GetTimeStep() > 0) {
            if (qp->Mcc().m_eventResumeSend.IsRunning()) {
                Simulator::Cancel(qp->Mcc().m_eventResumeSend);
                qp->Mcc().m_sourcePaused = true;
                qp->Mcc().m_eventResumeSend =
                    Simulator::Schedule(NanoSeconds(delta.GetTimeStep()),
                                        &RdmaHw::ResumeSend, this, qp);
            } else {
                qp->Mcc().m_sourcePaused = true;
                qp->Mcc().m_eventResumeSend =
                    Simulator::Schedule(NanoSeconds(delta.GetTimeStep()),
                                        &RdmaHw::ResumeSend, this, qp);
            }
        }
    }
}

void RdmaHw::SetEarlyStop(uint32_t dip, uint16_t sport, uint16_t pg, uint64_t early_stop_time) {
    Ptr<RdmaQueuePair> qp = GetQp(dip, sport, pg);
    if (need_early_stop) {
        qp->EarlyStop().m_early_stop_event = Simulator::Schedule(NanoSeconds(early_stop_time) - Simulator::Now(), &RdmaHw::DoEarlyStop, this, qp);
    }
}

void RdmaHw::DoEarlyStop(Ptr<RdmaQueuePair> qp) {
    std::cout << "[RDMAHW_EARLY_STOP] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId() << " QP " << *qp << " Early stop" << std::endl;
    qp->SetEarlyStop(true);
}

/**********************
 * PowerTCP (Int/Delay versions) called from HandleAckHp function at the moment
 *********************/

 void RdmaHw::UpdateRatePower(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch, bool fast_react) {
	uint32_t next_seq = qp->snd_nxt;
	bool print = !fast_react || true;
	double prevRtt = qp->m_baseRtt;
	double prevCompletion = Simulator::Now().GetNanoSeconds();
	std::map<uint32_t, double>::iterator it = qp->rates.find(ch.ack.seq);
	DataRate old ;
	double rtt;

	if (it != qp->rates.end()) {
		prevRtt = Simulator::Now().GetNanoSeconds() - it->second;
		if (PowerTCPdelay) {
			qp->m_baseRtt = std::min(uint64_t(Simulator::Now().GetNanoSeconds() - it->second), qp->m_baseRtt);
		}
		prevCompletion = Simulator::Now().GetNanoSeconds();
        qp->rates.erase(it);
	}
	// check packet INT
	IntHeader &ih = ch.ack.ih;
    if (qp->Hp().m_lastUpdateSeq[0] == 0 && !PowerTCPdelay) {  // Legacy path 0
		qp->prevRtt = prevRtt;
		qp->prevCompletion = Simulator::Now().GetNanoSeconds();
		qp->Hp().m_lastUpdateSeq[0] = next_seq;  // Legacy path 0
		// store INT
		IntHeader &ih = ch.ack.ih;
		NS_ASSERT(ih.nhop <= IntHeader::maxHop);
		for (uint32_t i = 0; i < ih.nhop; i++)
			qp->Hp().hop[0][i] = ih.hop[i];  // Legacy path 0
    } else {
        if (ih.nhop <= IntHeader::maxHop) {
            double max_c = 0;
            bool inStable = false;
            // check each hop
            double U = 0;
            uint64_t dt = 0;
            bool updated[IntHeader::maxHop] = {false}, updated_any = false;
            NS_ASSERT(ih.nhop <= IntHeader::maxHop);
            for (uint32_t i = 0; i < ih.nhop; i++) {
                if (m_sampleFeedback) {
                    if (ih.hop[i].GetQlen() == 0 and fast_react)
                        continue;
                }
                updated[i] = updated_any = true;

                uint64_t tau = ih.hop[i].GetTimeDelta(qp->Hp().hop[0][i]);  // Legacy path 0
                double duration = tau * 1e-9;
                double txRate = (ih.hop[i].GetBytesDelta(qp->Hp().hop[0][i])) * 8.0 / duration;  // Legacy path 0
                double dqdt = ( double(ih.hop[i].GetQlen()) - double(qp->Hp().hop[0][i].GetQlen())) * 8.0 / duration;  // Legacy path 0
                double rxRate = dqdt + txRate;
                double u;

                if (!PowerTCPdelay) {
                    double A = rxRate;
                    if (A < ih.hop[i].GetLineRate()*0.5 )
                        A = ih.hop[i].GetLineRate()*0.5;
                    // Power = (dequeue rate + queue gradient) * (queue length + bandwidth * baseRtt)
                    // Same as Power = (Arrival rate) * (queue length + bandwidth * baseRtt)
                    double power = ( A ) * (double(ih.hop[i].GetQlen() * 8.0) + ih.hop[i].GetLineRate() * (qp->m_baseRtt * 1e-9));
                    double powerx = (power) / (ih.hop[i].GetLineRate() * (ih.hop[i].GetLineRate() * qp->m_baseRtt * 1e-9) );
                    u = powerx; // PowerTCP
                }
                else {
                    // delay approach
                    double A = ( double(prevRtt - qp->prevRtt) / (prevCompletion - qp->prevCompletion) + 1  );
                    if (A < 0.5)
                        A = 0.5;
                    double power = ( A ) * (prevRtt);
                    double powerx = (power) / (1.05 * qp->m_baseRtt);
                    u = powerx; // theta-PowerTCP
                }
                if (u > U) {
                    U = u;
                    if (PowerTCPdelay) {
                        dt = prevCompletion - qp->prevCompletion;
                    }
                    else {
                        dt = tau;
                    }
                    // std::cout << "[RDMAHW_POWERTCP] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
                    // << " QP " << *qp << " hop " << i << " prevqlen: " << qp->Hp().hop[0][i].GetQlen() << " curqlen: " << ih.hop[i].GetQlen()  // Legacy path 0
                    // << " txrate: " << txRate << " rxrate: " << rxRate << " u: " << u << " duration: " << duration
                    // << " m_cur_rate: " << qp->Hp().m_curRate[0].GetBitRate()*1e-9 << std::endl;  // Legacy path 0
                }
                qp->Hp().hop[0][i] = ih.hop[i];  // Legacy path 0
            }

            DataRate new_rate;
            int32_t new_incStage;
            DataRate new_rate_per_hop[IntHeader::maxHop];
            int32_t new_incStage_per_hop[IntHeader::maxHop];

            if (updated_any) {
                if (dt > 1.0 * qp->m_baseRtt)
                    dt = 1.0 * qp->m_baseRtt;

                if (U < 0) {
                    U = qp->Hp().u;
                }
                qp->Hp().u = (qp->Hp().u * (1.0 * qp->m_baseRtt - dt) + U * dt) / double(1.0 * qp->m_baseRtt);
                if (!PowerTCPdelay) {
                    max_c = qp->Hp().u / m_targetUtil;
                    new_rate = (0.9 * ( qp->Hp().m_curRate[0] / max_c + DataRate("150Mbps") ) + 0.1 * qp->Hp().m_curRate[0]);  // Legacy path 0
                    // std::cout << "[RDMAHW_POWERTCP] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
                    // << " QP " << *qp << " qp->Hp().u: " << qp->Hp().u << " max_c: " << max_c
                    // << " m_cur_rate: " << qp->Hp().m_curRate[0].GetBitRate()*1e-9 << " new_rate: " << new_rate.GetBitRate()*1e-9 << std::endl;  // Legacy path 0
                }
                else {
                    max_c = qp->Hp().u;
                    new_rate = (0.7 * ( qp->Hp().m_curRate[0] / max_c + DataRate("150Mbps") ) + 0.3 * qp->Hp().m_curRate[0]);  // Legacy path 0
                }
                if (new_rate < m_minRate)
                    new_rate = m_minRate;
                if (new_rate > qp->m_max_rate)
                    new_rate = qp->m_max_rate;
            }
            qp->prevRtt = prevRtt;
            qp->prevCompletion = Simulator::Now().GetNanoSeconds();
            if (updated_any) {
                ChangeRate(qp, new_rate);
            }
            if (!fast_react) {
                if (updated_any) {
                    qp->Hp().m_curRate[0] = new_rate;  // Legacy single-path uses index 0
                    qp->Hp().m_incStage[0] = new_incStage;
                }
            }
            if (!fast_react) {
                if (next_seq > qp->Hp().m_lastUpdateSeq[0])
                    qp->Hp().m_lastUpdateSeq[0] = next_seq;
            }
        }
	}
}

void RdmaHw::FastReactPower(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch) {
	if (m_fast_react)
		UpdateRatePower(qp, p, ch, true);
}
/***********************
 * Poseidon
 ***********************/
 #define PARA_P 525000
 #define PARA_K 25000

 double CalculateTarget(DataRate rate, double min_rate, double max_rate) {
     double target = PARA_P * (log(max_rate) - log(rate.GetBitRate())) / (log(max_rate) - log(min_rate)) + PARA_K;
     return target;
 }

 double UpdateRate(double mpd, double mpt, double m, double min_rate, double max_rate) {
     double ratio = exp((mpt - mpd) / PARA_P * (log(max_rate) - log(min_rate)) * m);
     return ratio;
 }

void RdmaHw::HandleAckPoseidon(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch) {
	uint32_t ack_seq = ch.ack.seq;
	uint32_t next_seq = qp->snd_nxt;
	uint64_t rtt = Simulator::Now().GetTimeStep() - ch.ack.ih.poseidon_pts;
	qp->m_rtt = rtt;
	// bool read = (rand() % 250 == 99);
    bool read = false;
	if (qp->Poseidon().m_lastUpdateSeq == 0) { // first RTT
		qp->Poseidon().m_lastUpdateSeq = next_seq;
		qp->Poseidon().m_lastUpdateTime = 0;
		// store INT
		IntHeader &ih = ch.ack.ih;
		NS_ASSERT(ih.poseidon_nhop <= IntHeader::maxHop);
		for (uint32_t i = 0; i < ih.poseidon_nhop; i++)
			qp->Poseidon().hop[i] = ih.poseidon_hop[i];
	} else {
		// get MPD (max per-hop delay) from packet INT
		IntHeader &ih = ch.ack.ih;

		double mpt = CalculateTarget(qp->Poseidon().m_curRate, m_poseidon_min_rate, m_poseidon_max_rate);
		double queue_length_total = 0.0;

		if (ih.poseidon_nhop <= IntHeader::maxHop){
			double cwnd = 1.0 * rtt * 1e-9 / qp->Poseidon().m_curRate.CalculateTxTime(qp->lastPktSize);

			double mpd = 0;
			double global_error_integral = 0.0;
			NS_ASSERT(ih.poseidon_nhop <= IntHeader::maxHop);
			for (uint32_t i = 0; i < ih.poseidon_nhop; ++i) {
				// get queue length.
				auto delay = ih.poseidon_hop[i].GetQlen();
				double signal = delay;

				queue_length_total += ih.poseidon_hop[i].GetQlen();

				// record the queue length for ports
				// int port = -1;
				// if (qp->sip.Get() == 0x0b000001) {
				// 	if (i == 0) port = 0;
				// 	else if (i == 1) port = 1;
				// 	else if (i == 2) port = 2;
				// } else if (qp->sip.Get() == 0x0b002001) {
				// 	if (i == 0) port = 3;
				// 	else if (i == 1) port = 1;
				// 	else if (i == 2) port = 2;
				// } else if (qp->sip.Get() == 0x0b003001) {
				// 	if (i == 0) port = 4;
				// 	else if (i == 1) port = 1;
				// 	else if (i == 2) port = 2;
				// } else if (qp->sip.Get() == 0x0b000101) {
				// 	if (i == 0) port = 0;
				// 	else if (i == 1) port = 5;
				// 	else if (i == 2) port = 7;
				// } else if (qp->sip.Get() == 0x0b000201) {
				// 	if (i == 0) port = 0;
				// 	else if (i == 1) port = 6;
				// 	else if (i == 2) port = 8;
				// }
				// if (read) {
				// 	printf("Port: %lu %d %.10lf\n", Simulator::Now().GetTimeStep(), port, signal);
				// }

				// record the queue length.
				qp->Poseidon().signals[i] = signal;
				// if (read) {
				// 	printf("SPort: %lu %d %.10lf\n", Simulator::Now().GetTimeStep(), port, qp->Poseidon().signals[i]);
				// }

				// find the mpd.
				if (qp->Poseidon().signals[i] > mpd) {
					mpd = qp->Poseidon().signals[i];
				}

				qp->Poseidon().hop[i] = ih.hop[i];
			}

			// if (read) {
			// 	printf("Queue: %lu %08x %.10lf\n", Simulator::Now().GetTimeStep(), qp->sip.Get(), queue_length_total);
			// }

			// calculate update ratio
			double update_ratio = UpdateRate(mpd, mpt, m_poseidon_para_m, m_poseidon_min_rate, m_poseidon_max_rate);
			if (update_ratio > 2.5) update_ratio = 2.5;
			else if (update_ratio < 0.4) update_ratio = 0.4;

			// if (read) {
			// 	printf("MPD: %.10lf ", mpd);
			// 	printf("Target: %.10lf\n", mpt);
			// 	printf("Update: %.10lf ", update_ratio);
			// 	printf("RTT: %.10lf us\n", rtt / 1000.0);
			// 	printf("Bitrate: %.10lf ", qp->Poseidon().m_curRate.GetBitRate() * 1.0);
			// 	printf("CWND: %f\n", cwnd);
			// }

			if (update_ratio < 1.0) {  // multiplicative decrease
				bool use_per_rtt_md = false;
				if (use_per_rtt_md) {
					if (Simulator::Now().GetTimeStep() - qp->Poseidon().m_lastUpdateTime >= rtt) {
						// printf("MD operation: %lu - %lu >= %lu\n", Simulator::Now().GetTimeStep(), qp->Poseidon().m_lastUpdateTime, rtt);
						qp->Poseidon().m_lastUpdateTime = Simulator::Now().GetTimeStep();
					} else {
						update_ratio = 1.0;
					}
				} else {
					update_ratio = 1 + (update_ratio - 1) / cwnd;
				}
			} else {  // multiplicative increase
				update_ratio = 1 + (update_ratio - 1) / cwnd;
			}

			// if (read) {
			// 	printf("ActualUpdate: %.10f\n", update_ratio);
			// }

			DataRate new_rate = qp->Poseidon().m_curRate * update_ratio;
			if (new_rate < m_minRate)
				new_rate = m_minRate;
			if (new_rate > qp->m_max_rate)
				new_rate = qp->m_max_rate;  // qp->m_max_rate;

			// if (read) {
			// 	printf("SMPD: %lu %08x %.10lf\n", Simulator::Now().GetTimeStep(), qp->sip.Get(), mpd);
			// }

			ChangeRate(qp, new_rate);
			qp->Poseidon().m_curRate = new_rate;

			// if (read) {
			// 	printf("Rate: %lu %08x %.10lf\n", Simulator::Now().GetTimeStep(), qp->sip.Get(), new_rate.GetBitRate()*1e-9);
			// }
		}
		if (next_seq > qp->Poseidon().m_lastUpdateSeq)
			qp->Poseidon().m_lastUpdateSeq = next_seq;
	}
}

/***********************
 * Swift
 ***********************/
void RdmaHw::HandleAckSwift(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch) {
	uint32_t ack_seq = ch.ack.seq;
	uint32_t next_seq = qp->snd_nxt;
    uint64_t delay = Simulator::Now().GetTimeStep() - ch.ack.ih.ts;
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t minrtt = m_pairRtt[srcid][dstid];
    qp->Swift().m_prev_cwnd = qp->Swift().m_cwnd;
    bool can_decrease = (Simulator::Now().GetTimeStep() - qp->Swift().m_lastDecreaseTime) >= minrtt;
    // bool can_decrease = (ack_seq >= qp->Swift().m_lastDecreaseSeq);
    uint64_t target_delay = CalculateSwiftTargetDelay(qp, p, ch);
    uint32_t num_acked = 1000;
    double max_cwnd = qp->m_max_rate.GetBitRate() * m_base_rtt * 1e-9 / 8;
    if (delay < target_delay) {
        qp->Swift().m_cwnd += m_swift_alpha / std::max(1.0, qp->Swift().m_cwnd) * num_acked;
    } else {
        if (can_decrease) {
            qp->Swift().m_cwnd = std::max(1.0 - m_swift_beta * (delay - target_delay) / delay, 1.0 - m_swift_max_mdf) * qp->Swift().m_cwnd;
        }
    }
    qp->Swift().m_cwnd = std::min(std::max(qp->Swift().m_cwnd, SWIFT_MIN_CWND), max_cwnd);
    if (qp->Swift().m_cwnd < qp->Swift().m_prev_cwnd) {
        qp->Swift().m_lastDecreaseSeq = qp->snd_nxt;
        qp->Swift().m_lastDecreaseTime = Simulator::Now().GetTimeStep();
    }
    if (qp->Swift().m_cwnd != qp->Swift().m_prev_cwnd) {
        // std::cout << "[RDMAHW_SWIFT] " << Simulator::Now().GetTimeStep() << " Node" << m_node->GetId()
        // << " QP " << *qp << " cwnd: " << qp->Swift().m_cwnd << " prev_cwnd: " << qp->Swift().m_prev_cwnd << " target_delay: " << target_delay << " delay: " << delay << std::endl;
        qp->SetWin(qp->Swift().m_cwnd);
        double new_rate = qp->Swift().m_cwnd * 8 * 1.048 / (minrtt * 1e-9);
        ChangeRate(qp, new_rate);
    }

    // if (qp->Swift().m_cwnd < 1){
    //     double new_rate = qp->Swift().m_cwnd * 8 * 1.048 / (m_base_rtt * 1e-9);
    //     ChangeRate(qp, new_rate);
    // } else {
    //     ChangeRate(qp, qp->m_max_rate.GetBitRate());
    // }
}

uint64_t RdmaHw::CalculateSwiftTargetDelay(Ptr<RdmaQueuePair> qp, Ptr<Packet> p, CustomHeader &ch) {
    // return 1.02 * m_base_rtt;
    uint16_t srcid = ((Ipv4Address(qp->dip).Get()) >> 8) & 0xffff;
    uint16_t dstid = ((Ipv4Address(qp->sip).Get()) >> 8) & 0xffff;
    uint64_t base_target = 1000 * 8.0 / qp->m_max_rate.GetBitRate() * 1e9 * 2 + 2 * 2000;
    uint64_t minrtt = m_pairRtt[srcid][dstid]; // minrtt = base_target + #hops * h
    return minrtt + std::max(0.0, std::min(qp->Swift().m_scale_alpha / sqrt(qp->Swift().m_cwnd) + qp->Swift().m_scale_beta, qp->Swift().m_fs_range));
}

void RdmaHw::PrintThroughput(Ptr<RdmaQueuePair> qp) {
    if (!m_printTput) {
        return;
    }
    // if (qp->m_tmp_txBytes > 0) {
        // calculate throughput in Gbps: bytes * 8 bits / (period_us * 1e-6) seconds
        double throughput = qp->m_tmp_txBytes * 8.0 / (PRINT_THROUGHPUT_PERIOD_US * 1e-6) / 1e9; // Gbps
        if (Simulator::Now().GetSeconds() > 2.0) {
            std::cout << "[PRINT_THROUGHPUT] " << Simulator::Now().GetNanoSeconds()
                      << " Node" << m_node->GetId() << " QP " << *qp
                      << " throughput " << throughput << " Gbps" << std::endl;
        }
        // reset counter for next period
        qp->m_tmp_txBytes = 0;
    // }
    // schedule next print for this QP
    if (m_printTput) {
        Simulator::Schedule(MicroSeconds(PRINT_THROUGHPUT_PERIOD_US), &RdmaHw::PrintThroughput, this, qp);
    }
}

void RdmaHw::PrintTotalOooNumber() {
    if (!m_printTotalOoo) {
        return;
    }
    // Aggregate two distinct per-nic quantities across all rx QPs on this node
    // (acting as a receiver):
    //   - total_ooo_degree:  sum of reorder distances (GetHighestSetBitIndex),
    //                        i.e. how far ahead the furthest OOO arrivals are.
    //   - total_buffer_pkts: sum of reorder-buffer occupancy (the actual number
    //                        of buffered OOO packets), which is what a real
    //                        reorder buffer must hold.
    uint64_t total_ooo_degree = 0;
    uint64_t total_buffer_pkts = 0;
    for (auto& kv : m_rxQpMap) {
        total_ooo_degree += kv.second->m_rxBitmap.GetHighestSetBitIndex();
        total_buffer_pkts += kv.second->m_rxBitmap.CountSetBits();
    }
    // Match SampleOooStat's population: an idle NIC has no receive-side
    // reorder state, and printing its zero every period would both dominate
    // percentile calculations and make all-host time-series tracing enormous.
    if (Simulator::Now().GetSeconds() > 2.0 && !m_rxQpMap.empty() &&
        (m_printTotalOooThreshold == 0 ||
         total_ooo_degree > m_printTotalOooThreshold)) {
        std::cout << "[PRINT_TOTAL_OOO_NUMBER] " << Simulator::Now().GetNanoSeconds()
                  << " Node" << m_node->GetId()
                  << " total_ooo_degree " << total_ooo_degree
                  << " total_buffer_pkts " << total_buffer_pkts
                  << " num_rx_qp " << m_rxQpMap.size() << std::endl;
    }
    // reschedule next sample
    Simulator::Schedule(MicroSeconds(m_printTotalOooIntervalUs),
                        &RdmaHw::PrintTotalOooNumber, this);
}

void RdmaHw::SampleOooStat() {
    if (!m_oooStatEnable) {
        return;
    }
    // Same NIC-level quantities as PrintTotalOooNumber, but accumulated into
    // histograms instead of printed. At the same sampling point, also record the
    // individual RX-QP reorder distance distribution (not summed across QPs).
    // Only sample after warmup (>2.0s), matching the print path, so steady-state
    // behavior is captured. Skip nodes with no active receiving flow (empty
    // m_rxQpMap): an idle NIC has nothing to reorder, and counting its zeros
    // would flood the distribution and crush the tail percentiles. Only NICs
    // that are actually receiving contribute.
    bool ooo_stat_ready = m_oooStatStartNs > 0
        ? (Simulator::Now().GetNanoSeconds() >= m_oooStatStartNs)
        : (Simulator::Now().GetSeconds() > 2.0);
    if (ooo_stat_ready && !m_rxQpMap.empty()) {
        uint64_t total_ooo_degree = 0;
        uint64_t total_buffer_pkts = 0;
        for (auto& kv : m_rxQpMap) {
            uint32_t qp_ooo_degree = kv.second->m_rxBitmap.GetHighestSetBitIndex();
            uint32_t qp_buffer_pkts = kv.second->m_rxBitmap.CountSetBits();
            total_ooo_degree += qp_ooo_degree;
            total_buffer_pkts += qp_buffer_pkts;
            m_qpOooDegreeHist[qp_ooo_degree]++;
        }
        m_oooDegreeHist[(uint32_t)total_ooo_degree]++;
        m_oooBufferHist[(uint32_t)total_buffer_pkts]++;
    }
    Simulator::Schedule(MicroSeconds(m_oooStatIntervalUs),
                        &RdmaHw::SampleOooStat, this);
}

} // namespace ns3
