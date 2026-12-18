#include "rdma-queue-pair.h"
#include "ns3/ppp-header.h"
#include <ns3/hash.h>
#include <ns3/ipv4-header.h>
#include <ns3/seq-ts-header.h>
#include <ns3/simulator.h>
#include <ns3/udp-header.h>
#include <ns3/uinteger.h>
#include <algorithm>
#include <stdint.h>
#include <string>

namespace ns3 {

/**************************
 * RdmaQueuePair
 *************************/
TypeId RdmaQueuePair::GetTypeId(void) {
    static TypeId tid = TypeId("ns3::RdmaQueuePair").SetParent<Object>();
    return tid;
}

namespace {

template <typename T>
T& EnsureState(std::unique_ptr<T>& state) {
    if (!state) {
        state.reset(new T());
    }
    return *state;
}

template <typename T>
const T& RequireState(const std::unique_ptr<T>& state, const char* name) {
    if (!state) {
        throw std::runtime_error(std::string("RdmaQueuePair missing state: ") + name);
    }
    return *state;
}

} // namespace

RdmaQueuePair::RdmaQueuePair(uint16_t pg, Ipv4Address _sip, Ipv4Address _dip,
                             uint16_t _sport, uint16_t _dport) {
    startTime = Simulator::Now();
    sip = _sip;
    dip = _dip;
    sport = _sport;
    dport = _dport;
    m_size = 0;
    m_job_allowed_bytes = UINT64_MAX;
    snd_nxt = snd_una = 0;
    m_fpcc_app_limited = false;
    m_fpcc_app_ignore_old_acks = false;
    m_fpcc_app_psn_stop = 0;
    m_fpcc_app_pause_start_ns = 0;
    snd_nxt_pre = snd_una_pre = 0;
    ack_seq = 0;
    m_pg = pg;
    m_ipid = 0;
    m_win = 0;
    m_baseRtt = 0;
    m_max_rate = 0;
    m_var_win = false;
    m_rate = 0;
    m_fixed_rate_enabled = false;
    m_nextAvail = Time(0);
    m_nextAvailBySP = Time(0);
    m_SPUntil = Time(0);
    wp = 0;
    lastPktSize = 0;
    m_tmp_txBytes = 0;
    prevRtt = 0.0;
    prevCompletion = 0.0;
    powerEnabled = false;
    m_rtt = 0;
    m_cc_mode = 0;
    m_mp_window_mode = MP_WINDOW_MODE_PER_PATH;

    // OOO sender support
    m_ooo_retx_mode = 0;
    m_ooo_send_mode = 0;
    m_ooo_enabled = false;
    m_bw_probe_enabled = false;
    m_last_pkt_was_bw_probe = false;
    m_last_pkt_used_bw_probe_credit = false;
    m_bw_probe_start_ts = 0;
    m_bw_probe_end_ts = 0;
    m_multipath_enabled = false;
    m_num_paths = 1;
    m_multipath_path_selection = 0;
    m_rr_counter = 0;
    for (uint8_t i = 0; i < 16; i++) {
        m_ipid_per_path[i] = 0;
        m_win_per_path[i] = 0;
        m_ooo_dq_trace[i] = 0.0;
        m_ooo_dq_min_trace[i] = 0.0;
        m_ooo_dq_ref[i] = 0.0;
        m_ooo_dq_good_rtts[i] = 0;
        m_ooo_dq_sampled[i] = false;
        m_fpcc_app_wait_new_ack[i] = false;
        m_bw_probe_budget_pkts[i] = 0;
        m_bw_probe_sent_pkts[i] = 0;
        m_bw_probe_acked_pkts[i] = 0;
        m_bw_probe_acked_pre_pkts[i] = 0;
        m_bw_probe_path_end_ts[i] = 0;
        m_bw_probe_data_credit_pkts[i] = 0;
        m_fpcc_rate_control_started[i] = false;
        Fpcc().m_probe_eject_rate[i] = 0.0;
        Fpcc().m_probe_eject_rate_initialized[i] = false;
        Fpcc().m_pru_probe_active[i] = false;
        Fpcc().m_pru_probe_start_ts[i] = 0;
        Fpcc().m_pru_probe_send_end_ts[i] = 0;
        Fpcc().m_pru_probe_end_ts[i] = 0;
        Fpcc().m_bw_probe_episode_type[i] = FPCC_BW_PROBE_NONE;
        m_path_tx_bytes[i] = 0;
        m_path_tx_last_bytes[i] = 0;
    }
    m_path_tx_last_print_time = 0;
}

RdmaQpMlxState& RdmaQueuePair::Mlx() {
    if (!m_mlx) {
        m_mlx.reset(new RdmaQpMlxState());
        for (uint8_t i = 0; i < 16; i++) {
            m_mlx->m_alpha[i] = 1.0;
            m_mlx->m_first_cnp[i] = true;
        }
    }
    return *m_mlx;
}
RdmaQpHpState& RdmaQueuePair::Hp() {
    if (!m_hp) {
        m_hp.reset(new RdmaQpHpState());
        m_hp->u = 1.0;
        for (uint32_t i = 0; i < IntHeader::maxHop; i++) {
            m_hp->hopState[i].u = 1.0;
        }
    }
    return *m_hp;
}
RdmaQpTimelyState& RdmaQueuePair::Tmly() { return EnsureState(m_tmly); }
RdmaQpDctcpState& RdmaQueuePair::Dctcp() {
    if (!m_dctcp) {
        m_dctcp.reset(new RdmaQpDctcpState());
        m_dctcp->m_alpha = 1.0;
    }
    return *m_dctcp;
}
RdmaQpHpccPintState& RdmaQueuePair::HpccPint() { return EnsureState(m_hpccPint); }
RdmaQpPcnState& RdmaQueuePair::Pcn() {
    if (!m_pcn) {
        m_pcn.reset(new RdmaQpPcnState());
        m_pcn->m_weight = 1.0 / 128;
    }
    return *m_pcn;
}
RdmaQpMccState& RdmaQueuePair::Mcc() { return EnsureState(m_mcc); }
RdmaQpFpccState& RdmaQueuePair::Fpcc() { return EnsureState(m_fpcc); }
RdmaQpEarlyStopState& RdmaQueuePair::EarlyStop() { return EnsureState(m_early_stop); }
RdmaQpPoseidonState& RdmaQueuePair::Poseidon() { return EnsureState(m_poseidon); }
RdmaQpSwiftState& RdmaQueuePair::Swift() { return EnsureState(m_swift); }
RdmaQpMprdmaState& RdmaQueuePair::Mprdma() {
    if (!m_mprdma) {
        m_mprdma.reset(new RdmaQpMprdmaState());
        m_mprdma->m_cwnd = 1.0;
        m_mprdma->m_late_ack_delta_pkts = 4;
    }
    return *m_mprdma;
}
RdmaQpFalconState& RdmaQueuePair::Falcon() {
    if (!m_falcon) {
        m_falcon.reset(new RdmaQpFalconState());
        for (uint8_t i = 0; i < 16; i++) {
            m_falcon->m_path_cwnd[i] = 1000.0;
            m_falcon->m_path_prev_cwnd[i] = 1000.0;
        }
    }
    return *m_falcon;
}
RdmaQpFalconLbState& RdmaQueuePair::FalconLb() {
    if (!m_falcon_lb) {
        m_falcon_lb.reset(new RdmaQpFalconLbState());
        m_falcon_lb->m_repath_round_threshold = 3;
        for (uint8_t i = 0; i < 16; i++) {
            m_falcon_lb->m_physical_path[i] = i;
            m_falcon_lb->m_logical_path[i] = i;
        }
    }
    return *m_falcon_lb;
}
RdmaQpRepsState& RdmaQueuePair::Reps() { return EnsureState(m_reps); }
RdmaQpDelaypsLbState& RdmaQueuePair::DelaypsLb() { return EnsureState(m_delayps_lb); }
RdmaQpStrackState& RdmaQueuePair::Strack() {
    if (!m_strack) {
        m_strack.reset(new RdmaQpStrackState());
        m_strack->m_next_path_id = -1;
    }
    return *m_strack;
}
RdmaQpNsccState& RdmaQueuePair::Nscc() { return EnsureState(m_nscc); }

const RdmaQpMlxState& RdmaQueuePair::Mlx() const { return RequireState(m_mlx, "mlx"); }
const RdmaQpHpState& RdmaQueuePair::Hp() const { return RequireState(m_hp, "hp"); }
const RdmaQpTimelyState& RdmaQueuePair::Tmly() const { return RequireState(m_tmly, "tmly"); }
const RdmaQpDctcpState& RdmaQueuePair::Dctcp() const { return RequireState(m_dctcp, "dctcp"); }
const RdmaQpHpccPintState& RdmaQueuePair::HpccPint() const { return RequireState(m_hpccPint, "hpccPint"); }
const RdmaQpPcnState& RdmaQueuePair::Pcn() const { return RequireState(m_pcn, "pcn"); }
const RdmaQpMccState& RdmaQueuePair::Mcc() const { return RequireState(m_mcc, "mcc"); }
const RdmaQpFpccState& RdmaQueuePair::Fpcc() const { return RequireState(m_fpcc, "fpcc"); }
const RdmaQpEarlyStopState& RdmaQueuePair::EarlyStop() const { return RequireState(m_early_stop, "early_stop"); }
const RdmaQpPoseidonState& RdmaQueuePair::Poseidon() const { return RequireState(m_poseidon, "poseidon"); }
const RdmaQpSwiftState& RdmaQueuePair::Swift() const { return RequireState(m_swift, "swift"); }
const RdmaQpMprdmaState& RdmaQueuePair::Mprdma() const { return RequireState(m_mprdma, "mprdma"); }
const RdmaQpFalconState& RdmaQueuePair::Falcon() const { return RequireState(m_falcon, "falcon"); }
const RdmaQpFalconLbState& RdmaQueuePair::FalconLb() const { return RequireState(m_falcon_lb, "falcon_lb"); }
const RdmaQpRepsState& RdmaQueuePair::Reps() const { return RequireState(m_reps, "reps"); }
const RdmaQpDelaypsLbState& RdmaQueuePair::DelaypsLb() const { return RequireState(m_delayps_lb, "delayps_lb"); }
const RdmaQpStrackState& RdmaQueuePair::Strack() const { return RequireState(m_strack, "strack"); }
const RdmaQpNsccState& RdmaQueuePair::Nscc() const { return RequireState(m_nscc, "nscc"); }

bool RdmaQueuePair::HasFpcc() const { return static_cast<bool>(m_fpcc); }
bool RdmaQueuePair::HasFalcon() const { return static_cast<bool>(m_falcon); }
bool RdmaQueuePair::HasFalconLb() const { return static_cast<bool>(m_falcon_lb); }
bool RdmaQueuePair::HasNscc() const { return static_cast<bool>(m_nscc); }
bool RdmaQueuePair::HasReps() const { return static_cast<bool>(m_reps); }
bool RdmaQueuePair::HasPendingRetransmission() const {
    return m_reliability && m_reliability->HasPendingRetransmission();
}

void RdmaQueuePair::SetSize(uint64_t size) { m_size = size; }

void RdmaQueuePair::SetWin(uint32_t win) { m_win = win; }

void RdmaQueuePair::SetBaseRtt(uint64_t baseRtt) { m_baseRtt = baseRtt; }

void RdmaQueuePair::SetVarWin(bool v) { m_var_win = v; }

void RdmaQueuePair::SetAppNotifyCallback(Callback<void> notifyAppFinish) {
    m_notifyAppFinish = notifyAppFinish;
}

uint64_t RdmaQueuePair::GetBytesLeft() {
    uint64_t limit = GetSendLimit();
    return limit >= snd_nxt ? limit - snd_nxt : 0;
}

uint64_t RdmaQueuePair::GetSendLimit() const {
    return std::min(m_size, m_job_allowed_bytes);
}

void RdmaQueuePair::SetJobAllowedBytes(uint64_t bytes) {
    m_job_allowed_bytes = std::min(bytes, m_size);
}

void RdmaQueuePair::AddJobAllowedBytes(uint64_t bytes) {
    uint64_t old_limit = GetSendLimit();
    if (m_job_allowed_bytes == UINT64_MAX) {
        m_job_allowed_bytes = m_size;
        if (m_fpcc_app_limited && GetSendLimit() > old_limit) {
            ExitFpccApplicationLimited();
        }
        return;
    }
    if (bytes > m_size - m_job_allowed_bytes) {
        m_job_allowed_bytes = m_size;
    } else {
        m_job_allowed_bytes += bytes;
    }
    if (m_fpcc_app_limited && GetSendLimit() > old_limit) {
        ExitFpccApplicationLimited();
    }
}

bool RdmaQueuePair::IsFpccAppLimitedByJobGate() const {
    uint64_t send_limit = GetSendLimit();
    return HasFpcc() && m_job_allowed_bytes != UINT64_MAX &&
           send_limit < m_size && snd_nxt >= send_limit;
}

void RdmaQueuePair::EnterFpccApplicationLimited() {
    if (m_fpcc_app_limited || !IsFpccAppLimitedByJobGate()) {
        return;
    }
    m_fpcc_app_limited = true;
    m_fpcc_app_ignore_old_acks = true;
    m_fpcc_app_psn_stop = GetSendLimit();
    m_fpcc_app_pause_start_ns = Simulator::Now().GetTimeStep();
    for (uint8_t i = 0; i < m_num_paths && i < 16; i++) {
        Simulator::Cancel(Fpcc().m_eventCalculateFPCCTargetRate[i]);
        m_fpcc_app_wait_new_ack[i] = false;
        m_bw_probe_acked_pre_pkts[i] = m_bw_probe_acked_pkts[i];
    }
}

void RdmaQueuePair::ExitFpccApplicationLimited() {
    if (!m_fpcc_app_limited || !HasFpcc()) {
        return;
    }
    uint64_t now = Simulator::Now().GetTimeStep();
    uint64_t pause_ns = now > m_fpcc_app_pause_start_ns ?
        now - m_fpcc_app_pause_start_ns : 0;
    Time pause = NanoSeconds(pause_ns);
    auto shift_time = [&](Time& t) {
        if (pause_ns > 0 && t.GetTimeStep() > m_fpcc_app_pause_start_ns) {
            t += pause;
        }
    };
    auto shift_ts = [&](uint64_t& ts) {
        if (pause_ns > 0 && ts > m_fpcc_app_pause_start_ns) {
            ts += pause_ns;
        }
    };

    shift_time(m_nextAvail);
    shift_time(m_nextAvailBySP);
    shift_ts(m_bw_probe_start_ts);
    shift_ts(m_bw_probe_end_ts);

    m_fpcc_app_limited = false;
    for (uint8_t i = 0; i < m_num_paths && i < 16; i++) {
        Simulator::Cancel(Fpcc().m_eventCalculateFPCCTargetRate[i]);
        bool path_has_fpcc_history =
            Fpcc().first_ack_arrived[i] || m_fpcc_rate_control_started[i] ||
            Fpcc().m_total_sent[i] > 0 || Fpcc().m_total_acked[i] > 0;
        m_fpcc_app_wait_new_ack[i] = path_has_fpcc_history;
        Fpcc().m_total_acked_pre[i] = Fpcc().m_total_acked[i];
        m_bw_probe_acked_pre_pkts[i] = m_bw_probe_acked_pkts[i];
        if (path_has_fpcc_history) {
            Fpcc().snd_nxt_rq[i].Clear();
        }
        shift_ts(m_bw_probe_path_end_ts[i]);
        shift_ts(Fpcc().m_pru_probe_start_ts[i]);
        shift_ts(Fpcc().m_pru_probe_send_end_ts[i]);
        shift_ts(Fpcc().m_pru_probe_end_ts[i]);
    }
    NoteFpccAckProgress();
}

bool RdmaQueuePair::ShouldIgnoreAckForFpcc(uint64_t seq, bool is_bw_probe,
                                           uint8_t path_id) const {
    if (!HasFpcc()) {
        return false;
    }
    if (is_bw_probe) {
        if (m_fpcc_app_limited) {
            return true;
        }
        if (path_id < 16 && m_fpcc_app_wait_new_ack[path_id]) {
            return true;
        }
        return false;
    }
    if (m_fpcc_app_limited) {
        return true;
    }
    if (path_id < 16 && m_fpcc_app_wait_new_ack[path_id]) {
        return seq < m_fpcc_app_psn_stop;
    }
    if (m_fpcc_app_ignore_old_acks) {
        return seq < m_fpcc_app_psn_stop;
    }
    return false;
}

void RdmaQueuePair::AccountFpccDataAck(uint8_t path_id,
                                       bool ignored_for_cc) {
    if (!HasFpcc() || path_id >= 16) {
        return;
    }
    Fpcc().m_total_acked[path_id]++;
    if (ignored_for_cc &&
        Fpcc().m_total_acked_pre[path_id] < Fpcc().m_total_acked[path_id]) {
        Fpcc().m_total_acked_pre[path_id]++;
    }
}

void RdmaQueuePair::AccountIgnoredFpccBwProbeAck(uint8_t path_id) {
    if (!HasFpcc() || path_id >= 16) {
        return;
    }
    if (m_bw_probe_acked_pre_pkts[path_id] <
        m_bw_probe_acked_pkts[path_id]) {
        m_bw_probe_acked_pre_pkts[path_id]++;
    }
}

void RdmaQueuePair::NoteFpccAckProgress() {
    if (m_fpcc_app_ignore_old_acks && snd_una >= m_fpcc_app_psn_stop) {
        m_fpcc_app_ignore_old_acks = false;
    }
}

uint32_t RdmaQueuePair::GetHash(void) {
    union {
        struct {
            uint32_t sip, dip;
            uint16_t sport, dport;
        };
        char c[12];
    } buf;
    buf.sip = sip.Get();
    buf.dip = dip.Get();
    buf.sport = sport;
    buf.dport = dport;
    return Hash32(buf.c, 12);
}

void RdmaQueuePair::Acknowledge(uint64_t ack) {
    if (ack > snd_una) {
        snd_una = ack;
    }
}

uint64_t RdmaQueuePair::GetOnTheFly() {
    if (m_ooo_enabled) {
        uint32_t acked_ooo = m_sndBitmap.CountSetBitsInRange(snd_nxt);
        return snd_nxt - snd_una - (uint64_t)acked_ooo * 1000;
    }
    return snd_nxt - snd_una;
}

bool RdmaQueuePair::IsWinBound() {
    if (m_ooo_retx_mode == REL_ECMP_SR && m_reliability &&
        m_reliability->BlocksNewData()) return true;
    if (m_cc_mode == CC_MODE_MPRDMA && m_multipath_path_selection == LB_MODE_MPRDMA) {
        if (Mprdma().m_last_ack_was_late) {
            return true;
        }
        if (UsesSharedWindow()) {
            uint64_t shared_win = GetWin();
            return shared_win > 0 && GetTotalInflight() >= shared_win;
        }
    }

    if (UsesSharedWindow()) {
        uint64_t shared_win = GetWin();
        if (shared_win > 0 && GetTotalInflight() >= shared_win) {
            return true;
        }
    }

    if (!UsesPerPathWindow()) {
        return false;
    }

    for (uint8_t i = 0; i < m_num_paths; i++) {
        if (m_win_per_path[i] == 0 || GetInflightOnPath(i) < m_win_per_path[i]) {
            return false;
        }
    }
    return true;
}

bool RdmaQueuePair::UsesSharedWindow() const {
    return m_mp_window_mode == MP_WINDOW_MODE_SHARED ||
           m_mp_window_mode == MP_WINDOW_MODE_BOTH;
}

bool RdmaQueuePair::UsesPerPathWindow() const {
    return m_mp_window_mode == MP_WINDOW_MODE_PER_PATH ||
           m_mp_window_mode == MP_WINDOW_MODE_BOTH;
}

bool RdmaQueuePair::IsPathAvailable(uint8_t path_id) {
    if (path_id >= m_num_paths) {
        return false;
    }

    if (UsesSharedWindow()) {
        uint64_t shared_win = GetWin();
        if (shared_win > 0 && GetTotalInflight() >= shared_win) {
            return false;
        }
    }

    if (UsesPerPathWindow()) {
        uint64_t path_win = GetPathWindow(path_id);
        if (path_win > 0 && GetInflightOnPath(path_id) >= path_win) {
            return false;
        }
    }

    return true;
}

uint64_t RdmaQueuePair::GetPathWindow(uint8_t path_id) const {
    if (path_id >= m_num_paths) {
        return 0;
    }
    return m_win_per_path[path_id];
}

bool RdmaQueuePair::HasBwProbeToSend() {
    if (!m_bw_probe_enabled) {
        return false;
    }
    uint64_t now = Simulator::Now().GetTimeStep();
    for (uint8_t i = 0; i < m_num_paths && i < 16; i++) {
        uint64_t path_end = m_bw_probe_path_end_ts[i] > 0 ?
            m_bw_probe_path_end_ts[i] : m_bw_probe_end_ts;
        if (path_end > 0 && now > path_end) {
            continue;
        }
        uint8_t episode_type = Fpcc().m_bw_probe_episode_type[i];
        if ((episode_type == FPCC_BW_PROBE_SSPROBE ||
             episode_type == FPCC_BW_PROBE_PRU) &&
            m_bw_probe_sent_pkts[i] < m_bw_probe_budget_pkts[i]) {
            return true;
        }
    }
    return false;
}

bool RdmaQueuePair::HasBwProbeDataCredit() const {
    if (!m_bw_probe_enabled) {
        return false;
    }
    for (uint8_t i = 0; i < m_num_paths && i < 16; i++) {
        if (m_bw_probe_data_credit_pkts[i] > 0) {
            return true;
        }
    }
    return false;
}

int RdmaQueuePair::GetBwProbeDataCreditPath() const {
    if (!m_bw_probe_enabled) {
        return -1;
    }
    for (uint8_t k = 0; k < m_num_paths && k < 16; k++) {
        uint8_t path_id = (m_rr_counter + k) % m_num_paths;
        if (m_bw_probe_data_credit_pkts[path_id] > 0) {
            return path_id;
        }
    }
    return -1;
}

uint64_t RdmaQueuePair::GetTotalInflight() {
    if (m_ooo_enabled) {
        uint64_t inflight = 0;
        for (uint64_t seq : m_ooo_sent_seq) {
            if (!m_sndBitmap.GetBit(seq)) {
                inflight += 1000;
            }
        }
        return inflight;
    }

    uint64_t inflight = 0;
    for (uint64_t seq = snd_una; seq < snd_nxt; seq += 1000) {
        if (!m_sndBitmap.GetBit(seq)) {
            inflight += 1000;
        }
    }
    return inflight;
}

uint64_t RdmaQueuePair::GetInflightOnPath(uint8_t path_id) {
    if (m_ooo_enabled) {
        uint64_t inflight = 0;
        for (uint64_t seq : m_ooo_sent_seq) {
            if (m_sndBitmap.GetPathId(seq) == path_id && !m_sndBitmap.GetBit(seq)) {
                inflight += 1000;
            }
        }
        return inflight;
    }

    if (m_multipath_enabled || m_ooo_enabled || m_cc_mode == CC_MODE_MPRDMA) {
        uint64_t inflight = 0;
        for (uint64_t seq = snd_una; seq < snd_nxt; seq += 1000) {
            if (m_sndBitmap.GetPathId(seq) == path_id && !m_sndBitmap.GetBit(seq)) {
                inflight += 1000;
            }
        }
        return inflight;
    }

    if (HasFpcc()) {
        return (Fpcc().m_total_sent[path_id] - Fpcc().m_total_acked[path_id]) * 1000; // in bytes
    }
    return path_id == 0 ? GetOnTheFly() : 0;
}

uint64_t RdmaQueuePair::GetWin() {
    uint64_t w = 0;
    if (powerEnabled) {
        if (m_var_win) {
            w = m_rate.GetBitRate() * m_baseRtt * 1e-9 / 8.0;
            // if (w == 0)
            //     w = 1; // must > 0
        } else {
            w = m_win;
        }
    } else if (m_cc_mode == CC_MODE_POSEIDON) {
        if (m_win == 0)
		    return 0;
        if (m_var_win) {
            w = m_rtt * 1e-9;
        } else {
            w = m_win;
        }
    } else {
        if (m_win == 0)
            return 0;
        if (m_var_win) {
            w = m_win * m_rate.GetBitRate() / m_max_rate.GetBitRate();
            if (w == 0)
                w = 1; // must > 0
        } else {
            w = m_win;
        }
    }
    return w;
}

uint64_t RdmaQueuePair::HpGetCurWin() {
    if (m_win == 0)
        return 0;
    uint64_t w;
    if (m_var_win) {
        w = m_win * Hp().m_curRate[0].GetBitRate() / m_max_rate.GetBitRate();  // Use path 0 for legacy
        if (w == 0)
            w = 1; // must > 0
    } else {
        w = m_win;
    }
    return w;
}

void RdmaQueuePair::SetFPCCNoutRingSize(uint32_t size) {
    // Set size for all per-path ring queues
    for (uint8_t i = 0; i < 16; i++) {
        Fpcc().nout_rq[i].SetMaxSize(size);
    }
}

bool RdmaQueuePair::IsLastPacket(uint32_t pkt_size) {
    return snd_nxt + pkt_size >= m_size;
}

bool RdmaQueuePair::IsFinished() { 
    return (snd_una >= m_size) ||
           (m_early_stop && m_early_stop->m_have_early_stop && snd_una >= snd_nxt);
}

void RdmaQueuePair::SetEarlyStop(bool e) {
    if (!e && !m_early_stop) {
        return;
    }
    EarlyStop().m_have_early_stop = e;
}

bool RdmaQueuePair::GetEarlyStop() {
    return m_early_stop && m_early_stop->m_have_early_stop;
}

/*********************
 * RdmaRxQueuePair
 ********************/
TypeId RdmaRxQueuePair::GetTypeId(void) {
    static TypeId tid = TypeId("ns3::RdmaRxQueuePair").SetParent<Object>();
    return tid;
}

RdmaRxQueuePair::RdmaRxQueuePair() {
    sip = dip = sport = dport = 0;
    m_ipid = 0;
    ReceiverNextExpectedSeq = 0;
    m_nackTimer = Time(0);
    m_milestone_rx = 0;
    m_lastNACK = 0;
    fpcc_receiver.waiting_first_pkt = true;
    fpcc_receiver.r_nout_temp = 0;
    fpcc_receiver.r_pps_temp = 0;

    // OOO receiving support
    m_ooo_recv_win = 0;
    m_lastReceivedSeq = 0;
    m_oooLastPrintTime = 0;
    m_oooMaxDegree = 0;
    m_oooMaxBufferPkts = 0;
    m_oooDegreeSum = 0;
    m_oooDegreeSamples = 0;
    m_ooo_enabled = false;
}

uint32_t RdmaRxQueuePair::GetHash(void) {
    union {
        struct {
            uint32_t sip, dip;
            uint16_t sport, dport;
        };
        char c[12];
    } buf;
    buf.sip = sip;
    buf.dip = dip;
    buf.sport = sport;
    buf.dport = dport;
    return Hash32(buf.c, 12);
}

std::ostream& operator<<(std::ostream& os, const RdmaQueuePair& obj) {
    os << "QP (sip, sport, qpgroup, dip, dport): (" << obj.sip << ", " << obj.sport << ", " << obj.m_pg
       << ", " << obj.dip << ", " << obj.dport << ")";
    return os;
}

/*********************
 * RdmaQueuePairGroup
 ********************/
TypeId RdmaQueuePairGroup::GetTypeId(void) {
    static TypeId tid = TypeId("ns3::RdmaQueuePairGroup").SetParent<Object>();
    return tid;
}

RdmaQueuePairGroup::RdmaQueuePairGroup(void) {}

uint32_t RdmaQueuePairGroup::GetN(void) { return m_qps.size(); }

Ptr<RdmaQueuePair> RdmaQueuePairGroup::Get(uint32_t idx) { return m_qps[idx]; }

Ptr<RdmaQueuePair> RdmaQueuePairGroup::operator[](uint32_t idx) {
    return m_qps[idx];
}

void RdmaQueuePairGroup::AddQp(Ptr<RdmaQueuePair> qp) { m_qps.push_back(qp); }

#if 0
void RdmaQueuePairGroup::AddRxQp(Ptr<RdmaRxQueuePair> rxQp){
	m_rxQps.push_back(rxQp);
}
#endif

void RdmaQueuePairGroup::Clear(void) { m_qps.clear(); }

} // namespace ns3
