#pragma once

#include "Singleton.hpp"
#include "av_pacing.hpp"
#include <chrono>
#include <functional>
#ifndef LEVELUP_ENABLE_WEBRTC
#include "Settings.hpp"
#endif
#include <mutex>
#include <queue>

extern "C" {
#include <libavcodec/avcodec.h>
}

class AVFrameQueue {
public:
    explicit AVFrameQueue();
    ~AVFrameQueue();

    bool push(AVFrame* item);
    bool pushTransferred(AVFrame* item);
    AVFrame* pop(bool* consumed = nullptr);
    AVFrame* acquireWriteFrame();
    void recycleWriteFrame(AVFrame*& frame);
    void configure(size_t queueLimit, int streamFps, bool transferOwnershipEnabled, size_t capacityLimit = 0);
    void setLowLatencyMode(bool enabled);
    [[nodiscard]] const char* pacingModeName() const;
    static size_t capacityFor(size_t configuredQueueSize);

    [[nodiscard]] size_t size() const;
    [[nodiscard]] size_t targetDepth() const;
    [[nodiscard]] size_t capacity() const;
    [[nodiscard]] uint32_t getRenderQueueWaitUs() const;
    [[nodiscard]] bool isLowLatencyMode() const;
    [[nodiscard]] size_t getFakeFrameUsage() const;
    [[nodiscard]] size_t getFramesDropStat() const;
    [[nodiscard]] size_t getEmptyQueueStat() const;
    [[nodiscard]] size_t getRebufferHoldStat() const;
    [[nodiscard]] size_t getOverflowDropStat() const;
    [[nodiscard]] size_t getPacingSkipStat() const;
    [[nodiscard]] size_t getScheduledHoldStat() const;
    [[nodiscard]] size_t getMaxPushBurstStat() const;
    [[nodiscard]] size_t getLocalClockPacedFrameStat() const;
    [[nodiscard]] size_t getPlayoutResyncStat() const;
    [[nodiscard]] double getEstimatedSourceFps() const;

    void cleanup();

private:
    friend class AVFrameHolder;
    AVFrame* acquireFrameLocked();
    bool pushTransferredLocked(AVFrame* item);
    void recordArrivalLocked(std::chrono::steady_clock::time_point now);
    void resetArrivalRateEstimatorLocked();
    void trimToPlayoutWindowLocked();
    size_t llKeepFramesLocked() const;
    size_t limit = 0;
    std::queue<AVFrame*> queue;
    std::queue<std::chrono::steady_clock::time_point> enqueueTimes;
    std::queue<AVFrame*> freeQueue;
    AVFrame* bufferFrame = nullptr;
    bool transferOwnership = false;
    bool lowLatencyLatestWins = false;
    levelup::av::LlMode llPacingMode = levelup::av::LlMode::Legacy;
    size_t targetBufferedFrames = 0;
    size_t consecutiveBacklogPops = 0;
    levelup::av::LlReservePolicy reservePolicy;
    levelup::av::EagerDropPolicy eagerPolicy;
    uint64_t renderQueueWaitEmaUs = 0;
    int streamFps = 0;
    std::chrono::nanoseconds adaptiveFrameInterval{0};
    std::chrono::steady_clock::time_point lastDraw{};
    std::chrono::nanoseconds averageDrawInterval{0};
    std::chrono::steady_clock::time_point arrivalWindowStart{};
    std::chrono::steady_clock::time_point lastArrival{};
    size_t arrivalWindowFrames = 0;
    size_t arrivalRateSamples = 0;
    double estimatedSourceFps = 0.0;
    double frameCredit = 0.0;
    bool drawClockStarted = false;
    bool arrivalClockStarted = false;
    bool startupBuffering = true;
    bool playoutResyncNeeded = true;
    mutable std::mutex m_mutex;
    size_t fakeFrameUsedStat = 0;
    size_t framesDroppedStat = 0;
    size_t emptyQueueStat = 0;
    size_t rebufferHoldStat = 0;
    size_t overflowDropStat = 0;
    size_t pacingSkipStat = 0;
    size_t scheduledHoldStat = 0;
    size_t pushesSincePop = 0;
    size_t maxPushBurstStat = 0;
    size_t localClockPacedFrameStat = 0;
    size_t playoutResyncStat = 0;
};

class AVFrameHolder : public Singleton<AVFrameHolder> {
  public:
    void push(AVFrame* frame) {
        m_frame_queue.push(frame);
    }

    void pushTransferred(AVFrame* frame) {
        m_frame_queue.pushTransferred(frame);
    }

    void get(const std::function<void(AVFrame*)>& fn, bool* consumed = nullptr) {
        auto frame = m_frame_queue.pop(consumed);

        if (frame) {
            fn(frame);
        }
    }

    AVFrame* acquireWriteFrame() {
        return m_frame_queue.acquireWriteFrame();
    }

    void recycleWriteFrame(AVFrame*& frame) {
        m_frame_queue.recycleWriteFrame(frame);
    }

#ifdef LEVELUP_ENABLE_WEBRTC
    void prepare(int streamFps,
                 bool transferOwnership = false,
                 size_t capacityLimit = 0,
                 bool lowLatencyLatestWins = false,
                 size_t queueSize = 1)
    {
        m_frame_queue.configure(queueSize, streamFps, transferOwnership, capacityLimit);
        m_frame_queue.setLowLatencyMode(lowLatencyLatestWins);
    }
#else
    void prepare(int streamFps, bool transferOwnership = false, size_t capacityLimit = 0, bool lowLatencyLatestWins = false, size_t queueSize = 0)
    {
        m_frame_queue.configure(queueSize > 0 ? queueSize : Settings::instance().frames_queue_size(), streamFps, transferOwnership, capacityLimit);
        m_frame_queue.setLowLatencyMode(lowLatencyLatestWins);
    }
#endif

    void setLowLatencyMode(bool enabled) {
        m_frame_queue.setLowLatencyMode(enabled);
    }

    void cleanup() {
        m_frame_queue.cleanup();
    }

    [[nodiscard]] uint32_t getRenderQueueWaitUs() const { return m_frame_queue.getRenderQueueWaitUs(); }
    [[nodiscard]] bool isLowLatencyMode() const { return m_frame_queue.isLowLatencyMode(); }
    [[nodiscard]] const char* pacingModeName() const { return m_frame_queue.pacingModeName(); }

    [[nodiscard]] size_t getFakeFrameStat() const { return m_frame_queue.getFakeFrameUsage(); }
    [[nodiscard]] size_t getFrameDropStat() const { return m_frame_queue.getFramesDropStat(); }
    [[nodiscard]] size_t getFrameQueueSize() const { return m_frame_queue.size(); }
    [[nodiscard]] size_t getFrameQueueTargetDepth() const { return m_frame_queue.targetDepth(); }
    [[nodiscard]] size_t getFrameQueueCapacity() const { return m_frame_queue.capacity(); }
    [[nodiscard]] size_t getFrameQueueEmptyStat() const { return m_frame_queue.getEmptyQueueStat(); }
    [[nodiscard]] size_t getFrameQueueRebufferHoldStat() const { return m_frame_queue.getRebufferHoldStat(); }
    [[nodiscard]] size_t getFrameQueueOverflowDropStat() const { return m_frame_queue.getOverflowDropStat(); }
    [[nodiscard]] size_t getFrameQueuePacingSkipStat() const { return m_frame_queue.getPacingSkipStat(); }
    [[nodiscard]] size_t getFrameQueueScheduledHoldStat() const { return m_frame_queue.getScheduledHoldStat(); }
    [[nodiscard]] size_t getFrameQueueMaxPushBurstStat() const { return m_frame_queue.getMaxPushBurstStat(); }
    [[nodiscard]] size_t getFrameQueueLocalClockPacedFrameStat() const { return m_frame_queue.getLocalClockPacedFrameStat(); }
    [[nodiscard]] size_t getFrameQueuePlayoutResyncStat() const { return m_frame_queue.getPlayoutResyncStat(); }
    [[nodiscard]] double getFrameQueueEstimatedSourceFps() const { return m_frame_queue.getEstimatedSourceFps(); }

  private:
    AVFrameQueue m_frame_queue;
};
