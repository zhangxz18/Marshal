/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation;
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#undef PGO_TRAINING
#define PATH_TO_PGO_CONFIG "path_to_pgo_config"

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/error-model.h"
#include "ns3/global-route-manager.h"
#include "ns3/internet-module.h"
#include "ns3/ipv4-static-routing-helper.h"
#include "ns3/packet.h"
#include "ns3/point-to-point-helper.h"
#include "ns3/qbb-helper.h"
#include <fstream>
#include <iostream>
#include <limits>
#include <cmath>
#include <set>
#include <sstream>
#include <ns3/rdma-client-helper.h>
#include <ns3/rdma-client.h>
#include <ns3/rdma-driver.h>
#include <ns3/rdma.h>
#include <ns3/sim-setting.h>
#include <ns3/switch-node.h>
#include <ns3/common.h>
#include <time.h>
#include <unordered_map>


using namespace ns3;
using namespace std;

NS_LOG_COMPONENT_DEFINE("GENERIC_SIMULATION");

namespace {

const char *
GetCcModeName(uint32_t mode)
{
    switch (mode) {
    case CC_MODE_DCQCN:
        return "dcqcn";
    case 3:
        return "hpcc";
    case 7:
        return "timely";
    case 8:
        return "dctcp";
    case 10:
        return "hpcc-pint";
    case 15:
        return "acc";
    case CC_MODE_FILLPIPE:
        return "fpcc";
    case CC_MODE_POSEIDON:
        return "poseidon";
    case CC_MODE_SWIFT:
        return "swift";
    case CC_MODE_MPRDMA:
        return "mprdma";
    case CC_MODE_DCQCN_SHARED:
        return "dcqcn-shared";
    case CC_MODE_FALCON:
        return "falcon";
    case CC_MODE_STRACK:
        return "strack";
    case CC_MODE_NSCC:
        return "nscc";
    case CC_MODE_IDEAL:
        return "ideal";
    case CC_MODE_EQDS:
        return "eqds-rts";
    case CC_MODE_FPCC_COMBINEW:
        return "fpcc-mp";
    default:
        return "unknown";
    }
}

const char *
GetLbModeName(uint32_t mode)
{
    switch (mode) {
    case 0:
        return "random";
    case 1:
        return "round-robin";
    case 2:
        return "single-path";
    case 3:
        return "max-window";
    case LB_MODE_ACKRATE:
        return "ackrate";
    case LB_MODE_MPRDMA:
        return "mprdma";
    case LB_MODE_REPS:
        return "reps";
    case LB_MODE_FALCON:
        return "falcon";
    case LB_MODE_STRACK:
        return "strack";
    case 5:
        return "delayps";
    case LB_MODE_DEFICIT:
        return "deficit";
    default:
        return "unknown";
    }
}

} // namespace

uint32_t cc_mode = 1;
bool enable_qcn = true, use_dynamic_pfc_threshold = true, enable_tcd = false;
bool enable_tcd_cc = false; // enable tcd supported CC
uint32_t T_on = 24;         // tcd  100G 2us:48   400G 1us  24
//FPCC
double fpcc_ratio_qlen2rate = 1;
double fpcc_queue_len_offset = 0.1;
double fpcc_ratio_basertt2updateinterval = 0.2;
double fpcc_momentum = 0;
uint32_t fpcc_nout_rq_size = 5;
bool fpcc_use_injection_rate = false;
bool fpcc_use_fixed_queue_len = true;
uint32_t fpcc_mode = FPCC_CWND_RATE_MODE;
bool fpcc_lf_three_mode = false;
bool fpcc_fast_increase = true;
bool fpcc_slow_start = false;
bool fpcc_ssprobe = false;
bool fpcc_probe_rampup = false;
bool fpcc_probe_ack_rate_split = false;
bool fpcc_probe_persistent = false;
bool fpcc_disable_clear_all_past_long_tu = false;
bool ssprobe_bw_probe_red = false;
uint32_t ssprobe_bw_probe_queue_pkts = 10;

bool need_early_stop = false;

bool power_tcp_enabled = false;

uint32_t static_PFC_threshold = 512;
uint32_t packet_payload_size = 1000, l2_chunk_size = 0, l2_ack_interval = 0;
double pause_time = 5, simulator_stop_time = 3.01;
std::string data_rate, link_delay, topology_file, flow_file, trace_file,
    trace_output_file;
std::string fct_output_file = "fct.txt";
std::string pfc_output_file = "pfc.txt";
std::string link_event_file = "";

// Job/collective flows (ring allreduce, alltoall): when enabled, flows carry a
// job_id (for JCT grouping) and a trigger_id (dependency on another flow's
// completion). Default off -> legacy independent-flow behavior is unchanged.
bool enable_job_flows = false;
std::string jct_output_file = "jct.txt";
std::string job_segment_file = "";

// OOO degree / buffer aggregate statistics, accumulated inside RdmaHw and
// dumped once at sim end. NIC-level metrics sum all receive QPs on a host;
// QP-level metrics record each receive QP independently. No per-interval /
// per-node print.
bool ooo_stat_enable = false;
uint32_t ooo_stat_interval_us = 10;
uint64_t ooo_stat_start_ns = 0;
std::string ooo_stat_output_file = "ooostat.txt";

double alpha_resume_interval = 55, rp_timer, ewma_gain = 1 / 16;
double rate_decrease_interval = 4;
uint32_t fast_recovery_times = 5;
std::string rate_ai, rate_hai, min_rate = "100Mb/s";
std::string dctcp_rate_ai = "1000Mb/s";

bool clamp_target_rate = false, l2_back_to_zero = false;
double error_rate_per_link = 0.0;
double data_error_rate_per_link = 0.0;
uint32_t has_win = 1;
uint32_t global_t = 1;
uint32_t mi_thresh = 5;
bool var_win = false, fast_react = true;
bool multi_rate = true;
bool sample_feedback = false;
double pint_log_base = 1.05;
double pint_prob = 1.0;
double u_target = 0.95;
uint32_t int_multi = 1;
bool rate_bound = true;

uint32_t ack_high_prio = 0;
uint64_t link_down_time = 0;
uint32_t link_down_A = 32, link_down_B = 37;
uint32_t link_down_C = 35, link_down_D = 36;
// uint32_t link_down_C = 33, link_down_D = 34;

double poseidon_para_m = 0.25;
double poseidon_min_rate = 0.1 * 1000000000.0;
double poseidon_max_rate = 100.0 * 1000000000.0;

uint32_t enable_trace = 1;
uint32_t routing_mode = 0; // 0=ECMP (hash-per-flow, default), 1=per-packet random spraying

// Multipath configuration
bool multipath_enabled = false;
uint32_t multipath_num_paths = 0;  // 0 = auto-detect from routing table
uint32_t multipath_path_selection = 0;  // 0 = random, 1 = round-robin
uint32_t mp_shared_window = MP_WINDOW_MODE_PER_PATH;
uint32_t mprdma_late_ack_delta_pkts = 32;
double falcon_plb_target_delay_factor = 1.0;
bool falcon_ooo_send_enabled = false;
bool path_probe_based_ooo_send = false;
bool path_probe_use_forward_owd = true;
bool ooo_send_candidate_backfill = true;
std::string ideal_controller_window_file = "";
double delayps_max_delay_diff = std::numeric_limits<double>::max();

uint32_t buffer_size = 16;

// OOO receiving
uint32_t ooo_recv_win = 0;   // 0 = disabled
uint32_t ooo_retx_mode = 0;  // 0 = go-back-N, 1 = selective repeat, 2 = RTO + early retransmission
uint32_t rx_reliability_mode = 0; // 0 = legacy, 1 = NIC-shared reorder buffer
uint64_t reorder_buffer_size_bytes = 1200000;
uint32_t early_retx_threshold_pkts = 32;
double early_retx_recency_rtt_factor = 3.0;
double rack_reo_wnd_rtt_factor = 0.25;
bool rack_ignore_retx_ack_samples = false;
double tlp_pto_rtt_factor = 2.0;
bool recovery_stats = false;
bool recovery_nack_enabled = true;
double retx_rto_rtt_factor = 100.0;
double uet_loss_retx_factor = 1.5;
uint32_t uet_min_retx_pkts = 5;
bool enable_pfc = true;
uint32_t lossy_ingress_bytes = 0;
bool uet_rto_backoff = true;
bool uet_retx_cwnd_check = false;
bool ar_retx_cwnd_check = false;
bool ar_resource_nack_enabled = false;
bool uet_resource_nack_enabled = true;
bool mprdma_paper_scheduler = false;
bool falcon_nic_cc = false;
bool falcon_plb_repath = false;
bool nscc_inferred_loss = false;
uint32_t falcon_nic_target_bytes = 600000;
uint32_t falcon_nic_max_packets = 256;
double falcon_nic_ai_packets = 1.0;
double falcon_nic_md = 0.8;
double falcon_nic_max_md = 0.5;

uint32_t mprdma_recovery_threshold_pkts = 64;
uint32_t ooo_send_mode = 0;  // 0 = snd_nxt, 1 = FPCC queue-delay based
double ooo_send_threshold = 0.000001;
uint32_t ooo_send_stable_rtt_count = 4;
uint32_t ooo_send_max_skip_pkts = 100;
double ooo_send_dq_stable_abs_tol = 0.000001;

uint32_t qlen_dump_interval = 10000000, qlen_mon_interval = 100;
uint64_t qlen_mon_start = 2000000000, qlen_mon_end = 2100000000;
string qlen_mon_file;
bool qlen_mon_enabled = true;

// Debug-print enables. Defaults reproduce the previously hard-coded macro state:
// PRINT_TPUT/PRINT_OOO (rdma-hw.cc) and PRINT_UTIL/PRINT_QUEUE_PERIOD
// (switch-node.cc) were defined (enabled); PRINT_RATE/PRINT_FPCC were commented
// out (disabled). PRINT_TOTAL_OOO_NUMBER is new, so it defaults to disabled.
bool print_fpcc = false;
bool print_rate = false;
bool print_tput = true;
bool print_ooo = true;
bool print_ooo_arrival = true;
bool print_retx = false;
bool print_eqds = false;
uint32_t eqds_window_packets = 0;
double eqds_rts_rtt_factor = 10.0;
bool print_ooo_send_skip = false;
uint32_t ooo_send_skip_trace_src = std::numeric_limits<uint32_t>::max();
uint32_t ooo_send_skip_trace_dst = std::numeric_limits<uint32_t>::max();
uint32_t mp_path_rate_trace_src = 6;
uint32_t mp_path_rate_trace_dst = 10;
bool print_util = true;
bool print_queue_period = true;
bool print_queue_arrival = true;
bool print_path_map = false;
uint32_t print_queue_period_us = 10;
bool print_total_ooo_number = false;
uint32_t print_total_ooo_number_interval_us = 10;
uint32_t print_total_ooo_number_threshold = 0;

// Per-print node lists. An empty set means "enable on all nodes" (this preserves
// the prior behavior of prints that had no node filter). The non-empty defaults
// reproduce the node ranges that used to be hard-coded in the print bodies:
//   PRINT_OOO              -> node id in [10,13]
//   PRINT_UTIL/QUEUE       -> node id in [0,5]
// Lists are configured via the *_NODES keys, e.g. "PRINT_OOO_NODES 10 11 12 13".
std::set<uint32_t> print_fpcc_nodes;                              // all nodes
std::set<uint32_t> print_rate_nodes;                             // all nodes
std::set<uint32_t> print_tput_nodes;                             // all nodes
std::set<uint32_t> print_ooo_nodes = {10, 11, 12, 13};
std::set<uint32_t> print_util_nodes = {0, 1, 2, 3, 4, 5};
std::set<uint32_t> print_queue_period_nodes = {0, 1, 2, 3, 4, 5};
std::set<uint32_t> print_total_ooo_number_nodes = {10, 11, 12, 13};

unordered_map<uint64_t, uint32_t> rate2kmax, rate2kmin;
unordered_map<uint64_t, double> rate2pmax;

// Returns true if a per-node debug print should be enabled: the print must be
// globally enabled, and either the node list is empty (= all nodes) or it
// contains this node id.
static bool PrintNodeEnabled(bool globalEnable,
                             const std::set<uint32_t>& nodes, uint32_t nodeId) {
    return globalEnable && (nodes.empty() || nodes.count(nodeId) > 0);
}

/************************************************
 * Runtime varibles
 ***********************************************/
std::ifstream topof, flowf, tracef;

NodeContainer n;

uint64_t nic_rate;

uint64_t maxRtt, maxBdp, maxOwd;

struct Interface {
    uint32_t idx;
    bool up;
    uint64_t delay;
    uint64_t bw;

    Interface() : idx(0), up(false) {}
};
map<Ptr<Node>, map<Ptr<Node>, Interface>> nbr2if;
// Mapping destination to next hop for each node: <node, <dest, <nexthop0, ...>
// > >
map<Ptr<Node>, map<Ptr<Node>, vector<Ptr<Node>>>> nextHop;
map<Ptr<Node>, map<Ptr<Node>, uint64_t>> pairDelay;
map<Ptr<Node>, map<Ptr<Node>, uint64_t>> pairTxDelay;
map<uint32_t, map<uint32_t, uint64_t>> pairBw;
map<Ptr<Node>, map<Ptr<Node>, uint64_t>> pairBdp;
map<uint32_t, map<uint32_t, uint64_t>> pairRtt;

std::vector<Ipv4Address> serverAddress;

// maintain port number for each host pair
std::unordered_map<uint32_t, unordered_map<uint32_t, uint16_t>> portNumder;

struct FlowInput {
    uint32_t src, dst, pg, maxPacketCount, port, dport;
    double start_time;
    uint32_t idx;
    double early_stop_time;
    bool single_path_only;
    uint64_t fixed_rate_bps;
    int64_t job_id;      // job grouping for JCT (-1 = none); only in job mode
    int64_t trigger_id;  // global flow idx whose completion launches this flow
                         // (-1 = launch at start_time); only in job mode
};
FlowInput flow_input = {0};
uint32_t flow_num;

// Parse a v2 (job-mode) flow line:
//   src dst pg dport max_packet_count start_time job_id trigger_id
// Optional trailing fields mirror the legacy flow format:
//   ... single_path_only
//   ... single_path_only fixed_rate_gbps
bool ParseJobFlowLine(const std::string& line, FlowInput* input) {
    std::istringstream token_stream(line);
    std::string token;
    uint32_t token_count = 0;
    while (token_stream >> token) {
        token_count++;
    }
    NS_ABORT_MSG_IF(token_count != 8 && token_count != 9 && token_count != 10,
                    "Invalid job flow line '" << line << "' with "
                                              << token_count << " fields");

    std::istringstream s(line);
    input->single_path_only = false;
    input->fixed_rate_bps = 0;
    input->early_stop_time = 0;
    s >> input->src >> input->dst >> input->pg >> input->dport >>
        input->maxPacketCount >> input->start_time >> input->job_id >>
        input->trigger_id;
    if (s.fail()) {
        return false;
    }
    if (token_count >= 9) {
        uint32_t single_path_only = 0;
        s >> single_path_only;
        NS_ABORT_MSG_IF(single_path_only != 0 && single_path_only != 1,
                        "single_path_only must be 0 or 1 in job flow line '"
                            << line << "'");
        input->single_path_only = (single_path_only == 1);
    }
    if (token_count == 10) {
        double fixed_rate_gbps = 0;
        s >> fixed_rate_gbps;
        NS_ABORT_MSG_IF(fixed_rate_gbps < 0,
                        "fixed_rate_gbps must be non-negative in job flow line '"
                            << line << "'");
        input->fixed_rate_bps =
            static_cast<uint64_t>(std::llround(fixed_rate_gbps * 1e9));
    }
    return true;
}

bool ParseFlowInputLine(const std::string& line, FlowInput* input) {
    input->job_id = -1;
    input->trigger_id = -1;
    if (enable_job_flows) {
        // In job mode skip blank lines, otherwise require the v2 format.
        if (line.find_first_not_of(" \t\r\n") == std::string::npos) {
            return false;
        }
        NS_ABORT_MSG_IF(!ParseJobFlowLine(line, input),
                        "Failed to parse job flow line '" << line << "'");
        return true;
    }
    std::istringstream token_stream(line);
    std::string token;
    uint32_t token_count = 0;
    while (token_stream >> token) {
        token_count++;
    }
    if (token_count == 0) {
        return false;
    }

    uint32_t legacy_token_count = need_early_stop ? 7 : 6;
    uint32_t single_path_token_count = legacy_token_count + 1;
    uint32_t fixed_rate_token_count = legacy_token_count + 2;
    NS_ABORT_MSG_IF(token_count != legacy_token_count &&
                        token_count != single_path_token_count &&
                        token_count != fixed_rate_token_count,
                    "Invalid flow line '" << line << "' with " << token_count
                                          << " fields");

    std::istringstream line_stream(line);
    input->single_path_only = false;
    input->fixed_rate_bps = 0;
    line_stream >> input->src >> input->dst >> input->pg >> input->dport >>
        input->maxPacketCount >> input->start_time;
    NS_ABORT_MSG_IF(line_stream.fail(),
                    "Failed to parse flow line '" << line << "'");

    if (need_early_stop) {
        line_stream >> input->early_stop_time;
        NS_ABORT_MSG_IF(line_stream.fail(),
                        "Failed to parse early_stop_time in flow line '"
                            << line << "'");
    } else {
        input->early_stop_time = 0;
    }

    if (token_count >= single_path_token_count) {
        uint32_t single_path_only = 0;
        line_stream >> single_path_only;
        NS_ABORT_MSG_IF(single_path_only != 0 && single_path_only != 1,
                        "single_path_only must be 0 or 1 in flow line '"
                            << line << "'");
        input->single_path_only = (single_path_only == 1);
    }
    if (token_count == fixed_rate_token_count) {
        double fixed_rate_gbps = 0;
        line_stream >> fixed_rate_gbps;
        NS_ABORT_MSG_IF(fixed_rate_gbps < 0,
                        "fixed_rate_gbps must be non-negative in flow line '"
                            << line << "'");
        input->fixed_rate_bps =
            static_cast<uint64_t>(std::llround(fixed_rate_gbps * 1e9));
    }
    return true;
}

void ReadFlowInput() {
    if (flow_input.idx >= flow_num) {
        return;
    }

    std::string line;
    while (std::getline(flowf, line)) {
        if (!ParseFlowInputLine(line, &flow_input)) {
            continue;
        }
        if (flow_input.src > 20) {
            // flow_input.start_time = 2.02;
        }
        NS_ASSERT(n.Get(flow_input.src)->GetNodeType() == 0 &&
                  n.Get(flow_input.dst)->GetNodeType() == 0);
        return;
    }

    NS_ABORT_MSG("Flow file ended before reading all declared flows");
}

void ScheduleFlowInputs() {
    while (flow_input.idx < flow_num &&
           Seconds(flow_input.start_time) == Simulator::Now()) {
        uint32_t port = portNumder[flow_input.src]
                                  [flow_input.dst]++; // get a new port number
        RdmaClientHelper clientHelper(
            flow_input.pg, serverAddress[flow_input.src],
            serverAddress[flow_input.dst], port, flow_input.dport,
            flow_input.maxPacketCount,
            has_win
                ? (global_t == 1
                       ? maxBdp
                       : pairBdp[n.Get(flow_input.src)][n.Get(flow_input.dst)])
                : 0,
            global_t == 1 ? maxRtt : pairRtt[flow_input.src][flow_input.dst]);
        clientHelper.SetAttribute("SinglePathOnly",
                                  BooleanValue(flow_input.single_path_only));
        clientHelper.SetAttribute("FixedRateBps",
                                  UintegerValue(flow_input.fixed_rate_bps));
        if (need_early_stop) {
            clientHelper.SetAttribute("EarlyStopTime", UintegerValue(uint64_t(flow_input.early_stop_time * 1e9)));
        } else {
            clientHelper.SetAttribute("EarlyStopTime", UintegerValue(0));
        }
        ApplicationContainer appCon =
            clientHelper.Install(n.Get(flow_input.src));
        appCon.Start(Time(0));
        // std::cout<<"Flow "<<flow_input.idx<<" start"<<std::endl;

        // get the next flow input
        flow_input.idx++;
        ReadFlowInput();
    }

    // schedule the next time to run this function
    if (flow_input.idx < flow_num) {
        Simulator::Schedule(Seconds(flow_input.start_time) - Simulator::Now(),
                            ScheduleFlowInputs);
    } else { // no more flows, close the file
        flowf.close();
    }
}

/************************************************
 * Job/collective flows: dependency + JCT
 ***********************************************/
struct JobStat {
    uint64_t startNs = UINT64_MAX;
    uint64_t finishNs = 0;
    uint64_t totalBytes = 0;
    uint32_t totalFlows = 0;
    uint32_t doneFlows = 0;
};

std::vector<FlowInput> g_allFlows;                 // all flows, indexed by file order
std::map<int64_t, std::vector<int>> g_triggerMap; // trigger flow idx -> dependents
std::map<int64_t, JobStat> g_jobStat;             // job_id -> stats
std::map<uint64_t, int> g_flowIdxByPort;          // (src,dst,sport) -> flow idx
std::map<int, uint16_t> g_flowSportByIdx;          // flow idx -> source port

struct SegmentDependency {
    int dependentFlowIdx = -1;
    uint64_t addBytes = 0;
};

struct SegmentGate {
    uint64_t initialAllowed = UINT64_MAX;
    uint64_t segmentBytes = 0;
    uint32_t numSegments = 0;
    uint32_t completedSegments = 0;
};

bool g_enableSegmentDependencies = false;
std::map<int, SegmentGate> g_segmentGate;
std::map<std::pair<int, uint32_t>, std::vector<SegmentDependency>>
    g_segmentTriggerMap; // (trigger flow idx, 1-based completed segment) -> deps

static inline uint64_t FlowPortKey(uint32_t src, uint32_t dst, uint16_t sport) {
    return ((uint64_t)src << 40) | ((uint64_t)dst << 16) | (uint64_t)sport;
}

void LoadJobSegmentDependencies() {
    if (job_segment_file.empty()) {
        return;
    }
    std::ifstream segf(job_segment_file.c_str());
    NS_ABORT_MSG_IF(!segf.good(),
                    "Failed to open JOB_SEGMENT_FILE " << job_segment_file);

    std::string tag;
    while (segf >> tag) {
        if (tag.size() > 0 && tag[0] == '#') {
            std::string rest;
            std::getline(segf, rest);
            continue;
        }
        if (tag == "F") {
            int idx;
            SegmentGate gate;
            segf >> idx >> gate.initialAllowed >> gate.segmentBytes >>
                gate.numSegments;
            NS_ABORT_MSG_IF(segf.fail(), "Bad F line in " << job_segment_file);
            NS_ABORT_MSG_IF(idx < 0 || idx >= (int)g_allFlows.size(),
                            "Segment metadata flow idx out of range: " << idx);
            g_segmentGate[idx] = gate;
        } else if (tag == "D") {
            int triggerIdx, dependentIdx;
            uint32_t triggerSegment;
            uint64_t addBytes;
            segf >> triggerIdx >> triggerSegment >> dependentIdx >> addBytes;
            NS_ABORT_MSG_IF(segf.fail(), "Bad D line in " << job_segment_file);
            NS_ABORT_MSG_IF(triggerIdx < 0 ||
                                triggerIdx >= (int)g_allFlows.size() ||
                                dependentIdx < 0 ||
                                dependentIdx >= (int)g_allFlows.size(),
                            "Segment dependency flow idx out of range");
            SegmentDependency dep;
            dep.dependentFlowIdx = dependentIdx;
            dep.addBytes = addBytes;
            g_segmentTriggerMap[std::make_pair(triggerIdx, triggerSegment)]
                .push_back(dep);
        } else {
            NS_ABORT_MSG("Unknown token '" << tag << "' in "
                                          << job_segment_file);
        }
    }
    g_enableSegmentDependencies = !g_segmentGate.empty();
}

void AddJobFlowAllowance(int flowIdx, uint64_t addBytes) {
    NS_ABORT_MSG_IF(flowIdx < 0 || flowIdx >= (int)g_allFlows.size(),
                    "AddJobFlowAllowance flow idx out of range");
    auto sportIt = g_flowSportByIdx.find(flowIdx);
    NS_ABORT_MSG_IF(sportIt == g_flowSportByIdx.end(),
                    "Dependent persistent flow " << flowIdx
                                                 << " has not been launched");
    FlowInput& f = g_allFlows[flowIdx];
    Ptr<RdmaDriver> rdma = n.Get(f.src)->GetObject<RdmaDriver>();
    Ptr<RdmaQueuePair> qp =
        rdma->m_rdma->GetQp(serverAddress[f.dst].Get(), sportIt->second, f.pg);
    NS_ABORT_MSG_IF(qp == NULL,
                    "Cannot find sender QP for persistent flow " << flowIdx);
    qp->AddJobAllowedBytes(addBytes);
    uint32_t nic_idx = rdma->m_rdma->GetNicIdxOfQp(qp);
    rdma->m_rdma->m_nic[nic_idx].dev->TriggerTransmit();
}

void OnJobSegmentProgress(uint32_t src, uint32_t dst, uint16_t sport,
                          uint16_t dport, uint16_t pg,
                          uint64_t completedBytes) {
    if (!g_enableSegmentDependencies) {
        return;
    }
    (void)dport;
    (void)pg;
    auto flowIt = g_flowIdxByPort.find(FlowPortKey(src, dst, sport));
    if (flowIt == g_flowIdxByPort.end()) {
        return;
    }
    int idx = flowIt->second;
    auto gateIt = g_segmentGate.find(idx);
    if (gateIt == g_segmentGate.end()) {
        return;
    }
    SegmentGate& gate = gateIt->second;
    if (gate.segmentBytes == 0) {
        return;
    }
    while (gate.completedSegments < gate.numSegments &&
           completedBytes >=
               (uint64_t)(gate.completedSegments + 1) * gate.segmentBytes) {
        gate.completedSegments++;
        auto depIt =
            g_segmentTriggerMap.find(std::make_pair(idx, gate.completedSegments));
        if (depIt == g_segmentTriggerMap.end()) {
            continue;
        }
        for (const SegmentDependency& dep : depIt->second) {
            AddJobFlowAllowance(dep.dependentFlowIdx, dep.addBytes);
        }
    }
}

// Install and start flow g_allFlows[idx] at the current simulation time. Mirrors
// the RdmaClient setup in ScheduleFlowInputs and registers the (src,dst,sport)
// -> idx mapping so qp_finish can attribute completion to this flow.
void LaunchFlow(int idx) {
    FlowInput& f = g_allFlows[idx];
    uint16_t port = portNumder[f.src][f.dst]++; // unique sport per host pair
    RdmaClientHelper clientHelper(
        f.pg, serverAddress[f.src], serverAddress[f.dst], port, f.dport,
        f.maxPacketCount,
        has_win ? (global_t == 1 ? maxBdp : pairBdp[n.Get(f.src)][n.Get(f.dst)])
                : 0,
        global_t == 1 ? maxRtt : pairRtt[f.src][f.dst]);
    clientHelper.SetAttribute("SinglePathOnly",
                              BooleanValue(f.single_path_only));
    clientHelper.SetAttribute("FixedRateBps", UintegerValue(f.fixed_rate_bps));
    uint64_t initialAllowed = UINT64_MAX;
    auto gateIt = g_segmentGate.find(idx);
    if (gateIt != g_segmentGate.end()) {
        initialAllowed = gateIt->second.initialAllowed;
    }
    clientHelper.SetAttribute("InitialAllowedBytes",
                              UintegerValue(initialAllowed));
    clientHelper.SetAttribute("EarlyStopTime", UintegerValue(0));
    ApplicationContainer appCon = clientHelper.Install(n.Get(f.src));
    appCon.Start(Time(0));

    g_flowIdxByPort[FlowPortKey(f.src, f.dst, port)] = idx;
    g_flowSportByIdx[idx] = port;
    if (f.job_id >= 0) {
        JobStat& js = g_jobStat[f.job_id];
        uint64_t now = Simulator::Now().GetNanoSeconds();
        if (now < js.startNs)
            js.startNs = now;
    }
}

// Read the whole flow file into g_allFlows and build the trigger / job tables.
void LoadJobFlows() {
    std::string line;
    uint32_t parsed = 0;
    while (parsed < flow_num && std::getline(flowf, line)) {
        FlowInput f = {0};
        if (!ParseFlowInputLine(line, &f)) {
            continue;
        }
        f.idx = g_allFlows.size();
        NS_ASSERT(n.Get(f.src)->GetNodeType() == 0 &&
                  n.Get(f.dst)->GetNodeType() == 0);
        g_allFlows.push_back(f);
        parsed++;
    }
    NS_ABORT_MSG_IF(parsed != flow_num,
                    "Job flow file ended before reading all declared flows");

    for (auto& f : g_allFlows) {
        if (f.job_id >= 0) {
            JobStat& js = g_jobStat[f.job_id];
            js.totalFlows++;
            js.totalBytes += f.maxPacketCount;
        }
        if (f.trigger_id >= 0) {
            NS_ABORT_MSG_IF(f.trigger_id >= (int64_t)g_allFlows.size(),
                            "trigger_id out of range in flow " << f.idx);
            g_triggerMap[f.trigger_id].push_back(f.idx);
        }
    }
    LoadJobSegmentDependencies();

    // schedule all root flows (no dependency) at their start_time
    for (auto& f : g_allFlows) {
        if (f.trigger_id < 0) {
            Simulator::Schedule(Seconds(f.start_time), &LaunchFlow, (int)f.idx);
        }
    }
    flowf.close();
}

// Called from qp_finish when a flow completes (job mode only): record JCT
// contribution and launch any dependent flows.
void OnJobFlowComplete(uint32_t src, uint32_t dst, uint16_t sport) {
    auto it = g_flowIdxByPort.find(FlowPortKey(src, dst, sport));
    if (it == g_flowIdxByPort.end())
        return; // not a tracked job flow
    int idx = it->second;
    FlowInput& f = g_allFlows[idx];
    uint64_t now = Simulator::Now().GetNanoSeconds();
    if (f.job_id >= 0) {
        JobStat& js = g_jobStat[f.job_id];
        if (now > js.finishNs)
            js.finishNs = now;
        js.doneFlows++;
    }
    auto dep = g_triggerMap.find(idx);
    if (!g_enableSegmentDependencies && dep != g_triggerMap.end()) {
        for (int j : dep->second)
            LaunchFlow(j);
    }
}

// Merge per-node OOO/buffer histograms across all hosts.  NIC-level degree and
// buffer histograms are sampled per receiver NIC; QP-level degree is sampled per
// receiving QP at the same sampling ticks.
void WriteOooStatOutput() {
    if (!ooo_stat_enable)
        return;
    std::map<uint32_t, uint64_t> degHist, bufHist, qpDegHist;
    for (uint32_t i = 0; i < n.GetN(); i++) {
        if (n.Get(i)->GetNodeType() != 0)
            continue;
        Ptr<RdmaDriver> rdma = n.Get(i)->GetObject<RdmaDriver>();
        if (rdma == NULL || rdma->m_rdma == NULL)
            continue;
        for (auto& kv : rdma->m_rdma->GetOooDegreeHist())
            degHist[kv.first] += kv.second;
        for (auto& kv : rdma->m_rdma->GetOooBufferHist())
            bufHist[kv.first] += kv.second;
        for (auto& kv : rdma->m_rdma->GetQpOooDegreeHist())
            qpDegHist[kv.first] += kv.second;
    }
    auto stats = [](const std::map<uint32_t, uint64_t>& h, double& avg,
                    double& p99, double& maxVal, uint64_t& count) {
        count = 0;
        double sum = 0;
        for (auto& kv : h) {
            count += kv.second;
            sum += (double)kv.first * kv.second;
        }
        avg = count ? sum / count : 0.0;
        p99 = 0.0;
        if (count) {
            uint64_t target = (uint64_t)(0.99 * count); // 99th percentile rank
            uint64_t cum = 0;
            for (auto& kv : h) {
                cum += kv.second;
                if (cum > target) {
                    p99 = kv.first;
                    break;
                }
            }
        }
        maxVal = h.empty() ? 0.0 : h.rbegin()->first;
    };
    double degAvg, degP99, degMax, bufAvg, bufP99, bufMax, qpDegAvg, qpDegP99, qpDegMax;
    uint64_t degCount, bufCount, qpDegCount;
    stats(degHist, degAvg, degP99, degMax, degCount);
    stats(bufHist, bufAvg, bufP99, bufMax, bufCount);
    stats(qpDegHist, qpDegAvg, qpDegP99, qpDegMax, qpDegCount);
    (void)degMax;
    (void)bufMax;
    (void)qpDegAvg;
    FILE* out = fopen(ooo_stat_output_file.c_str(), "w");
    if (!out)
        return;
    // Line 1-2: summary (kept for back-compat). Then the full merged histograms
    // (value count), so any percentile / max can be recomputed in post-processing
    // without re-running the simulation.
    fprintf(out, "ooo_degree_avg ooo_degree_p99 buffer_avg buffer_p99 num_samples "
                 "qp_ooo_degree_p99 qp_ooo_degree_max qp_ooo_degree_num_samples\n");
    fprintf(out, "%.6f %.6f %.6f %.6f %lu %.6f %.6f %lu\n",
            degAvg, degP99, bufAvg, bufP99, degCount, qpDegP99, qpDegMax,
            qpDegCount);
    fprintf(out, "# degree_hist value count\n");
    for (auto& kv : degHist)
        fprintf(out, "%u %lu\n", kv.first, kv.second);
    fprintf(out, "# buffer_hist value count\n");
    for (auto& kv : bufHist)
        fprintf(out, "%u %lu\n", kv.first, kv.second);
    fprintf(out, "# qp_degree_hist value count\n");
    for (auto& kv : qpDegHist)
        fprintf(out, "%u %lu\n", kv.first, kv.second);
    fclose(out);
}

void WriteJctOutput() {
    if (!enable_job_flows)
        return;
    FILE* out = fopen(jct_output_file.c_str(), "w");
    if (!out)
        return;
    // job_id num_flows done_flows total_bytes start_ns finish_ns jct_ns
    // done_flows < num_flows means the job did NOT finish within the sim window;
    // jct_ns is then only the last *completed* flow and must not be trusted.
    for (auto& kv : g_jobStat) {
        const JobStat& js = kv.second;
        uint64_t start = (js.startNs == UINT64_MAX) ? 0 : js.startNs;
        uint64_t jct = (js.finishNs > start) ? (js.finishNs - start) : 0;
        fprintf(out, "%ld %u %u %lu %lu %lu %lu\n", (long)kv.first,
                js.totalFlows, js.doneFlows, js.totalBytes, start, js.finishNs,
                jct);
    }
    fclose(out);
}

Ipv4Address node_id_to_ip(uint32_t id) {
    return Ipv4Address(0x0b000001 + ((id / 256) * 0x00010000) +
                       ((id % 256) * 0x00000100));
}

uint32_t ip_to_node_id(Ipv4Address ip) { return (ip.Get() >> 8) & 0xffff; }

void qp_finish(FILE* fout, Ptr<RdmaQueuePair> q) {
    uint32_t sid = ip_to_node_id(q->sip), did = ip_to_node_id(q->dip);
    uint64_t base_rtt = pairRtt[sid][did], b = pairBw[sid][did];
    uint32_t total_bytes =
        q->m_size +
        ((q->m_size - 1) / packet_payload_size + 1) *
            (CustomHeader::GetStaticWholeHeaderSize() -
             IntHeader::GetStaticSize()); // translate to the minimum bytes
                                          // required (with header but no INT)
    uint64_t standalone_fct = base_rtt + total_bytes * 8000000000lu / b;
    // sip, dip, sport, dport, size (B), start_time, fct (ns), standalone_fct
    // (ns)
    fprintf(fout, "%08x %08x %u %u %lu %lu %lu %lu\n", q->sip.Get(),
            q->dip.Get(), q->sport, q->dport, q->m_size,
            q->startTime.GetTimeStep(),
            (Simulator::Now() - q->startTime).GetTimeStep(), standalone_fct);
    fflush(fout);

    // job/collective bookkeeping + dependent-flow launch
    if (enable_job_flows) {
        OnJobFlowComplete(sid, did, q->sport);
    }

    // remove rxQp from the receiver
    Ptr<Node> dstNode = n.Get(did);
    Ptr<RdmaDriver> rdma = dstNode->GetObject<RdmaDriver>();
    rdma->m_rdma->DeleteRxQp(q->sip.Get(), q->m_pg, q->sport);
}

void get_pfc(FILE* fout, Ptr<QbbNetDevice> dev, uint32_t type) {
    fprintf(fout, "%lu %u %u %u %u\n", Simulator::Now().GetTimeStep(),
            dev->GetNode()->GetId(), dev->GetNode()->GetNodeType(),
            dev->GetIfIndex(), type);
}

struct QlenDistribution {
    vector<uint32_t>
        cnt; // cnt[i] is the number of times that the queue len is i KB

    void add(uint32_t qlen) {
        uint32_t kb = qlen / 1000;
        if (cnt.size() < kb + 1)
            cnt.resize(kb + 1);
        cnt[kb]++;
    }
};
map<uint32_t, map<uint32_t, QlenDistribution>> queue_result;
void monitor_buffer(FILE* qlen_output, NodeContainer* n) {
    for (uint32_t i = 0; i < n->GetN(); i++) {
        if (n->Get(i)->GetNodeType() == 1) { // is switch
            Ptr<SwitchNode> sw = DynamicCast<SwitchNode>(n->Get(i));
            if (queue_result.find(i) == queue_result.end())
                queue_result[i];
            for (uint32_t j = 1; j < sw->GetNDevices(); j++) {
                uint32_t size = 0;
                for (uint32_t k = 0; k < SwitchMmu::qCnt; k++)
                    size += sw->m_mmu->egress_bytes[j][k];
                queue_result[i][j].add(size);
            }
        }
    }
    if (Simulator::Now().GetTimeStep() % qlen_dump_interval == 0) {
        fprintf(qlen_output, "time: %lu\n", Simulator::Now().GetTimeStep());
        for (auto& it0 : queue_result)
            for (auto& it1 : it0.second) {
                fprintf(qlen_output, "%u %u", it0.first, it1.first);
                auto& dist = it1.second.cnt;
                for (uint32_t i = 0; i < dist.size(); i++)
                    fprintf(qlen_output, " %u", dist[i]);
                fprintf(qlen_output, "\n");
            }
        fflush(qlen_output);
    }
    if (Simulator::Now().GetTimeStep() < qlen_mon_end)
        Simulator::Schedule(NanoSeconds(qlen_mon_interval), &monitor_buffer,
                            qlen_output, n);
}

void CalculateRoute(Ptr<Node> host) {
    // queue for the BFS.
    vector<Ptr<Node>> q;
    // Distance from the host to each node.
    map<Ptr<Node>, int> dis;
    map<Ptr<Node>, uint64_t> delay;
    map<Ptr<Node>, uint64_t> txDelay;
    map<Ptr<Node>, uint64_t> bw;
    // init BFS.
    q.push_back(host);
    dis[host] = 0;
    delay[host] = 0;
    txDelay[host] = 0;
    bw[host] = 0xfffffffffffffffflu;
    // BFS.
    for (int i = 0; i < (int)q.size(); i++) {
        Ptr<Node> now = q[i];
        int d = dis[now];
        for (auto it = nbr2if[now].begin(); it != nbr2if[now].end(); it++) {
            // skip down link
            if (!it->second.up)
                continue;
            Ptr<Node> next = it->first;
            // If 'next' have not been visited.
            if (dis.find(next) == dis.end()) {
                dis[next] = d + 1;
                delay[next] = delay[now] + it->second.delay;
                txDelay[next] = txDelay[now] + packet_payload_size *
                                                   1000000000lu * 8 /
                                                   it->second.bw;
                bw[next] = std::min(bw[now], it->second.bw);
                // we only enqueue switch, because we do not want packets to go
                // through host as middle point
                if (next->GetNodeType() == 1)
                    q.push_back(next);
            }
            // if 'now' is on the shortest path from 'next' to 'host'.
            if (d + 1 == dis[next]) {
                nextHop[next][host].push_back(now);
            }
        }
    }
    for (auto it : delay)
        pairDelay[it.first][host] = it.second;
    for (auto it : txDelay)
        pairTxDelay[it.first][host] = it.second;
    for (auto it : bw)
        pairBw[it.first->GetId()][host->GetId()] = it.second;
}

void CalculateRoutes(NodeContainer& n) {
    for (int i = 0; i < (int)n.GetN(); i++) {
        Ptr<Node> node = n.Get(i);
        if (node->GetNodeType() == 0)
            CalculateRoute(node);
    }
}

void SetRoutingEntries() {
    // For each node.
    for (auto i = nextHop.begin(); i != nextHop.end(); i++) {
        Ptr<Node> node = i->first;
        auto& table = i->second;
        for (auto j = table.begin(); j != table.end(); j++) {
            // The destination node.
            Ptr<Node> dst = j->first;
            // The IP address of the dst.
            Ipv4Address dstAddr =
                dst->GetObject<Ipv4>()->GetAddress(1, 0).GetLocal();
            // The next hops towards the dst.
            vector<Ptr<Node>> nexts = j->second;
            for (int k = 0; k < (int)nexts.size(); k++) {
                Ptr<Node> next = nexts[k];
                uint32_t interface = nbr2if[node][next].idx;
                if (node->GetNodeType() == 1)
                    DynamicCast<SwitchNode>(node)->AddTableEntry(dstAddr,
                                                                 interface);
                else {
                    node->GetObject<RdmaDriver>()->m_rdma->AddTableEntry(
                        dstAddr, interface);
                }
            }
        }
    }
}

void RefreshSwitchPortConfig(Ptr<Node> node, uint32_t ifIndex) {
    if (node->GetNodeType() != 1) {
        return;
    }
    Ptr<SwitchNode> sw = DynamicCast<SwitchNode>(node);
    Ptr<QbbNetDevice> dev = DynamicCast<QbbNetDevice>(node->GetDevice(ifIndex));
    if (sw == NULL || dev == NULL || sw->m_mmu == NULL) {
        return;
    }
    uint64_t rate = dev->GetDataRate().GetBitRate();
    NS_ABORT_MSG_IF(rate2kmin.find(rate) == rate2kmin.end(),
                    "must set kmin for each runtime link speed");
    NS_ABORT_MSG_IF(rate2kmax.find(rate) == rate2kmax.end(),
                    "must set kmax for each runtime link speed");
    NS_ABORT_MSG_IF(rate2pmax.find(rate) == rate2pmax.end(),
                    "must set pmax for each runtime link speed");
    sw->m_mmu->ConfigEcn(ifIndex, rate2kmin[rate], rate2kmax[rate],
                         rate2pmax[rate]);
    uint64_t delay = DynamicCast<QbbChannel>(dev->GetChannel())
                         ->GetDelay()
                         .GetTimeStep();
    uint32_t headroom = rate * delay / 8 / 1000000000 * 3;
    sw->m_mmu->ConfigHdrm(ifIndex, headroom);
}

// take down the link between a and b, and redo the routing
void TakeDownLink(NodeContainer n, Ptr<Node> a, Ptr<Node> b) {
    if (!nbr2if[a][b].up)
        return;
    // take down link between a and b
    nbr2if[a][b].up = nbr2if[b][a].up = false;
    nextHop.clear();
    CalculateRoutes(n);
    // clear routing tables
    for (uint32_t i = 0; i < n.GetN(); i++) {
        if (n.Get(i)->GetNodeType() == 1)
            DynamicCast<SwitchNode>(n.Get(i))->ClearTable();
        else
            n.Get(i)->GetObject<RdmaDriver>()->m_rdma->ClearTable();
    }
    DynamicCast<QbbNetDevice>(a->GetDevice(nbr2if[a][b].idx))->TakeDown();
    DynamicCast<QbbNetDevice>(b->GetDevice(nbr2if[b][a].idx))->TakeDown();
    // reset routing table
    SetRoutingEntries();

    // redistribute qp on each host
    for (uint32_t i = 0; i < n.GetN(); i++) {
        if (n.Get(i)->GetNodeType() == 0)
            n.Get(i)->GetObject<RdmaDriver>()->m_rdma->RedistributeQp();
    }
}

// Runtime failure model for transient control-plane lag: mark the physical link
// down, but keep all routing/QP state unchanged so packets continue to follow
// stale routes until another mechanism changes them.
void TakeDownLinkWithoutRouteUpdate(Ptr<Node> a, Ptr<Node> b) {
    if (!nbr2if[a][b].up)
        return;
    nbr2if[a][b].up = nbr2if[b][a].up = false;
    DynamicCast<QbbNetDevice>(a->GetDevice(nbr2if[a][b].idx))->TakeDown();
    DynamicCast<QbbNetDevice>(b->GetDevice(nbr2if[b][a].idx))->TakeDown();
}

void ChangeLinkRate(Ptr<Node> a, Ptr<Node> b, const std::string& rate) {
    NS_ABORT_MSG_IF(nbr2if[a].find(b) == nbr2if[a].end(),
                    "runtime rate event references a missing link");
    Ptr<QbbNetDevice> adev =
        DynamicCast<QbbNetDevice>(a->GetDevice(nbr2if[a][b].idx));
    Ptr<QbbNetDevice> bdev =
        DynamicCast<QbbNetDevice>(b->GetDevice(nbr2if[b][a].idx));
    DataRate newRate(rate);
    adev->SetDataRate(newRate);
    bdev->SetDataRate(newRate);
    nbr2if[a][b].bw = nbr2if[b][a].bw = newRate.GetBitRate();
    RefreshSwitchPortConfig(a, nbr2if[a][b].idx);
    RefreshSwitchPortConfig(b, nbr2if[b][a].idx);
    std::cout << "[LINK_EVENT] time=" << Simulator::Now().GetSeconds()
              << " action=rate src=" << a->GetId() << " dst=" << b->GetId()
              << " rate=" << rate << std::endl;
}

void ChangeLinkDelay(Ptr<Node> a, Ptr<Node> b, const std::string& delay) {
    NS_ABORT_MSG_IF(nbr2if[a].find(b) == nbr2if[a].end(),
                    "runtime delay event references a missing link");
    Ptr<QbbNetDevice> adev =
        DynamicCast<QbbNetDevice>(a->GetDevice(nbr2if[a][b].idx));
    Ptr<QbbNetDevice> bdev =
        DynamicCast<QbbNetDevice>(b->GetDevice(nbr2if[b][a].idx));
    Ptr<QbbChannel> ach = DynamicCast<QbbChannel>(adev->GetChannel());
    Ptr<QbbChannel> bch = DynamicCast<QbbChannel>(bdev->GetChannel());
    ach->ClearDirectionalDelays();
    bch->ClearDirectionalDelays();
    ach->SetAttribute("Delay", StringValue(delay));
    bch->SetAttribute("Delay", StringValue(delay));
    nbr2if[a][b].delay = ach->GetDelay().GetTimeStep();
    nbr2if[b][a].delay = bch->GetDelay().GetTimeStep();
    RefreshSwitchPortConfig(a, nbr2if[a][b].idx);
    RefreshSwitchPortConfig(b, nbr2if[b][a].idx);
    std::cout << "[LINK_EVENT] time=" << Simulator::Now().GetSeconds()
              << " action=delay src=" << a->GetId() << " dst=" << b->GetId()
              << " delay=" << delay << std::endl;
}

void ChangeOneWayLinkDelay(Ptr<Node> a, Ptr<Node> b,
                           const std::string& delay) {
    NS_ABORT_MSG_IF(nbr2if[a].find(b) == nbr2if[a].end(),
                    "runtime one-way delay event references a missing link");
    Ptr<QbbNetDevice> adev =
        DynamicCast<QbbNetDevice>(a->GetDevice(nbr2if[a][b].idx));
    Ptr<QbbChannel> channel =
        DynamicCast<QbbChannel>(adev->GetChannel());
    TimeValue parsedDelay;
    NS_ABORT_MSG_IF(
        !parsedDelay.DeserializeFromString(delay, MakeTimeChecker()),
        "invalid one-way link delay value: " << delay);
    channel->SetDirectionalDelay(adev, parsedDelay.Get());
    nbr2if[a][b].delay = parsedDelay.Get().GetTimeStep();
    RefreshSwitchPortConfig(a, nbr2if[a][b].idx);
    RefreshSwitchPortConfig(b, nbr2if[b][a].idx);
    std::cout << "[LINK_EVENT] time=" << Simulator::Now().GetSeconds()
              << " action=delay_oneway src=" << a->GetId()
              << " dst=" << b->GetId()
              << " delay=" << delay << std::endl;
}

void ApplyLinkEvent(NodeContainer nodes, uint32_t src, uint32_t dst,
                    std::string action, std::string value) {
    Ptr<Node> a = nodes.Get(src);
    Ptr<Node> b = nodes.Get(dst);
    if (action == "down") {
        TakeDownLinkWithoutRouteUpdate(a, b);
        std::cout << "[LINK_EVENT] time=" << Simulator::Now().GetSeconds()
                  << " action=down src=" << src << " dst=" << dst
                  << " routing=stale" << std::endl;
    } else if (action == "rate") {
        ChangeLinkRate(a, b, value);
    } else if (action == "delay") {
        ChangeLinkDelay(a, b, value);
    } else if (action == "delay_oneway") {
        ChangeOneWayLinkDelay(a, b, value);
    } else {
        NS_ABORT_MSG("Unknown LINK_EVENT action '" << action << "'");
    }
}

void LoadAndScheduleLinkEvents(NodeContainer nodes) {
    if (link_event_file.empty()) {
        return;
    }
    std::ifstream eventf(link_event_file.c_str());
    NS_ABORT_MSG_IF(!eventf.good(),
                    "Failed to open LINK_EVENT_FILE " << link_event_file);
    uint32_t event_num = 0;
    eventf >> event_num;
    NS_ABORT_MSG_IF(eventf.fail(),
                    "Bad LINK_EVENT_FILE header in " << link_event_file);
    for (uint32_t i = 0; i < event_num; i++) {
        double time_s;
        uint32_t src, dst;
        std::string action, value;
        eventf >> time_s >> src >> dst >> action;
        if (action == "down") {
            value = "-";
        } else {
            eventf >> value;
        }
        NS_ABORT_MSG_IF(eventf.fail(),
                        "Bad link event " << i << " in " << link_event_file);
        Simulator::Schedule(Seconds(time_s), &ApplyLinkEvent, nodes, src, dst,
                            action, value);
    }
    std::cout << "LINK_EVENT_FILE\t\t\t" << link_event_file << " events="
              << event_num << "\n";
}

uint64_t get_nic_rate(NodeContainer& n) {
    for (uint32_t i = 0; i < n.GetN(); i++)
        if (n.Get(i)->GetNodeType() == 0)
            return DynamicCast<QbbNetDevice>(n.Get(i)->GetDevice(1))
                ->GetDataRate()
                .GetBitRate();
}

int main(int argc, char* argv[]) {
    clock_t begint, endt;
    begint = clock();
#ifndef PGO_TRAINING
    if (argc > 1)
#else
    if (true)
#endif
    {
        // Read the configuration file
        std::ifstream conf;
#ifndef PGO_TRAINING
        conf.open(argv[1]);
#else
        conf.open(PATH_TO_PGO_CONFIG);
#endif
        // Reads the remainder of the current config line as a whitespace-
        // separated list of node ids, e.g. "PRINT_OOO_NODES 10 11 12 13".
        // An empty list means "all nodes".
        auto readNodeList = [&conf]() {
            std::set<uint32_t> nodes;
            std::string rest;
            std::getline(conf, rest);
            std::istringstream iss(rest);
            uint32_t id;
            while (iss >> id)
                nodes.insert(id);
            return nodes;
        };
        auto printNodeList = [](const std::set<uint32_t>& nodes) {
            if (nodes.empty()) {
                std::cout << "(all)";
            } else {
                for (uint32_t id : nodes)
                    std::cout << ' ' << id;
            }
        };
        while (!conf.eof()) {
            std::string key;
            conf >> key;

            // std::cout << conf.cur << "\n";

            if (key.compare("ENABLE_QCN") == 0) {
                uint32_t v;
                conf >> v;
                enable_qcn = v;
                if (enable_qcn)
                    std::cout << "ENABLE_QCN\t\t\t"
                              << "Yes"
                              << "\n";
                else
                    std::cout << "ENABLE_QCN\t\t\t"
                              << "No"
                              << "\n";
            } else if (key.compare("USE_DYNAMIC_PFC_THRESHOLD") == 0) {
                uint32_t v;
                conf >> v;
                use_dynamic_pfc_threshold = v;
                if (use_dynamic_pfc_threshold)
                    std::cout << "USE_DYNAMIC_PFC_THRESHOLD\t"
                              << "Yes"
                              << "\n";
                else
                    std::cout << "USE_DYNAMIC_PFC_THRESHOLD\t"
                              << "No"
                              << "\n";
            } else if (key.compare("STATIC_PFC_THRESHOLD") == 0) {
                uint32_t v;
                conf >> v;
                static_PFC_threshold = v;
                if (static_PFC_threshold)
                    std::cout << "STATIC_PFC_THRESHOLD\t"
                              << static_PFC_threshold << "\n";
                // else
                // std::cout << "USE_DYNAMIC_PFC_THRESHOLD\t" << "No" << "\n";
            } else if (key.compare("ENABLE_TCD") == 0) {
                uint32_t v;
                conf >> v;
                enable_tcd = v;
                if (enable_tcd)
                    std::cout << "ENABLE_TCD\t"
                              << "Yes"
                              << "\n";
                else
                    std::cout << "ENABLE_TCD\t"
                              << "No"
                              << "\n";
            } else if (key.compare("ENABLE_TCD_CC") == 0) {
                uint32_t v;
                conf >> v;
                enable_tcd_cc = v;
                if (enable_tcd_cc)
                    std::cout << "ENABLE_TCD_CC\t"
                              << "Yes"
                              << "\n";
                else
                    std::cout << "ENABLE_TCD_CC\t"
                              << "No"
                              << "\n";
            } else if (key.compare("TCD_TON") == 0) {
                uint32_t v;
                conf >> v;
                T_on = v;
                if (T_on)
                    std::cout << "TCD_TON\t" << T_on << "\n";
            } else if (key.compare("CLAMP_TARGET_RATE") == 0) {
                uint32_t v;
                conf >> v;
                clamp_target_rate = v;
                if (clamp_target_rate)
                    std::cout << "CLAMP_TARGET_RATE\t\t"
                              << "Yes"
                              << "\n";
                else
                    std::cout << "CLAMP_TARGET_RATE\t\t"
                              << "No"
                              << "\n";
            } else if (key.compare("PAUSE_TIME") == 0) {
                double v;
                conf >> v;
                pause_time = v;
                std::cout << "PAUSE_TIME\t\t\t" << pause_time << "\n";
            } else if (key.compare("DATA_RATE") == 0) {
                std::string v;
                conf >> v;
                data_rate = v;
                std::cout << "DATA_RATE\t\t\t" << data_rate << "\n";
            } else if (key.compare("LINK_DELAY") == 0) {
                std::string v;
                conf >> v;
                link_delay = v;
                std::cout << "LINK_DELAY\t\t\t" << link_delay << "\n";
            } else if (key.compare("PACKET_PAYLOAD_SIZE") == 0) {
                uint32_t v;
                conf >> v;
                packet_payload_size = v;
                std::cout << "PACKET_PAYLOAD_SIZE\t\t" << packet_payload_size
                          << "\n";
            } else if (key.compare("L2_CHUNK_SIZE") == 0) {
                uint32_t v;
                conf >> v;
                l2_chunk_size = v;
                std::cout << "L2_CHUNK_SIZE\t\t\t" << l2_chunk_size << "\n";
            } else if (key.compare("L2_ACK_INTERVAL") == 0) {
                uint32_t v;
                conf >> v;
                l2_ack_interval = v;
                std::cout << "L2_ACK_INTERVAL\t\t\t" << l2_ack_interval << "\n";
            } else if (key.compare("L2_BACK_TO_ZERO") == 0) {
                uint32_t v;
                conf >> v;
                l2_back_to_zero = v;
                if (l2_back_to_zero)
                    std::cout << "L2_BACK_TO_ZERO\t\t\t"
                              << "Yes"
                              << "\n";
                else
                    std::cout << "L2_BACK_TO_ZERO\t\t\t"
                              << "No"
                              << "\n";
            } else if (key.compare("TOPOLOGY_FILE") == 0) {
                std::string v;
                conf >> v;
                topology_file = v;
                std::cout << "TOPOLOGY_FILE\t\t\t" << topology_file << "\n";
            } else if (key.compare("FLOW_FILE") == 0) {
                std::string v;
                conf >> v;
                flow_file = v;
                std::cout << "FLOW_FILE\t\t\t" << flow_file << "\n";
            } else if (key.compare("TRACE_FILE") == 0) {
                std::string v;
                conf >> v;
                trace_file = v;
                std::cout << "TRACE_FILE\t\t\t" << trace_file << "\n";
            } else if (key.compare("TRACE_OUTPUT_FILE") == 0) {
                std::string v;
                conf >> v;
                trace_output_file = v;
                if (argc > 2) {
                    trace_output_file =
                        trace_output_file + std::string(argv[2]);
                }
                std::cout << "TRACE_OUTPUT_FILE\t\t" << trace_output_file
                          << "\n";
            } else if (key.compare("SIMULATOR_STOP_TIME") == 0) {
                double v;
                conf >> v;
                simulator_stop_time = v;
                std::cout << "SIMULATOR_STOP_TIME\t\t" << simulator_stop_time
                          << "\n";
            } else if (key.compare("ALPHA_RESUME_INTERVAL") == 0) {
                double v;
                conf >> v;
                alpha_resume_interval = v;
                std::cout << "ALPHA_RESUME_INTERVAL\t\t"
                          << alpha_resume_interval << "\n";
            } else if (key.compare("RP_TIMER") == 0) {
                double v;
                conf >> v;
                rp_timer = v;
                std::cout << "RP_TIMER\t\t\t" << rp_timer << "\n";
            } else if (key.compare("EWMA_GAIN") == 0) {
                double v;
                conf >> v;
                ewma_gain = v;
                std::cout << "EWMA_GAIN\t\t\t" << ewma_gain << "\n";
            } else if (key.compare("FAST_RECOVERY_TIMES") == 0) {
                uint32_t v;
                conf >> v;
                fast_recovery_times = v;
                std::cout << "FAST_RECOVERY_TIMES\t\t" << fast_recovery_times
                          << "\n";
            } else if (key.compare("RATE_AI") == 0) {
                std::string v;
                conf >> v;
                rate_ai = v;
                std::cout << "RATE_AI\t\t\t\t" << rate_ai << "\n";
            } else if (key.compare("RATE_HAI") == 0) {
                std::string v;
                conf >> v;
                rate_hai = v;
                std::cout << "RATE_HAI\t\t\t" << rate_hai << "\n";
            } else if (key.compare("ERROR_RATE_PER_LINK") == 0) {
                double v;
                conf >> v;
                error_rate_per_link = v;
                std::cout << "ERROR_RATE_PER_LINK\t\t" << error_rate_per_link
                          << "\n";
            } else if (key.compare("DATA_ERROR_RATE_PER_LINK") == 0) {
                conf >> data_error_rate_per_link;
                std::cout << "DATA_ERROR_RATE_PER_LINK\t"
                          << data_error_rate_per_link << "\n";
            } else if (key.compare("CC_MODE") == 0) {
                conf >> cc_mode;
                std::cout << "CC_MODE\t\t" << cc_mode << " ("
                          << GetCcModeName(cc_mode) << ")\n";
            } else if (key.compare("RATE_DECREASE_INTERVAL") == 0) {
                double v;
                conf >> v;
                rate_decrease_interval = v;
                std::cout << "RATE_DECREASE_INTERVAL\t\t"
                          << rate_decrease_interval << "\n";
            } else if (key.compare("MIN_RATE") == 0) {
                conf >> min_rate;
                std::cout << "MIN_RATE\t\t" << min_rate << "\n";
            } else if (key.compare("FCT_OUTPUT_FILE") == 0) {
                conf >> fct_output_file;
                std::cout << "FCT_OUTPUT_FILE\t\t" << fct_output_file << '\n';
            } else if (key.compare("HAS_WIN") == 0) {
                conf >> has_win;
                std::cout << "HAS_WIN\t\t" << has_win << "\n";
            } else if (key.compare("GLOBAL_T") == 0) {
                conf >> global_t;
                std::cout << "GLOBAL_T\t\t" << global_t << '\n';
            } else if (key.compare("MI_THRESH") == 0) {
                conf >> mi_thresh;
                std::cout << "MI_THRESH\t\t" << mi_thresh << '\n';
            } else if (key.compare("VAR_WIN") == 0) {
                uint32_t v;
                conf >> v;
                var_win = v;
                std::cout << "VAR_WIN\t\t" << v << '\n';
            } else if (key.compare("FAST_REACT") == 0) {
                uint32_t v;
                conf >> v;
                fast_react = v;
                std::cout << "FAST_REACT\t\t" << v << '\n';
            } else if (key.compare("U_TARGET") == 0) {
                conf >> u_target;
                std::cout << "U_TARGET\t\t" << u_target << '\n';
            } else if (key.compare("INT_MULTI") == 0) {
                conf >> int_multi;
                std::cout << "INT_MULTI\t\t\t\t" << int_multi << '\n';
            } else if (key.compare("RATE_BOUND") == 0) {
                uint32_t v;
                conf >> v;
                rate_bound = v;
                std::cout << "RATE_BOUND\t\t" << rate_bound << '\n';
            } else if (key.compare("ACK_HIGH_PRIO") == 0) {
                conf >> ack_high_prio;
                std::cout << "ACK_HIGH_PRIO\t\t" << ack_high_prio << '\n';
            } else if (key.compare("DCTCP_RATE_AI") == 0) {
                conf >> dctcp_rate_ai;
                std::cout << "DCTCP_RATE_AI\t\t\t\t" << dctcp_rate_ai << "\n";
            } else if (key.compare("PFC_OUTPUT_FILE") == 0) {
                conf >> pfc_output_file;
                std::cout << "PFC_OUTPUT_FILE\t\t\t\t" << pfc_output_file
                          << '\n';
            } else if (key.compare("LINK_DOWN") == 0) {
                conf >> link_down_time >> link_down_A >> link_down_B;
                std::cout << "LINK_DOWN\t\t\t\t" << link_down_time << ' '
                          << link_down_A << ' ' << link_down_B << '\n';
            } else if (key.compare("LINK_EVENT_FILE") == 0) {
                conf >> link_event_file;
                std::cout << "LINK_EVENT_FILE\t\t\t" << link_event_file << "\n";
            } else if (key.compare("ENABLE_TRACE") == 0) {
                conf >> enable_trace;
                std::cout << "ENABLE_TRACE\t\t\t\t" << enable_trace << '\n';
            } else if (key.compare("KMAX_MAP") == 0) {
                int n_k;
                conf >> n_k;
                std::cout << "KMAX_MAP\t\t\t\t";
                for (int i = 0; i < n_k; i++) {
                    uint64_t rate;
                    uint32_t k;
                    conf >> rate >> k;
                    rate2kmax[rate] = k;
                    std::cout << ' ' << rate << ' ' << k;
                }
                std::cout << '\n';
            } else if (key.compare("KMIN_MAP") == 0) {
                int n_k;
                conf >> n_k;
                std::cout << "KMIN_MAP\t\t\t\t";
                for (int i = 0; i < n_k; i++) {
                    uint64_t rate;
                    uint32_t k;
                    conf >> rate >> k;
                    rate2kmin[rate] = k;
                    std::cout << ' ' << rate << ' ' << k;
                }
                std::cout << '\n';
            } else if (key.compare("PMAX_MAP") == 0) {
                int n_k;
                conf >> n_k;
                std::cout << "PMAX_MAP\t\t\t\t";
                for (int i = 0; i < n_k; i++) {
                    uint64_t rate;
                    double p;
                    conf >> rate >> p;
                    rate2pmax[rate] = p;
                    std::cout << ' ' << rate << ' ' << p;
                }
                std::cout << '\n';
            } else if (key.compare("BUFFER_SIZE") == 0) {
                conf >> buffer_size;
                std::cout << "BUFFER_SIZE\t\t\t\t" << buffer_size << '\n';
            } else if (key.compare("QLEN_MON_FILE") == 0) {
                conf >> qlen_mon_file;
                std::cout << "QLEN_MON_FILE\t\t\t\t" << qlen_mon_file << '\n';
            } else if (key.compare("QLEN_MON_ENABLE") == 0) {
                conf >> qlen_mon_enabled;
                std::cout << "QLEN_MON_ENABLE\t\t\t\t" << qlen_mon_enabled << '\n';
            } else if (key.compare("QLEN_MON_START") == 0) {
                conf >> qlen_mon_start;
                std::cout << "QLEN_MON_START\t\t\t\t" << qlen_mon_start << '\n';
            } else if (key.compare("QLEN_MON_END") == 0) {
                conf >> qlen_mon_end;
                std::cout << "QLEN_MON_END\t\t\t\t" << qlen_mon_end << '\n';
            } else if (key.compare("MULTI_RATE") == 0) {
                int v;
                conf >> v;
                multi_rate = v;
                std::cout << "MULTI_RATE\t\t\t\t" << multi_rate << '\n';
            } else if (key.compare("SAMPLE_FEEDBACK") == 0) {
                int v;
                conf >> v;
                sample_feedback = v;
                std::cout << "SAMPLE_FEEDBACK\t\t\t\t" << sample_feedback
                          << '\n';
            } else if (key.compare("PINT_LOG_BASE") == 0) {
                conf >> pint_log_base;
                std::cout << "PINT_LOG_BASE\t\t\t\t" << pint_log_base << '\n';
            } else if (key.compare("PINT_PROB") == 0) {
                conf >> pint_prob;
                std::cout << "PINT_PROB\t\t\t\t" << pint_prob << '\n';
            } else if (key.compare("FPCC_QUEUE_Len_Offset") == 0){
                conf >> fpcc_queue_len_offset;
                std::cout << "FPCC_QUEUE_Len_offset\t\t\t\t" << fpcc_queue_len_offset << '\n';
            } else if (key.compare("FPCC_Ratio_QLen2Rate") == 0){
                conf >> fpcc_ratio_qlen2rate;
                std::cout << "FPCC_Ratio_QLen2Rate\t\t\t\t" << fpcc_ratio_qlen2rate << '\n';
            } else if (key.compare("FPCC_Ratio_BaseRTT2UpdateInterval") == 0){
                conf >> fpcc_ratio_basertt2updateinterval;
                std::cout << "FPCC_Ratio_BaseRTT2UpdateInterval\t\t\t\t" << fpcc_ratio_basertt2updateinterval << '\n';
            } else if (key.compare("FPCC_Momentum") == 0){
                conf >> fpcc_momentum;
                std::cout << "FPCC_Momentum\t\t\t\t" << fpcc_momentum << '\n';
            } else if (key.compare("FPCC_Nout_RQ_Size") == 0){
                conf >> fpcc_nout_rq_size;
                std::cout << "FPCC_Nout_RQ_Size\t\t\t\t" << fpcc_nout_rq_size << '\n';
            } else if (key.compare("FPCC_Use_Injection_Rate") == 0){
                uint32_t v;
                conf >> v;
                fpcc_use_injection_rate = v;
                std::cout << "FPCC_Use_Injection_Rate\t\t\t\t" << fpcc_use_injection_rate << '\n';
            } else if (key.compare("FPCC_Mode") == 0){
                uint32_t v;
                conf >> v;
                fpcc_mode = v;
                std::cout << "FPCC_Mode\t\t\t\t" << fpcc_mode << '\n';
            } else if (key.compare("FPCC_Use_Fixed_Queue_Len") == 0){
                uint32_t v;
                conf >> v;
                fpcc_use_fixed_queue_len = v;
                std::cout << "FPCC_Use_Fixed_Queue_Len\t\t\t\t" << fpcc_use_fixed_queue_len << '\n';
            } else if (key.compare("FPCCLFThreeMode") == 0){
                uint32_t v;
                conf >> v;
                fpcc_lf_three_mode = v;
                std::cout << "FPCC_LF_Three_Mode\t\t\t\t" << fpcc_lf_three_mode << '\n';
            } else if (key.compare("FPCC_FAST_INCREASE") == 0){
                uint32_t v;
                conf >> v;
                fpcc_fast_increase = v;
                std::cout << "FPCC_FAST_INCREASE\t\t\t\t" << fpcc_fast_increase << '\n';
            } else if (key.compare("FPCC_SLOW_START") == 0){
                uint32_t v;
                conf >> v;
                fpcc_slow_start = v;
                std::cout << "FPCC_SLOW_START\t\t\t\t" << fpcc_slow_start << '\n';
            } else if (key.compare("FPCC_SSPROBE") == 0){
                uint32_t v;
                conf >> v;
                fpcc_ssprobe = v;
                std::cout << "FPCC_SSPROBE\t\t\t\t" << fpcc_ssprobe << '\n';
            } else if (key.compare("FPCC_PROBE_RAMPUP") == 0){
                uint32_t v;
                conf >> v;
                fpcc_probe_rampup = v;
                std::cout << "FPCC_PROBE_RAMPUP\t\t\t\t" << fpcc_probe_rampup << '\n';
            } else if (key.compare("FPCC_PROBE_ACK_RATE_SPLIT") == 0){
                uint32_t v;
                conf >> v;
                fpcc_probe_ack_rate_split = v;
                std::cout << "FPCC_PROBE_ACK_RATE_SPLIT\t\t\t\t" << fpcc_probe_ack_rate_split << '\n';
            } else if (key.compare("FPCC_PROBE_PERSISTENT") == 0){
                uint32_t v;
                conf >> v;
                fpcc_probe_persistent = v;
                std::cout << "FPCC_PROBE_PERSISTENT\t\t\t\t" << fpcc_probe_persistent << '\n';
            } else if (key.compare("FPCC_DISABLE_CLEAR_ALL_PAST_LONG_TU") == 0){
                uint32_t v;
                conf >> v;
                fpcc_disable_clear_all_past_long_tu = v;
                std::cout << "FPCC_DISABLE_CLEAR_ALL_PAST_LONG_TU\t\t\t\t"
                          << fpcc_disable_clear_all_past_long_tu << '\n';
            } else if (key.compare("SSPROBE_BW_PROBE_RED") == 0){
                uint32_t v;
                conf >> v;
                ssprobe_bw_probe_red = v;
                std::cout << "SSPROBE_BW_PROBE_RED\t\t\t\t" << ssprobe_bw_probe_red << '\n';
            } else if (key.compare("SSPROBE_BW_PROBE_QUEUE_PKTS") == 0){
                conf >> ssprobe_bw_probe_queue_pkts;
                std::cout << "SSPROBE_BW_PROBE_QUEUE_PKTS\t\t\t\t" << ssprobe_bw_probe_queue_pkts << '\n';
            } else if (key.compare("NEED_EARLY_STOP") == 0){
                conf >> need_early_stop;
                std::cout << "NEED_EARLY_STOP\t\t\t\t" << need_early_stop << '\n';
            } else if (key.compare("POWER_TCP_ENABLED") == 0){
                conf >> power_tcp_enabled;
                std::cout << "POWER_TCP_ENABLED\t\t\t\t" << power_tcp_enabled << '\n';
            } else if (key.compare("POSEIDON_M") == 0){
                conf >> poseidon_para_m;
                std::cout << "POSEIDON_M\t\t\t\t" << poseidon_para_m << '\n';
            } else if (key.compare("POSEIDON_MIN_RATE") == 0){
                conf >> poseidon_min_rate;
                std::cout << "POSEIDON_MIN_RATE\t\t\t\t" << poseidon_min_rate << '\n';
            } else if (key.compare("POSEIDON_MAX_RATE") == 0){
                conf >> poseidon_max_rate;
                std::cout << "POSEIDON_MAX_RATE\t\t\t\t" << poseidon_max_rate << '\n';
            } else if (key.compare("ROUTING_MODE") == 0) {
                conf >> routing_mode;
                std::cout << "ROUTING_MODE\t\t\t\t" << routing_mode << '\n';
            } else if (key.compare("OOO_RECV_WIN") == 0) {
                conf >> ooo_recv_win;
                std::cout << "OOO_RECV_WIN\t\t\t\t" << ooo_recv_win << '\n';
            } else if (key.compare("OOO_RETX_MODE") == 0) {
                conf >> ooo_retx_mode;
                std::cout << "OOO_RETX_MODE\t\t\t\t" << ooo_retx_mode << '\n';
            } else if (key.compare("RX_RELIABILITY_MODE") == 0) {
                conf >> rx_reliability_mode;
                std::cout << "RX_RELIABILITY_MODE\t\t\t" << rx_reliability_mode << '\n';
            } else if (key.compare("REORDER_BUFFER_SIZE_BYTES") == 0) {
                conf >> reorder_buffer_size_bytes;
                std::cout << "REORDER_BUFFER_SIZE_BYTES\t\t" << reorder_buffer_size_bytes << '\n';
            } else if (key.compare("EARLY_RETX_THRESHOLD_PKTS") == 0) {
                conf >> early_retx_threshold_pkts;
                std::cout << "EARLY_RETX_THRESHOLD_PKTS\t\t" << early_retx_threshold_pkts << '\n';
            } else if (key.compare("EARLY_RETX_RECENCY_RTT_FACTOR") == 0) {
                conf >> early_retx_recency_rtt_factor;
                std::cout << "EARLY_RETX_RECENCY_RTT_FACTOR\t" << early_retx_recency_rtt_factor << '\n';
            } else if (key.compare("RACK_REO_WND_RTT_FACTOR") == 0) {
                conf >> rack_reo_wnd_rtt_factor;
                std::cout << key << " " << rack_reo_wnd_rtt_factor << '\n';
            } else if (key.compare("RACK_IGNORE_RETX_ACK_SAMPLES") == 0) {
                conf >> rack_ignore_retx_ack_samples;
                std::cout << key << " " << rack_ignore_retx_ack_samples << '\n';
            } else if (key.compare("TLP_PTO_RTT_FACTOR") == 0) {
                conf >> tlp_pto_rtt_factor;
                std::cout << key << " " << tlp_pto_rtt_factor << '\n';
            } else if (key.compare("RECOVERY_STATS") == 0) {
                conf >> recovery_stats;
                std::cout << key << " " << recovery_stats << '\n';
            } else if (key.compare("RECOVERY_NACK_ENABLED") == 0) {
                conf >> recovery_nack_enabled;
                std::cout << key << " " << recovery_nack_enabled << '\n';
            } else if (key.compare("RETX_RTO_RTT_FACTOR") == 0) {
                conf >> retx_rto_rtt_factor;
                std::cout << "RETX_RTO_RTT_FACTOR\t\t" << retx_rto_rtt_factor << '\n';
            } else if (key == "UET_LOSS_RETX_FACTOR") {
                conf >> uet_loss_retx_factor;
            } else if (key == "UET_MIN_RETX_PKTS") {
                conf >> uet_min_retx_pkts;
            } else if (key == "MPRDMA_PAPER_SCHEDULER") {
                conf >> mprdma_paper_scheduler;
                std::cout << key << " " << mprdma_paper_scheduler << "\n";
            } else if (key == "FALCON_NIC_CC") {
                conf >> falcon_nic_cc;
                std::cout << key << " " << falcon_nic_cc << "\n";
            } else if (key == "FALCON_PLB_REPATH") {
                conf >> falcon_plb_repath;
                std::cout << key << " " << falcon_plb_repath << "\n";
            } else if (key == "NSCC_INFERRED_LOSS") {
                conf >> nscc_inferred_loss;
                std::cout << key << " " << nscc_inferred_loss << "\n";
            } else if (key == "FALCON_NIC_TARGET_BYTES") {
                conf >> falcon_nic_target_bytes;
                std::cout << key << " " << falcon_nic_target_bytes << "\n";
            } else if (key == "FALCON_NIC_MAX_PACKETS") {
                conf >> falcon_nic_max_packets;
                std::cout << key << " " << falcon_nic_max_packets << "\n";
            } else if (key == "FALCON_NIC_AI_PACKETS") {
                conf >> falcon_nic_ai_packets;
                std::cout << key << " " << falcon_nic_ai_packets << "\n";
            } else if (key == "FALCON_NIC_MD") {
                conf >> falcon_nic_md;
                std::cout << key << " " << falcon_nic_md << "\n";
            } else if (key == "FALCON_NIC_MAX_MD") {
                conf >> falcon_nic_max_md;
                std::cout << key << " " << falcon_nic_max_md << "\n";
            } else if (key == "ENABLE_PFC") {
                conf >> enable_pfc;
                std::cout << key << " " << enable_pfc << "\n";
            } else if (key == "LOSSY_INGRESS_BYTES") {
                conf >> lossy_ingress_bytes;
                std::cout << key << " " << lossy_ingress_bytes << "\n";
            } else if (key == "AR_RESOURCE_NACK_ENABLED") {
                conf >> ar_resource_nack_enabled;
            } else if (key == "UET_RESOURCE_NACK_ENABLED") {
                conf >> uet_resource_nack_enabled;
            } else if (key == "AR_RETX_CWND_CHECK") {
                conf >> ar_retx_cwnd_check;
            } else if (key == "UET_RETX_CWND_CHECK") {
                conf >> uet_retx_cwnd_check;
            } else if (key == "UET_RTO_BACKOFF") {
                conf >> uet_rto_backoff;
            } else if (key == "MPRDMA_RECOVERY_THRESHOLD_PKTS") {
                conf >> mprdma_recovery_threshold_pkts;
            } else if (key.compare("OOO_SEND_MODE") == 0) {
                conf >> ooo_send_mode;
                std::cout << "OOO_SEND_MODE\t\t\t\t" << ooo_send_mode << '\n';
            } else if (key.compare("OOO_SEND_THRESHOLD") == 0) {
                conf >> ooo_send_threshold;
                std::cout << "OOO_SEND_THRESHOLD\t\t\t\t" << ooo_send_threshold << '\n';
            } else if (key.compare("OOO_SEND_STABLE_RTT_COUNT") == 0) {
                conf >> ooo_send_stable_rtt_count;
                std::cout << "OOO_SEND_STABLE_RTT_COUNT\t\t\t\t" << ooo_send_stable_rtt_count << '\n';
            } else if (key.compare("OOO_SEND_MAX_SKIP_PKTS") == 0) {
                conf >> ooo_send_max_skip_pkts;
                std::cout << "OOO_SEND_MAX_SKIP_PKTS\t\t\t\t" << ooo_send_max_skip_pkts << '\n';
            } else if (key.compare("OOO_SEND_DQ_STABLE_ABS_TOL") == 0) {
                conf >> ooo_send_dq_stable_abs_tol;
                std::cout << "OOO_SEND_DQ_STABLE_ABS_TOL\t\t\t\t" << ooo_send_dq_stable_abs_tol << '\n';
            } else if (key.compare("MULTIPATH_ENABLED") == 0) {
                uint32_t v;
                conf >> v;
                multipath_enabled = (v != 0);
                std::cout << "MULTIPATH_ENABLED\t\t\t\t" << multipath_enabled << '\n';
            } else if (key.compare("MULTIPATH_NUM_PATHS") == 0) {
                conf >> multipath_num_paths;
                std::cout << "MULTIPATH_NUM_PATHS\t\t\t\t" << multipath_num_paths << '\n';
            } else if (key.compare("MULTIPATH_PATH_SELECTION") == 0) {
                conf >> multipath_path_selection;
                std::cout << "MULTIPATH_PATH_SELECTION\t\t\t\t"
                          << multipath_path_selection << " ("
                          << GetLbModeName(multipath_path_selection) << ")\n";
            } else if (key.compare("MP_SHARED_WINDOW") == 0) {
                conf >> mp_shared_window;
                std::cout << "MP_SHARED_WINDOW\t\t\t\t" << mp_shared_window << '\n';
            } else if (key.compare("MPRDMA_LATE_ACK_DELTA_PKTS") == 0) {
                conf >> mprdma_late_ack_delta_pkts;
                std::cout << "MPRDMA_LATE_ACK_DELTA_PKTS\t\t\t\t"
                          << mprdma_late_ack_delta_pkts << '\n';
            } else if (key.compare("FALCON_PLB_TARGET_DELAY_FACTOR") == 0) {
                conf >> falcon_plb_target_delay_factor;
                std::cout << "FALCON_PLB_TARGET_DELAY_FACTOR\t\t\t"
                          << falcon_plb_target_delay_factor << '\n';
            } else if (key.compare("FALCON_OOO_SEND_ENABLED") == 0) {
                conf >> falcon_ooo_send_enabled;
                std::cout << "FALCON_OOO_SEND_ENABLED\t\t\t"
                          << falcon_ooo_send_enabled << '\n';
            } else if (key.compare("PATH_PROBE_BASED_OOO_SEND") == 0) {
                conf >> path_probe_based_ooo_send;
                std::cout << "PATH_PROBE_BASED_OOO_SEND\t\t\t"
                          << path_probe_based_ooo_send << '\n';
            } else if (key.compare("PATH_PROBE_USE_FORWARD_OWD") == 0) {
                conf >> path_probe_use_forward_owd;
                std::cout << "PATH_PROBE_USE_FORWARD_OWD\t\t\t"
                          << path_probe_use_forward_owd << '\n';
            } else if (key.compare("OOO_SEND_CANDIDATE_BACKFILL") == 0) {
                conf >> ooo_send_candidate_backfill;
                std::cout << "OOO_SEND_CANDIDATE_BACKFILL\t\t"
                          << ooo_send_candidate_backfill << '\n';
            } else if (key.compare("IDEAL_CONTROLLER_WINDOW_FILE") == 0) {
                conf >> ideal_controller_window_file;
                std::cout << "IDEAL_CONTROLLER_WINDOW_FILE\t\t"
                          << ideal_controller_window_file << '\n';
            } else if (key.compare("DELAYPS_MAX_DELAY_DIFF") == 0) {
                conf >> delayps_max_delay_diff;
                std::cout << "DELAYPS_MAX_DELAY_DIFF\t\t\t\t"
                          << delayps_max_delay_diff << '\n';
            } else if (key.compare("PRINT_FPCC") == 0) {
                conf >> print_fpcc;
                std::cout << "PRINT_FPCC\t\t\t\t" << print_fpcc << '\n';
            } else if (key.compare("PRINT_FPCC_NODES") == 0) {
                print_fpcc_nodes = readNodeList();
                std::cout << "PRINT_FPCC_NODES\t\t\t";
                printNodeList(print_fpcc_nodes);
                std::cout << '\n';
            } else if (key.compare("PRINT_RATE") == 0) {
                conf >> print_rate;
                std::cout << "PRINT_RATE\t\t\t\t" << print_rate << '\n';
            } else if (key.compare("PRINT_RATE_NODES") == 0) {
                print_rate_nodes = readNodeList();
                std::cout << "PRINT_RATE_NODES\t\t\t";
                printNodeList(print_rate_nodes);
                std::cout << '\n';
            } else if (key.compare("PRINT_TPUT") == 0 || key.compare("PRINT_THROUGHPUT") == 0) {
                conf >> print_tput;
                std::cout << "PRINT_TPUT\t\t\t\t" << print_tput << '\n';
            } else if (key.compare("PRINT_TPUT_NODES") == 0 || key.compare("PRINT_THROUGHPUT_NODES") == 0) {
                print_tput_nodes = readNodeList();
                std::cout << "PRINT_TPUT_NODES\t\t\t";
                printNodeList(print_tput_nodes);
                std::cout << '\n';
            } else if (key.compare("PRINT_OOO") == 0) {
                conf >> print_ooo;
                std::cout << "PRINT_OOO\t\t\t\t" << print_ooo << '\n';
            } else if (key.compare("PRINT_OOO_NODES") == 0) {
                print_ooo_nodes = readNodeList();
                std::cout << "PRINT_OOO_NODES\t\t\t";
                printNodeList(print_ooo_nodes);
                std::cout << '\n';
            } else if (key.compare("PRINT_OOO_ARRIVAL") == 0) {
                conf >> print_ooo_arrival;
                std::cout << "PRINT_OOO_ARRIVAL\t\t\t"
                          << print_ooo_arrival << '\n';
            } else if (key.compare("EQDS_WINDOW_PACKETS") == 0) {
                conf >> eqds_window_packets;
            } else if (key.compare("EQDS_RTS_RTT_FACTOR") == 0) {
                conf >> eqds_rts_rtt_factor;
                NS_ABORT_MSG_IF(!(eqds_rts_rtt_factor > 0), "EQDS_RTS_RTT_FACTOR must be positive");
            } else if (key.compare("PRINT_EQDS") == 0) {
                conf >> print_eqds;
            } else if (key.compare("PRINT_RETX") == 0) {
                conf >> print_retx;
                std::cout << "PRINT_RETX\t\t\t\t" << print_retx << '\n';
            } else if (key.compare("PRINT_OOO_SEND_SKIP") == 0) {
                conf >> print_ooo_send_skip;
                std::cout << "PRINT_OOO_SEND_SKIP\t\t\t"
                          << print_ooo_send_skip << '\n';
            } else if (key.compare("OOO_SEND_SKIP_TRACE_SRC") == 0) {
                conf >> ooo_send_skip_trace_src;
                std::cout << "OOO_SEND_SKIP_TRACE_SRC\t\t\t"
                          << ooo_send_skip_trace_src << '\n';
            } else if (key.compare("OOO_SEND_SKIP_TRACE_DST") == 0) {
                conf >> ooo_send_skip_trace_dst;
                std::cout << "OOO_SEND_SKIP_TRACE_DST\t\t\t"
                          << ooo_send_skip_trace_dst << '\n';
            } else if (key.compare("MP_PATH_RATE_TRACE_SRC") == 0) {
                conf >> mp_path_rate_trace_src;
                std::cout << "MP_PATH_RATE_TRACE_SRC\t\t\t"
                          << mp_path_rate_trace_src << '\n';
            } else if (key.compare("MP_PATH_RATE_TRACE_DST") == 0) {
                conf >> mp_path_rate_trace_dst;
                std::cout << "MP_PATH_RATE_TRACE_DST\t\t\t"
                          << mp_path_rate_trace_dst << '\n';
            } else if (key.compare("PRINT_UTIL") == 0) {
                conf >> print_util;
                std::cout << "PRINT_UTIL\t\t\t\t" << print_util << '\n';
            } else if (key.compare("PRINT_UTIL_NODES") == 0) {
                print_util_nodes = readNodeList();
                std::cout << "PRINT_UTIL_NODES\t\t\t";
                printNodeList(print_util_nodes);
                std::cout << '\n';
            } else if (key.compare("PRINT_QUEUE_PERIOD") == 0) {
                conf >> print_queue_period;
                std::cout << "PRINT_QUEUE_PERIOD\t\t\t\t" << print_queue_period << '\n';
            } else if (key.compare("PRINT_QUEUE_PERIOD_NODES") == 0) {
                print_queue_period_nodes = readNodeList();
                std::cout << "PRINT_QUEUE_PERIOD_NODES\t\t";
                printNodeList(print_queue_period_nodes);
                std::cout << '\n';
            } else if (key.compare("PRINT_QUEUE_ARRIVAL") == 0) {
                conf >> print_queue_arrival;
                std::cout << "PRINT_QUEUE_ARRIVAL\t\t\t"
                          << print_queue_arrival << '\n';
            } else if (key.compare("PRINT_PATH_MAP") == 0) {
                conf >> print_path_map;
                std::cout << "PRINT_PATH_MAP\t\t\t\t"
                          << print_path_map << '\n';
            } else if (key.compare("PRINT_QUEUE_PERIOD_US") == 0) {
                conf >> print_queue_period_us;
                std::cout << "PRINT_QUEUE_PERIOD_US\t\t\t"
                          << print_queue_period_us << '\n';
            } else if (key.compare("PRINT_TOTAL_OOO_NUMBER") == 0) {
                conf >> print_total_ooo_number;
                std::cout << "PRINT_TOTAL_OOO_NUMBER\t\t\t" << print_total_ooo_number << '\n';
            } else if (key.compare("PRINT_TOTAL_OOO_NUMBER_NODES") == 0) {
                print_total_ooo_number_nodes = readNodeList();
                std::cout << "PRINT_TOTAL_OOO_NUMBER_NODES\t\t";
                printNodeList(print_total_ooo_number_nodes);
                std::cout << '\n';
            } else if (key.compare("PRINT_TOTAL_OOO_NUMBER_INTERVAL_US") == 0) {
                conf >> print_total_ooo_number_interval_us;
                std::cout << "PRINT_TOTAL_OOO_NUMBER_INTERVAL_US\t" << print_total_ooo_number_interval_us << '\n';
            } else if (key.compare("PRINT_TOTAL_OOO_NUMBER_THRESHOLD") == 0) {
                conf >> print_total_ooo_number_threshold;
                std::cout << "PRINT_TOTAL_OOO_NUMBER_THRESHOLD\t\t" << print_total_ooo_number_threshold << '\n';
            } else if (key.compare("ENABLE_JOB_FLOWS") == 0) {
                conf >> enable_job_flows;
                std::cout << "ENABLE_JOB_FLOWS\t\t\t" << enable_job_flows << '\n';
            } else if (key.compare("JCT_OUTPUT_FILE") == 0) {
                conf >> jct_output_file;
                std::cout << "JCT_OUTPUT_FILE\t\t\t" << jct_output_file << '\n';
            } else if (key.compare("JOB_SEGMENT_FILE") == 0) {
                conf >> job_segment_file;
                std::cout << "JOB_SEGMENT_FILE\t\t\t" << job_segment_file << '\n';
            } else if (key.compare("OOO_STAT_ENABLE") == 0) {
                conf >> ooo_stat_enable;
                std::cout << "OOO_STAT_ENABLE\t\t\t" << ooo_stat_enable << '\n';
            } else if (key.compare("OOO_STAT_INTERVAL_US") == 0) {
                conf >> ooo_stat_interval_us;
                std::cout << "OOO_STAT_INTERVAL_US\t\t\t" << ooo_stat_interval_us << '\n';
            } else if (key.compare("OOO_STAT_START_NS") == 0) {
                conf >> ooo_stat_start_ns;
                std::cout << "OOO_STAT_START_NS\t\t\t" << ooo_stat_start_ns << '\n';
            } else if (key.compare("OOO_STAT_OUTPUT_FILE") == 0) {
                conf >> ooo_stat_output_file;
                std::cout << "OOO_STAT_OUTPUT_FILE\t\t\t" << ooo_stat_output_file << '\n';
            }
            fflush(stdout);
        }
        conf.close();
    } else {
        std::cout << "Error: require a config file\n";
        fflush(stdout);
        return 1;
    }

    bool dynamicth = use_dynamic_pfc_threshold;

    NS_ABORT_MSG_IF(lossy_ingress_bytes && enable_pfc, "LOSSY_INGRESS_BYTES requires ENABLE_PFC=0");
    Config::SetDefault("ns3::QbbNetDevice::QbbEnabled", BooleanValue(enable_pfc));
    Config::SetDefault("ns3::SwitchNode::PfcEnabled", BooleanValue(enable_pfc));
    Config::SetDefault("ns3::SwitchNode::LossyIngressBytes", UintegerValue(lossy_ingress_bytes));
    Config::SetDefault("ns3::QbbNetDevice::PauseTime",
                       UintegerValue(pause_time));
    Config::SetDefault("ns3::QbbNetDevice::QcnEnabled",
                       BooleanValue(enable_qcn));
    Config::SetDefault("ns3::QbbNetDevice::DynamicThreshold",
                       BooleanValue(dynamicth));
    Config::SetDefault("ns3::BEgressQueue::StrictLowPrioQ2",
                       BooleanValue(ssprobe_bw_probe_red));

    // set int_multi
    IntHop::multi = int_multi;
    // IntHeader::mode
    if (cc_mode == 7 || cc_mode == CC_MODE_SWIFT ||
        cc_mode == CC_MODE_FALCON || cc_mode == CC_MODE_NSCC) // timely/swift/falcon/nscc use ts
        IntHeader::mode = IntHeader::TS;
    else if (cc_mode == 3) // hpcc, use int
        IntHeader::mode = IntHeader::NORMAL;
    else if (cc_mode == 10) // hpcc-pint
        IntHeader::mode = IntHeader::PINT;
    else if (cc_mode == 15) // myCC
        ;                   // IntHeader::mode = IntHeader::TS;
    else if (cc_mode == CC_MODE_FILLPIPE) // FillPipe
        ;
    else if (cc_mode == CC_MODE_POSEIDON) // Poseidon
        IntHeader::mode = IntHeader::POSEIDON;
    else                    // others, no extra header
        IntHeader::mode = IntHeader::NONE;

    // Set Pint
    if (cc_mode == 10) {
        Pint::set_log_base(pint_log_base);
        IntHeader::pint_bytes = Pint::get_n_bytes();
        printf("PINT bits: %d bytes: %d\n", Pint::get_n_bits(),
               Pint::get_n_bytes());
    }

    // SeedManager::SetSeed(time(NULL));

    topof.open(topology_file.c_str());
    flowf.open(flow_file.c_str());
    tracef.open(trace_file.c_str());
    uint32_t node_num, switch_num, link_num, trace_num;
    topof >> node_num >> switch_num >> link_num;
    flowf >> flow_num;
    tracef >> trace_num;

    // n.Create(node_num);
    std::vector<uint32_t> node_type(node_num, 0);
    for (uint32_t i = 0; i < switch_num; i++) {
        uint32_t sid;
        topof >> sid;
        node_type[sid] = 1;
    }
    for (uint32_t i = 0; i < node_num; i++) {
        if (node_type[i] == 0) {
            n.Add(CreateObject<Node>());
        } else {
            Ptr<SwitchNode> sw = CreateObject<SwitchNode>();
            n.Add(sw);
            sw->m_mmu = CreateObject<SwitchMmu>();
            sw->SetAttribute("EcnEnabled", BooleanValue(enable_qcn));
            sw->SetAttribute("TcdEnabled", BooleanValue(enable_tcd));
            sw->SetAttribute("TON", UintegerValue(T_on));
            sw->SetAttribute("BwProbeRedEnabled", BooleanValue(ssprobe_bw_probe_red));
            sw->SetAttribute("BwProbeRedQueuePkts", UintegerValue(ssprobe_bw_probe_queue_pkts));
        }
    }
    std::cout << "Create nodes." << std::endl;

    NS_LOG_INFO("Create nodes.");

    InternetStackHelper internet;
    internet.Install(n);

    //
    // Assign IP to each server
    //
    for (uint32_t i = 0; i < node_num; i++) {
        if (n.Get(i)->GetNodeType() == 0) { // is server
            serverAddress.resize(i + 1);
            serverAddress[i] = node_id_to_ip(i);
        }
    }

    NS_LOG_INFO("Create channels.");

    //
    // Explicitly create the channels required by the topology.
    //

    Ptr<RateErrorModel> rem = CreateObject<RateErrorModel>();
    Ptr<UniformRandomVariable> uv = CreateObject<UniformRandomVariable>();
    rem->SetRandomVariable(uv);
    uv->SetStream(50);
    rem->SetAttribute("ErrorRate", DoubleValue(error_rate_per_link));
    rem->SetAttribute("ErrorUnit", StringValue("ERROR_UNIT_PACKET"));

    FILE* pfc_file = fopen(pfc_output_file.c_str(), "w");

    QbbHelper qbb;
    qbb.SetDeviceAttribute("DataErrorRate",
                           DoubleValue(data_error_rate_per_link));
    Ipv4AddressHelper ipv4;
    std::cout << "Create links." << std::endl;
    for (uint32_t i = 0; i < link_num; i++) {
        uint32_t src, dst;
        std::string data_rate, link_delay;
        double error_rate;
        topof >> src >> dst >> data_rate >> link_delay >> error_rate;

        Ptr<Node> snode = n.Get(src), dnode = n.Get(dst);

        qbb.SetDeviceAttribute("DataRate", StringValue(data_rate));
        qbb.SetChannelAttribute("Delay", StringValue(link_delay));

        if (error_rate > 0) {
            Ptr<RateErrorModel> rem = CreateObject<RateErrorModel>();
            Ptr<UniformRandomVariable> uv =
                CreateObject<UniformRandomVariable>();
            rem->SetRandomVariable(uv);
            uv->SetStream(50);
            rem->SetAttribute("ErrorRate", DoubleValue(error_rate));
            rem->SetAttribute("ErrorUnit", StringValue("ERROR_UNIT_PACKET"));
            qbb.SetDeviceAttribute("ReceiveErrorModel", PointerValue(rem));
        } else {
            qbb.SetDeviceAttribute("ReceiveErrorModel", PointerValue(rem));
        }

        fflush(stdout);

        // Assigne server IP
        // Note: this should be before the automatic assignment below
        // (ipv4.Assign(d)), because we want our IP to be the primary IP (first
        // in the IP address list), so that the global routing is based on our
        // IP
        NetDeviceContainer d = qbb.Install(snode, dnode);
        DynamicCast<QbbNetDevice>(d.Get(0))->SetDataErrorStream(5000 + 2 * i);
        DynamicCast<QbbNetDevice>(d.Get(1))->SetDataErrorStream(5001 + 2 * i);
        if (snode->GetNodeType() == 0) {
            Ptr<Ipv4> ipv4 = snode->GetObject<Ipv4>();
            ipv4->AddInterface(d.Get(0));
            ipv4->AddAddress(1, Ipv4InterfaceAddress(serverAddress[src],
                                                     Ipv4Mask(0xff000000)));
        }
        if (dnode->GetNodeType() == 0) {
            Ptr<Ipv4> ipv4 = dnode->GetObject<Ipv4>();
            ipv4->AddInterface(d.Get(1));
            ipv4->AddAddress(1, Ipv4InterfaceAddress(serverAddress[dst],
                                                     Ipv4Mask(0xff000000)));
        }

        // used to create a graph of the topology
        nbr2if[snode][dnode].idx =
            DynamicCast<QbbNetDevice>(d.Get(0))->GetIfIndex();
        nbr2if[snode][dnode].up = true;
        nbr2if[snode][dnode].delay =
            DynamicCast<QbbChannel>(
                DynamicCast<QbbNetDevice>(d.Get(0))->GetChannel())
                ->GetDelay()
                .GetTimeStep();
        nbr2if[snode][dnode].bw =
            DynamicCast<QbbNetDevice>(d.Get(0))->GetDataRate().GetBitRate();
        nbr2if[dnode][snode].idx =
            DynamicCast<QbbNetDevice>(d.Get(1))->GetIfIndex();
        nbr2if[dnode][snode].up = true;
        nbr2if[dnode][snode].delay =
            DynamicCast<QbbChannel>(
                DynamicCast<QbbNetDevice>(d.Get(1))->GetChannel())
                ->GetDelay()
                .GetTimeStep();
        nbr2if[dnode][snode].bw =
            DynamicCast<QbbNetDevice>(d.Get(1))->GetDataRate().GetBitRate();

        // This is just to set up the connectivity between nodes. The IP
        // addresses are useless
        char ipstring[16];
        sprintf(ipstring, "10.%d.%d.0", i / 254 + 1, i % 254 + 1);
        ipv4.SetBase(ipstring, "255.255.255.0");
        ipv4.Assign(d);

        // setup PFC trace
        DynamicCast<QbbNetDevice>(d.Get(0))->TraceConnectWithoutContext(
            "QbbPfc", MakeBoundCallback(&get_pfc, pfc_file,
                                        DynamicCast<QbbNetDevice>(d.Get(0))));
        DynamicCast<QbbNetDevice>(d.Get(1))->TraceConnectWithoutContext(
            "QbbPfc", MakeBoundCallback(&get_pfc, pfc_file,
                                        DynamicCast<QbbNetDevice>(d.Get(1))));
    }

    nic_rate = get_nic_rate(n);

    // config switch
    std::cout << "Config switches." << std::endl;
    for (uint32_t i = 0; i < node_num; i++) {
        if (n.Get(i)->GetNodeType() == 1) { // is switch
            Ptr<SwitchNode> sw = DynamicCast<SwitchNode>(n.Get(i));
            sw->SetAttribute("RoutingMode", UintegerValue(routing_mode));
            uint32_t sw_id = sw->GetId();
            sw->SetAttribute("PrintUtil",
                             BooleanValue(PrintNodeEnabled(print_util, print_util_nodes, sw_id)));
            sw->SetAttribute("PrintQueuePeriod",
                             BooleanValue(PrintNodeEnabled(print_queue_period, print_queue_period_nodes, sw_id)));
            sw->SetAttribute("PrintQueueArrival",
                             BooleanValue(print_queue_arrival));
            sw->SetAttribute("PrintPathMap",
                             BooleanValue(print_path_map));
            sw->SetAttribute("PrintQueuePeriodUs",
                             UintegerValue(print_queue_period_us));
            sw->StartDebugPrints();
            uint32_t shift = 3; // by default 1/8
            for (uint32_t j = 1; j < sw->GetNDevices(); j++) {
                Ptr<QbbNetDevice> dev =
                    DynamicCast<QbbNetDevice>(sw->GetDevice(j));
                // set ecn
                uint64_t rate = dev->GetDataRate().GetBitRate();
                NS_ASSERT_MSG(rate2kmin.find(rate) != rate2kmin.end(),
                              "must set kmin for each link speed");
                NS_ASSERT_MSG(rate2kmax.find(rate) != rate2kmax.end(),
                              "must set kmax for each link speed");
                NS_ASSERT_MSG(rate2pmax.find(rate) != rate2pmax.end(),
                              "must set pmax for each link speed");
                sw->m_mmu->ConfigEcn(j, rate2kmin[rate], rate2kmax[rate],
                                     rate2pmax[rate]);
                if (cc_mode == 13) // PCN
                {
                    sw->m_mmu->ConfigEcn(j, 0, 0, 1);
                }
                if (!sw->m_mmu) {
                    std::cout << "null mmu!" << std::endl;
                }
                // set pfc
                uint64_t delay = DynamicCast<QbbChannel>(dev->GetChannel())
                                     ->GetDelay()
                                     .GetTimeStep();
                uint32_t headroom = rate * delay / 8 / 1000000000 * 3;
                sw->m_mmu->ConfigHdrm(j, headroom);

                // set pfc alpha, proportional to link bw
                sw->m_mmu->pfc_a_shift[j] = shift;
                while (rate > nic_rate && sw->m_mmu->pfc_a_shift[j] > 0) {
                    sw->m_mmu->pfc_a_shift[j]--;
                    rate /= 2;
                }
            }
            sw->m_mmu->ConfigNPort(sw->GetNDevices() - 1);
            sw->m_mmu->ConfigBufferSize(buffer_size * 1024 * 1024);
            sw->m_mmu->ConfigStaticPFC(dynamicth, static_PFC_threshold);
            sw->m_mmu->ingress_capacity_bytes = lossy_ingress_bytes;
            sw->m_mmu->node_id = sw->GetId();
        }
    }

#if ENABLE_QP
    FILE* fct_output = fopen(fct_output_file.c_str(), "w");
    //
    // install RDMA driver
    //
    std::cout << "install RDMA driver." << std::endl;
    for (uint32_t i = 0; i < node_num; i++) {
        if (n.Get(i)->GetNodeType() == 0) { // is server
            // create RdmaHw
            Ptr<RdmaHw> rdmaHw = CreateObject<RdmaHw>();
            rdmaHw->m_eqdsWindowPackets = eqds_window_packets;
            rdmaHw->m_eqdsRtsRttFactor = eqds_rts_rtt_factor;
            rdmaHw->m_printEqds = print_eqds;
            rdmaHw->SetJobSegmentCompleteCallback(
                MakeCallback(&OnJobSegmentProgress));
            rdmaHw->SetAttribute("ClampTargetRate",
                                 BooleanValue(clamp_target_rate));
            rdmaHw->SetAttribute("AlphaResumInterval",
                                 DoubleValue(alpha_resume_interval));
            rdmaHw->SetAttribute("RPTimer", DoubleValue(rp_timer));
            rdmaHw->SetAttribute("FastRecoveryTimes",
                                 UintegerValue(fast_recovery_times));
            rdmaHw->SetAttribute("EwmaGain", DoubleValue(ewma_gain));
            rdmaHw->SetAttribute("RateAI", DataRateValue(DataRate(rate_ai)));
            rdmaHw->SetAttribute("RateHAI", DataRateValue(DataRate(rate_hai)));
            rdmaHw->SetAttribute("L2BackToZero", BooleanValue(l2_back_to_zero));
            rdmaHw->SetAttribute("L2ChunkSize", UintegerValue(l2_chunk_size));
            rdmaHw->SetAttribute("L2AckInterval",
                                 UintegerValue(l2_ack_interval));
            rdmaHw->SetAttribute("CcMode", UintegerValue(cc_mode));
            uint32_t host_id = n.Get(i)->GetId();
            rdmaHw->SetAttribute("PrintFpcc",
                                 BooleanValue(PrintNodeEnabled(print_fpcc, print_fpcc_nodes, host_id)));
            rdmaHw->SetAttribute("PrintRate",
                                 BooleanValue(PrintNodeEnabled(print_rate, print_rate_nodes, host_id)));
            rdmaHw->SetAttribute("PrintTput",
                                 BooleanValue(PrintNodeEnabled(print_tput, print_tput_nodes, host_id)));
            rdmaHw->SetAttribute("PrintOoo",
                                 BooleanValue(PrintNodeEnabled(print_ooo, print_ooo_nodes, host_id)));
            rdmaHw->SetAttribute("PrintOooArrival",
                                 BooleanValue(print_ooo_arrival));
            rdmaHw->SetAttribute("PrintRetx", BooleanValue(print_retx));
            rdmaHw->SetAttribute("PrintOooSendSkip",
                                 BooleanValue(print_ooo_send_skip));
            rdmaHw->SetAttribute("OooSendSkipTraceSrc",
                                 UintegerValue(ooo_send_skip_trace_src));
            rdmaHw->SetAttribute("OooSendSkipTraceDst",
                                 UintegerValue(ooo_send_skip_trace_dst));
            rdmaHw->SetAttribute("MpPathRateTraceSrc",
                                 UintegerValue(mp_path_rate_trace_src));
            rdmaHw->SetAttribute("MpPathRateTraceDst",
                                 UintegerValue(mp_path_rate_trace_dst));
            rdmaHw->SetAttribute("PrintTotalOooNumber",
                                 BooleanValue(PrintNodeEnabled(print_total_ooo_number, print_total_ooo_number_nodes, host_id)));
            rdmaHw->SetAttribute("PrintTotalOooNumberIntervalUs",
                                 UintegerValue(print_total_ooo_number_interval_us));
            rdmaHw->SetAttribute("PrintTotalOooThreshold",
                                 UintegerValue(print_total_ooo_number_threshold));
            rdmaHw->SetAttribute("OooStatEnable", BooleanValue(ooo_stat_enable));
            rdmaHw->SetAttribute("OooStatIntervalUs",
                                 UintegerValue(ooo_stat_interval_us));
            rdmaHw->SetAttribute("OooStatStartNs",
                                 UintegerValue(ooo_stat_start_ns));
            rdmaHw->SetAttribute("RateDecreaseInterval",
                                 DoubleValue(rate_decrease_interval));
            rdmaHw->SetAttribute("MinRate", DataRateValue(DataRate(min_rate)));
            rdmaHw->SetAttribute("Mtu", UintegerValue(packet_payload_size));
            rdmaHw->SetAttribute("MiThresh", UintegerValue(mi_thresh));
            rdmaHw->SetAttribute("VarWin", BooleanValue(var_win));
            rdmaHw->SetAttribute("FastReact", BooleanValue(fast_react));
            rdmaHw->SetAttribute("MultiRate", BooleanValue(multi_rate));
            rdmaHw->SetAttribute("SampleFeedback",
                                 BooleanValue(sample_feedback));
            rdmaHw->SetAttribute("TargetUtil", DoubleValue(u_target));
            rdmaHw->SetAttribute("RateBound", BooleanValue(rate_bound));
            rdmaHw->SetAttribute("DctcpRateAI",
                                 DataRateValue(DataRate(dctcp_rate_ai)));
            rdmaHw->SetAttribute("TcdEnabled", BooleanValue(enable_tcd_cc));
            rdmaHw->SetAttribute("FPCCQueueLengthOffset", DoubleValue(fpcc_queue_len_offset));
            rdmaHw->SetAttribute("FPCCRatioQLen2Rate", DoubleValue(fpcc_ratio_qlen2rate));
            rdmaHw->SetAttribute("FPCCRatioBasertt2UpdateInterval", DoubleValue(fpcc_ratio_basertt2updateinterval));
            rdmaHw->SetAttribute("FPCCMomentum", DoubleValue(fpcc_momentum));
            rdmaHw->SetAttribute("FPCCNoutRingSize", UintegerValue(fpcc_nout_rq_size));
            rdmaHw->SetAttribute("FPCCUseInjectionRate", BooleanValue(fpcc_use_injection_rate));
            rdmaHw->SetAttribute("FPCCMode", UintegerValue(fpcc_mode));
            rdmaHw->SetAttribute("FPCCUseFixedQueueLen", BooleanValue(fpcc_use_fixed_queue_len));
            rdmaHw->SetAttribute("FPCCLFThreeMode", BooleanValue(fpcc_lf_three_mode));
            rdmaHw->SetAttribute("FPCCFastIncrease", BooleanValue(fpcc_fast_increase));
            rdmaHw->SetAttribute("FPCCSlowStart", BooleanValue(fpcc_slow_start));
            rdmaHw->SetAttribute("FPCCSSProbe", BooleanValue(fpcc_ssprobe));
            rdmaHw->SetAttribute("FPCCProbeRampup", BooleanValue(fpcc_probe_rampup));
            rdmaHw->SetAttribute("FPCCProbeAckRateSplit", BooleanValue(fpcc_probe_ack_rate_split));
            rdmaHw->SetAttribute("FPCCProbePersistent", BooleanValue(fpcc_probe_persistent));
            rdmaHw->SetAttribute("FPCCDisableClearAllPastLongTu",
                                 BooleanValue(fpcc_disable_clear_all_past_long_tu));
            rdmaHw->SetAttribute("NeedEarlyStop", BooleanValue(need_early_stop));
            rdmaHw->SetAttribute("PowerTCPEnabled", BooleanValue(power_tcp_enabled));
            rdmaHw->SetAttribute("PoseidonParaM", DoubleValue(poseidon_para_m));
            rdmaHw->SetAttribute("PoseidonMinRate", DoubleValue(poseidon_min_rate));
            rdmaHw->SetAttribute("PoseidonMaxRate", DoubleValue(poseidon_max_rate));
            rdmaHw->SetAttribute("OOORecvWin", UintegerValue(ooo_recv_win));
            rdmaHw->SetAttribute("OOORetxMode", UintegerValue(ooo_retx_mode));
            rdmaHw->SetAttribute("RackReoWndRttFactor", DoubleValue(rack_reo_wnd_rtt_factor));
            rdmaHw->SetAttribute("RackIgnoreRetxAckSamples", BooleanValue(rack_ignore_retx_ack_samples));
            rdmaHw->SetAttribute("TlpPtoRttFactor", DoubleValue(tlp_pto_rtt_factor));
            rdmaHw->SetAttribute("RecoveryStats", BooleanValue(recovery_stats));
            rdmaHw->SetAttribute("RecoveryNackEnabled", BooleanValue(recovery_nack_enabled));
            rdmaHw->SetAttribute("UetLossRetxFactor", DoubleValue(uet_loss_retx_factor));
            rdmaHw->SetAttribute("UetMinRetxPkts", UintegerValue(uet_min_retx_pkts));
            rdmaHw->SetAttribute("MprdmaPaperScheduler", BooleanValue(mprdma_paper_scheduler));
            rdmaHw->SetAttribute("FalconNicCc", BooleanValue(falcon_nic_cc));
            rdmaHw->SetAttribute("FalconPlbRepath", BooleanValue(falcon_plb_repath));
            rdmaHw->SetAttribute("NsccInferredLoss", BooleanValue(nscc_inferred_loss));
            rdmaHw->SetAttribute("FalconNicTargetBytes", UintegerValue(falcon_nic_target_bytes));
            rdmaHw->SetAttribute("FalconNicMaxPackets", UintegerValue(falcon_nic_max_packets));
            rdmaHw->SetAttribute("FalconNicAiPackets", DoubleValue(falcon_nic_ai_packets));
            rdmaHw->SetAttribute("FalconNicMd", DoubleValue(falcon_nic_md));
            rdmaHw->SetAttribute("FalconNicMaxMd", DoubleValue(falcon_nic_max_md));
            rdmaHw->SetAttribute("UetRtoBackoff", BooleanValue(uet_rto_backoff));
            rdmaHw->SetAttribute("UetRetxCwndCheck", BooleanValue(uet_retx_cwnd_check));
            rdmaHw->SetAttribute("ArRetxCwndCheck", BooleanValue(ar_retx_cwnd_check));
            rdmaHw->SetAttribute("ArResourceNackEnabled", BooleanValue(ar_resource_nack_enabled));
            rdmaHw->SetAttribute("UetResourceNackEnabled", BooleanValue(uet_resource_nack_enabled));
            rdmaHw->SetAttribute("MprdmaRecoveryThresholdPkts", UintegerValue(mprdma_recovery_threshold_pkts));
            rdmaHw->SetAttribute("RxReliabilityMode",
                                 UintegerValue(rx_reliability_mode));
            rdmaHw->SetAttribute("ReorderBufferSizeBytes",
                                 UintegerValue(reorder_buffer_size_bytes));
            rdmaHw->SetAttribute("EarlyRetxThresholdPkts",
                                 UintegerValue(early_retx_threshold_pkts));
            rdmaHw->SetAttribute("EarlyRetxRecencyRttFactor",
                                 DoubleValue(early_retx_recency_rtt_factor));
            rdmaHw->SetAttribute("RetxRtoRttFactor",
                                 DoubleValue(retx_rto_rtt_factor));
            rdmaHw->SetAttribute("OOOSendMode", UintegerValue(ooo_send_mode));
            rdmaHw->SetAttribute("OOOSendThreshold", DoubleValue(ooo_send_threshold));
            rdmaHw->SetAttribute("OOOSendStableRttCount", UintegerValue(ooo_send_stable_rtt_count));
            rdmaHw->SetAttribute("OOOSendMaxSkipPkts", UintegerValue(ooo_send_max_skip_pkts));
            rdmaHw->SetAttribute("OOOSendDqStableAbsTol", DoubleValue(ooo_send_dq_stable_abs_tol));
            rdmaHw->SetAttribute("MultipathEnabled", BooleanValue(multipath_enabled));
            rdmaHw->SetAttribute("MultipathNumPaths", UintegerValue(multipath_num_paths));
            rdmaHw->SetAttribute("MultipathPathSelection", UintegerValue(multipath_path_selection));
            rdmaHw->SetAttribute("MprdmaSharedWindow", UintegerValue(mp_shared_window));
            rdmaHw->SetAttribute("MprdmaLateAckDeltaPkts", UintegerValue(mprdma_late_ack_delta_pkts));
            rdmaHw->SetAttribute("FalconPlbTargetDelayFactor",
                                 DoubleValue(falcon_plb_target_delay_factor));
            rdmaHw->SetAttribute("FalconOooSendEnabled",
                                 BooleanValue(falcon_ooo_send_enabled));
            rdmaHw->SetAttribute("PathProbeBasedOooSend",
                                 BooleanValue(path_probe_based_ooo_send));
            rdmaHw->SetAttribute("PathProbeUseForwardOwd",
                                 BooleanValue(path_probe_use_forward_owd));
            rdmaHw->SetAttribute("OOOSendCandidateBackfill",
                                 BooleanValue(ooo_send_candidate_backfill));
            rdmaHw->SetAttribute("IdealControllerWindowFile",
                                 StringValue(ideal_controller_window_file));
            rdmaHw->SetAttribute("MaxDelayDiff",
                                 DoubleValue(delayps_max_delay_diff));
            rdmaHw->SetPintSmplThresh(pint_prob);
            // create and install RdmaDriver
            Ptr<RdmaDriver> rdma = CreateObject<RdmaDriver>();
            Ptr<Node> node = n.Get(i);
            rdma->SetNode(node);
            rdma->SetRdmaHw(rdmaHw);

            node->AggregateObject(rdma);
            rdma->Init();
            rdma->TraceConnectWithoutContext(
                "QpComplete", MakeBoundCallback(qp_finish, fct_output));
        }
    }
#endif

    // set ACK priority on hosts
    if (ack_high_prio)
        RdmaEgressQueue::ack_q_idx = 0;
    else
        RdmaEgressQueue::ack_q_idx = 3;

    // setup routing
    CalculateRoutes(n);
    SetRoutingEntries();
    std::cout << "setup routing." << std::endl;

    //
    // get BDP and delay
    //
    maxRtt = maxBdp = maxOwd = 0;
    for (uint32_t i = 0; i < node_num; i++) {
        uint64_t my_max_rtt = 0;
        if (n.Get(i)->GetNodeType() != 0)
            continue;
        for (uint32_t j = 0; j < node_num; j++) {
            if (n.Get(j)->GetNodeType() != 0)
                continue;
            uint64_t delay = pairDelay[n.Get(i)][n.Get(j)];
            uint64_t txDelay = pairTxDelay[n.Get(i)][n.Get(j)];
            uint64_t rtt = delay * 2 + txDelay;
            uint64_t owd = delay + txDelay;
            uint64_t bw = pairBw[i][j];
            uint64_t bdp = rtt * bw / 1000000000 / 8;
            pairBdp[n.Get(i)][n.Get(j)] = bdp;
            pairRtt[i][j] = rtt;
            if (i == 10 && j == 101)
                printf("Rtt[10][101]=%lu \n", pairRtt[i][j]);
            if (bdp > maxBdp)
                maxBdp = bdp;
            if (rtt > maxRtt)
                maxRtt = rtt;
            if (owd > maxOwd)
                maxOwd = owd;
            if (rtt > my_max_rtt)
                my_max_rtt = rtt;
        }
        // Ptr<RdmaDriver> rdma_driver = DynamicCast<RdmaDriver>(n.Get(i)->GetObject<RdmaDriver>());
        // rdma_driver->m_rdma->SetAttribute("FPCCBaseRTT", UintegerValue(my_max_rtt));
    }
    for (uint32_t i = 0; i < node_num; i++) {
        if (n.Get(i)->GetNodeType() != 0)
            continue;
        Ptr<RdmaDriver> rdma_driver =
            DynamicCast<RdmaDriver>(n.Get(i)->GetObject<RdmaDriver>());
        rdma_driver->m_rdma->SetAttribute("FPCCBaseRTT", UintegerValue(maxRtt));
    }
    printf("maxRtt=%lu maxBdp=%lu maxOwd=%lu\n", maxRtt, maxBdp, maxOwd);

    Config::SetDefault("ns3::RdmaHw::Cal_Interval", UintegerValue((maxRtt))); // maxRtt/1000
    std::cout << "maxRtt=" << maxRtt << std::endl;
    Config::SetDefault("ns3::RdmaHw::FPCCBaseRTT", UintegerValue((maxRtt))); //
    std::cout << "maxRtt=" << maxRtt << std::endl;

    Config::SetDefault("ns3::RdmaHw::OWD_MIN", UintegerValue(maxOwd));

    // set pair rtt
    for(uint32_t i = 0; i < node_num; i++) {
        for(uint32_t j = 0; j < node_num; j++) {
            if(n.Get(i)->GetNodeType() == 0 && n.Get(j)->GetNodeType() == 0 && i != j) {
                n.Get(i)->GetObject<RdmaDriver>()->m_rdma->SetPairRtt(i, j, pairRtt[i][j]);
                n.Get(i)->GetObject<RdmaDriver>()->m_rdma->SetPairRtt(j, i, pairRtt[j][i]);
            }
        }
    }
    //
    // setup switch CC
    //
    for (uint32_t i = 0; i < node_num; i++) {
        if (n.Get(i)->GetNodeType() == 1) { // switch
            Ptr<SwitchNode> sw = DynamicCast<SwitchNode>(n.Get(i));
            sw->SetAttribute("CcMode", UintegerValue(cc_mode));
            sw->SetAttribute("MaxRtt", UintegerValue(maxRtt));
        }
    }

    //
    // add trace
    //

    NodeContainer trace_nodes;
    for (uint32_t i = 0; i < trace_num; i++) {
        uint32_t nid;
        tracef >> nid;
        if (nid >= n.GetN()) {
            continue;
        }
        trace_nodes = NodeContainer(trace_nodes, n.Get(nid));
    }

    FILE* trace_output = fopen(trace_output_file.c_str(), "w");
    if (enable_trace)
        qbb.EnableTracing(trace_output, trace_nodes);

    // dump link speed to trace file
    {
        SimSetting sim_setting;
        for (auto i : nbr2if) {
            for (auto j : i.second) {
                uint16_t node = i.first->GetId();
                uint8_t intf = j.second.idx;
                uint64_t bps =
                    DynamicCast<QbbNetDevice>(i.first->GetDevice(j.second.idx))
                        ->GetDataRate()
                        .GetBitRate();
                sim_setting.port_speed[node][intf] = bps;
            }
        }
        sim_setting.win = maxBdp;
        sim_setting.Serialize(trace_output);
    }

    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    NS_LOG_INFO("Create Applications.");

    Time interPacketInterval = Seconds(0.0000005 / 2);

    // maintain port number for each host
    for (uint32_t i = 0; i < node_num; i++) {
        if (n.Get(i)->GetNodeType() == 0)
            for (uint32_t j = 0; j < node_num; j++) {
                if (n.Get(j)->GetNodeType() == 0)
                    portNumder[i][j] =
                        10000; // each host pair use port number from 10000
            }
    }

    flow_input.idx = 0;
    if (enable_job_flows) {
        if (flow_num > 0)
            LoadJobFlows();
    } else if (flow_num > 0) {
        ReadFlowInput();
        Simulator::Schedule(Seconds(flow_input.start_time) - Simulator::Now(),
                            ScheduleFlowInputs);
    }

    topof.close();
    tracef.close();

    // schedule link down
    if (link_down_time > 0) {
        // Simulator::Schedule(Seconds(2) + MicroSeconds(link_down_time),
        // &TakeDownLink, n, n.Get(link_down_A), n.Get(link_down_B));
        // Simulator::Schedule(Seconds(2), &TakeDownLink, n, n.Get(link_down_A),
        // n.Get(link_down_B));
        TakeDownLink(n, n.Get(link_down_A), n.Get(link_down_B));
        std::cout << "Link down:" << link_down_A << " -> " << link_down_B
                  << std::endl;
        // Simulator::Schedule(Seconds(2), &TakeDownLink, n, n.Get(link_down_C),
        // n.Get(link_down_D));
        TakeDownLink(n, n.Get(link_down_C), n.Get(link_down_D));
        std::cout << "Link down:" << link_down_C << " -> " << link_down_D
                  << std::endl;
    }
    LoadAndScheduleLinkEvents(n);

    // schedule buffer monitor
    FILE* qlen_output = NULL;
    if (qlen_mon_enabled) {
        qlen_output = fopen(qlen_mon_file.c_str(), "w");
        Simulator::Schedule(NanoSeconds(qlen_mon_start), &monitor_buffer,
                            qlen_output, &n);
    }

    //
    // Now, do the actual simulation.
    //
    std::cout << "Running Simulation.\n";
    fflush(stdout);
    NS_LOG_INFO("Run Simulation.");
    Simulator::Stop(Seconds(simulator_stop_time));
    Simulator::Run();
    for (uint32_t i = 0; i < n.GetN(); ++i) {
        Ptr<SwitchNode> sw = DynamicCast<SwitchNode>(n.Get(i));
        if (sw) sw->PrintLossyStats();
    }
    // dump aggregate stats while node objects are still alive
    WriteOooStatOutput();
    WriteJctOutput();
    Simulator::Destroy();
    NS_LOG_INFO("Done.");
    fclose(trace_output);

    endt = clock();
    std::cout << "Duration: " << (double)(endt - begint) / CLOCKS_PER_SEC
              << "\n";
}
