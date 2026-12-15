#include "levelup/gst_h264_decoder.hpp"

#include "levelup/log.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>

#if defined(__linux__) && defined(PLATFORM_DESKTOP) && !defined(LEVELUP_HOST_TEST)
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#define LEVELUP_DYNAMIC_GSTREAMER 1
#else
#define LEVELUP_DYNAMIC_GSTREAMER 0
#endif

namespace levelup::video {

#if LEVELUP_DYNAMIC_GSTREAMER

namespace {

// Opaque GStreamer / GLib types. Only pointers and the public GError layout
// are needed; no GStreamer headers or link-time dependency.
struct GError {
    uint32_t domain;
    int32_t code;
    char* message;
};
using GstElement = void;
using GstBuffer = void;
using GstSample = void;
using GstCaps = void;
using GstStructure = void;
using GstAppSrc = void;
using GstAppSink = void;

using FnGstInit = void (*)(int*, char***);
using FnGstParseLaunch = GstElement* (*)(const char*, GError**);
using FnGstBinGetByName = GstElement* (*)(GstElement*, const char*);
using FnGstObjectUnref = void (*)(void*);
using FnGstElementSetState = int (*)(GstElement*, int);
using FnGstAppSrcPushBuffer = int (*)(GstAppSrc*, GstBuffer*);
using FnGstAppSrcSetDoTimestamp = void (*)(GstAppSrc*, int);
using FnGstBufferNewAllocate = GstBuffer* (*)(void*, size_t, void*);
using FnGstBufferFill = size_t (*)(GstBuffer*, size_t, const void*, size_t);
using FnGstBufferGetSize = size_t (*)(GstBuffer*);
using FnGstBufferExtract = size_t (*)(GstBuffer*, size_t, void*, size_t);
using FnGstBufferUnref = void (*)(GstBuffer*);
using FnGstAppSinkTryPullSample = GstSample* (*)(GstAppSink*, uint64_t);
using FnGstSampleGetBuffer = GstBuffer* (*)(GstSample*);
using FnGstSampleGetCaps = GstCaps* (*)(GstSample*);
using FnGstSampleUnref = void (*)(GstSample*);
using FnGstCapsGetStructure = GstStructure* (*)(const GstCaps*, unsigned int);
using FnGstStructureGetName = const char* (*)(const GstStructure*);
using FnGstStructureGetInt = int (*)(const GstStructure*, const char*, int*);
using FnGstStructureGetString = const char* (*)(const GstStructure*, const char*);
using FnGErrorFree = void (*)(GError*);
using FnGstDeinit = void (*)();

struct GstApi {
    void* core = nullptr;
    void* app = nullptr;
    void* glib = nullptr;
    FnGstInit init = nullptr;
    FnGstParseLaunch parseLaunch = nullptr;
    FnGstBinGetByName binGetByName = nullptr;
    FnGstObjectUnref objectUnref = nullptr;
    FnGstElementSetState elementSetState = nullptr;
    FnGstAppSrcPushBuffer appSrcPushBuffer = nullptr;
    FnGstAppSrcSetDoTimestamp appSrcSetDoTimestamp = nullptr;
    FnGstBufferNewAllocate bufferNewAllocate = nullptr;
    FnGstBufferFill bufferFill = nullptr;
    FnGstBufferGetSize bufferGetSize = nullptr;
    FnGstBufferExtract bufferExtract = nullptr;
    FnGstBufferUnref bufferUnref = nullptr;
    FnGstAppSinkTryPullSample appSinkTryPullSample = nullptr;
    FnGstSampleGetBuffer sampleGetBuffer = nullptr;
    FnGstSampleGetCaps sampleGetCaps = nullptr;
    FnGstSampleUnref sampleUnref = nullptr;
    FnGstCapsGetStructure capsGetStructure = nullptr;
    FnGstStructureGetName structureGetName = nullptr;
    FnGstStructureGetInt structureGetInt = nullptr;
    FnGstStructureGetString structureGetString = nullptr;
    FnGErrorFree errorFree = nullptr;
    FnGstDeinit deinit = nullptr;
    bool loaded = false;
    bool ready = false;
    std::string loadError;

    template <typename T>
    bool resolve(void* handle, const char* name, T& out) {
        void* sym = dlsym(handle, name);
        if (sym == nullptr) {
            loadError = std::string("missing GStreamer symbol: ") + name;
            return false;
        }
        out = reinterpret_cast<T>(sym);
        return true;
    }

    bool ensureLoaded();
};

std::mutex g_apiMu;

void ensureGizletGstEnvironment() {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (const char* existing = std::getenv("GST_PLUGIN_PATH"); existing == nullptr || existing[0] == '\0') {
        std::vector<std::string> roots;
        if (const char* runtime = std::getenv("GIZLET_RUNTIME_1"); runtime && runtime[0] != '\0') {
            roots.emplace_back(runtime);
        }
        roots.emplace_back("/data/device/runtime/1");
        for (const auto& root : roots) {
            const fs::path plugins = fs::path(root) / "lib" / "gstreamer-1.0";
            if (fs::is_directory(plugins, ec)) {
                ::setenv("GST_PLUGIN_PATH", plugins.c_str(), 1);
                break;
            }
        }
    }
    if (const char* existing = std::getenv("GST_REGISTRY"); existing == nullptr || existing[0] == '\0') {
        fs::path cacheDir;
        if (const char* cache = std::getenv("XDG_CACHE_HOME"); cache && cache[0] != '\0') {
            cacheDir = fs::path(cache) / "levelup-gstreamer";
        } else if (const char* save = std::getenv("GIZLET_SAVE_DIR"); save && save[0] != '\0') {
            cacheDir = fs::path(save) / "gstreamer-cache";
        } else {
            cacheDir = fs::temp_directory_path(ec) / "levelup-gstreamer-cache";
        }
        if (!ec) {
            fs::create_directories(cacheDir, ec);
            if (!ec) {
                const fs::path registry = cacheDir / "registry-1.0.bin";
                ::setenv("GST_REGISTRY", registry.c_str(), 1);
                ::setenv("GST_REGISTRY_1_0", registry.c_str(), 1);
            }
        }
    }
}

bool GstApi::ensureLoaded() {
    std::lock_guard lock(g_apiMu);
    if (ready) {
        return true;
    }
    if (loaded && !ready) {
        return false;
    }
    loaded = true;
    ensureGizletGstEnvironment();

    core = dlopen("libgstreamer-1.0.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (core == nullptr) {
        loadError = std::string("libgstreamer-1.0.so.0: ") + (dlerror() ? dlerror() : "not found");
        return false;
    }
    app = dlopen("libgstapp-1.0.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (app == nullptr) {
        loadError = std::string("libgstapp-1.0.so.0: ") + (dlerror() ? dlerror() : "not found");
        return false;
    }
    glib = dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (glib == nullptr) {
        loadError = std::string("libglib-2.0.so.0: ") + (dlerror() ? dlerror() : "not found");
        return false;
    }

    bool ok = true;
    ok = ok && resolve(core, "gst_init", init);
    ok = ok && resolve(core, "gst_parse_launch", parseLaunch);
    ok = ok && resolve(core, "gst_bin_get_by_name", binGetByName);
    ok = ok && resolve(core, "gst_object_unref", objectUnref);
    ok = ok && resolve(core, "gst_element_set_state", elementSetState);
    ok = ok && resolve(app, "gst_app_src_push_buffer", appSrcPushBuffer);
    ok = ok && resolve(app, "gst_app_src_set_do_timestamp", appSrcSetDoTimestamp);
    ok = ok && resolve(core, "gst_buffer_new_allocate", bufferNewAllocate);
    ok = ok && resolve(core, "gst_buffer_fill", bufferFill);
    ok = ok && resolve(core, "gst_buffer_get_size", bufferGetSize);
    ok = ok && resolve(core, "gst_buffer_extract", bufferExtract);
    ok = ok && resolve(core, "gst_buffer_unref", bufferUnref);
    ok = ok && resolve(app, "gst_app_sink_try_pull_sample", appSinkTryPullSample);
    ok = ok && resolve(core, "gst_sample_get_buffer", sampleGetBuffer);
    ok = ok && resolve(core, "gst_sample_get_caps", sampleGetCaps);
    ok = ok && resolve(core, "gst_sample_unref", sampleUnref);
    ok = ok && resolve(core, "gst_caps_get_structure", capsGetStructure);
    ok = ok && resolve(core, "gst_structure_get_name", structureGetName);
    ok = ok && resolve(core, "gst_structure_get_int", structureGetInt);
    ok = ok && resolve(core, "gst_structure_get_string", structureGetString);
    ok = ok && resolve(glib, "g_error_free", errorFree);
    ok = ok && resolve(core, "gst_deinit", deinit);
    if (!ok) {
        return false;
    }
    init(nullptr, nullptr);
    ready = true;
    logInfo("[GstH264] GStreamer core + app library loaded dynamically");
    return true;
}

GstApi& gstApi() {
    static GstApi api;
    return api;
}

} // namespace

struct GstH264Decoder::Impl {
    GstElement* pipeline = nullptr;
    GstAppSrc* appSrc = nullptr;
    GstAppSink* appSink = nullptr;
    int width = 0;
    int height = 0;
    uint64_t pushed = 0;
    uint64_t pulled = 0;
};

#else

struct GstH264Decoder::Impl {};

#endif

GstH264Decoder::GstH264Decoder() = default;

GstH264Decoder::~GstH264Decoder() {
    close();
}

bool GstH264Decoder::probeAvailability(std::string* errOut) {
#if LEVELUP_DYNAMIC_GSTREAMER
    auto& api = gstApi();
    if (!api.ensureLoaded()) {
        if (errOut) {
            *errOut = api.loadError;
        }
        return false;
    }
    return true;
#else
    if (errOut) {
        *errOut = "GStreamer backend only compiled for Linux desktop";
    }
    return false;
#endif
}

bool GstH264Decoder::open(int width, int height, std::string* errOut) {
#if LEVELUP_DYNAMIC_GSTREAMER
    close();
    auto& api = gstApi();
    if (!api.ensureLoaded()) {
        if (errOut) {
            *errOut = api.loadError;
        }
        return false;
    }

    const auto start = std::chrono::steady_clock::now();
    // appsrc pushes complete Annex-B access units. h264parse aligns them for
    // v4l2slh264dec; with the NV12 caps filter the decoder can output system
    // memory directly (the RK3326 Hantro decoder supports both DMABuf and
    // normal NV12). A software videoconvert is only used as a fallback because
    // it is expensive on the R36S CPU and was a source of frame drops.
    const char* descriptions[] = {
        "appsrc name=src format=time stream-type=stream do-timestamp=true "
        "caps=\"video/x-h264,stream-format=byte-stream,alignment=au\" ! "
        "h264parse ! v4l2slh264dec ! video/x-raw,format=NV12 ! "
        "appsink name=sink sync=false max-buffers=4 drop=true",
        "appsrc name=src format=time stream-type=stream do-timestamp=true "
        "caps=\"video/x-h264,stream-format=byte-stream,alignment=au\" ! "
        "h264parse ! v4l2slh264dec ! videoconvert ! video/x-raw,format=NV12 ! "
        "appsink name=sink sync=false max-buffers=4 drop=true",
    };
    GstElement* pipeline = nullptr;
    GstAppSrc* appSrc = nullptr;
    GstAppSink* appSink = nullptr;
    std::string lastError;
    for (size_t variant = 0; variant < sizeof(descriptions) / sizeof(descriptions[0]); ++variant) {
        GError* error = nullptr;
        pipeline = api.parseLaunch(descriptions[variant], &error);
        if (pipeline == nullptr) {
            lastError = error && error->message ? error->message : "gst_parse_launch failed";
            if (error && api.errorFree) {
                api.errorFree(error);
            }
            logWarn("[GstH264] cannot create v4l2slh264dec pipeline variant " +
                    std::to_string(variant) + ": " + lastError);
            continue;
        }
        appSrc = static_cast<GstAppSrc*>(api.binGetByName(pipeline, "src"));
        appSink = static_cast<GstAppSink*>(api.binGetByName(pipeline, "sink"));
        if (appSrc == nullptr || appSink == nullptr) {
            if (appSrc) api.objectUnref(appSrc);
            if (appSink) api.objectUnref(appSink);
            api.objectUnref(pipeline);
            appSrc = nullptr;
            appSink = nullptr;
            pipeline = nullptr;
            lastError = "appsink/appsrc missing from GStreamer pipeline";
            continue;
        }
        if (api.elementSetState(pipeline, 4 /* GST_STATE_PLAYING */) != 0) {
            api.objectUnref(appSrc);
            api.objectUnref(appSink);
            api.objectUnref(pipeline);
            appSrc = nullptr;
            appSink = nullptr;
            pipeline = nullptr;
            lastError = "GStreamer v4l2slh264dec failed to enter PLAYING";
            logWarn("[GstH264] pipeline variant " + std::to_string(variant) + " failed: " + lastError);
            continue;
        }
        logInfo("[GstH264] pipeline variant " + std::to_string(variant) +
                (variant == 0 ? " (direct NV12)" : " (videoconvert fallback)") + " ready");
        break;
    }
    if (pipeline == nullptr) {
        if (errOut) {
            *errOut = lastError.empty() ? "GStreamer v4l2slh264dec pipeline unavailable" : lastError;
        }
        return false;
    }

    auto* impl = new Impl();
    impl->pipeline = pipeline;
    impl->appSrc = appSrc;
    impl->appSink = appSink;
    impl->width = width;
    impl->height = height;
    m_impl = impl;

    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count();
    logInfo("[GstH264] pipeline ready: h264parse ! v4l2slh264dec ! NV12 appsink (" +
            std::to_string(width) + "x" + std::to_string(height) + ", init=" +
            std::to_string(ms) + "ms)");
    return true;
#else
    (void)width;
    (void)height;
    if (errOut) {
        *errOut = "GStreamer backend not available on this platform";
    }
    return false;
#endif
}

void GstH264Decoder::close() {
#if LEVELUP_DYNAMIC_GSTREAMER
    if (m_impl == nullptr) {
        return;
    }
    auto& api = gstApi();
    if (api.ready && m_impl->pipeline != nullptr) {
        api.elementSetState(m_impl->pipeline, 1 /* GST_STATE_NULL */);
    }
    if (api.ready) {
        if (m_impl->appSrc) api.objectUnref(m_impl->appSrc);
        if (m_impl->appSink) api.objectUnref(m_impl->appSink);
        if (m_impl->pipeline) api.objectUnref(m_impl->pipeline);
    }
    logInfo("[GstH264] pipeline closed (pushed=" + std::to_string(m_impl->pushed) +
            " pulled=" + std::to_string(m_impl->pulled) + ")");
    delete m_impl;
    m_impl = nullptr;
#endif
}

bool GstH264Decoder::isOpen() const {
    return m_impl != nullptr;
}

bool GstH264Decoder::pushAccessUnit(const uint8_t* annexb, size_t len, std::string* errOut) {
#if LEVELUP_DYNAMIC_GSTREAMER
    if (m_impl == nullptr || annexb == nullptr || len == 0) {
        if (errOut) *errOut = "GStreamer decoder not open or empty access unit";
        return false;
    }
    auto& api = gstApi();
    GstBuffer* buffer = api.bufferNewAllocate(nullptr, len, nullptr);
    if (buffer == nullptr) {
        if (errOut) *errOut = "gst_buffer_new_allocate failed";
        return false;
    }
    const size_t filled = api.bufferFill(buffer, 0, annexb, len);
    if (filled != len) {
        api.bufferUnref(buffer);
        if (errOut) *errOut = "gst_buffer_fill short write";
        return false;
    }
    const int flow = api.appSrcPushBuffer(m_impl->appSrc, buffer); // takes ownership
    if (flow != 0 /* GST_FLOW_OK */) {
        if (errOut) *errOut = "appsrc push returned flow " + std::to_string(flow);
        return false;
    }
    m_impl->pushed++;
    return true;
#else
    (void)annexb;
    (void)len;
    if (errOut) *errOut = "GStreamer backend not available";
    return false;
#endif
}

GstH264Decoder::PullResult GstH264Decoder::pullFrame(int& width,
                                                     int& height,
                                                     std::vector<uint8_t>& nv12,
                                                     uint64_t timeoutMs,
                                                     std::string* errOut) {
#if LEVELUP_DYNAMIC_GSTREAMER
    if (m_impl == nullptr) {
        return PullResult::Error;
    }
    auto& api = gstApi();
    const uint64_t timeoutNs = timeoutMs * 1000000ULL;
    GstSample* sample = api.appSinkTryPullSample(m_impl->appSink, timeoutNs);
    if (sample == nullptr) {
        return PullResult::Empty;
    }
    GstBuffer* buffer = api.sampleGetBuffer(sample);
    GstCaps* caps = api.sampleGetCaps(sample);
    if (buffer == nullptr || caps == nullptr) {
        api.sampleUnref(sample);
        return PullResult::Empty;
    }
    GstStructure* structure = api.capsGetStructure(caps, 0);
    int w = 0;
    int h = 0;
    if (structure == nullptr || !api.structureGetInt(structure, "width", &w) ||
        !api.structureGetInt(structure, "height", &h) || w <= 0 || h <= 0 || (w & 1) != 0 || (h & 1) != 0) {
        api.sampleUnref(sample);
        if (errOut) *errOut = "GStreamer sample caps missing valid NV12 width/height";
        return PullResult::Error;
    }
    const char* format = api.structureGetString(structure, "format");
    if (format != nullptr && std::strcmp(format, "NV12") != 0) {
        api.sampleUnref(sample);
        if (errOut) *errOut = std::string("unexpected GStreamer pixel format: ") + format;
        return PullResult::Error;
    }
    const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 3U / 2U;
    const size_t bufferSize = api.bufferGetSize(buffer);
    if (bufferSize < expected) {
        api.sampleUnref(sample);
        if (errOut) *errOut = "GStreamer buffer smaller than NV12 frame";
        return PullResult::Error;
    }
    nv12.resize(expected);
    const size_t copied = api.bufferExtract(buffer, 0, nv12.data(), expected);
    api.sampleUnref(sample);
    if (copied != expected) {
        if (errOut) *errOut = "gst_buffer_extract short read";
        return PullResult::Error;
    }
    width = w;
    height = h;
    m_impl->width = w;
    m_impl->height = h;
    m_impl->pulled++;
    return PullResult::GotFrame;
#else
    (void)width;
    (void)height;
    (void)nv12;
    (void)timeoutMs;
    if (errOut) *errOut = "GStreamer backend not available";
    return PullResult::Error;
#endif
}

} // namespace levelup::video
