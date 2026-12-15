#include "levelup/gst_h264_decoder.hpp"

#include "levelup/log.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>

#if (defined(__linux__) && defined(PLATFORM_DESKTOP) && !defined(LEVELUP_HOST_TEST)) || \
    (defined(__linux__) && defined(LEVELUP_TEST_DYNAMIC_GSTREAMER))
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#define LEVELUP_DYNAMIC_GSTREAMER 1
#else
#define LEVELUP_DYNAMIC_GSTREAMER 0
#endif

namespace levelup::video {

bool gstStateChangeSucceeded(int stateChangeReturn) {
    return stateChangeReturn != 0 /* GST_STATE_CHANGE_FAILURE */;
}

#if LEVELUP_DYNAMIC_GSTREAMER

namespace {

// Opaque GStreamer / GLib types. Only pointers and the ABI-stable GError /
// GstVideoMeta prefix layouts are needed; no GStreamer headers or link-time dep.
struct GError {
    uint32_t domain;
    int32_t code;
    char* message;
};
struct GstMetaHeader {
    uint32_t flags;
    const void* info;
};
using GstElement = void;
using GstBuffer = void;
using GstSample = void;
using GstCaps = void;
using GstStructure = void;
using GstAppSrc = void;
using GstAppSink = void;
using GstBus = void;
using GstMessage = void;

struct GstVideoMetaPrefix {
    GstMetaHeader meta;
    GstBuffer* buffer;
    uint32_t flags;
    int32_t format;
    uint32_t id;
    uint32_t width;
    uint32_t height;
    uint32_t n_planes;
    size_t offset[4];
    int32_t stride[4];
};

using FnGstInit = void (*)(int*, char***);
using FnGstParseLaunch = GstElement* (*)(const char*, GError**);
using FnGstBinGetByName = GstElement* (*)(GstElement*, const char*);
using FnGstObjectUnref = void (*)(void*);
using FnGstElementSetState = int (*)(GstElement*, int);
using FnGstElementGetBus = GstBus* (*)(GstElement*);
using FnGstBusPopFiltered = GstMessage* (*)(GstBus*, unsigned int);
using FnGstMessageParseError = void (*)(GstMessage*, GError**, char**);
using FnGstMiniObjectUnref = void (*)(void*);
using FnGstAppSrcPushBuffer = int (*)(GstAppSrc*, GstBuffer*);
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
using FnGstStructureGetInt = int (*)(const GstStructure*, const char*, int*);
using FnGstStructureGetString = const char* (*)(const GstStructure*, const char*);
using FnGstBufferGetVideoMeta = const GstVideoMetaPrefix* (*)(GstBuffer*);
using FnGErrorFree = void (*)(GError*);
using FnGFree = void (*)(void*);

struct GstApi {
    void* core = nullptr;
    void* app = nullptr;
    void* glib = nullptr;
    void* video = nullptr;
    FnGstInit init = nullptr;
    FnGstParseLaunch parseLaunch = nullptr;
    FnGstBinGetByName binGetByName = nullptr;
    FnGstObjectUnref objectUnref = nullptr;
    FnGstElementSetState elementSetState = nullptr;
    FnGstElementGetBus elementGetBus = nullptr;
    FnGstBusPopFiltered busPopFiltered = nullptr;
    FnGstMessageParseError messageParseError = nullptr;
    FnGstMiniObjectUnref miniObjectUnref = nullptr;
    FnGstAppSrcPushBuffer appSrcPushBuffer = nullptr;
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
    FnGstStructureGetInt structureGetInt = nullptr;
    FnGstStructureGetString structureGetString = nullptr;
    FnGstBufferGetVideoMeta bufferGetVideoMeta = nullptr;
    FnGErrorFree errorFree = nullptr;
    FnGFree gFree = nullptr;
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

    template <typename T>
    void resolveOptional(void* handle, const char* name, T& out) {
        if (handle == nullptr) {
            return;
        }
        if (void* sym = dlsym(handle, name)) {
            out = reinterpret_cast<T>(sym);
        }
    }

    bool ensureLoaded();
};

std::mutex g_apiMu;

std::string drainPipelineBusError(GstApi& api, GstElement* pipeline) {
    if (pipeline == nullptr || !api.elementGetBus || !api.busPopFiltered ||
        !api.messageParseError || !api.miniObjectUnref || !api.objectUnref) {
        return {};
    }
    GstBus* bus = api.elementGetBus(pipeline);
    if (bus == nullptr) {
        return {};
    }
    std::string collected;
    constexpr unsigned int kGstMessageError = (1U << 1);
    while (GstMessage* msg = api.busPopFiltered(bus, kGstMessageError)) {
        GError* err = nullptr;
        char* dbg = nullptr;
        api.messageParseError(msg, &err, &dbg);
        std::string item;
        if (err && err->message) {
            item = err->message;
        }
        if (dbg && dbg[0] != '\0') {
            if (!item.empty()) {
                item += " (";
                item += dbg;
                item += ")";
            } else {
                item = dbg;
            }
        }
        if (!item.empty()) {
            if (!collected.empty()) {
                collected += "; ";
            }
            collected += item;
        }
        if (err && api.errorFree) {
            api.errorFree(err);
        }
        if (dbg && api.gFree) {
            api.gFree(dbg);
        }
        api.miniObjectUnref(msg);
    }
    api.objectUnref(bus);
    return collected;
}

void ensureGizletGstEnvironment() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const char* pluginPath = std::getenv("GST_PLUGIN_PATH");
    const char* sysPluginPath = std::getenv("GST_PLUGIN_SYSTEM_PATH_1_0");
    if ((pluginPath == nullptr || pluginPath[0] == '\0') &&
        (sysPluginPath == nullptr || sysPluginPath[0] == '\0')) {
        std::vector<std::string> roots;
        if (const char* running = std::getenv("GIZLET_RUNNING_RUNTIME"); running && running[0] != '\0') {
            roots.emplace_back(running);
        }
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

    auto dlopenChecked = [&](const char* soname) -> void* {
        (void)dlerror();
        void* handle = dlopen(soname, RTLD_NOW | RTLD_GLOBAL);
        if (handle == nullptr) {
            const char* err = dlerror();
            loadError = std::string(soname) + ": " + (err ? err : "not found");
        }
        return handle;
    };

    core = dlopenChecked("libgstreamer-1.0.so.0");
    if (core == nullptr) {
        return false;
    }
    app = dlopenChecked("libgstapp-1.0.so.0");
    if (app == nullptr) {
        return false;
    }
    glib = dlopenChecked("libglib-2.0.so.0");
    if (glib == nullptr) {
        return false;
    }

    // Resolve mini-object unref first so buffer/sample unref can fall back to it
    // if a GStreamer build exposes them only as inline header wrappers.
    resolveOptional(core, "gst_mini_object_unref", miniObjectUnref);

    bool ok = true;
    ok = ok && resolve(core, "gst_init", init);
    ok = ok && resolve(core, "gst_parse_launch", parseLaunch);
    ok = ok && resolve(core, "gst_bin_get_by_name", binGetByName);
    ok = ok && resolve(core, "gst_object_unref", objectUnref);
    ok = ok && resolve(core, "gst_element_set_state", elementSetState);
    ok = ok && resolve(app, "gst_app_src_push_buffer", appSrcPushBuffer);
    ok = ok && resolve(core, "gst_buffer_new_allocate", bufferNewAllocate);
    ok = ok && resolve(core, "gst_buffer_fill", bufferFill);
    ok = ok && resolve(core, "gst_buffer_get_size", bufferGetSize);
    ok = ok && resolve(core, "gst_buffer_extract", bufferExtract);
    resolveOptional(core, "gst_buffer_unref", bufferUnref);
    if (bufferUnref == nullptr) {
        bufferUnref = miniObjectUnref;
    }
    if (ok && bufferUnref == nullptr) {
        loadError = "missing GStreamer symbol: gst_buffer_unref";
        ok = false;
    }
    ok = ok && resolve(app, "gst_app_sink_try_pull_sample", appSinkTryPullSample);
    ok = ok && resolve(core, "gst_sample_get_buffer", sampleGetBuffer);
    ok = ok && resolve(core, "gst_sample_get_caps", sampleGetCaps);
    resolveOptional(core, "gst_sample_unref", sampleUnref);
    if (sampleUnref == nullptr) {
        sampleUnref = miniObjectUnref;
    }
    if (ok && sampleUnref == nullptr) {
        loadError = "missing GStreamer symbol: gst_sample_unref";
        ok = false;
    }
    ok = ok && resolve(core, "gst_caps_get_structure", capsGetStructure);
    ok = ok && resolve(core, "gst_structure_get_int", structureGetInt);
    ok = ok && resolve(core, "gst_structure_get_string", structureGetString);
    ok = ok && resolve(glib, "g_error_free", errorFree);
    if (!ok) {
        return false;
    }

    // Optional bus error + stride metadata helpers (must never fail ensureLoaded).
    resolveOptional(core, "gst_element_get_bus", elementGetBus);
    resolveOptional(core, "gst_bus_pop_filtered", busPopFiltered);
    resolveOptional(core, "gst_message_parse_error", messageParseError);
    resolveOptional(glib, "g_free", gFree);
    video = dlopen("libgstvideo-1.0.so.0", RTLD_NOW | RTLD_GLOBAL);
    resolveOptional(video, "gst_buffer_get_video_meta", bufferGetVideoMeta);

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
    bool directNv12 = false;
    uint64_t pushed = 0;
    uint64_t pulled = 0;
    std::vector<uint8_t> rawScratch;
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

bool GstH264Decoder::open(int width, int height, std::string* errOut, bool allowDirectNv12) {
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
    // normal NV12). A software videoconvert is used as a fallback if direct
    // NV12 caps/layout fails to negotiate.
    const char* descriptions[] = {
        "appsrc name=src format=time stream-type=stream do-timestamp=true "
        "caps=\"video/x-h264,stream-format=byte-stream,alignment=au\" ! "
        "h264parse ! v4l2slh264dec ! video/x-raw,format=NV12 ! "
        "appsink name=sink sync=false max-buffers=2 drop=true",
        "appsrc name=src format=time stream-type=stream do-timestamp=true "
        "caps=\"video/x-h264,stream-format=byte-stream,alignment=au\" ! "
        "h264parse ! v4l2slh264dec ! videoconvert ! video/x-raw,format=NV12 ! "
        "appsink name=sink sync=false max-buffers=2 drop=true",
    };
    GstElement* pipeline = nullptr;
    GstAppSrc* appSrc = nullptr;
    GstAppSink* appSink = nullptr;
    bool chosenDirectNv12 = false;
    int chosenStateResult = 0;
    std::string lastError;
    const size_t startVariant = allowDirectNv12 ? 0U : 1U;
    for (size_t variant = startVariant; variant < sizeof(descriptions) / sizeof(descriptions[0]); ++variant) {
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
        const int stateResult = api.elementSetState(pipeline, 4 /* GST_STATE_PLAYING */);
        if (!gstStateChangeSucceeded(stateResult)) {
            const std::string busErr = drainPipelineBusError(api, pipeline);
            api.elementSetState(pipeline, 1 /* GST_STATE_NULL */);
            api.objectUnref(appSrc);
            api.objectUnref(appSink);
            api.objectUnref(pipeline);
            appSrc = nullptr;
            appSink = nullptr;
            pipeline = nullptr;
            lastError = "GStreamer v4l2slh264dec failed to enter PLAYING (rc=" +
                        std::to_string(stateResult) + ")" +
                        (busErr.empty() ? std::string() : (": " + busErr));
            logWarn("[GstH264] pipeline variant " + std::to_string(variant) + " failed: " + lastError);
            continue;
        }
        chosenDirectNv12 = (variant == 0);
        chosenStateResult = stateResult;
        logInfo("[GstH264] pipeline variant " + std::to_string(variant) +
                (chosenDirectNv12 ? " (direct NV12)" : " (videoconvert fallback)") +
                " ready (stateRc=" + std::to_string(stateResult) + ")");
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
    impl->directNv12 = chosenDirectNv12;
    m_impl = impl;

    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count();
    logInfo(std::string("[GstH264] pipeline ready: h264parse ! v4l2slh264dec ! ") +
            (chosenDirectNv12 ? "NV12 appsink (" : "videoconvert ! NV12 appsink (") +
            std::to_string(width) + "x" + std::to_string(height) + ", stateRc=" +
            std::to_string(chosenStateResult) + ", init=" + std::to_string(ms) + "ms)");
    return true;
#else
    (void)width;
    (void)height;
    (void)allowDirectNv12;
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

bool GstH264Decoder::usingDirectNv12() const {
#if LEVELUP_DYNAMIC_GSTREAMER
    return m_impl != nullptr && m_impl->directNv12;
#else
    return false;
#endif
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
        const std::string busErr = drainPipelineBusError(api, m_impl->pipeline);
        if (errOut) {
            *errOut = "appsrc push returned flow " + std::to_string(flow) +
                      (busErr.empty() ? std::string() : (": " + busErr));
        }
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
        const std::string busErr = drainPipelineBusError(api, m_impl->pipeline);
        if (!busErr.empty()) {
            if (errOut) {
                *errOut = "GStreamer pipeline bus error: " + busErr;
            }
            return PullResult::Error;
        }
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

    size_t yOffset = 0;
    size_t uvOffset = static_cast<size_t>(w) * static_cast<size_t>(h);
    size_t yStride = static_cast<size_t>(w);
    size_t uvStride = static_cast<size_t>(w);
    if (api.bufferGetVideoMeta != nullptr) {
        const GstVideoMetaPrefix* meta = api.bufferGetVideoMeta(buffer);
        if (meta != nullptr && meta->buffer == buffer &&
            meta->width == static_cast<uint32_t>(w) &&
            meta->height == static_cast<uint32_t>(h) &&
            meta->n_planes >= 2 &&
            meta->stride[0] >= w && meta->stride[1] >= w) {
            const size_t ys = static_cast<size_t>(meta->stride[0]);
            const size_t uvs = static_cast<size_t>(meta->stride[1]);
            const size_t yo = meta->offset[0];
            const size_t uvo = meta->offset[1];
            if (yo <= bufferSize && ys * static_cast<size_t>(h) <= bufferSize - yo &&
                uvo <= bufferSize && uvs * static_cast<size_t>(h / 2) <= bufferSize - uvo) {
                yOffset = yo;
                uvOffset = uvo;
                yStride = ys;
                uvStride = uvs;
            }
        }
    }

    if (m_impl->pulled == 0) {
        logInfo("[GstH264] first frame caps=" + std::to_string(w) + "x" + std::to_string(h) +
                " fmt=NV12 bufSize=" + std::to_string(bufferSize) +
                " stride=(" + std::to_string(yStride) + "," + std::to_string(uvStride) + ")" +
                " offset=(" + std::to_string(yOffset) + "," + std::to_string(uvOffset) + ")");
    }

    nv12.resize(expected);
    if (yOffset == 0 && uvOffset == static_cast<size_t>(w) * static_cast<size_t>(h) &&
        yStride == static_cast<size_t>(w) && uvStride == static_cast<size_t>(w)) {
        const size_t copied = api.bufferExtract(buffer, 0, nv12.data(), expected);
        api.sampleUnref(sample);
        if (copied != expected) {
            if (errOut) *errOut = "gst_buffer_extract short read";
            return PullResult::Error;
        }
    } else {
        m_impl->rawScratch.resize(bufferSize);
        const size_t copied = api.bufferExtract(buffer, 0, m_impl->rawScratch.data(), bufferSize);
        api.sampleUnref(sample);
        if (copied != bufferSize) {
            if (errOut) *errOut = "gst_buffer_extract short read";
            return PullResult::Error;
        }
        const uint8_t* src = m_impl->rawScratch.data();
        uint8_t* yDst = nv12.data();
        for (int row = 0; row < h; ++row) {
            std::memcpy(yDst + static_cast<size_t>(row) * static_cast<size_t>(w),
                        src + yOffset + static_cast<size_t>(row) * yStride,
                        static_cast<size_t>(w));
        }
        uint8_t* uvDst = nv12.data() + static_cast<size_t>(w) * static_cast<size_t>(h);
        for (int row = 0; row < h / 2; ++row) {
            std::memcpy(uvDst + static_cast<size_t>(row) * static_cast<size_t>(w),
                        src + uvOffset + static_cast<size_t>(row) * uvStride,
                        static_cast<size_t>(w));
        }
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
