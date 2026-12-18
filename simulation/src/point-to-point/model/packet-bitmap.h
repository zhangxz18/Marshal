#ifndef PACKET_BITMAP_H
#define PACKET_BITMAP_H

#include <cstdint>
#include <cstring>
#include <vector>
#include <map>

namespace ns3 {

/**
 * Sliding-window bitmap for tracking packet reception/acknowledgment.
 * Each bit represents one fixed-size packet (default 1000 bytes).
 * Internally stored as a vector of uint64_t words.
 * Also tracks path ID for multipath support.
 */
class PacketBitmap {
  public:
    PacketBitmap() : m_base(0), m_pktSize(1000), m_maxPackets(0) {}

    /**
     * Initialize the bitmap.
     * @param baseSeq  starting byte offset (bit 0 corresponds to this seq)
     * @param maxPackets  maximum number of packets the bitmap can track (window size)
     * @param pktSize  fixed packet size in bytes (default 1000)
     */
    void Init(uint64_t baseSeq, uint32_t maxPackets, uint32_t pktSize = 1000) {
        m_base = baseSeq;
        m_pktSize = pktSize;
        m_maxPackets = maxPackets;
        // Allocate enough words; start small, grow on demand
        uint32_t initWords = (maxPackets + 63) / 64;
        if (initWords > 64) initWords = 64; // cap initial alloc at 64 words (4096 pkts)
        m_bits.assign(initWords, 0);
    }

    /**
     * Mark a packet as received/ACKed.
     * @param seq  byte offset of the packet
     * @return true if successfully set (within window), false if out of range
     */
    bool SetBit(uint64_t seq) {
        if (seq < m_base) return false;
        uint32_t pktIdx = (uint32_t)((seq - m_base) / m_pktSize);
        if (m_maxPackets > 0 && pktIdx >= m_maxPackets) return false;
        EnsureCapacity(pktIdx);
        uint32_t wordIdx = pktIdx / 64;
        uint32_t bitIdx = pktIdx % 64;
        m_bits[wordIdx] |= (1ULL << bitIdx);
        return true;
    }

    /**
     * Check if a packet is marked.
     * @param seq  byte offset of the packet
     * @return true if marked, also true if seq < base (already consumed)
     */
    bool GetBit(uint64_t seq) const {
        if (seq < m_base) return true; // already advanced past
        uint32_t pktIdx = (uint32_t)((seq - m_base) / m_pktSize);
        uint32_t wordIdx = pktIdx / 64;
        if (wordIdx >= m_bits.size()) return false;
        uint32_t bitIdx = pktIdx % 64;
        return (m_bits[wordIdx] & (1ULL << bitIdx)) != 0;
    }

    /**
     * Advance the base past consecutive set bits from bit 0.
     * Shifts out consumed bits and returns the new base.
     */
    uint64_t AdvanceBase() {
        if (m_bits.empty()) return m_base;

        uint32_t totalAdvanced = 0;

        // Count full words of all-ones
        uint32_t fullWords = 0;
        while (fullWords < m_bits.size() && m_bits[fullWords] == ~0ULL) {
            fullWords++;
        }
        totalAdvanced = fullWords * 64;

        // Count remaining consecutive bits in the next word
        uint32_t remainBits = 0;
        if (fullWords < m_bits.size()) {
            uint64_t w = m_bits[fullWords];
            if (w != 0) {
                // Count trailing ones = count trailing zeros of ~w
                uint64_t inv = ~w;
                if (inv != 0) {
                    remainBits = __builtin_ctzll(inv);
                }
                // if inv == 0, all bits set (shouldn't happen since we checked fullWords)
            }
        }
        totalAdvanced += remainBits;

        if (totalAdvanced == 0) return m_base;

        // Shift the bitmap
        ShiftBy(totalAdvanced);
        m_base += (uint64_t)totalAdvanced * m_pktSize;

        // Clean up consumed path mappings and shift remaining ones
        std::map<uint32_t, uint8_t> newPathMap;
        for (auto& kv : m_pathMap) {
            if (kv.first >= totalAdvanced) {
                newPathMap[kv.first - totalAdvanced] = kv.second;
            }
        }
        m_pathMap = std::move(newPathMap);

        return m_base;
    }

    /**
     * Count set bits from m_base up to (but not including) seq.
     */
    uint32_t CountSetBitsInRange(uint64_t toSeq) const {
        if (toSeq <= m_base) return 0;
        uint32_t maxPktIdx = (uint32_t)((toSeq - m_base) / m_pktSize);
        uint32_t count = 0;
        uint32_t fullWords = maxPktIdx / 64;
        uint32_t remainBits = maxPktIdx % 64;
        for (uint32_t i = 0; i < fullWords && i < m_bits.size(); i++) {
            count += __builtin_popcountll(m_bits[i]);
        }
        if (remainBits > 0 && fullWords < m_bits.size()) {
            uint64_t mask = (1ULL << remainBits) - 1;
            count += __builtin_popcountll(m_bits[fullWords] & mask);
        }
        return count;
    }

    uint32_t CountSetBits() const {
        uint32_t count = 0;
        for (uint64_t word : m_bits) {
            count += __builtin_popcountll(word);
        }
        return count;
    }

    uint64_t GetBase() const { return m_base; }

    /**
     * Get the packet index of the highest set bit relative to m_base.
     * Returns 0 if no bits are set.
     */
    uint32_t GetHighestSetBitIndex() const {
        for (int i = (int)m_bits.size() - 1; i >= 0; i--) {
            if (m_bits[i] != 0) {
                return i * 64 + (63 - __builtin_clzll(m_bits[i]));
            }
        }
        return 0;
    }

    /**
     * Reset the bitmap to a new base, clearing all bits.
     */
    void Reset(uint64_t newBase) {
        m_base = newBase;
        for (auto& w : m_bits) w = 0;
        m_pathMap.clear();
    }

    /**
     * Store path ID for a packet sequence (multipath support).
     * @param seq  byte offset of the packet
     * @param path_id  path identifier (0-15)
     */
    void SetPathId(uint64_t seq, uint8_t path_id) {
        if (seq < m_base) return;
        uint32_t pktIdx = (uint32_t)((seq - m_base) / m_pktSize);
        m_pathMap[pktIdx] = path_id;
    }

    /**
     * Retrieve path ID for a packet sequence.
     * @param seq  byte offset of the packet
     * @return path_id (0 if not found or seq < base)
     */
    uint8_t GetPathId(uint64_t seq) const {
        if (seq < m_base) return 0;
        uint32_t pktIdx = (uint32_t)((seq - m_base) / m_pktSize);
        auto it = m_pathMap.find(pktIdx);
        return (it != m_pathMap.end()) ? it->second : 0;
    }

  private:
    uint64_t m_base;
    uint32_t m_pktSize;
    uint32_t m_maxPackets;
    std::vector<uint64_t> m_bits;
    std::map<uint32_t, uint8_t> m_pathMap;  // packet index -> path_id mapping

    void EnsureCapacity(uint32_t pktIdx) {
        uint32_t wordIdx = pktIdx / 64;
        if (wordIdx >= m_bits.size()) {
            // Grow to accommodate, but respect maxPackets
            uint32_t newSize = wordIdx + 1;
            uint32_t maxWords = (m_maxPackets + 63) / 64;
            if (newSize > maxWords) newSize = maxWords;
            m_bits.resize(newSize, 0);
        }
    }

    /**
     * Shift the bitmap left by numBits bits.
     */
    void ShiftBy(uint32_t numBits) {
        if (numBits == 0) return;
        uint32_t wordShift = numBits / 64;
        uint32_t bitShift = numBits % 64;
        uint32_t n = m_bits.size();

        if (wordShift >= n) {
            // Shift out everything
            for (auto& w : m_bits) w = 0;
            return;
        }

        if (bitShift == 0) {
            // Pure word shift
            for (uint32_t i = 0; i + wordShift < n; i++) {
                m_bits[i] = m_bits[i + wordShift];
            }
        } else {
            for (uint32_t i = 0; i + wordShift < n; i++) {
                m_bits[i] = m_bits[i + wordShift] >> bitShift;
                if (i + wordShift + 1 < n) {
                    m_bits[i] |= m_bits[i + wordShift + 1] << (64 - bitShift);
                }
            }
        }
        // Zero out the tail
        for (uint32_t i = (n > wordShift) ? (n - wordShift) : 0; i < n; i++) {
            m_bits[i] = 0;
        }
    }
};

} // namespace ns3

#endif /* PACKET_BITMAP_H */
