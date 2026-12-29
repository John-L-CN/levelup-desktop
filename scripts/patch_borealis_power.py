#!/usr/bin/env python3
"""Idempotent power-saving hooks for extern/borealis on Switch 1.

1. `switch_input.cpp` (`LEVELUP_SWITCH_POWER_HOOK`):
   - `levelupSwitchUseOnDemandSensors()`: skips always-on SixAxis sensor start/stop
     and per-frame `handleControllerSensors()` polling.
   - `levelupSwitchDisableSystemButtonThread()`: skips launching the 20Hz
     `system_button_thread` when unused.
   - `levelupSwitchFastStreamingInput()`: skips redundant half-Joy-Con, USB mouse,
     256-key keyboard, and unified controller scans during fullscreen streaming
     (while keeping `updateTouchStates()` active for touch overlay/virtual keyboard).

2. `switch_video.hpp` & `switch_video.cpp` (`LEVELUP_SWITCH_SKIP_CLEAR_HOOK`):
   - `levelupSwitchSkipBackgroundClear()`: selects a secondary static command list
     (`renderCmdlistNoColorClear`) that skips the full-screen `clearColor` pass
     when 16:9 streaming video covers 100% of the viewport.

Usage: patch_borealis_power.py <switch_input.cpp> <switch_video.hpp> <switch_video.cpp>
Exit status is always 0 unless CLI args are invalid - the build must not be
blocked by an upstream refactor.
"""

from __future__ import annotations

import sys

INPUT_SENTINEL = "LEVELUP_SWITCH_POWER_HOOK"
VIDEO_SENTINEL = "LEVELUP_SWITCH_SKIP_CLEAR_HOOK"
PURE_VIDEO_SENTINEL = "LEVELUP_SWITCH_PURE_VIDEO_HOOK"
VSYNC_SENTINEL = "LEVELUP_SWITCH_VSYNC_PACING_HOOK"
VSYNC_REUSE_SENTINEL = "LEVELUP_SWITCH_VSYNC_REUSE_HOOK"

INPUT_NS_OLD = """using namespace std::chrono_literals;

namespace brls"""

INPUT_NS_NEW = """using namespace std::chrono_literals;

// """ + INPUT_SENTINEL + """: weak power-saving hooks overridden by LevelUp-NX.
extern "C" {
__attribute__((weak)) bool levelupSwitchUseOnDemandSensors()
{
    return false;
}

__attribute__((weak)) bool levelupSwitchDisableSystemButtonThread()
{
    return false;
}

__attribute__((weak)) bool levelupSwitchFastStreamingInput()
{
    return false;
}
}

namespace brls"""

SYS_BTN_THREAD_OLD = """SwitchInputManager::SwitchInputManager()
{
    this->system_button_thread = std::jthread(&SwitchInputManager::system_button_thread_fn, this);"""

SYS_BTN_THREAD_NEW = """SwitchInputManager::SwitchInputManager()
{
    if (!levelupSwitchDisableSystemButtonThread())
        this->system_button_thread = std::jthread(&SwitchInputManager::system_button_thread_fn, this);"""

SIXAXIS_START_OLD = """    hidStartSixAxisSensor(this->m_six_axis_sensor_handle[0]);
    hidStartSixAxisSensor(this->m_six_axis_sensor_handle[1]);
    hidStartSixAxisSensor(this->m_six_axis_sensor_handle[2]);
    hidStartSixAxisSensor(this->m_six_axis_sensor_handle[3]);"""

SIXAXIS_START_NEW = """    if (!levelupSwitchUseOnDemandSensors())
    {
        hidStartSixAxisSensor(this->m_six_axis_sensor_handle[0]);
        hidStartSixAxisSensor(this->m_six_axis_sensor_handle[1]);
        hidStartSixAxisSensor(this->m_six_axis_sensor_handle[2]);
        hidStartSixAxisSensor(this->m_six_axis_sensor_handle[3]);
    }"""

SIXAXIS_STOP_OLD = """    hidStopSixAxisSensor(this->m_six_axis_sensor_handle[0]);
    hidStopSixAxisSensor(this->m_six_axis_sensor_handle[1]);
    hidStopSixAxisSensor(this->m_six_axis_sensor_handle[2]);
    hidStopSixAxisSensor(this->m_six_axis_sensor_handle[3]);"""

SIXAXIS_STOP_NEW = """    if (!levelupSwitchUseOnDemandSensors())
    {
        hidStopSixAxisSensor(this->m_six_axis_sensor_handle[0]);
        hidStopSixAxisSensor(this->m_six_axis_sensor_handle[1]);
        hidStopSixAxisSensor(this->m_six_axis_sensor_handle[2]);
        hidStopSixAxisSensor(this->m_six_axis_sensor_handle[3]);
    }"""

UNIFIED_CTRL_OLD = """void SwitchInputManager::updateUnifiedControllerState(ControllerState* state)
{
    for (size_t i         = 0; i < _BUTTON_MAX; i++)
        state->buttons[i] = false;

    for (size_t i      = 0; i < _AXES_MAX; i++)
        state->axes[i] = 0;

    auto connected = getControllersConnectedCount();"""

UNIFIED_CTRL_NEW = """void SwitchInputManager::updateUnifiedControllerState(ControllerState* state)
{
    for (size_t i         = 0; i < _BUTTON_MAX; i++)
        state->buttons[i] = false;

    for (size_t i      = 0; i < _AXES_MAX; i++)
        state->axes[i] = 0;

    if (levelupSwitchFastStreamingInput())
        return;

    auto connected = getControllersConnectedCount();"""

RUNLOOP_START_OLD = """void SwitchInputManager::runloopStart()
{
    refreshHalfJoyConClaims();"""

RUNLOOP_START_NEW = """void SwitchInputManager::runloopStart()
{
    if (levelupSwitchFastStreamingInput())
        return;

    refreshHalfJoyConClaims();"""

HANDLE_SENSORS_OLD = """void SwitchInputManager::handleControllerSensors()
{
    HidSixAxisSensorState sixaxis = { 0 };"""

HANDLE_SENSORS_NEW = """void SwitchInputManager::handleControllerSensors()
{
    if (levelupSwitchUseOnDemandSensors())
        return;

    HidSixAxisSensorState sixaxis = { 0 };"""

VIDEO_HPP_OLD = """    DkCmdList framebuffersCmdLists[FRAMEBUFFERS_COUNT];
    DkCmdList renderCmdlist;"""

VIDEO_HPP_NEW = """    DkCmdList framebuffersCmdLists[FRAMEBUFFERS_COUNT];
    DkCmdList renderCmdlist;
    DkCmdList renderCmdlistNoColorClear; // """ + VIDEO_SENTINEL

VIDEO_CPP_NS_OLD = """#define DATA_POOL_SIZE 1 * 1024 * 1024

namespace brls"""

VIDEO_CPP_NS_NEW = """#define DATA_POOL_SIZE 1 * 1024 * 1024

// """ + VIDEO_SENTINEL + """: weak hook to skip redundant fullscreen clearColor.
extern "C" {
__attribute__((weak)) bool levelupSwitchSkipBackgroundClear()
{
    return false;
}
}

namespace brls"""

VIDEO_RECORD_OLD = """    // Bind required state
    this->cmdbuf.bindRasterizerState(rasterizerState);
    this->cmdbuf.bindColorState(colorState);
    this->cmdbuf.bindColorWriteState(colorWriteState);

    this->renderCmdlist = cmdbuf.finishList();
}"""

VIDEO_RECORD_NEW = """    // Bind required state
    this->cmdbuf.bindRasterizerState(rasterizerState);
    this->cmdbuf.bindColorState(colorState);
    this->cmdbuf.bindColorWriteState(colorWriteState);

    this->renderCmdlist = cmdbuf.finishList();

    // """ + VIDEO_SENTINEL + """: secondary static cmdlist without color clear for fullscreen video
    this->cmdbuf.setViewports(0, { { 0.0f, 0.0f, this->framebufferWidth, this->framebufferHeight, 0.0f, 1.0f } });
    this->cmdbuf.setScissors(0, { { 0, 0, static_cast<uint32_t>(this->framebufferWidth), static_cast<uint32_t>(this->framebufferHeight) } });
    this->cmdbuf.clearDepthStencil(true, 1.0f, 0xFF, 0);
    this->cmdbuf.bindRasterizerState(rasterizerState);
    this->cmdbuf.bindColorState(colorState);
    this->cmdbuf.bindColorWriteState(colorWriteState);

    this->renderCmdlistNoColorClear = cmdbuf.finishList();
}"""

VIDEO_BEGIN_OLD = """    // Run the main rendering command list
    queue.submitCommands(this->renderCmdlist);"""

VIDEO_BEGIN_NEW = """    // Run the main rendering command list
    queue.submitCommands(levelupSwitchSkipBackgroundClear()
        ? this->renderCmdlistNoColorClear
        : this->renderCmdlist);"""

PURE_VIDEO_HPP_OLD = """    DkCmdList renderCmdlistNoColorClear; // """ + VIDEO_SENTINEL

PURE_VIDEO_HPP_NEW = """    DkCmdList renderCmdlistNoColorClear; // """ + VIDEO_SENTINEL + """
    DkCmdList renderCmdlistPureVideo; // """ + PURE_VIDEO_SENTINEL

PURE_VIDEO_CPP_NS_OLD = """__attribute__((weak)) bool levelupSwitchSkipBackgroundClear()
{
    return false;
}
}"""

PURE_VIDEO_CPP_NS_NEW = """__attribute__((weak)) bool levelupSwitchSkipBackgroundClear()
{
    return false;
}

// """ + PURE_VIDEO_SENTINEL + """: weak hook to skip both clearColor and clearDepthStencil on pure fullscreen video frames.
__attribute__((weak)) bool levelupSwitchPureVideoFrame()
{
    return false;
}
}"""

PURE_VIDEO_RECORD_OLD = """    this->renderCmdlistNoColorClear = cmdbuf.finishList();
}"""

PURE_VIDEO_RECORD_NEW = """    this->renderCmdlistNoColorClear = cmdbuf.finishList();

    // """ + PURE_VIDEO_SENTINEL + """: static cmdlist skipping both color and depth/stencil clear for pure fullscreen video
    this->cmdbuf.setViewports(0, { { 0.0f, 0.0f, this->framebufferWidth, this->framebufferHeight, 0.0f, 1.0f } });
    this->cmdbuf.setScissors(0, { { 0, 0, static_cast<uint32_t>(this->framebufferWidth), static_cast<uint32_t>(this->framebufferHeight) } });
    this->cmdbuf.bindRasterizerState(rasterizerState);
    this->cmdbuf.bindColorState(colorState);
    this->cmdbuf.bindColorWriteState(colorWriteState);

    this->renderCmdlistPureVideo = cmdbuf.finishList();
}"""

PURE_VIDEO_BEGIN_OLD = """    // Run the main rendering command list
    queue.submitCommands(levelupSwitchSkipBackgroundClear()
        ? this->renderCmdlistNoColorClear
        : this->renderCmdlist);"""

PURE_VIDEO_BEGIN_NEW = """    // Run the main rendering command list (""" + PURE_VIDEO_SENTINEL + """)
    queue.submitCommands(levelupSwitchPureVideoFrame()
        ? this->renderCmdlistPureVideo
        : (levelupSwitchSkipBackgroundClear()
            ? this->renderCmdlistNoColorClear
            : this->renderCmdlist));"""

VSYNC_HPP_OLD = """    _LibNXEvent defaultDisplayResolutionChangeEvent;
    bool displayResolutionChangeEventReady = true;"""

VSYNC_HPP_NEW = """    _LibNXEvent defaultDisplayResolutionChangeEvent;
    bool displayResolutionChangeEventReady = true;
    // """ + VSYNC_SENTINEL + """
    ViDisplay vsyncDisplay{};
    _LibNXEvent vsyncEvent{};
    bool viInitialized = false;
    bool viDisplayOpen = false;
    bool vsyncEventReady = false;
    bool wasLowLatencyVsync = false; // """ + VSYNC_REUSE_SENTINEL + """
    void initVsyncEvent();
    void closeVsyncEvent();"""

VSYNC_REUSE_HPP_OLD = """    bool viDisplayOpen = false;
    bool vsyncEventReady = false;
    bool wasLowLatencyVsync = false;"""

VSYNC_REUSE_HPP_NEW = """    bool viInitialized = false;
    bool viDisplayOpen = false;
    bool vsyncEventReady = false;
    bool wasLowLatencyVsync = false; // """ + VSYNC_REUSE_SENTINEL

VSYNC_CPP_HOOK_OLD = """// nanovg implementation
#include <nanovg_dk.h>"""

VSYNC_CPP_HOOK_NEW = """// nanovg implementation
#include <nanovg_dk.h>

// """ + VSYNC_SENTINEL + """: weak hook for Just-In-Time single-frame-in-flight VSync pacing.
extern "C" {
__attribute__((weak)) bool levelupSwitchLowLatencyVsync()
{
    return false;
}
}"""

VSYNC_CPP_CTOR_OLD = """    setSwapInterval(VideoContext::swapInterval);
}"""

VSYNC_CPP_CTOR_NEW = """    setSwapInterval(VideoContext::swapInterval);
    this->initVsyncEvent();
}

void SwitchVideoContext::initVsyncEvent()
{
    // """ + VSYNC_REUSE_SENTINEL + """
    if (this->vsyncEventReady)
        return;

    Result rc = viInitialize(ViServiceType_Default);
    if (R_FAILED(rc))
    {
        Logger::warning(fmt::runtime("switch: viInitialize failed ({:#x}); low-latency VSync pacing disabled"), rc);
        return;
    }
    this->viInitialized = true;

    rc = viOpenDefaultDisplay(&this->vsyncDisplay);
    if (R_SUCCEEDED(rc))
    {
        this->viDisplayOpen = true;
    }
    else if (R_MODULE(rc) == 0x72 && R_DESCRIPTION(rc) == 9)
    {
        // nwindowGetDefault() already opened the "Default" display (display_id=0) on this
        // vi session before main(); reuse it without taking ownership (do not viCloseDisplay).
        this->vsyncDisplay = {};
        this->vsyncDisplay.display_id = 0;
        this->vsyncDisplay.initialized = true;
        this->viDisplayOpen = false;
    }
    else
    {
        Logger::warning(fmt::runtime("switch: viOpenDefaultDisplay failed ({:#x}); low-latency VSync pacing disabled"), rc);
        viExit();
        this->viInitialized = false;
        return;
    }

    rc = viGetDisplayVsyncEvent(&this->vsyncDisplay, &this->vsyncEvent);
    if (R_FAILED(rc))
    {
        Logger::warning(fmt::runtime("switch: viGetDisplayVsyncEvent failed ({:#x}); low-latency VSync pacing disabled"), rc);
        if (this->viDisplayOpen)
        {
            viCloseDisplay(&this->vsyncDisplay);
            this->viDisplayOpen = false;
        }
        viExit();
        this->viInitialized = false;
        return;
    }

    this->vsyncEventReady = true;
    Logger::info("switch: low-latency VSync event ready (ownedDisplay={})", this->viDisplayOpen ? 1 : 0);
}

void SwitchVideoContext::closeVsyncEvent()
{
    if (this->vsyncEventReady)
    {
        eventClose(&this->vsyncEvent);
        this->vsyncEventReady = false;
    }
    if (this->viDisplayOpen)
    {
        viCloseDisplay(&this->vsyncDisplay);
        this->viDisplayOpen = false;
    }
    if (this->viInitialized)
    {
        viExit();
        this->viInitialized = false;
    }
    this->wasLowLatencyVsync = false;
}"""

VSYNC_REUSE_CPP_OLD = """void SwitchVideoContext::initVsyncEvent()
{
    if (this->vsyncEventReady)
        return;

    Result rc = viInitialize(ViServiceType_Default);
    if (R_FAILED(rc))
    {
        Logger::warning(fmt::runtime("switch: viInitialize failed ({:#x}); low-latency VSync pacing disabled"), rc);
        return;
    }

    rc = viOpenDefaultDisplay(&this->vsyncDisplay);
    if (R_FAILED(rc))
    {
        Logger::warning(fmt::runtime("switch: viOpenDefaultDisplay failed ({:#x}); low-latency VSync pacing disabled"), rc);
        viExit();
        return;
    }
    this->viDisplayOpen = true;

    rc = viGetDisplayVsyncEvent(&this->vsyncDisplay, &this->vsyncEvent);
    if (R_FAILED(rc))
    {
        Logger::warning(fmt::runtime("switch: viGetDisplayVsyncEvent failed ({:#x}); low-latency VSync pacing disabled"), rc);
        viCloseDisplay(&this->vsyncDisplay);
        viExit();
        this->viDisplayOpen = false;
        return;
    }

    this->vsyncEventReady = true;
    Logger::info("switch: low-latency VSync event ready");
}

void SwitchVideoContext::closeVsyncEvent()
{
    if (this->vsyncEventReady)
    {
        eventClose(&this->vsyncEvent);
        this->vsyncEventReady = false;
    }
    if (this->viDisplayOpen)
    {
        viCloseDisplay(&this->vsyncDisplay);
        viExit();
        this->viDisplayOpen = false;
    }
    this->wasLowLatencyVsync = false;
}"""

VSYNC_REUSE_CPP_NEW = """void SwitchVideoContext::initVsyncEvent()
{
    // """ + VSYNC_REUSE_SENTINEL + """
    if (this->vsyncEventReady)
        return;

    Result rc = viInitialize(ViServiceType_Default);
    if (R_FAILED(rc))
    {
        Logger::warning(fmt::runtime("switch: viInitialize failed ({:#x}); low-latency VSync pacing disabled"), rc);
        return;
    }
    this->viInitialized = true;

    rc = viOpenDefaultDisplay(&this->vsyncDisplay);
    if (R_SUCCEEDED(rc))
    {
        this->viDisplayOpen = true;
    }
    else if (R_MODULE(rc) == 0x72 && R_DESCRIPTION(rc) == 9)
    {
        // nwindowGetDefault() already opened the "Default" display (display_id=0) on this
        // vi session before main(); reuse it without taking ownership (do not viCloseDisplay).
        this->vsyncDisplay = {};
        this->vsyncDisplay.display_id = 0;
        this->vsyncDisplay.initialized = true;
        this->viDisplayOpen = false;
    }
    else
    {
        Logger::warning(fmt::runtime("switch: viOpenDefaultDisplay failed ({:#x}); low-latency VSync pacing disabled"), rc);
        viExit();
        this->viInitialized = false;
        return;
    }

    rc = viGetDisplayVsyncEvent(&this->vsyncDisplay, &this->vsyncEvent);
    if (R_FAILED(rc))
    {
        Logger::warning(fmt::runtime("switch: viGetDisplayVsyncEvent failed ({:#x}); low-latency VSync pacing disabled"), rc);
        if (this->viDisplayOpen)
        {
            viCloseDisplay(&this->vsyncDisplay);
            this->viDisplayOpen = false;
        }
        viExit();
        this->viInitialized = false;
        return;
    }

    this->vsyncEventReady = true;
    Logger::info("switch: low-latency VSync event ready (ownedDisplay={})", this->viDisplayOpen ? 1 : 0);
}

void SwitchVideoContext::closeVsyncEvent()
{
    if (this->vsyncEventReady)
    {
        eventClose(&this->vsyncEvent);
        this->vsyncEventReady = false;
    }
    if (this->viDisplayOpen)
    {
        viCloseDisplay(&this->vsyncDisplay);
        this->viDisplayOpen = false;
    }
    if (this->viInitialized)
    {
        viExit();
        this->viInitialized = false;
    }
    this->wasLowLatencyVsync = false;
}"""

VSYNC_CPP_RESET_OLD = """void SwitchVideoContext::resetFramebuffer()
{
    brls::Logger::error("resetFramebuffer");
    this->destroyFramebufferResources();
    this->updateWindowSize();
    this->createFramebufferResources();
}"""

VSYNC_CPP_RESET_NEW = """void SwitchVideoContext::resetFramebuffer()
{
    brls::Logger::error("resetFramebuffer");
    this->destroyFramebufferResources();
    this->closeVsyncEvent();
    this->updateWindowSize();
    this->createFramebufferResources();
    this->initVsyncEvent();
}"""

VSYNC_CPP_BEGIN_OLD = """    this->imageSlot = this->queue.acquireImage(this->swapchain);"""

VSYNC_CPP_BEGIN_NEW = """    const bool lowLatencyVsync = levelupSwitchLowLatencyVsync();
    if (lowLatencyVsync && this->vsyncEventReady)
    {
        if (!this->wasLowLatencyVsync)
        {
            eventClear(&this->vsyncEvent);
            this->wasLowLatencyVsync = true;
        }
        eventWait(&this->vsyncEvent, 25000000ULL);
    }
    else
    {
        this->wasLowLatencyVsync = false;
    }

    this->imageSlot = this->queue.acquireImage(this->swapchain);"""

VSYNC_CPP_DTOR_OLD = """SwitchVideoContext::~SwitchVideoContext()
{
    // Destroy the framebuffer resources. This should be done first."""

VSYNC_CPP_DTOR_NEW = """SwitchVideoContext::~SwitchVideoContext()
{
    this->closeVsyncEvent();

    // Destroy the framebuffer resources. This should be done first."""


def patch_switch_input(path: str) -> str:
    try:
        with open(path, "r", encoding="utf-8", newline="") as handle:
            raw = handle.read()
    except OSError as exc:
        return f"switch_input skipped ({exc})"

    if INPUT_SENTINEL in raw:
        return "switch_input already patched"

    crlf = "\r\n" in raw
    norm = raw.replace("\r\n", "\n")

    replacements = [
        (INPUT_NS_OLD, INPUT_NS_NEW),
        (SYS_BTN_THREAD_OLD, SYS_BTN_THREAD_NEW),
        (SIXAXIS_START_OLD, SIXAXIS_START_NEW),
        (SIXAXIS_STOP_OLD, SIXAXIS_STOP_NEW),
        (UNIFIED_CTRL_OLD, UNIFIED_CTRL_NEW),
        (RUNLOOP_START_OLD, RUNLOOP_START_NEW),
        (HANDLE_SENSORS_OLD, HANDLE_SENSORS_NEW),
    ]
    for old, _ in replacements:
        if old not in norm:
            return "switch_input pattern not found, left untouched"

    for old, new in replacements:
        norm = norm.replace(old, new, 1)

    out = norm.replace("\n", "\r\n") if crlf else norm
    with open(path, "w", encoding="utf-8", newline="") as handle:
        handle.write(out)

    return "switch_input patched" + (" (crlf)" if crlf else "")


def patch_switch_video_hpp(path: str) -> str:
    try:
        with open(path, "r", encoding="utf-8", newline="") as handle:
            raw = handle.read()
    except OSError as exc:
        return f"switch_video.hpp skipped ({exc})"

    crlf = "\r\n" in raw
    norm = raw.replace("\r\n", "\n")
    notes: list[str] = []
    changed = False

    if VIDEO_SENTINEL in norm:
        notes.append("skip-clear already patched")
    elif VIDEO_HPP_OLD in norm:
        norm = norm.replace(VIDEO_HPP_OLD, VIDEO_HPP_NEW, 1)
        notes.append("skip-clear patched")
        changed = True
    else:
        notes.append("skip-clear pattern not found")

    if PURE_VIDEO_SENTINEL in norm:
        notes.append("pure-video already patched")
    elif PURE_VIDEO_HPP_OLD in norm:
        norm = norm.replace(PURE_VIDEO_HPP_OLD, PURE_VIDEO_HPP_NEW, 1)
        notes.append("pure-video patched")
        changed = True
    else:
        notes.append("pure-video pattern not found")

    if VSYNC_SENTINEL in norm:
        if VSYNC_REUSE_SENTINEL in norm:
            notes.append("vsync already patched")
        elif VSYNC_REUSE_HPP_OLD in norm:
            norm = norm.replace(VSYNC_REUSE_HPP_OLD, VSYNC_REUSE_HPP_NEW, 1)
            notes.append("vsync-reuse upgraded")
            changed = True
        else:
            notes.append("vsync already patched")
    elif VSYNC_HPP_OLD in norm:
        norm = norm.replace(VSYNC_HPP_OLD, VSYNC_HPP_NEW, 1)
        notes.append("vsync patched")
        changed = True
    else:
        notes.append("vsync pattern not found")

    if changed:
        out = norm.replace("\n", "\r\n") if crlf else norm
        with open(path, "w", encoding="utf-8", newline="") as handle:
            handle.write(out)

    return "switch_video.hpp: " + ", ".join(notes) + (" (crlf)" if changed and crlf else "")


def patch_switch_video_cpp(path: str) -> str:
    try:
        with open(path, "r", encoding="utf-8", newline="") as handle:
            raw = handle.read()
    except OSError as exc:
        return f"switch_video.cpp skipped ({exc})"

    crlf = "\r\n" in raw
    norm = raw.replace("\r\n", "\n")
    notes: list[str] = []
    changed = False

    if VIDEO_SENTINEL in norm:
        notes.append("skip-clear already patched")
    else:
        skip_replacements = [
            (VIDEO_CPP_NS_OLD, VIDEO_CPP_NS_NEW),
            (VIDEO_RECORD_OLD, VIDEO_RECORD_NEW),
            (VIDEO_BEGIN_OLD, VIDEO_BEGIN_NEW),
        ]
        if all(old in norm for old, _ in skip_replacements):
            for old, new in skip_replacements:
                norm = norm.replace(old, new, 1)
            notes.append("skip-clear patched")
            changed = True
        else:
            notes.append("skip-clear pattern not found")

    if PURE_VIDEO_SENTINEL in norm:
        notes.append("pure-video already patched")
    else:
        pure_replacements = [
            (PURE_VIDEO_CPP_NS_OLD, PURE_VIDEO_CPP_NS_NEW),
            (PURE_VIDEO_RECORD_OLD, PURE_VIDEO_RECORD_NEW),
            (PURE_VIDEO_BEGIN_OLD, PURE_VIDEO_BEGIN_NEW),
        ]
        if all(old in norm for old, _ in pure_replacements):
            for old, new in pure_replacements:
                norm = norm.replace(old, new, 1)
            notes.append("pure-video patched")
            changed = True
        else:
            notes.append("pure-video pattern not found")

    if VSYNC_SENTINEL in norm:
        if VSYNC_REUSE_SENTINEL in norm:
            notes.append("vsync already patched")
        elif VSYNC_REUSE_CPP_OLD in norm:
            norm = norm.replace(VSYNC_REUSE_CPP_OLD, VSYNC_REUSE_CPP_NEW, 1)
            notes.append("vsync-reuse upgraded")
            changed = True
        else:
            notes.append("vsync already patched")
    else:
        vsync_replacements = [
            (VSYNC_CPP_HOOK_OLD, VSYNC_CPP_HOOK_NEW),
            (VSYNC_CPP_CTOR_OLD, VSYNC_CPP_CTOR_NEW),
            (VSYNC_CPP_RESET_OLD, VSYNC_CPP_RESET_NEW),
            (VSYNC_CPP_BEGIN_OLD, VSYNC_CPP_BEGIN_NEW),
            (VSYNC_CPP_DTOR_OLD, VSYNC_CPP_DTOR_NEW),
        ]
        if all(old in norm for old, _ in vsync_replacements):
            for old, new in vsync_replacements:
                norm = norm.replace(old, new, 1)
            notes.append("vsync patched")
            changed = True
        else:
            notes.append("vsync pattern not found")

    if changed:
        out = norm.replace("\n", "\r\n") if crlf else norm
        with open(path, "w", encoding="utf-8", newline="") as handle:
            handle.write(out)

    return "switch_video.cpp: " + ", ".join(notes) + (" (crlf)" if changed and crlf else "")


def main() -> int:
    if len(sys.argv) != 4:
        print("usage: patch_borealis_power.py <switch_input.cpp> <switch_video.hpp> <switch_video.cpp>")
        return 0

    msg1 = patch_switch_input(sys.argv[1])
    msg2 = patch_switch_video_hpp(sys.argv[2])
    msg3 = patch_switch_video_cpp(sys.argv[3])
    print(f"{msg1}; {msg2}; {msg3}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
