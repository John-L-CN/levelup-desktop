#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace levelup::audio {

/// RTP Opus 包的抖动缓冲（纯逻辑，主机端可单测）。
///
/// 职责：按 16 位 RTP 序号重排 / 去重 / 丢迟到包、缺包超时后判定丢失（交由
/// Opus PLC 补帧），以及积压超过高水位时回落到低水位以保证端到端延迟。
///
/// 序号按首次收到的包展开成 32 位（`m_nextSeq + (int16_t)(seq - nextSeq)`），
/// 因此 65536 回绕不影响排序。内部使用 32 槽固定槽位池实现零堆分配。
class JitterBuffer {
  public:
    static constexpr size_t kPoolCapacity = 32;
    static constexpr size_t kMaxSlotBytes = 1500;

    enum class Take {
        None,    ///< 暂时没有可播的帧（等包 / 等乱序追平）
        Packet,  ///< payload 已填充，可直接解码
        Conceal, ///< 该序号判定丢失，应输出一帧 PLC
    };

    JitterBuffer() = default;

    void reset() {
        for (size_t i = 0; i < m_count; ++i) {
            m_pool[m_order[i]].used = false;
        }
        m_count = 0;
        m_seqInit = false;
        m_nextSeq = 0;
        m_dropped = 0;
        m_concealed = 0;
        m_trimmed = 0;
    }

    /// 收到一个包。返回 false 表示被判为迟到/重复而丢弃。
    bool push(uint16_t seq, const uint8_t* data, size_t len, int64_t arrivalMs) {
        if (!m_seqInit) {
            m_seqInit = true;
            m_nextSeq = seq;
        }

        const int16_t delta =
            static_cast<int16_t>(static_cast<uint16_t>(seq - static_cast<uint16_t>(m_nextSeq)));
        if (delta < -16) {
            // 已经播过的迟到包，丢掉（不打断连续播放）
            m_dropped++;
            return false;
        }
        const uint32_t extSeq = m_nextSeq + static_cast<uint32_t>(static_cast<int32_t>(delta));

        for (size_t i = 0; i < m_count; ++i) {
            if (m_pool[m_order[i]].extSeq == extSeq) {
                m_dropped++; // 重复包
                return false;
            }
        }

        // 若池已满，先腾出最旧一帧
        if (m_count >= kPoolCapacity) {
            const uint32_t dropped = m_pool[m_order[0]].extSeq;
            popFrontLocked();
            m_nextSeq = dropped + 1;
            m_trimmed++;
        }

        const uint8_t slotIdx = allocSlotLocked();
        Slot& slot = m_pool[slotIdx];
        slot.used = true;
        slot.extSeq = extSeq;
        slot.arrivalMs = arrivalMs;
        const size_t copyLen = (data && len > 0) ? std::min(len, kMaxSlotBytes) : 0;
        if (copyLen > 0) {
            std::memcpy(slot.data.data(), data, copyLen);
        }
        slot.len = static_cast<uint16_t>(copyLen);

        size_t pos = 0;
        while (pos < m_count && static_cast<int32_t>(m_pool[m_order[pos]].extSeq - extSeq) < 0) {
            ++pos;
        }
        for (size_t i = m_count; i > pos; --i) {
            m_order[i] = m_order[i - 1];
        }
        m_order[pos] = slotIdx;
        m_count++;

        const size_t effHardCap = std::min(m_hardCap, kPoolCapacity);
        while (m_count > effHardCap) {
            // 丢掉最旧的一帧，并把下一个期望序号推进到它之后
            const uint32_t dropped = m_pool[m_order[0]].extSeq;
            popFrontLocked();
            m_nextSeq = dropped + 1;
            m_trimmed++;
        }
        if (m_count > m_highWater) {
            while (m_count > m_lowWater) {
                const uint32_t dropped = m_pool[m_order[0]].extSeq;
                popFrontLocked();
                m_nextSeq = dropped + 1;
                m_trimmed++;
            }
        }
        return true;
    }

    /// 取下一帧。
    Take take(int64_t nowMs, std::vector<uint8_t>& payloadOut) {
        payloadOut.clear();
        if (!m_seqInit || m_count == 0) {
            return Take::None;
        }

        // 丢掉过期/重复序号
        while (m_count > 0 && static_cast<int32_t>(m_pool[m_order[0]].extSeq - m_nextSeq) < 0) {
            popFrontLocked();
            m_dropped++;
        }
        if (m_count == 0) {
            return Take::None;
        }

        const Slot& front = m_pool[m_order[0]];
        const int32_t lead = static_cast<int32_t>(front.extSeq - m_nextSeq);
        if (lead == 0) {
            if (front.len > 0) {
                payloadOut.assign(front.data.data(), front.data.data() + front.len);
            }
            popFrontLocked();
            m_nextSeq++;
            return Take::Packet;
        }

        if (lead > m_maxGap) {
            // 缺口太大（对端重启 / 长抖动）：直接对齐，不合成几百毫秒假音
            m_nextSeq = front.extSeq;
            return Take::None;
        }
        if ((nowMs - front.arrivalMs) >= m_gapWaitMs) {
            m_nextSeq++;
            m_concealed++;
            return Take::Conceal;
        }
        return Take::None;
    }

    /// 查询距离下一次可执行 take()（消费/对齐/触发 PLC）还需等待多少毫秒。
    /// 返回 -1 表示队空（仅需等待新包到达）；返回 0 表示立即可执行。
    int64_t nextActionDelayMs(int64_t nowMs) const {
        if (!m_seqInit || m_count == 0) {
            return -1;
        }
        size_t idx = 0;
        while (idx < m_count &&
               static_cast<int32_t>(m_pool[m_order[idx]].extSeq - m_nextSeq) < 0) {
            ++idx;
        }
        if (idx >= m_count) {
            return -1;
        }
        const Slot& entry = m_pool[m_order[idx]];
        const int32_t lead = static_cast<int32_t>(entry.extSeq - m_nextSeq);
        if (lead <= 0 || lead > m_maxGap) {
            return 0;
        }
        const int64_t rem = m_gapWaitMs - (nowMs - entry.arrivalMs);
        return rem <= 0 ? 0 : rem;
    }

    size_t size() const { return m_count; }
    bool initialized() const { return m_seqInit; }
    uint32_t nextSeq() const { return m_nextSeq; }
    uint64_t dropped() const { return m_dropped; }
    uint64_t concealed() const { return m_concealed; }
    uint64_t trimmed() const { return m_trimmed; }

    void setGapWaitMs(int64_t ms) { m_gapWaitMs = ms; }
    void setWatermarks(size_t high, size_t low) {
        m_highWater = high;
        m_lowWater = low;
    }
    void setHardCap(size_t cap) { m_hardCap = cap; }
    void setMaxGapPackets(int32_t n) { m_maxGap = n; }

  private:
    struct Slot {
        std::array<uint8_t, kMaxSlotBytes> data{};
        uint16_t len = 0;
        uint32_t extSeq = 0;
        int64_t arrivalMs = 0;
        bool used = false;
    };

    uint8_t allocSlotLocked() {
        for (size_t i = 0; i < kPoolCapacity; ++i) {
            if (!m_pool[i].used) {
                return static_cast<uint8_t>(i);
            }
        }
        return 0;
    }

    void popFrontLocked() {
        if (m_count == 0) {
            return;
        }
        m_pool[m_order[0]].used = false;
        for (size_t i = 1; i < m_count; ++i) {
            m_order[i - 1] = m_order[i];
        }
        m_count--;
    }

    std::array<Slot, kPoolCapacity> m_pool{};
    std::array<uint8_t, kPoolCapacity> m_order{};
    size_t m_count = 0;
    bool m_seqInit = false;
    uint32_t m_nextSeq = 0;

    int64_t m_gapWaitMs = 18;
    size_t m_highWater = 14;
    size_t m_lowWater = 8;
    size_t m_hardCap = 24;
    int32_t m_maxGap = 8;

    uint64_t m_dropped = 0;
    uint64_t m_concealed = 0;
    uint64_t m_trimmed = 0;
};

} // namespace levelup::audio
