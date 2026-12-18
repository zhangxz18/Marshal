#define FAP_THIRD_NO_MAIN
#include "../third.cc"

#include "astra-sim/common/AstraNetworkAPI.hh"
#include "astra-sim/common/Logging.hh"
#include "astra-sim/system/BaseStream.hh"
#include "astra-sim/system/DataSet.hh"
#include "astra-sim/system/Sys.hh"
#include "astra-sim/system/astraccl/native_collectives/collective_algorithm/Ring.hh"
#include "extern/remote_memory_backend/analytical/AnalyticalRemoteMemory.hh"

#include <json/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using json = nlohmann::json;

namespace {

std::string workload_configuration;
std::string system_configuration;
std::string network_configuration;
std::string memory_configuration;
std::string comm_group_configuration = "empty";
std::string logical_topology_configuration;
std::string logging_configuration = "empty";
std::string iteration_summary_output_file;
int num_queues_per_dim = 1;
double comm_scale = 1.0;
double injection_scale = 1.0;
bool rendezvous_protocol = false;
int workload_iterations = 1;
std::vector<int> logical_dims;
std::vector<int> queues_per_dim;
int num_npus = 1;

struct MsgEvent {
    int src_id;
    int dst_id;
    uint64_t remaining_msg_bytes;
    void* fun_arg;
    void (*msg_handler)(void* fun_arg);

    MsgEvent()
        : src_id(0), dst_id(0), remaining_msg_bytes(0), fun_arg(NULL),
          msg_handler(NULL) {}

    MsgEvent(int src, int dst, uint64_t bytes, void* arg,
             void (*handler)(void* fun_arg))
        : src_id(src), dst_id(dst), remaining_msg_bytes(bytes), fun_arg(arg),
          msg_handler(handler) {}

    void CallHandler() const {
        if (msg_handler != NULL) {
            msg_handler(fun_arg);
        }
    }
};

typedef std::tuple<int, int, int, uint64_t> ChunkIdBaseKey;
typedef std::tuple<int, int, int, uint64_t, int> ChunkEventKey;
typedef std::pair<ChunkEventKey, uint16_t> SendEventKey;
typedef std::pair<uint16_t, std::pair<int, int> > PortTagKey;

std::map<SendEventKey, MsgEvent> sim_send_waiting_hash;
std::map<ChunkEventKey, MsgEvent> sim_recv_waiting_hash;
std::map<ChunkEventKey, uint64_t> received_msg_standby_hash;
std::map<PortTagKey, ChunkEventKey> sender_src_port_map;
std::map<ChunkIdBaseKey, int> next_send_chunk_id;
std::map<ChunkIdBaseKey, int> next_recv_chunk_id;

ChunkIdBaseKey MakeChunkIdBaseKey(int tag, int src_id, int dst_id,
                                  uint64_t chunk_size) {
    return std::make_tuple(tag, src_id, dst_id, chunk_size);
}

ChunkEventKey MakeChunkEventKey(const ChunkIdBaseKey& base, int chunk_id) {
    return std::make_tuple(std::get<0>(base), std::get<1>(base),
                           std::get<2>(base), std::get<3>(base), chunk_id);
}

int CreateChunkId(std::map<ChunkIdBaseKey, int>& next_id,
                  const ChunkIdBaseKey& base) {
    std::map<ChunkIdBaseKey, int>::iterator it = next_id.find(base);
    if (it == next_id.end()) {
        next_id[base] = 1;
        return 0;
    }
    int chunk_id = it->second;
    it->second++;
    return chunk_id;
}

void PrintChunkEventKey(std::ostream& os, const ChunkEventKey& key) {
    os << "tag=" << std::get<0>(key) << " src=" << std::get<1>(key)
       << " dst=" << std::get<2>(key) << " size=" << std::get<3>(key)
       << " chunk_id=" << std::get<4>(key);
}

void PrintChunkIdBaseKey(std::ostream& os, const ChunkIdBaseKey& key) {
    os << "tag=" << std::get<0>(key) << " src=" << std::get<1>(key)
       << " dst=" << std::get<2>(key) << " size=" << std::get<3>(key);
}

ChunkIdBaseKey GetChunkIdBaseKey(const ChunkEventKey& key) {
    return MakeChunkIdBaseKey(std::get<0>(key), std::get<1>(key),
                              std::get<2>(key), std::get<3>(key));
}

bool AstraFapTracePostsEnabled() {
    static bool enabled = std::getenv("ASTRA_FAP_TRACE_POSTS") != NULL;
    return enabled;
}

bool AstraFapDumpWorkloadEnabled() {
    static bool enabled = std::getenv("ASTRA_FAP_DUMP_WORKLOAD") != NULL;
    return enabled;
}

uint32_t AstraFapDumpLimit() {
    static uint32_t limit = []() {
        const char* env = std::getenv("ASTRA_FAP_DUMP_LIMIT");
        if (env == NULL) {
            return 16u;
        }
        int value = std::atoi(env);
        return value <= 0 ? 16u : static_cast<uint32_t>(value);
    }();
    return limit;
}

bool ShouldTraceAstraChunk(const ChunkEventKey& key) {
    if (!AstraFapTracePostsEnabled()) {
        return false;
    }
    int tag = std::get<0>(key);
    int src = std::get<1>(key);
    int dst = std::get<2>(key);
    if (src >= 16 && dst >= 16) {
        return false;
    }
    return tag >= 500000000 && tag <= 521000100;
}

void TraceAstraChunkEvent(const char* event,
                          const ChunkEventKey& key,
                          const std::string& extra = "") {
    if (!ShouldTraceAstraChunk(key)) {
        return;
    }
    std::cerr << event << " time_ns=" << Simulator::Now().GetNanoSeconds()
              << " ";
    PrintChunkEventKey(std::cerr, key);
    if (!extra.empty()) {
        std::cerr << " " << extra;
    }
    std::cerr << "\n";
}

void DumpAstraFapTimeoutState(uint32_t max_entries = 32) {
    std::cerr << "ASTRA_FAP_TIMEOUT_STATE"
              << " time_ns=" << Simulator::Now().GetNanoSeconds()
              << " send_waiting=" << sim_send_waiting_hash.size()
              << " recv_waiting=" << sim_recv_waiting_hash.size()
              << " recv_standby=" << received_msg_standby_hash.size()
              << " port_tags=" << sender_src_port_map.size() << "\n";

    uint32_t printed = 0;
    for (std::map<SendEventKey, MsgEvent>::const_iterator it =
             sim_send_waiting_hash.begin();
         it != sim_send_waiting_hash.end() && printed < max_entries;
         ++it, ++printed) {
        std::cerr << "ASTRA_FAP_TIMEOUT_SEND_WAIT ";
        PrintChunkEventKey(std::cerr, it->first.first);
        std::cerr << " sport=" << it->first.second
                  << " remaining=" << it->second.remaining_msg_bytes
                  << "\n";
    }

    printed = 0;
    for (std::map<ChunkEventKey, MsgEvent>::const_iterator it =
             sim_recv_waiting_hash.begin();
         it != sim_recv_waiting_hash.end() && printed < max_entries;
         ++it, ++printed) {
        std::cerr << "ASTRA_FAP_TIMEOUT_RECV_WAIT ";
        PrintChunkEventKey(std::cerr, it->first);
        std::cerr << " remaining=" << it->second.remaining_msg_bytes
                  << "\n";
    }

    printed = 0;
    for (std::map<ChunkEventKey, uint64_t>::const_iterator it =
             received_msg_standby_hash.begin();
         it != received_msg_standby_hash.end() && printed < max_entries;
         ++it, ++printed) {
        std::cerr << "ASTRA_FAP_TIMEOUT_RECV_STANDBY ";
        PrintChunkEventKey(std::cerr, it->first);
        std::cerr << " bytes=" << it->second << "\n";
    }

    std::map<ChunkIdBaseKey, std::pair<int, int> > unresolved_counts;
    for (std::map<ChunkEventKey, MsgEvent>::const_iterator it =
             sim_recv_waiting_hash.begin();
         it != sim_recv_waiting_hash.end(); ++it) {
        unresolved_counts[GetChunkIdBaseKey(it->first)].first++;
    }
    for (std::map<ChunkEventKey, uint64_t>::const_iterator it =
             received_msg_standby_hash.begin();
         it != received_msg_standby_hash.end(); ++it) {
        unresolved_counts[GetChunkIdBaseKey(it->first)].second++;
    }

    printed = 0;
    for (std::map<ChunkIdBaseKey, std::pair<int, int> >::const_iterator it =
             unresolved_counts.begin();
         it != unresolved_counts.end() && printed < max_entries;
         ++it, ++printed) {
        std::map<ChunkIdBaseKey, int>::const_iterator send_it =
            next_send_chunk_id.find(it->first);
        std::map<ChunkIdBaseKey, int>::const_iterator recv_it =
            next_recv_chunk_id.find(it->first);
        int send_created =
            send_it == next_send_chunk_id.end() ? 0 : send_it->second;
        int recv_created =
            recv_it == next_recv_chunk_id.end() ? 0 : recv_it->second;
        std::cerr << "ASTRA_FAP_TIMEOUT_BASE ";
        PrintChunkIdBaseKey(std::cerr, it->first);
        std::cerr << " send_created=" << send_created
                  << " recv_created=" << recv_created
                  << " recv_waiting=" << it->second.first
                  << " recv_standby=" << it->second.second << "\n";
    }
    fflush(stderr);
}

const char* ChakraNodeTypeName(int type) {
    switch (type) {
    case ChakraProtoMsg::INVALID_NODE:
        return "INVALID";
    case ChakraProtoMsg::METADATA_NODE:
        return "METADATA";
    case ChakraProtoMsg::MEM_LOAD_NODE:
        return "MEM_LOAD";
    case ChakraProtoMsg::MEM_STORE_NODE:
        return "MEM_STORE";
    case ChakraProtoMsg::COMP_NODE:
        return "COMP";
    case ChakraProtoMsg::COMM_SEND_NODE:
        return "COMM_SEND";
    case ChakraProtoMsg::COMM_RECV_NODE:
        return "COMM_RECV";
    case ChakraProtoMsg::COMM_COLL_NODE:
        return "COMM_COLL";
    default:
        return "UNKNOWN";
    }
}

const char* ChakraCommTypeName(uint64_t type) {
    switch (type) {
    case ChakraProtoMsg::ALL_REDUCE:
        return "ALL_REDUCE";
    case ChakraProtoMsg::REDUCE:
        return "REDUCE";
    case ChakraProtoMsg::ALL_GATHER:
        return "ALL_GATHER";
    case ChakraProtoMsg::GATHER:
        return "GATHER";
    case ChakraProtoMsg::SCATTER:
        return "SCATTER";
    case ChakraProtoMsg::BROADCAST:
        return "BROADCAST";
    case ChakraProtoMsg::ALL_TO_ALL:
        return "ALL_TO_ALL";
    case ChakraProtoMsg::REDUCE_SCATTER:
        return "REDUCE_SCATTER";
    case ChakraProtoMsg::REDUCE_SCATTER_BLOCK:
        return "REDUCE_SCATTER_BLOCK";
    case ChakraProtoMsg::BARRIER:
        return "BARRIER";
    default:
        return "UNKNOWN";
    }
}

const char* AstraComTypeName(AstraSim::ComType type) {
    switch (type) {
    case AstraSim::ComType::None:
        return "None";
    case AstraSim::ComType::Reduce_Scatter:
        return "Reduce_Scatter";
    case AstraSim::ComType::All_Gather:
        return "All_Gather";
    case AstraSim::ComType::All_Reduce:
        return "All_Reduce";
    case AstraSim::ComType::All_to_All:
        return "All_to_All";
    case AstraSim::ComType::All_Reduce_All_to_All:
        return "All_Reduce_All_to_All";
    default:
        return "Unknown";
    }
}

const char* StreamStateName(AstraSim::StreamState state) {
    switch (state) {
    case AstraSim::StreamState::Created:
        return "Created";
    case AstraSim::StreamState::Transferring:
        return "Transferring";
    case AstraSim::StreamState::Ready:
        return "Ready";
    case AstraSim::StreamState::Executing:
        return "Executing";
    case AstraSim::StreamState::Zombie:
        return "Zombie";
    case AstraSim::StreamState::Dead:
        return "Dead";
    default:
        return "Unknown";
    }
}

void PrintWorkloadNode(std::ostream& os,
                       AstraSim::Workload* workload,
                       uint64_t node_id) {
    os << "node_id=" << node_id;
    if (workload == NULL || workload->et_feeder == NULL) {
        os << " node_lookup=unavailable";
        return;
    }
    try {
        std::shared_ptr<Chakra::FeederV3::ETFeederNode> node =
            workload->et_feeder->lookupNode(node_id);
        int type = static_cast<int>(node->type());
        os << " type=" << ChakraNodeTypeName(type)
           << " name=\"" << node->name() << "\"";
        if (type == ChakraProtoMsg::COMM_COLL_NODE) {
            uint64_t comm_type = node->comm_type<uint64_t>(999999);
            os << " comm_type=" << ChakraCommTypeName(comm_type)
               << " comm_group=" << node->pg_name<std::string>("")
               << " comm_size=" << node->comm_size<uint64_t>(0)
               << " comm_priority=" << node->comm_priority<uint32_t>(0);
        } else if (type == ChakraProtoMsg::COMM_SEND_NODE ||
                   type == ChakraProtoMsg::COMM_RECV_NODE) {
            os << " src=" << node->comm_src<uint32_t>(0xffffffff)
               << " dst=" << node->comm_dst<uint32_t>(0xffffffff)
               << " tag=" << node->comm_tag<uint32_t>(0xffffffff)
               << " comm_size=" << node->comm_size<uint64_t>(0);
        } else if (type == ChakraProtoMsg::COMP_NODE) {
            os << " runtime_us=" << node->runtime();
        }
    } catch (const std::exception& e) {
        os << " lookup_error=\"" << e.what() << "\"";
    }
}

void PrintWorkloadNodeSet(std::ostream& os,
                          const char* label,
                          int rank,
                          AstraSim::Workload* workload,
                          const std::unordered_set<uint64_t>& nodes,
                          uint32_t max_entries) {
    std::vector<uint64_t> sorted(nodes.begin(), nodes.end());
    std::sort(sorted.begin(), sorted.end());
    os << "ASTRA_WORKLOAD_TIMEOUT_" << label << "_SUMMARY rank=" << rank
       << " count=" << sorted.size() << "\n";
    for (uint32_t i = 0; i < sorted.size() && i < max_entries; i++) {
        os << "ASTRA_WORKLOAD_TIMEOUT_" << label << " rank=" << rank
           << " index=" << i << " ";
        PrintWorkloadNode(os, workload, sorted[i]);
        if (workload != NULL && workload->hw_resource != NULL &&
            workload->et_feeder != NULL) {
            try {
                std::shared_ptr<Chakra::FeederV3::ETFeederNode> node =
                    workload->et_feeder->lookupNode(sorted[i]);
                os << " hw_available="
                   << (workload->hw_resource->is_available(node) ? 1 : 0);
            } catch (const std::exception&) {
            }
        }
        os << "\n";
    }
}

uint64_t WorkloadNodeForStream(AstraSim::Workload* workload,
                               AstraSim::BaseStream* stream) {
    if (workload == NULL || stream == NULL || stream->dataset == NULL) {
        return 0;
    }
    std::unordered_map<int, uint64_t>::const_iterator it =
        workload->collective_comm_node_id_map.find(stream->dataset->my_id);
    if (it == workload->collective_comm_node_id_map.end()) {
        return 0;
    }
    return it->second;
}

void PrintStreamState(std::ostream& os,
                      const char* label,
                      int rank,
                      AstraSim::Workload* workload,
                      AstraSim::BaseStream* stream,
                      uint32_t index) {
    if (stream == NULL) {
        return;
    }
    uint64_t node_id = WorkloadNodeForStream(workload, stream);
    os << "ASTRA_WORKLOAD_TIMEOUT_" << label << " rank=" << rank
       << " index=" << index << " stream_id=" << stream->stream_id
       << " dataset_id="
       << (stream->dataset == NULL ? -1 : stream->dataset->my_id)
       << " workload_node_id=" << node_id
       << " state=" << StreamStateName(stream->state)
       << " initialized=" << (stream->initialized ? 1 : 0)
       << " current_queue=" << stream->current_queue_id
       << " current_com_type=" << AstraComTypeName(stream->current_com_type)
       << " steps_finished=" << stream->steps_finished
       << " phases_to_go=" << stream->phases_to_go.size()
       << " phase_queue=" << stream->my_current_phase.queue_id
       << " phase_comm_type="
       << AstraComTypeName(stream->my_current_phase.comm_type)
       << " phase_initial=" << stream->my_current_phase.initial_data_size
       << " phase_final=" << stream->my_current_phase.final_data_size
       << " phase_enabled=" << (stream->my_current_phase.enabled ? 1 : 0);

    AstraSim::Ring* ring =
        dynamic_cast<AstraSim::Ring*>(stream->my_current_phase.algorithm);
    if (ring != NULL) {
        os << " ring_sender=" << ring->curr_sender
           << " ring_receiver=" << ring->curr_receiver
           << " ring_nodes=" << ring->nodes_in_ring
           << " ring_stream_count=" << ring->stream_count
           << " ring_free_packets=" << ring->free_packets
           << " ring_sent=" << ring->total_packets_sent
           << " ring_received=" << ring->total_packets_received
           << " ring_msg_size=" << ring->msg_size
           << " ring_zero_latency=" << ring->zero_latency_packets
           << " ring_nonzero_latency=" << ring->non_zero_latency_packets;
    }
    if (node_id != 0) {
        os << " ";
        PrintWorkloadNode(os, workload, node_id);
    }
    os << "\n";
}

void DumpAstraWorkloadTimeoutState() {
    if (!AstraFapDumpWorkloadEnabled()) {
        return;
    }
    uint32_t limit = AstraFapDumpLimit();
    std::cerr << "ASTRA_WORKLOAD_TIMEOUT_BEGIN"
              << " time_ns=" << Simulator::Now().GetNanoSeconds()
              << " systems=" << AstraSim::Sys::all_sys.size()
              << " dump_limit=" << limit << "\n";
    for (std::vector<AstraSim::Sys*>::const_iterator sys_it =
             AstraSim::Sys::all_sys.begin();
         sys_it != AstraSim::Sys::all_sys.end(); ++sys_it) {
        AstraSim::Sys* sys = *sys_it;
        if (sys == NULL || sys->workload == NULL) {
            continue;
        }
        AstraSim::Workload* workload = sys->workload;
        auto& dep_resolver = workload->et_feeder->getDependancyResolver();
        const std::unordered_set<uint64_t>& free_nodes =
            dep_resolver.get_dependancy_free_nodes();
        const std::unordered_set<uint64_t>& ongoing_nodes =
            dep_resolver.get_ongoing_nodes();
        std::cerr << "ASTRA_WORKLOAD_TIMEOUT_RANK"
                  << " rank=" << sys->id
                  << " finished=" << (workload->is_finished ? 1 : 0)
                  << " hw_cpu=" << workload->hw_resource->num_in_flight_cpu_ops
                  << " hw_gpu_comp="
                  << workload->hw_resource->num_in_flight_gpu_comp_ops
                  << " hw_gpu_comm="
                  << workload->hw_resource->num_in_flight_gpu_comm_ops
                  << " free_nodes=" << free_nodes.size()
                  << " ongoing_nodes=" << ongoing_nodes.size()
                  << " ready_list=" << sys->ready_list.size()
                  << " total_running_streams=" << sys->total_running_streams
                  << " first_phase_streams=" << sys->first_phase_streams
                  << " active_queues=" << sys->active_Streams.size()
                  << " pending_events=" << sys->pending_events
                  << " event_queue_times=" << sys->event_queue.size()
                  << " active_chunks_per_dimension="
                  << sys->active_chunks_per_dimension
                  << " preferred_dataset_splits="
                  << sys->preferred_dataset_splits
                  << "\n";

        PrintWorkloadNodeSet(std::cerr, "GPU_COMM_NODE", sys->id, workload,
                             workload->hw_resource->gpu_comms_node, limit);
        PrintWorkloadNodeSet(std::cerr, "GPU_COMP_NODE", sys->id, workload,
                             workload->hw_resource->gpu_ops_node, limit);
        PrintWorkloadNodeSet(std::cerr, "ONGOING_NODE", sys->id, workload,
                             ongoing_nodes, limit);
        PrintWorkloadNodeSet(std::cerr, "FREE_NODE", sys->id, workload,
                             free_nodes, limit);

        uint32_t printed = 0;
        for (std::list<AstraSim::BaseStream*>::const_iterator it =
                 sys->ready_list.begin();
             it != sys->ready_list.end() && printed < limit; ++it, ++printed) {
            PrintStreamState(std::cerr, "READY_STREAM", sys->id, workload, *it,
                             printed);
        }

        for (std::map<int, std::list<AstraSim::BaseStream*> >::const_iterator
                 qit = sys->active_Streams.begin();
             qit != sys->active_Streams.end(); ++qit) {
            if (qit->second.empty()) {
                continue;
            }
            std::cerr << "ASTRA_WORKLOAD_TIMEOUT_ACTIVE_QUEUE"
                      << " rank=" << sys->id << " queue=" << qit->first
                      << " streams=" << qit->second.size() << "\n";
            printed = 0;
            for (std::list<AstraSim::BaseStream*>::const_iterator it =
                     qit->second.begin();
                 it != qit->second.end() && printed < limit;
                 ++it, ++printed) {
                PrintStreamState(std::cerr, "ACTIVE_STREAM", sys->id, workload,
                                 *it, printed);
            }
        }
    }
    std::cerr << "ASTRA_WORKLOAD_TIMEOUT_END\n";
    fflush(stderr);
}

uint64_t ToNs(const AstraSim::timespec_t& t) {
    switch (t.time_res) {
    case AstraSim::SE:
        return static_cast<uint64_t>(t.time_val * 1000000000.0L);
    case AstraSim::MS:
        return static_cast<uint64_t>(t.time_val * 1000000.0L);
    case AstraSim::US:
        return static_cast<uint64_t>(t.time_val * 1000.0L);
    case AstraSim::NS:
        return static_cast<uint64_t>(t.time_val);
    case AstraSim::FS:
        return static_cast<uint64_t>(t.time_val / 1000000.0L);
    }
    return static_cast<uint64_t>(t.time_val);
}

void NotifyReceiverReceiveData(const ChunkEventKey& key,
                               uint64_t message_size) {
    TraceAstraChunkEvent("ASTRA_FAP_DATA_ARRIVE", key);
    std::map<ChunkEventKey, MsgEvent>::iterator waiting =
        sim_recv_waiting_hash.find(key);

    if (waiting != sim_recv_waiting_hash.end()) {
        MsgEvent event = waiting->second;
        if (event.remaining_msg_bytes != message_size) {
            std::cerr << "ASTRA recv size mismatch: ";
            PrintChunkEventKey(std::cerr, key);
            std::cerr << " expected=" << event.remaining_msg_bytes
                      << " actual=" << message_size << "\n";
            std::exit(1);
        }
        sim_recv_waiting_hash.erase(waiting);
        TraceAstraChunkEvent("ASTRA_FAP_RECV_MATCH_WAITING", key);
        event.CallHandler();
        return;
    }
    received_msg_standby_hash[key] = message_size;
    TraceAstraChunkEvent("ASTRA_FAP_RECV_TO_STANDBY", key);
}

void ScheduleMsgHandler(const MsgEvent& event) {
    if (event.msg_handler != NULL) {
        Simulator::Schedule(NanoSeconds(0), event.msg_handler, event.fun_arg);
    }
}

void NotifySenderSendingFinished(const ChunkEventKey& chunk_key,
                                 uint64_t message_size,
                                 uint16_t src_port) {
    std::ostringstream finish_extra;
    finish_extra << "sport=" << src_port;
    TraceAstraChunkEvent("ASTRA_FAP_SEND_DONE", chunk_key,
                         finish_extra.str());
    SendEventKey key = std::make_pair(chunk_key, src_port);
    std::map<SendEventKey, MsgEvent>::iterator it =
        sim_send_waiting_hash.find(key);
    if (it == sim_send_waiting_hash.end()) {
        std::cerr << "Cannot find ASTRA send event: ";
        PrintChunkEventKey(std::cerr, chunk_key);
        std::cerr << " sport=" << src_port << "\n";
        std::exit(1);
    }

    MsgEvent event = it->second;
    if (event.remaining_msg_bytes != message_size) {
        std::cerr << "ASTRA send size mismatch: ";
        PrintChunkEventKey(std::cerr, chunk_key);
        std::cerr << " expected=" << event.remaining_msg_bytes
                  << " actual=" << message_size << "\n";
        std::exit(1);
    }

    sim_send_waiting_hash.erase(it);
    event.CallHandler();
}

void OnFapQpComplete(Ptr<RdmaQueuePair> q) {
    int src_id = static_cast<int>(ip_to_node_id(q->sip));
    int dst_id = static_cast<int>(ip_to_node_id(q->dip));
    uint16_t sport = q->sport;
    PortTagKey port_key = std::make_pair(sport, std::make_pair(src_id, dst_id));

    std::map<PortTagKey, ChunkEventKey>::iterator tag_it =
        sender_src_port_map.find(port_key);
    if (tag_it == sender_src_port_map.end()) {
        std::cerr << "Cannot find ASTRA chunk for completed QP: src=" << src_id
                  << " dst=" << dst_id << " sport=" << sport << "\n";
        std::exit(1);
    }
    ChunkEventKey chunk_key = tag_it->second;
    sender_src_port_map.erase(tag_it);

    NotifySenderSendingFinished(chunk_key, q->m_size, sport);
    NotifyReceiverReceiveData(chunk_key, q->m_size);
}

void SendFlowFromAstra(int src_id,
                       int dst_id,
                       uint64_t message_size,
                       void (*msg_handler)(void* fun_arg),
                       void* fun_arg,
                       int tag) {
    if (src_id < 0 || dst_id < 0 ||
        static_cast<uint32_t>(src_id) >= n.GetN() ||
        static_cast<uint32_t>(dst_id) >= n.GetN() ||
        n.Get(src_id)->GetNodeType() != 0 ||
        n.Get(dst_id)->GetNodeType() != 0) {
        std::cerr << "Invalid ASTRA rank to FAP host mapping: src=" << src_id
                  << " dst=" << dst_id << "\n";
        std::exit(1);
    }

    MsgEvent event(src_id, dst_id, message_size, fun_arg, msg_handler);
    ChunkIdBaseKey base_key =
        MakeChunkIdBaseKey(tag, src_id, dst_id, message_size);
    int chunk_id = CreateChunkId(next_send_chunk_id, base_key);
    ChunkEventKey chunk_key = MakeChunkEventKey(base_key, chunk_id);

    uint16_t port = portNumder[src_id][dst_id]++;
    sender_src_port_map[std::make_pair(port, std::make_pair(src_id, dst_id))] =
        chunk_key;

    SendEventKey send_key = std::make_pair(chunk_key, port);
    sim_send_waiting_hash[send_key] = event;
    std::ostringstream post_extra;
    post_extra << "sport=" << port;
    TraceAstraChunkEvent("ASTRA_FAP_POST_SEND", chunk_key, post_extra.str());

    int pg = 3;
    int dport = 100;
    RdmaClientHelper clientHelper(
        pg, serverAddress[src_id], serverAddress[dst_id], port, dport,
        message_size,
        has_win ? (global_t == 1 ? maxBdp : pairBdp[n.Get(src_id)][n.Get(dst_id)])
                : 0,
        global_t == 1 ? maxRtt : pairRtt[src_id][dst_id]);
    clientHelper.SetAttribute("SinglePathOnly", BooleanValue(false));
    clientHelper.SetAttribute("FixedRateBps", UintegerValue(0));
    clientHelper.SetAttribute("EarlyStopTime", UintegerValue(0));
    ApplicationContainer appCon = clientHelper.Install(n.Get(src_id));
    appCon.Start(Time(0));
}

class CompletionTracker {
  public:
    CompletionTracker(int ranks, int iteration, uint64_t start_ns,
                      FILE* summary_file)
        : ranks_(ranks), iteration_(iteration), start_ns_(start_ns),
          summary_file_(summary_file) {
        Reset();
    }

    void Reset() {
        unfinished_ = ranks_;
        complete_ = false;
        finished_.assign(ranks_, 0);
        rank_finish_ns_.assign(ranks_, 0);
    }

    void MarkFinished(int rank) {
        if (rank < 0 || rank >= static_cast<int>(finished_.size())) {
            return;
        }
        if (finished_[rank] == 0) {
            finished_[rank] = 1;
            rank_finish_ns_[rank] = Simulator::Now().GetNanoSeconds();
            unfinished_--;
        }
        if (unfinished_ == 0) {
            std::cout << "All ASTRA ranks finished. Stopping FAP simulation.\n";
            complete_ = true;
            uint64_t finish_ns = Simulator::Now().GetNanoSeconds();
            uint64_t duration_ns =
                finish_ns >= start_ns_ ? finish_ns - start_ns_ : 0;
            if (summary_file_ != NULL) {
                fprintf(summary_file_, "%d,%lu,%lu,%lu,%.6f,%d\n",
                        iteration_, start_ns_, finish_ns, duration_ns,
                        duration_ns / 1000000.0, ranks_);
                fflush(summary_file_);
            }
            Simulator::Stop();
        }
    }

    bool IsComplete() const { return complete_; }

  private:
    int ranks_;
    int iteration_;
    uint64_t start_ns_;
    FILE* summary_file_;
    int unfinished_;
    bool complete_;
    std::vector<int> finished_;
    std::vector<uint64_t> rank_finish_ns_;
};

class AstraFapNetwork : public AstraSim::AstraNetworkAPI {
  public:
    AstraFapNetwork(int rank, CompletionTracker* tracker)
        : AstraNetworkAPI(rank), completion_tracker_(tracker) {}

    int sim_send(void* buffer,
                 uint64_t message_size,
                 int type,
                 int dst_id,
                 int tag,
                 AstraSim::sim_request* request,
                 void (*msg_handler)(void* fun_arg),
                 void* fun_arg) {
        (void)buffer;
        (void)type;
        (void)request;
        SendFlowFromAstra(rank, dst_id, message_size, msg_handler, fun_arg,
                          tag);
        return 0;
    }

    int sim_recv(void* buffer,
                 uint64_t message_size,
                 int type,
                 int src_id,
                 int tag,
                 AstraSim::sim_request* request,
                 void (*msg_handler)(void* fun_arg),
                 void* fun_arg) {
        (void)buffer;
        (void)type;
        (void)request;
        int dst_id = rank;
        MsgEvent recv_event(src_id, dst_id, message_size, fun_arg,
                            msg_handler);
        ChunkIdBaseKey base_key =
            MakeChunkIdBaseKey(tag, src_id, dst_id, message_size);
        int chunk_id = CreateChunkId(next_recv_chunk_id, base_key);
        ChunkEventKey key = MakeChunkEventKey(base_key, chunk_id);

        std::map<ChunkEventKey, uint64_t>::iterator standby =
            received_msg_standby_hash.find(key);
        TraceAstraChunkEvent(
            "ASTRA_FAP_POST_RECV", key,
            standby != received_msg_standby_hash.end() ? "standby_hit=1"
                                                       : "standby_hit=0");
        if (standby != received_msg_standby_hash.end()) {
            if (standby->second != message_size) {
                std::cerr << "ASTRA standby recv size mismatch: ";
                PrintChunkEventKey(std::cerr, key);
                std::cerr << " expected=" << message_size
                          << " actual=" << standby->second << "\n";
                std::exit(1);
            }
            received_msg_standby_hash.erase(standby);
            TraceAstraChunkEvent("ASTRA_FAP_RECV_MATCH_STANDBY", key);
            ScheduleMsgHandler(recv_event);
        } else {
            std::map<ChunkEventKey, MsgEvent>::iterator waiting =
                sim_recv_waiting_hash.find(key);
            if (waiting == sim_recv_waiting_hash.end()) {
                sim_recv_waiting_hash[key] = recv_event;
            } else {
                std::cerr << "Duplicate ASTRA recv chunk registration: ";
                PrintChunkEventKey(std::cerr, key);
                std::cerr << "\n";
                std::exit(1);
            }
        }
        return 0;
    }

    void sim_schedule(AstraSim::timespec_t delta,
                      void (*fun_ptr)(void* fun_arg),
                      void* fun_arg) {
        Simulator::Schedule(NanoSeconds(ToNs(delta)), fun_ptr, fun_arg);
    }

    AstraSim::timespec_t sim_get_time() {
        AstraSim::timespec_t t;
        t.time_res = AstraSim::NS;
        t.time_val = Simulator::Now().GetNanoSeconds();
        return t;
    }

    AstraSim::AstraNetworkAPI::BackendType get_backend_type() {
        return AstraSim::AstraNetworkAPI::BackendType::NS3;
    }

    void sim_notify_finished() {
        completion_tracker_->MarkFinished(rank);
    }

  private:
    CompletionTracker* completion_tracker_;
};

void ReadLogicalTopologyConfig(const std::string& path) {
    std::ifstream in(path.c_str());
    if (!in) {
        std::cerr << "Unable to open logical topology file: " << path << "\n";
        std::exit(1);
    }

    json j;
    in >> j;
    logical_dims.clear();
    num_npus = 1;
    if (j.contains("logical-dims")) {
        std::vector<std::string> dims = j["logical-dims"];
        for (std::vector<std::string>::const_iterator it = dims.begin();
             it != dims.end(); ++it) {
            int dim = std::atoi(it->c_str());
            logical_dims.push_back(dim);
            num_npus *= dim;
        }
    }
    if (logical_dims.empty()) {
        std::cerr << "logical-dims is empty in " << path << "\n";
        std::exit(1);
    }
    queues_per_dim.assign(logical_dims.size(), num_queues_per_dim);

    std::cout << "ASTRA logical topology ranks=" << num_npus << " dims=";
    for (std::vector<int>::const_iterator it = logical_dims.begin();
         it != logical_dims.end(); ++it) {
        std::cout << *it << " ";
    }
    std::cout << "\n";
}

void ResetAstraIterationState() {
    sim_send_waiting_hash.clear();
    sim_recv_waiting_hash.clear();
    received_msg_standby_hash.clear();
    sender_src_port_map.clear();
    next_send_chunk_id.clear();
    next_recv_chunk_id.clear();
    portNumder.clear();
    AstraSim::BaseStream::synchronizer.clear();
    AstraSim::BaseStream::ready_counter.clear();
    AstraSim::BaseStream::suspended_streams.clear();
}

void ParseArgs(int argc, char* argv[]) {
    CommandLine cmd;
    cmd.AddValue("workload-configuration", "ASTRA workload configuration.",
                 workload_configuration);
    cmd.AddValue("system-configuration", "ASTRA system configuration.",
                 system_configuration);
    cmd.AddValue("network-configuration", "FAP network configuration.",
                 network_configuration);
    cmd.AddValue("remote-memory-configuration",
                 "ASTRA remote memory configuration.", memory_configuration);
    cmd.AddValue("comm-group-configuration",
                 "ASTRA communicator group configuration.",
                 comm_group_configuration);
    cmd.AddValue("logical-topology-configuration",
                 "ASTRA logical topology configuration.",
                 logical_topology_configuration);
    cmd.AddValue("logging-configuration", "ASTRA logging configuration.",
                 logging_configuration);
    cmd.AddValue("iteration-summary-output",
                 "CSV file for per-iteration ASTRA completion time.",
                 iteration_summary_output_file);
    cmd.AddValue("num-queues-per-dim", "Queues per logical dimension.",
                 num_queues_per_dim);
    cmd.AddValue("comm-scale", "ASTRA communication scale.", comm_scale);
    cmd.AddValue("injection-scale", "ASTRA injection scale.",
                 injection_scale);
    cmd.AddValue("rendezvous-protocol", "Enable ASTRA rendezvous protocol.",
                 rendezvous_protocol);
    cmd.AddValue("workload-iterations",
                 "Run the same ASTRA workload this many consecutive times.",
                 workload_iterations);
    cmd.Parse(argc, argv);

    if (workload_configuration.empty() || system_configuration.empty() ||
        network_configuration.empty() || memory_configuration.empty() ||
        logical_topology_configuration.empty()) {
        std::cerr << "Missing required ASTRA-FAP configuration argument.\n";
        std::exit(1);
    }
    if (workload_iterations <= 0) {
        std::cerr << "workload-iterations must be positive.\n";
        std::exit(1);
    }
}

void SetupFapNetwork() {
    fap_external_flow_mode = true;
    fap_external_qp_complete_hook = &OnFapQpComplete;

    char prog[] = "astra_fap_fap_setup";
    std::vector<char> config(network_configuration.begin(),
                             network_configuration.end());
    config.push_back('\0');
    char* fap_argv[] = {prog, &config[0]};
    int rc = FapThirdMain(2, fap_argv);
    if (rc != 0) {
        std::cerr << "FAP network setup failed with code " << rc << "\n";
        std::exit(rc);
    }

    uint32_t host_count = 0;
    for (uint32_t i = 0; i < n.GetN(); i++) {
        if (n.Get(i)->GetNodeType() == 0) {
            host_count++;
        }
    }
    if (static_cast<uint32_t>(num_npus) > host_count) {
        std::cerr << "ASTRA ranks exceed FAP hosts: ranks=" << num_npus
                  << " hosts=" << host_count << "\n";
        std::exit(1);
    }
}

} // namespace

int main(int argc, char* argv[]) {
    std::cout << "ASTRA-sim + FAP ns-3\n";
    ParseArgs(argc, argv);
    AstraSim::LoggerFactory::init(logging_configuration);
    ReadLogicalTopologyConfig(logical_topology_configuration);
    SetupFapNetwork();

    Analytical::AnalyticalRemoteMemory* mem =
        new Analytical::AnalyticalRemoteMemory(memory_configuration);
    FILE* iteration_summary_file = NULL;
    if (!iteration_summary_output_file.empty()) {
        iteration_summary_file =
            fopen(iteration_summary_output_file.c_str(), "w");
        if (iteration_summary_file == NULL) {
            std::cerr << "Unable to open iteration summary file: "
                      << iteration_summary_output_file << "\n";
            FapFinalizeSimulation();
            std::_Exit(1);
        }
        fprintf(iteration_summary_file,
                "iteration,start_ns,finish_ns,duration_ns,duration_ms,ranks\n");
        fflush(iteration_summary_file);
    }

    for (int iter = 0; iter < workload_iterations; iter++) {
        uint64_t iteration_start_ns = Simulator::Now().GetNanoSeconds();
        std::cout << "Starting ASTRA workload iteration " << (iter + 1)
                  << "/" << workload_iterations << " at ns="
                  << iteration_start_ns << "\n";
        ResetAstraIterationState();
        CompletionTracker* completion_tracker =
            new CompletionTracker(num_npus, iter + 1, iteration_start_ns,
                                  iteration_summary_file);

        for (int rank = 0; rank < num_npus; rank++) {
            AstraFapNetwork* network =
                new AstraFapNetwork(rank, completion_tracker);
            AstraSim::Sys* system =
                new AstraSim::Sys(rank, workload_configuration,
                                  comm_group_configuration,
                                  system_configuration, mem, network,
                                  logical_dims, queues_per_dim,
                                  injection_scale, comm_scale,
                                  rendezvous_protocol);
            system->workload->fire();
        }

        Simulator::Stop(Seconds(simulator_stop_time));
        Simulator::Run();
        if (!completion_tracker->IsComplete()) {
            std::cerr << "ASTRA workload iteration " << (iter + 1)
                      << " did not finish before stop-time="
                      << simulator_stop_time << " seconds.\n";
            DumpAstraFapTimeoutState();
            DumpAstraWorkloadTimeoutState();
            if (iteration_summary_file != NULL) {
                fclose(iteration_summary_file);
                iteration_summary_file = NULL;
            }
            FapFinalizeSimulation();
            std::_Exit(2);
        }
    }

    if (iteration_summary_file != NULL) {
        fclose(iteration_summary_file);
        iteration_summary_file = NULL;
    }
    FapFinalizeSimulation();
    std::cout << "ASTRA-sim + FAP ns-3 done." << std::endl;
    std::_Exit(0);
}
