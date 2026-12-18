#ifndef RDMA_QUEUE_PAIR_H
#define RDMA_QUEUE_PAIR_H

#include <cstdint>
#include <cstring>
#include <ns3/custom-header.h>
#include <ns3/data-rate.h>
#include <ns3/event-id.h>
#include <ns3/int-header.h>
#include <ns3/ipv4-address.h>
#include <ns3/object.h>
#include <ns3/packet.h>
#include <map>
#include <array>
#include <memory>
#include <set>
#include <stdexcept>
#include <ns3/common.h>
#include <ns3/packet-bitmap.h>

// Modular component base classes (Ptr<T> requires full type for Unref)
#include <ns3/rdma-hw-cc-algorithm.h>
#include <ns3/rdma-hw-lb-algorithm.h>
#include <ns3/rdma-hw-reliability.h>

namespace ns3 {

enum FpccBwProbeEpisodeType {
    FPCC_BW_PROBE_NONE = 0,
    FPCC_BW_PROBE_SSPROBE = 1,
    FPCC_BW_PROBE_PRU = 2
};

    class FPCCRingQueue {
    public:
        FPCCRingQueue() 
            : m_head(0), m_tail(0), m_size(0), m_maxSize(0), m_data(nullptr) {}
        FPCCRingQueue(uint32_t maxSize) 
            : m_head(0), m_tail(0), m_size(0), m_maxSize(maxSize) {
            m_data = new uint64_t[m_maxSize];
            memset(m_data, 0, sizeof(uint64_t) * m_maxSize);
        }

        ~FPCCRingQueue() {
            delete[] m_data;
        }

        void SetMaxSize(uint32_t maxSize) {
            if (m_data) {
                delete[] m_data;
            }
            m_maxSize = maxSize;
            m_data = new uint64_t[m_maxSize];
            memset(m_data, 0, sizeof(uint64_t) * m_maxSize);
        }

        bool IsEmpty() const {
            return m_size == 0;
        }

        bool IsFull() const {
            return m_size == m_maxSize;
        }

        bool Enqueue(uint64_t value) {
            if (IsFull()) {
                return false;
            }
            m_data[m_tail] = value;
            m_tail = (m_tail + 1) % m_maxSize;
            ++m_size;
            return true;
        }

        uint32_t GetSize() const {
            return m_size;
        }

        uint64_t Dequeue() {
            if (IsEmpty()) {
                throw std::runtime_error("Dequeue: Queue is empty");
            }
            uint64_t value = m_data[m_head];
            m_head = (m_head + 1) % m_maxSize;
            --m_size;
            return value;
        }

        uint64_t Peek() const {
            if (IsEmpty()) {
                throw std::runtime_error("Peek: Queue is empty");
            }
            return m_data[m_head];
        }

        uint64_t CalculateTotal() const {
            uint64_t total = 0;
            for (uint32_t i = 0; i < m_size; ++i) {
                total += m_data[(m_head + i) % m_maxSize];
            }
            return total;
        }
        
        double CalculateAverage() const{
            if (m_size == 0) {
                return 0.0;
            }
            return static_cast<double>(CalculateTotal()) / m_size;
        }

        void AddNewNout(uint64_t value) {
            if (IsFull()) {
                Dequeue();
            }
            Enqueue(value);
        }

        void Clear() {
            m_head = 0;
            m_tail = 0;
            m_size = 0;
        }

    protected:
        uint64_t* m_data;
        uint32_t m_head;
        uint32_t m_tail;
        uint32_t m_size;
        uint32_t m_maxSize;
    };

    class SndNxtRingQueue : public FPCCRingQueue {
    public:
        SndNxtRingQueue() : FPCCRingQueue(2) {}
        SndNxtRingQueue(uint32_t maxSize) : FPCCRingQueue(maxSize) {}
        uint64_t GetSndNxt1RTTBeforeAndWriteNew(uint64_t snd_nxt) {
            uint64_t nxt = Dequeue();
            Enqueue(snd_nxt);
            return nxt;
        }
    };

struct RdmaQpMlxState {
    DataRate m_targetRate[16];
    double m_alpha[16];
    bool m_first_cnp[16];
    bool m_alpha_cnp_arrived[16];
    bool m_decrease_cnp_arrived[16];
    uint32_t m_rpTimeStage[16];
    EventId m_rpTimer[16];
    EventId m_eventUpdateAlpha[16];
    EventId m_eventDecreaseRate[16];
    bool m_first_ack;
    bool m_cnp_ue_arrived;
    uint32_t m_temp_recv_ack;
    uint32_t m_temp_recv_cnp;
    uint32_t m_total_recv_ack;
    EventId m_calculate_cnp_fraction;
};

struct RdmaQpHpState {
    uint32_t m_lastUpdateSeq[16];
    DataRate m_curRate[16];
    uint32_t m_incStage[16];
    double m_lastGap[16];
    IntHop hop[16][IntHeader::maxHop];
    uint32_t keep[16][IntHeader::maxHop];
    double u;
    struct {
        double u;
        DataRate Rc;
        uint32_t incStage;
    } hopState[IntHeader::maxHop];
};

struct RdmaQpTimelyState {
    uint32_t m_lastUpdateSeq;
    DataRate m_curRate;
    uint32_t m_incStage;
    uint64_t lastRtt;
    double rttDiff;
    uint64_t last_print_rtt_time;
};

struct RdmaQpDctcpState {
    uint32_t m_lastUpdateSeq;
    uint32_t m_caState;
    uint32_t m_highSeq;
    double m_alpha;
    uint32_t m_ecnCnt;
    uint32_t m_batchSizeOfAlpha;
};

struct RdmaQpHpccPintState {
    uint32_t m_lastUpdateSeq;
    DataRate m_curRate;
    uint32_t m_incStage;
};

struct RdmaQpPcnState {
    double m_weight;
};

struct RdmaQpMccState {
    bool m_sourcePaused;
    DataRate m_targetRate;
    DataRate m_prevRate;
    DataRate ACKrate;
    double m_cetime;
    EventId m_eventCalculateACK;
    EventId m_eventResumeSend;
    uint64_t rtt1;
    uint64_t rtt2;
    uint64_t m_rttonPause;
    uint64_t m_pausetime;
    uint64_t m_owd_min;
    Time m_PauseTo;
    Time m_stoptime;
    Time m_resumetime;
    uint32_t UEcon;
    uint32_t NOcon;
    uint64_t nxt_delta;
    uint64_t una_delta;
    uint64_t resume_nxt;
    uint64_t pause_nxt;
    uint32_t ack_seq_pre;
    uint32_t ack_seq;
};

struct RdmaQpFpccState {
    double m_eject_rate[16];
    double m_eject_rate_slow[16];
    double m_probe_eject_rate[16];
    bool m_probe_eject_rate_initialized[16];
    DataRate m_targetRate[16];
    double m_current_queue_offset[16];
    uint32_t m_inc_stage[16];
    double w_inc_rate[16];
    double m_unused_cwnd[16];
    FPCCRingQueue nout_rq[16];
    SndNxtRingQueue snd_nxt_rq[16];
    uint64_t m_total_sent[16];
    uint64_t m_total_acked[16];
    uint64_t m_total_acked_pre[16];
    uint64_t first_acked_ts[16];
    uint64_t last_acked_ts[16];
    bool first_ack_arrived[16];
    EventId m_eventCalculateFPCCTargetRate[16];
    bool m_path_probe_pending[16];
    double m_probe_delay_ewma[16];
    double m_probe_delay_trace[16];
    bool m_probe_delay_sampled[16];
    bool m_pru_probe_active[16];
    uint64_t m_pru_probe_start_ts[16];
    uint64_t m_pru_probe_send_end_ts[16];
    uint64_t m_pru_probe_end_ts[16];
    uint8_t m_bw_probe_episode_type[16];
    uint64_t N_out_now;
    double m_delta_rate;
    uint64_t num_sent_packet;
    double inject_rate_2_period_ago[2];
    uint64_t inflight_data_2_period_ago[3];
};

struct RdmaQpEarlyStopState {
    bool m_have_early_stop;
    EventId m_early_stop_event;
};

struct RdmaQpPoseidonState {
    uint32_t m_lastUpdateSeq;
    uint64_t m_lastUpdateTime;
    DataRate m_curRate;
    IntHop hop[IntHeader::maxHop];
    double signals[IntHeader::maxHop];
};

struct RdmaQpSwiftState {
    uint64_t m_lastDecreaseTime;
    uint32_t m_lastDecreaseSeq;
    uint64_t m_target_delay;
    double m_prev_cwnd;
    double m_cwnd;
    double m_scale_alpha;
    double m_scale_beta;
    double m_fs_range;
};

struct RdmaQpMprdmaState {
    uint32_t m_last_acked_pathid;
    uint32_t m_last_late_pathid;
    double m_cwnd;
    uint64_t m_snd_ooh;
    uint32_t m_late_ack_delta_pkts;
    bool m_has_ack_clock;
    bool m_last_ack_was_late;
    uint8_t m_bootstrap_path;
};

struct RdmaQpFalconState {
    double m_ncwnd = 0;
    double m_min_ncwnd = 0;
    uint64_t m_nic_last_decrease = 0;
    uint64_t m_nic_decreases = 0;
    uint64_t m_rx_peak_bytes = 0;
    double m_path_cwnd[16];
    double m_path_prev_cwnd[16];
    uint64_t m_target_delay[16];
    uint64_t m_lastDecreaseTime[16];
    uint32_t m_lastDecreaseSeq[16];
    double m_scale_alpha[16];
    double m_scale_beta[16];
    double m_fs_range[16];
};

struct RdmaQpFalconLbState {
    uint64_t m_repaths = 0;
    uint64_t m_total_delivered[16];
    uint64_t m_next_round_delivered[16];
    uint32_t m_round_delivered[16];
    uint32_t m_round_congested[16];
    uint8_t m_congested_rounds[16];
    uint32_t m_physical_path[16];
    std::map<uint32_t, uint8_t> m_logical_path;
    uint64_t m_last_repath_time[16];
    uint8_t m_repath_round_threshold;
};

struct RdmaQpRepsState {
    std::array<uint8_t, 8> cached_ev;
    std::array<bool, 8> has_cached_ev;
    std::array<bool, 8> is_valid;
    uint8_t head;
    uint8_t number_of_valid_evs;
    uint8_t number_of_cached_evs;
    uint32_t explore_counter;
    bool is_freezing_mode;
    uint64_t exit_freezing_mode;
    uint64_t freeze_timeout_ns;
};

struct RdmaQpDelaypsLbState {
    uint64_t m_last_sent_time[16];
    uint64_t m_last_packet_sent_time;
    uint8_t m_last_selected_path;
    double m_last_queueing_delay;
};

struct RdmaQpStrackState {
    double m_cwnd;
    double m_avg_delay;
    uint64_t m_base_rtt;
    uint64_t m_net_base_rtt;
    uint64_t m_last_decrease_ts;
    uint64_t m_last_selfai_ts;
    uint64_t m_rx_count_bytes;
    uint64_t m_rxcount_clear_ts;
    uint64_t m_achieved_bdp;
    bool m_bitmap[16];
    int16_t m_next_path_id;
    uint8_t m_rr;
};

struct RdmaQpNsccState {
    uint64_t m_inferred_losses = 0;
    double m_cwnd;
    double m_max_wnd;
    double m_avg_delay;
    double m_inc_bytes;
    uint64_t m_base_rtt;
    uint64_t m_target_qdelay;
    uint64_t m_qa_threshold;
    uint64_t m_achieved_bytes;
    uint64_t m_received_bytes;
    uint64_t m_fi_count;
    uint64_t m_bytes_to_ignore;
    uint64_t m_bytes_ignored;
    uint64_t m_last_adjust_time;
    uint64_t m_last_dec_time;
    uint64_t m_qa_endtime;
    bool m_trigger_qa;
    bool m_increase;
};

class RdmaQueuePair : public Object {
  public:
    Time startTime;
    Ipv4Address sip, dip;
    uint16_t sport, dport;
    uint64_t m_size;
    uint64_t m_job_allowed_bytes; // optional app/job gate; UINT64_MAX means no gate
    uint64_t snd_nxt, snd_una; // next seq to send, the highest unacked seq
    bool m_fpcc_app_limited;
    bool m_fpcc_app_ignore_old_acks;
    bool m_fpcc_app_wait_new_ack[16];
    uint64_t m_fpcc_app_psn_stop;
    uint64_t m_fpcc_app_pause_start_ns;
    // add by yiran
    uint64_t snd_nxt_pre, snd_una_pre;
    uint32_t ack_seq;
    uint16_t m_pg;
    uint16_t m_ipid;
    uint32_t m_win;      // bound of on-the-fly packets
    uint64_t m_baseRtt;  // base RTT of this qp
    DataRate m_max_rate; // max rate
    bool m_var_win;      // variable window size
    Time m_nextAvail;    //< Soonest time of next send
    uint32_t wp;         // current window of packets
    uint32_t lastPktSize;
    uint32_t m_tmp_txBytes; // used for throughput calculation
    Callback<void> m_notifyAppFinish;

    struct ACKAccount {
        uint16_t qIndex;
        uint8_t ecnbits;
        uint16_t cetmp;
        uint64_t total;
        uint32_t totaltmp;
        double last_time;    // for ACK receiving rate calculation
        double arrival_time; // for ACK receiving rate calculation
        Time first_time;
        Time last_ack_time;
        double last_resume;

        ACKAccount() { memset(this, 0, sizeof(ACKAccount)); }
    };
    ACKAccount m_ack_source;
    
    /**********************
     * PowerTCP and Delay-PowerTCP
     *********************/
     std::map<uint32_t,double> rates;
     double prevRtt;
     double prevCompletion;
     bool powerEnabled;

    /******************************
     * runtime states
     *****************************/
    DataRate m_rate; //< Current rate
    bool m_fixed_rate_enabled;
    std::unique_ptr<RdmaQpMlxState> m_mlx;
    std::unique_ptr<RdmaQpHpState> m_hp;
    std::unique_ptr<RdmaQpTimelyState> m_tmly;
    std::unique_ptr<RdmaQpDctcpState> m_dctcp;
    std::unique_ptr<RdmaQpHpccPintState> m_hpccPint;
    std::unique_ptr<RdmaQpPcnState> m_pcn;
    std::unique_ptr<RdmaQpMccState> m_mcc;
    std::unique_ptr<RdmaQpFpccState> m_fpcc;
    std::unique_ptr<RdmaQpEarlyStopState> m_early_stop;

    // Out-of-Order sender support
    PacketBitmap m_sndBitmap;
    std::set<uint64_t> m_ooo_sent_seq;
    uint32_t m_ooo_retx_mode;   // 0 = go-back-N, 1 = selective repeat
    uint32_t m_ooo_send_mode;   // 0 = snd_nxt, 1 = FPCC queue-delay based
    bool m_ooo_enabled;
    double m_ooo_dq_trace[16];       // latest sampled queueing delay per path, seconds
    double m_ooo_dq_min_trace[16];   // latest sampled min queueing delay, seconds
    double m_ooo_dq_ref[16];         // stable-delay reference for OOO trigger
    uint32_t m_ooo_dq_good_rtts[16]; // consecutive stable RTT samples above threshold
    bool m_ooo_dq_sampled[16];

    // FPCC startup bandwidth probe support. BW-probe packets are synthetic:
    // no real data/PSN, no receiver reorder-buffer entry, but their ACKs feed
    // FPCC's startup ACK-rate estimator.
    bool m_bw_probe_enabled;
    bool m_last_pkt_was_bw_probe;
    bool m_last_pkt_used_bw_probe_credit;
    uint64_t m_bw_probe_start_ts;
    uint64_t m_bw_probe_end_ts;
    uint64_t m_bw_probe_path_end_ts[16];
    uint32_t m_bw_probe_budget_pkts[16];
    uint32_t m_bw_probe_sent_pkts[16];
    uint32_t m_bw_probe_acked_pkts[16];
    uint32_t m_bw_probe_acked_pre_pkts[16];
    uint32_t m_bw_probe_data_credit_pkts[16];
    bool m_fpcc_rate_control_started[16];

    // Multipath support
    bool m_multipath_enabled;       // Enable multipath mode
    uint8_t m_num_paths;            // Number of active paths (max 16)
    uint32_t m_multipath_path_selection; // Cached per-QP load-balancer mode
    uint16_t m_ipid_per_path[16];   // Per-path sequence counter for ipid
    uint32_t m_win_per_path[16];    // Per-path congestion window in bytes
    uint8_t m_rr_counter;           // Round-robin path selection counter
    uint64_t m_path_tx_bytes[16];      // Per-physical-path transmitted bytes
    uint64_t m_path_tx_last_bytes[16]; // Last printed transmitted bytes
    uint64_t m_path_tx_last_print_time; // Last path-rate print timestamp (ns)

	uint64_t m_rtt; 
    uint32_t m_cc_mode;
    std::unique_ptr<RdmaQpPoseidonState> m_poseidon;
    std::unique_ptr<RdmaQpSwiftState> m_swift;
    std::unique_ptr<RdmaQpMprdmaState> m_mprdma;
    std::unique_ptr<RdmaQpFalconState> m_falcon;
    std::unique_ptr<RdmaQpFalconLbState> m_falcon_lb;
    std::unique_ptr<RdmaQpRepsState> m_reps;
    std::unique_ptr<RdmaQpDelaypsLbState> m_delayps_lb;
    std::unique_ptr<RdmaQpStrackState> m_strack;
    std::unique_ptr<RdmaQpNsccState> m_nscc;

    /**** Multipath-specific variables */
    uint8_t m_mp_window_mode;       // 0: per-path, 1: shared, 2: both

    Time m_nextAvailBySP;
    Time m_SPUntil;

    /***********
     * Modular Components (Phase 2)
     * These are created per-QP by RdmaHw factory methods.
     * Initially nullptr until concrete implementations are registered (Phase 3).
     **********/
    Ptr<RdmaCongestionControl> m_ccAlgorithm;
    // Only CC_MODE_EQDS uses these cumulative byte-credit counters.
    uint64_t m_eqdsCredit = 0, m_eqdsPull = 0, m_eqdsConsumed = 0;
    uint32_t m_eqdsMtu = 1000;
    bool HasEqdsCredit() const {
        if (m_cc_mode != CC_MODE_EQDS) return true;
        uint64_t remaining = m_size > snd_una ? m_size - snd_una : 0;
        return remaining > 0 && m_eqdsCredit >= std::min<uint64_t>(m_eqdsMtu, remaining);
    }
    Ptr<RdmaLoadBalancer> m_loadBalancer;
    Ptr<RdmaReliability> m_reliability;

    /***********
     * methods
     **********/
    static TypeId GetTypeId(void);
    RdmaQueuePair(uint16_t pg, Ipv4Address _sip, Ipv4Address _dip,
                  uint16_t _sport, uint16_t _dport);
    void SetSize(uint64_t size);
    void SetWin(uint32_t win);
    void SetBaseRtt(uint64_t baseRtt);
    void SetVarWin(bool v);
    void SetAppNotifyCallback(Callback<void> notifyAppFinish);

    RdmaQpMlxState& Mlx();
    RdmaQpHpState& Hp();
    RdmaQpTimelyState& Tmly();
    RdmaQpDctcpState& Dctcp();
    RdmaQpHpccPintState& HpccPint();
    RdmaQpPcnState& Pcn();
    RdmaQpMccState& Mcc();
    RdmaQpFpccState& Fpcc();
    RdmaQpEarlyStopState& EarlyStop();
    RdmaQpPoseidonState& Poseidon();
    RdmaQpSwiftState& Swift();
    RdmaQpMprdmaState& Mprdma();
    RdmaQpFalconState& Falcon();
    RdmaQpFalconLbState& FalconLb();
    RdmaQpRepsState& Reps();
    RdmaQpDelaypsLbState& DelaypsLb();
    RdmaQpStrackState& Strack();
    RdmaQpNsccState& Nscc();

    const RdmaQpMlxState& Mlx() const;
    const RdmaQpHpState& Hp() const;
    const RdmaQpTimelyState& Tmly() const;
    const RdmaQpDctcpState& Dctcp() const;
    const RdmaQpHpccPintState& HpccPint() const;
    const RdmaQpPcnState& Pcn() const;
    const RdmaQpMccState& Mcc() const;
    const RdmaQpFpccState& Fpcc() const;
    const RdmaQpEarlyStopState& EarlyStop() const;
    const RdmaQpPoseidonState& Poseidon() const;
    const RdmaQpSwiftState& Swift() const;
    const RdmaQpMprdmaState& Mprdma() const;
    const RdmaQpFalconState& Falcon() const;
    const RdmaQpFalconLbState& FalconLb() const;
    const RdmaQpRepsState& Reps() const;
    const RdmaQpDelaypsLbState& DelaypsLb() const;
    const RdmaQpStrackState& Strack() const;
    const RdmaQpNsccState& Nscc() const;

    bool HasFpcc() const;
    bool HasFalcon() const;
    bool HasFalconLb() const;
    bool HasNscc() const;
    bool HasReps() const;
    bool HasPendingRetransmission() const;

    uint64_t GetBytesLeft();
    uint64_t GetSendLimit() const;
    void SetJobAllowedBytes(uint64_t bytes);
    void AddJobAllowedBytes(uint64_t bytes);
    bool IsFpccAppLimitedByJobGate() const;
    void EnterFpccApplicationLimited();
    void ExitFpccApplicationLimited();
    bool ShouldIgnoreAckForFpcc(uint64_t seq, bool is_bw_probe,
                                uint8_t path_id) const;
    void AccountFpccDataAck(uint8_t path_id, bool ignored_for_cc);
    void AccountIgnoredFpccBwProbeAck(uint8_t path_id);
    void NoteFpccAckProgress();
    uint32_t GetHash(void);
    void Acknowledge(uint64_t ack);
    uint64_t GetOnTheFly();
    bool IsWinBound();
    uint64_t GetTotalInflight();
    uint64_t GetInflightOnPath(uint8_t path_id);
    uint64_t GetWin(); // window size calculated from m_rate
    bool UsesSharedWindow() const;
    bool UsesPerPathWindow() const;
    bool IsPathAvailable(uint8_t path_id);
    uint64_t GetPathWindow(uint8_t path_id) const;
    bool HasBwProbeToSend();
    bool HasBwProbeDataCredit() const;
    int GetBwProbeDataCreditPath() const;
    bool IsLastPacket(uint32_t pkt_size);
    bool IsFinished();
    uint64_t
    HpGetCurWin(); // window size calculated from hp.m_curRate, used by HPCC

    //fpcc
    void SetFPCCNoutRingSize(uint32_t size);
    // for test
    void SetEarlyStop(bool e);
    bool GetEarlyStop();
};

std::ostream& operator<<(std::ostream& os, const RdmaQueuePair& obj);

class RdmaRxQueuePair : public Object { // Rx side queue pair
  public:
    struct ECNAccount {
        uint16_t qIndex;
        uint8_t ecnbits;
        uint32_t qfb;
        uint32_t total;
        uint32_t totaltmp;
        double last_time;    // for PCN
        double arrival_time; // for PCN

        uint16_t ecn3;
        uint16_t ecn2;

        ECNAccount() { memset(this, 0, sizeof(ECNAccount)); }
    };
    ECNAccount m_ecn_source;
    uint32_t sip, dip;
    uint16_t sport, dport;
    uint16_t m_ipid;
    uint32_t ReceiverNextExpectedSeq;
    Time m_nackTimer;
    int32_t m_milestone_rx;
    uint32_t m_lastNACK;
    struct {
        bool waiting_first_pkt;
        uint32_t r_nout_temp;
        uint32_t r_pps_temp;
        // uint64_t r_last_acked_ts;
    } fpcc_receiver;

    EventId
        QcnTimerEvent; // if destroy this rxQp, remember to cancel this timer
    EventId m_eventSendPCN;
    EventId m_eventSendRfp;

    // Out-of-Order receiving support
    PacketBitmap m_rxBitmap;
    uint32_t m_ooo_recv_win;     // receive window in packets (0/1 = disabled)
    uint32_t m_lastReceivedSeq;  // PSN of last accepted packet (for per-packet ACK)
    uint64_t m_oooLastPrintTime; // last receiver-side OOO print timestamp (ns)
    uint32_t m_oooMaxDegree;     // max receiver-side OOO degree since last print
    uint32_t m_oooMaxBufferPkts; // max receiver-side buffered OOO packets since last print
    uint64_t m_oooDegreeSum;     // sum of receiver-side OOO degree samples since last print
    uint32_t m_oooDegreeSamples; // receiver-side OOO degree samples since last print
    bool m_ooo_enabled;

    static TypeId GetTypeId(void);
    RdmaRxQueuePair();
    uint32_t GetHash(void);
    bool flag;
};

class RdmaQueuePairGroup : public Object {
  public:
    std::vector<Ptr<RdmaQueuePair>> m_qps;
    // std::vector<Ptr<RdmaRxQueuePair> > m_rxQps;

    static TypeId GetTypeId(void);
    RdmaQueuePairGroup(void);
    uint32_t GetN(void);
    Ptr<RdmaQueuePair> Get(uint32_t idx);
    Ptr<RdmaQueuePair> operator[](uint32_t idx);
    void AddQp(Ptr<RdmaQueuePair> qp);
    // void AddRxQp(Ptr<RdmaRxQueuePair> rxQp);
    void Clear(void);
};

} // namespace ns3

#endif /* RDMA_QUEUE_PAIR_H */
