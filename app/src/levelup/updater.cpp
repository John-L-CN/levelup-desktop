#include "levelup/updater.hpp"

#include "levelup/crypto_util.hpp"
#include "levelup/exit_guard.hpp"
#include "levelup/log.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <zlib.h>

#if !defined(_WIN32) && !defined(__SWITCH__)
#include <sys/wait.h>
#endif

#if defined(LEVELUP_HAS_ZSTD) || __has_include(<zstd.h>)
#define LEVELUP_UPDATER_WITH_ZSTD 1
#include <zstd.h>
#else
#define LEVELUP_UPDATER_WITH_ZSTD 0
#endif

#ifndef LEVELUP_NO_CURL
#include <curl/curl.h>
#endif

#ifdef __SWITCH__
#include <switch.h>
#ifndef LEVELUP_NO_RTC
#include "levelup/rtc_session.hpp"
#endif
#endif

#ifndef APP_VERSION
#define APP_VERSION "0.0.0"
#endif

namespace fs = std::filesystem;

namespace levelup::updater {
namespace {

constexpr const char* kPendingCleanupFilename = "pending_cleanup.json";
constexpr const char* kNroDirFilename = "nro_dir.txt";
constexpr const char* kOverrideUrlFilename = "update_url.txt";

bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool startsWithIgnoreCaseAscii(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) {
        return false;
    }
    return equalsIgnoreCaseAscii(s.substr(0, prefix.size()), prefix);
}

bool endsWithIgnoreCaseAscii(std::string_view s, std::string_view suffix) {
    if (s.size() < suffix.size()) {
        return false;
    }
    return equalsIgnoreCaseAscii(s.substr(s.size() - suffix.size()), suffix);
}

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string trimWhitespace(std::string_view s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) {
        ++b;
    }
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
        --e;
    }
    return std::string(s.substr(b, e - b));
}

bool isHex64(std::string_view s) {
    if (s.size() != 64) {
        return false;
    }
    for (unsigned char c : s) {
        if (!std::isxdigit(c)) {
            return false;
        }
    }
    return true;
}

bool isHttpUrl(std::string_view url) {
    return startsWithIgnoreCaseAscii(url, "https://") ||
           startsWithIgnoreCaseAscii(url, "http://");
}

uint32_t readU32Le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8U) |
           (static_cast<uint32_t>(p[2]) << 16U) |
           (static_cast<uint32_t>(p[3]) << 24U);
}

uint64_t readU64Le(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(p[i]) << (i * 8);
    }
    return v;
}

bool parseUintPart(const char*& p, int& outVal) {
    if (!std::isdigit(static_cast<unsigned char>(*p))) {
        return false;
    }
    long long val = 0;
    while (std::isdigit(static_cast<unsigned char>(*p))) {
        val = val * 10 + (*p - '0');
        if (val > INT_MAX / 2) {
            val = INT_MAX / 2;
        }
        ++p;
    }
    outVal = static_cast<int>(val);
    return true;
}

std::string stripQuotesAndNormalizeSlashes(std::string_view raw) {
    std::string s = trimWhitespace(raw);
    if (s.size() >= 2 &&
        ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        s = trimWhitespace(std::string_view(s).substr(1, s.size() - 2));
    }
    for (char& c : s) {
        if (c == '\\') {
            c = '/';
        }
    }
#ifdef __SWITCH__
    if (!s.empty() && s.front() == '/') {
        s = "sdmc:" + s;
    }
#endif
    return s;
}

std::string stripTrailingSlashes(std::string dir) {
    while (dir.size() > 1 && dir.back() == '/') {
        if (dir == "sdmc:/") {
            break;
        }
        if (dir.size() == 3 && std::isalpha(static_cast<unsigned char>(dir[0])) && dir[1] == ':') {
            break;
        }
        dir.pop_back();
    }
    if (dir == "sdmc:") {
        dir = "sdmc:/";
    }
    return dir;
}

std::string joinDirFile(std::string_view dir, std::string_view filename) {
    std::string d = stripTrailingSlashes(std::string(dir));
    if (d.empty()) {
        return std::string(filename);
    }
    if (d.back() == '/') {
        return d + std::string(filename);
    }
    return d + "/" + std::string(filename);
}

std::string basenameOf(std::string_view path) {
    const size_t slash = path.find_last_of("/\\");
    if (slash == std::string_view::npos) {
        return std::string(path);
    }
    return std::string(path.substr(slash + 1));
}

std::string dirnameOf(std::string_view path) {
    const size_t slash = path.find_last_of("/\\");
    if (slash == std::string_view::npos) {
        return {};
    }
    if (slash == 0) {
        return "/";
    }
    std::string dir(path.substr(0, slash));
    if (dir == "sdmc:") {
        return "sdmc:/";
    }
    return stripTrailingSlashes(std::move(dir));
}

std::string canonicalComparePath(std::string_view p) {
    std::string s = stripQuotesAndNormalizeSlashes(p);
    if (startsWithIgnoreCaseAscii(s, "sdmc:/")) {
        s = s.substr(5); // compare "/switch/..." uniformly
    }
    return toLowerAscii(s);
}

bool pathsEqualCi(std::string_view a, std::string_view b) {
    if (a.empty() || b.empty()) {
        return false;
    }
    return canonicalComparePath(a) == canonicalComparePath(b);
}

bool isLauncherBasename(std::string_view base) {
    return equalsIgnoreCaseAscii(base, "launcher.nro") ||
           equalsIgnoreCaseAscii(base, "levelup-launcher.nro");
}

bool readTextFile(const std::string& path, std::string& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }
    ifs.seekg(0, std::ios::end);
    const auto sz = ifs.tellg();
    if (sz < 0) {
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) {
        ifs.read(out.data(), sz);
    }
    return static_cast<bool>(ifs) || ifs.eof();
}

bool writeTextFileAtomic(const std::string& path, std::string_view content) {
    std::error_code ec;
    const std::string parent = dirnameOf(path);
    if (!parent.empty()) {
        fs::create_directories(parent, ec);
    }
    const std::string tmp = path + ".tmp";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        if (!content.empty()) {
            ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        }
        ofs.flush();
        if (!ofs) {
            ofs.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmp, path, ec);
    }
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

std::string insertSuffixBeforeExt(std::string_view filename, std::string_view suffix) {
    if (endsWithIgnoreCaseAscii(filename, ".nro")) {
        return std::string(filename.substr(0, filename.size() - 4)) + std::string(suffix) + ".nro";
    }
    return std::string(filename) + std::string(suffix);
}

#ifndef LEVELUP_NO_CURL
std::atomic<bool> g_updaterPreferInsecureTls{false};

bool isTlsError(CURLcode code) {
    return code == CURLE_PEER_FAILED_VERIFICATION ||
           code == CURLE_SSL_CACERT_BADFILE ||
           code == CURLE_SSL_CONNECT_ERROR;
}

struct ManifestCurlBuf {
    std::string data;
    size_t maxBytes = 1024 * 1024;
    bool overflow = false;
};

size_t manifestWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const size_t total = size * nmemb;
    auto* buf = static_cast<ManifestCurlBuf*>(userdata);
    if (!buf || total == 0) {
        return total;
    }
    if (buf->data.size() + total > buf->maxBytes) {
        buf->overflow = true;
        return 0;
    }
    buf->data.append(ptr, total);
    return total;
}

struct AbortProbeCtx {
    const std::atomic<bool>* cancelFlag = nullptr;
};

int manifestXferCb(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto* ctx = static_cast<const AbortProbeCtx*>(clientp);
    if (isExiting()) {
        return 1;
    }
    if (ctx && ctx->cancelFlag && ctx->cancelFlag->load()) {
        return 1;
    }
    return 0;
}

bool fetchUrlText(const std::string& url,
                  const std::atomic<bool>* cancelFlag,
                  std::string& outText,
                  std::string* errOut) {
    auto attempt = [&](bool insecureTls, CURLcode& outCode, long& outHttp, std::string& outErr) -> bool {
        CURL* curl = curl_easy_init();
        if (!curl) {
            outErr = "curl_easy_init failed";
            return false;
        }
        ManifestCurlBuf buf;
        AbortProbeCtx abortCtx{cancelFlag};
        const std::string ua = std::string("LevelUp-NX/") + APP_VERSION;

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, ua.c_str());
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, manifestXferCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &abortCtx);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, manifestWriteCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
        if (insecureTls) {
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        } else {
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        }

        outCode = curl_easy_perform(curl);
        outHttp = 0;
        if (outCode == CURLE_OK) {
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &outHttp);
        } else {
            outErr = buf.overflow ? "manifest exceeded 1 MiB" : curl_easy_strerror(outCode);
        }
        curl_easy_cleanup(curl);

        if (outCode != CURLE_OK) {
            return false;
        }
        if (outHttp != 200) {
            outErr = "HTTP " + std::to_string(outHttp);
            return false;
        }
        outText = std::move(buf.data);
        return true;
    };

    CURLcode code = CURLE_OK;
    long httpCode = 0;
    std::string err;
    const bool startInsecure = g_updaterPreferInsecureTls.load(std::memory_order_relaxed);
    if (attempt(startInsecure, code, httpCode, err)) {
        return true;
    }
    if (!startInsecure && isTlsError(code) && !isExiting() && !(cancelFlag && cancelFlag->load())) {
        g_updaterPreferInsecureTls.store(true, std::memory_order_relaxed);
        logWarn("[Updater] TLS verify failed for " + url + " (" + err + "), retrying insecure fallback");
        if (attempt(true, code, httpCode, err)) {
            return true;
        }
    }
    if (errOut) {
        *errOut = err;
    }
    return false;
}

struct MirrorDownloadCtx {
    CURL* curl = nullptr;
    StreamDecoderWriter* writer = nullptr;
    const std::atomic<bool>* cancelFlag = nullptr;
    const ProgressCallback* progressCb = nullptr;
    size_t mirrorIndex = 0;
    size_t mirrorCount = 0;
    std::string mirrorName;
    uint64_t expectedDownloadSize = 0;

    bool checkedHttpStatus = false;
    long httpError = 0;
    std::string writerError;

    uint64_t lastReportedDl = 0;
    std::chrono::steady_clock::time_point lastReportTime{};
    std::chrono::steady_clock::time_point startTime{};
    double smoothedSpeed = 0.0;
};

size_t mirrorWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const size_t total = size * nmemb;
    auto* ctx = static_cast<MirrorDownloadCtx*>(userdata);
    if (!ctx || !ctx->writer || total == 0) {
        return total;
    }
    if (!ctx->checkedHttpStatus) {
        long code = 0;
        curl_easy_getinfo(ctx->curl, CURLINFO_RESPONSE_CODE, &code);
        if (code >= 400) {
            ctx->httpError = code;
            return 0;
        }
        if (code >= 300 && code < 400) {
            // Skip intermediate redirect bodies when CURLOPT_FOLLOWLOCATION=1.
            return total;
        }
        if (code == 200) {
            ctx->checkedHttpStatus = true;
        } else if (code > 0) {
            ctx->httpError = code;
            return 0;
        }
    }
    if (!ctx->writer->writeCompressed(reinterpret_cast<const uint8_t*>(ptr), total, &ctx->writerError)) {
        return 0;
    }
    return total;
}

int mirrorXferCb(void* clientp,
                 curl_off_t dltotal,
                 curl_off_t dlnow,
                 curl_off_t,
                 curl_off_t) {
    auto* ctx = static_cast<MirrorDownloadCtx*>(clientp);
    if (!ctx) {
        return 0;
    }
    if (isExiting() || (ctx->cancelFlag && ctx->cancelFlag->load())) {
        return 1;
    }
    if (!ctx->progressCb || !(*ctx->progressCb)) {
        return 0;
    }

    const auto now = std::chrono::steady_clock::now();
    if (ctx->startTime.time_since_epoch().count() == 0) {
        ctx->startTime = now;
        ctx->lastReportTime = now;
    }
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - ctx->lastReportTime).count();
    const uint64_t dlU64 = dlnow > 0 ? static_cast<uint64_t>(dlnow) : 0;
    const uint64_t totalU64 =
        dltotal > 0 ? static_cast<uint64_t>(dltotal) : ctx->expectedDownloadSize;
    if (elapsedMs < 100 && (totalU64 == 0 || dlU64 < totalU64)) {
        return 0;
    }

    if (elapsedMs > 0) {
        const double instSpeed =
            static_cast<double>(dlU64 >= ctx->lastReportedDl ? (dlU64 - ctx->lastReportedDl) : 0) /
            (static_cast<double>(elapsedMs) / 1000.0);
        if (ctx->smoothedSpeed <= 0.0) {
            ctx->smoothedSpeed = instSpeed;
        } else {
            ctx->smoothedSpeed = ctx->smoothedSpeed * 0.7 + instSpeed * 0.3;
        }
    }
    ctx->lastReportedDl = dlU64;
    ctx->lastReportTime = now;

    DownloadProgress prog;
    prog.stage = "downloading";
    prog.mirrorIndex = ctx->mirrorIndex;
    prog.mirrorCount = ctx->mirrorCount;
    prog.mirrorName = ctx->mirrorName;
    prog.downloadedBytes = dlU64;
    prog.totalBytes = totalU64;
    prog.speedBytesPerSec = ctx->smoothedSpeed;
    (*ctx->progressCb)(prog);
    return 0;
}

bool downloadMirrorToStaging(const UpdateMirror& mirror,
                             size_t mirrorIdx,
                             size_t mirrorCount,
                             const std::string& stagingPath,
                             const ProgressCallback& progressCb,
                             const std::atomic<bool>* cancelFlag,
                             uint64_t& outWrittenBytes,
                             std::string& outSha256Hex,
                             std::string* errOut) {
    Encoding enc = Encoding::Raw;
    if (!parseEncoding(mirror.encoding, enc)) {
        if (errOut) {
            *errOut = "unsupported mirror encoding: " + mirror.encoding;
        }
        return false;
    }

    auto runAttempt = [&](bool insecureTls, CURLcode& outCode, std::string& outErr) -> bool {
        StreamDecoderWriter writer;
        if (!writer.open(stagingPath, enc, &outErr)) {
            return false;
        }

        CURL* curl = curl_easy_init();
        if (!curl) {
            writer.abortAndRemove();
            outErr = "curl_easy_init failed";
            return false;
        }

        MirrorDownloadCtx ctx;
        ctx.curl = curl;
        ctx.writer = &writer;
        ctx.cancelFlag = cancelFlag;
        ctx.progressCb = &progressCb;
        ctx.mirrorIndex = mirrorIdx;
        ctx.mirrorCount = mirrorCount;
        ctx.mirrorName = mirror.name;
        ctx.expectedDownloadSize = mirror.downloadSize;
        ctx.startTime = std::chrono::steady_clock::now();
        ctx.lastReportTime = ctx.startTime;

        const std::string ua = std::string("LevelUp-NX/") + APP_VERSION;
        curl_easy_setopt(curl, CURLOPT_URL, mirror.url.c_str());
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 10240L); // < 10 KB/s for 15s -> failover
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 15L);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, ua.c_str());
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, mirrorXferCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, mirrorWriteCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
        if (insecureTls) {
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        } else {
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        }

        outCode = curl_easy_perform(curl);
        long finalHttp = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &finalHttp);
        curl_easy_cleanup(curl);

        if (outCode != CURLE_OK) {
            writer.abortAndRemove();
            if (ctx.httpError > 0) {
                outErr = "HTTP " + std::to_string(ctx.httpError);
            } else if (!ctx.writerError.empty()) {
                outErr = ctx.writerError;
            } else if (outCode == CURLE_ABORTED_BY_CALLBACK) {
                outErr = "cancelled";
            } else {
                outErr = curl_easy_strerror(outCode);
            }
            return false;
        }
        if (finalHttp != 200) {
            writer.abortAndRemove();
            outErr = "HTTP " + std::to_string(finalHttp);
            return false;
        }
        if (!writer.finish(outWrittenBytes, outSha256Hex, &outErr)) {
            writer.abortAndRemove();
            return false;
        }
        return true;
    };

    CURLcode code = CURLE_OK;
    std::string err;
    const bool startInsecure = g_updaterPreferInsecureTls.load(std::memory_order_relaxed);
    if (runAttempt(startInsecure, code, err)) {
        return true;
    }
    if (!startInsecure && isTlsError(code) && !isExiting() && !(cancelFlag && cancelFlag->load())) {
        g_updaterPreferInsecureTls.store(true, std::memory_order_relaxed);
        logWarn("[Updater] TLS verify failed for " + mirror.url + " (" + err + "), retrying insecure fallback");
        if (runAttempt(true, code, err)) {
            return true;
        }
    }
    if (errOut) {
        *errOut = err;
    }
    return false;
}
#endif // !LEVELUP_NO_CURL

} // namespace

bool parseSemVer(std::string_view text, SemVer& out) {
    out = SemVer{};
    std::string s(text);
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(s[i]);
        if (!std::isdigit(ch)) {
            continue;
        }
        if (i > 0 && std::isdigit(static_cast<unsigned char>(s[i - 1]))) {
            continue;
        }
        if (i >= 2 && s[i - 1] == '.' && std::isdigit(static_cast<unsigned char>(s[i - 2]))) {
            continue;
        }
        const char* p = s.c_str() + i;
        int maj = 0;
        int min = 0;
        int pat = 0;
        if (!parseUintPart(p, maj) || *p != '.') {
            continue;
        }
        ++p;
        if (!parseUintPart(p, min) || *p != '.') {
            continue;
        }
        ++p;
        if (!parseUintPart(p, pat)) {
            continue;
        }
        // Reject 4-segment numeric versions like 1.2.3.4 while allowing ".nro".
        if (*p == '.' && std::isdigit(static_cast<unsigned char>(p[1]))) {
            continue;
        }
        out.major = maj;
        out.minor = min;
        out.patch = pat;
        out.valid = true;
        return true;
    }
    return false;
}

int compareSemVer(const SemVer& a, const SemVer& b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return 0;
}

bool isNewerVersion(std::string_view remoteVer, std::string_view currentVer) {
    SemVer r;
    SemVer c;
    if (!parseSemVer(remoteVer, r) || !parseSemVer(currentVer, c)) {
        return false;
    }
    return compareSemVer(r, c) > 0;
}

bool zstdSupported() {
    return LEVELUP_UPDATER_WITH_ZSTD != 0;
}

bool isSupportedEncoding(std::string_view enc) {
    if (enc.empty() || equalsIgnoreCaseAscii(enc, "raw") || equalsIgnoreCaseAscii(enc, "gzip")) {
        return true;
    }
    if (equalsIgnoreCaseAscii(enc, "zstd")) {
        return zstdSupported();
    }
    return false;
}

bool parseEncoding(std::string_view enc, Encoding& out) {
    if (enc.empty() || equalsIgnoreCaseAscii(enc, "raw")) {
        out = Encoding::Raw;
        return true;
    }
    if (equalsIgnoreCaseAscii(enc, "gzip")) {
        out = Encoding::Gzip;
        return true;
    }
    if (equalsIgnoreCaseAscii(enc, "zstd") && zstdSupported()) {
        out = Encoding::Zstd;
        return true;
    }
    return false;
}

std::vector<std::string> defaultManifestUrls() {
    return {
        "https://levelup.niujuyan.de5.net/update.json",
        "https://gh-proxy.com/https://raw.githubusercontent.com/John-L-CN/levelup-switch/main/update.json",
        "https://cdn.jsdelivr.net/gh/John-L-CN/levelup-switch@main/update.json",
        "https://raw.githubusercontent.com/John-L-CN/levelup-switch/main/update.json",
    };
}

std::vector<std::string> resolveManifestUrls(std::string_view dataDir) {
    std::vector<std::string> urls = defaultManifestUrls();
    if (!dataDir.empty()) {
        std::string raw;
        const std::string overridePath = joinDirFile(dataDir, kOverrideUrlFilename);
        if (readTextFile(overridePath, raw)) {
            size_t pos = 0;
            while (pos < raw.size()) {
                size_t nl = raw.find_first_of("\r\n", pos);
                if (nl == std::string::npos) {
                    nl = raw.size();
                }
                const std::string line = trimWhitespace(std::string_view(raw).substr(pos, nl - pos));
                pos = nl + 1;
                if (line.empty() || line[0] == '#') {
                    continue;
                }
                if (isHttpUrl(line)) {
                    auto it = std::find(urls.begin(), urls.end(), line);
                    if (it != urls.end()) {
                        urls.erase(it);
                    }
                    urls.insert(urls.begin(), line);
                }
                break;
            }
        }
    }
    return urls;
}

std::string sanitizeUpdateFilename(std::string_view candidate, std::string_view fallbackVersion) {
    const std::string trimmed = trimWhitespace(candidate);
    bool valid = !trimmed.empty() && trimmed.front() != '.' && trimmed.size() <= 128 &&
                 endsWithIgnoreCaseAscii(trimmed, ".nro") && !isLauncherBasename(trimmed);
    if (valid) {
        if (trimmed.find('/') != std::string::npos || trimmed.find('\\') != std::string::npos ||
            trimmed.find("..") != std::string::npos || trimmed.find(':') != std::string::npos) {
            valid = false;
        }
        for (unsigned char c : trimmed) {
            if (c < 0x20U) {
                valid = false;
                break;
            }
        }
    }
    if (valid) {
        return trimmed;
    }

    SemVer sv;
    if (parseSemVer(fallbackVersion, sv)) {
        return "LevelUp-NX-v" + sv.str() + ".nro";
    }
    return "LevelUp-NX-update.nro";
}

bool parseUpdateManifest(std::string_view rawJson, UpdateManifest& out, std::string* errOut) {
    out = UpdateManifest{};
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(rawJson.begin(), rawJson.end());
    } catch (const std::exception& e) {
        if (errOut) {
            *errOut = std::string("manifest JSON parse failed: ") + e.what();
        }
        return false;
    }
    if (!j.is_object()) {
        if (errOut) {
            *errOut = "manifest JSON is not an object";
        }
        return false;
    }

    const std::string rawVersion = j.value("version", "");
    SemVer sv;
    if (!parseSemVer(rawVersion, sv)) {
        if (errOut) {
            *errOut = "invalid manifest version";
        }
        return false;
    }
    out.version = sv.str();
    out.tag = trimWhitespace(j.value("tag", ""));
    if (out.tag.empty()) {
        out.tag = "v" + out.version;
    }

    const std::string sha = trimWhitespace(j.value("sha256", ""));
    if (!isHex64(sha)) {
        if (errOut) {
            *errOut = "invalid or missing manifest sha256";
        }
        return false;
    }
    out.sha256 = toLowerAscii(sha);

    if (j.contains("size") && j["size"].is_number_unsigned()) {
        out.size = j["size"].get<uint64_t>();
    } else if (j.contains("size") && j["size"].is_number_integer() && j["size"].get<int64_t>() >= 0) {
        out.size = static_cast<uint64_t>(j["size"].get<int64_t>());
    }
    if (out.size > kMaxDecompressedNroBytes) {
        if (errOut) {
            *errOut = "manifest size exceeds safety limit";
        }
        return false;
    }

    out.filename = sanitizeUpdateFilename(j.value("filename", ""), out.version);
    out.publishedAt = j.value("published_at", "");
    out.changelog = j.value("changelog", "");

    if (!j.contains("mirrors") || !j["mirrors"].is_array()) {
        if (errOut) {
            *errOut = "missing mirrors array";
        }
        return false;
    }

    for (const auto& item : j["mirrors"]) {
        if (!item.is_object()) {
            continue;
        }
        const std::string url = trimWhitespace(item.value("url", ""));
        if (!isHttpUrl(url)) {
            continue;
        }
        std::string enc = toLowerAscii(trimWhitespace(item.value("encoding", "raw")));
        if (enc.empty()) {
            enc = "raw";
        }
        if (!isSupportedEncoding(enc)) {
            continue;
        }
        UpdateMirror m;
        m.name = trimWhitespace(item.value("name", ""));
        if (m.name.empty()) {
            m.name = "镜像节点 " + std::to_string(out.mirrors.size() + 1);
        }
        m.url = url;
        m.encoding = enc;
        if (item.contains("download_size") && item["download_size"].is_number_unsigned()) {
            m.downloadSize = item["download_size"].get<uint64_t>();
        } else if (item.contains("download_size") && item["download_size"].is_number_integer() &&
                   item["download_size"].get<int64_t>() >= 0) {
            m.downloadSize = static_cast<uint64_t>(item["download_size"].get<int64_t>());
        } else if (enc == "raw") {
            m.downloadSize = out.size;
        }
        out.mirrors.push_back(std::move(m));
    }

    if (out.mirrors.empty()) {
        if (errOut) {
            *errOut = "no usable download mirror in manifest";
        }
        return false;
    }
    return true;
}

InstallPlan resolveInstallPlan(std::string_view launchPath,
                               std::string_view targetFilename,
                               std::string_view fallbackDir) {
    InstallPlan plan;
    const std::string cleanFallback =
        fallbackDir.empty() ? std::string(kDefaultFallbackInstallDir)
                            : stripTrailingSlashes(stripQuotesAndNormalizeSlashes(fallbackDir));
    const std::string normLaunch = stripQuotesAndNormalizeSlashes(launchPath);
    const std::string launchBase = basenameOf(normLaunch);

    if (!normLaunch.empty() && !isLauncherBasename(launchBase) &&
        endsWithIgnoreCaseAscii(launchBase, ".nro")) {
        plan.currentNroPath = normLaunch;
        const std::string parent = dirnameOf(normLaunch);
        plan.installDir = parent.empty() ? cleanFallback : parent;
    } else {
        plan.installDir = cleanFallback;
    }

    std::string safeName = sanitizeUpdateFilename(targetFilename, "");
    plan.targetNroPath = joinDirFile(plan.installDir, safeName);

    if (!plan.currentNroPath.empty() && pathsEqualCi(plan.targetNroPath, plan.currentNroPath)) {
        safeName = insertSuffixBeforeExt(safeName, "-update");
        plan.targetNroPath = joinDirFile(plan.installDir, safeName);
        plan.renamedToAvoidRunningOverwrite = true;
    }

    plan.stagingPartPath = joinDirFile(plan.installDir, "." + safeName + ".part");
    return plan;
}

bool inspectNroFile(const std::string& path, NroVerifyInfo& out, std::string* errOut) {
    out = NroVerifyInfo{};
    std::error_code ec;
    const uint64_t fileSize = fs::file_size(path, ec);
    if (ec || fileSize < 0x80) {
        if (errOut) {
            *errOut = "NRO file too small or unreadable";
        }
        return false;
    }
    out.fileSize = fileSize;

    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        if (errOut) {
            *errOut = "failed to open NRO file";
        }
        return false;
    }

    std::array<uint8_t, 0x20> hdr{};
    if (std::fread(hdr.data(), 1, hdr.size(), f) != hdr.size()) {
        std::fclose(f);
        if (errOut) {
            *errOut = "failed to read NRO header";
        }
        return false;
    }
    if (std::memcmp(hdr.data() + 0x10, "NRO0", 4) != 0) {
        std::fclose(f);
        if (errOut) {
            *errOut = "invalid NRO0 magic";
        }
        return false;
    }
    const uint32_t nroSize = readU32Le(hdr.data() + 0x18);
    if (nroSize < 0x80 || static_cast<uint64_t>(nroSize) > fileSize) {
        std::fclose(f);
        if (errOut) {
            *errOut = "invalid NRO size field";
        }
        return false;
    }
    out.validMagic = true;
    out.nroSize = nroSize;

    if (static_cast<uint64_t>(nroSize) + 0x28ULL <= fileSize &&
        std::fseek(f, static_cast<long>(nroSize), SEEK_SET) == 0) {
        std::array<uint8_t, 0x28> aset{};
        if (std::fread(aset.data(), 1, aset.size(), f) == aset.size() &&
            std::memcmp(aset.data(), "ASET", 4) == 0) {
            const uint64_t nacpOffset = readU64Le(aset.data() + 0x18);
            const uint64_t nacpSize = readU64Le(aset.data() + 0x20);
            if (nacpSize >= 0x3070ULL && nacpOffset <= fileSize - nroSize - 0x3070ULL) {
                const uint64_t verPos = static_cast<uint64_t>(nroSize) + nacpOffset + 0x3060ULL;
                if (verPos <= static_cast<uint64_t>(LONG_MAX) &&
                    std::fseek(f, static_cast<long>(verPos), SEEK_SET) == 0) {
                    std::array<char, 16> rawVer{};
                    if (std::fread(rawVer.data(), 1, rawVer.size(), f) == rawVer.size()) {
                        size_t len = 0;
                        while (len < rawVer.size() && rawVer[len] != '\0') {
                            ++len;
                        }
                        while (len > 0 && std::isspace(static_cast<unsigned char>(rawVer[len - 1]))) {
                            --len;
                        }
                        if (len > 0) {
                            out.hasNacpVersion = true;
                            out.nacpVersion.assign(rawVer.data(), len);
                        }
                    }
                }
            }
        }
    }

    std::fclose(f);
    return true;
}

struct StreamDecoderWriter::Impl {
    std::FILE* file = nullptr;
    Sha256 sha256;
    std::array<uint8_t, 65536> outBuf{};

    bool zStreamInit = false;
    z_stream zs{};
    bool gzipEnded = false;

#if LEVELUP_UPDATER_WITH_ZSTD
    ZSTD_DStream* zstd = nullptr;
    bool zstdFrameCompleted = false;
#endif
};

StreamDecoderWriter::~StreamDecoderWriter() {
    if (m_opened && !m_finished) {
        abortAndRemove();
    } else {
        closeResources();
    }
}

void StreamDecoderWriter::closeResources() {
    if (!m_impl) {
        return;
    }
    if (m_impl->file) {
        std::fclose(m_impl->file);
        m_impl->file = nullptr;
    }
    if (m_impl->zStreamInit) {
        inflateEnd(&m_impl->zs);
        m_impl->zStreamInit = false;
    }
#if LEVELUP_UPDATER_WITH_ZSTD
    if (m_impl->zstd) {
        ZSTD_freeDStream(m_impl->zstd);
        m_impl->zstd = nullptr;
    }
#endif
    delete m_impl;
    m_impl = nullptr;
}

bool StreamDecoderWriter::open(const std::string& stagingPath, Encoding enc, std::string* errOut) {
    abortAndRemove();

    if (enc == Encoding::Zstd && !zstdSupported()) {
        if (errOut) {
            *errOut = "zstd decompression not compiled in";
        }
        return false;
    }

    std::error_code ec;
    const std::string parent = dirnameOf(stagingPath);
    if (!parent.empty()) {
        fs::create_directories(parent, ec);
    }

    m_impl = new Impl();
    m_path = stagingPath;
    m_encoding = enc;
    m_writtenBytes = 0;
    m_finished = false;

    m_impl->file = std::fopen(stagingPath.c_str(), "wb");
    if (!m_impl->file) {
        if (errOut) {
            *errOut = "failed to open staging file: " + stagingPath;
        }
        closeResources();
        return false;
    }

    if (enc == Encoding::Gzip) {
        if (inflateInit2(&m_impl->zs, 16 + MAX_WBITS) != Z_OK) {
            if (errOut) {
                *errOut = "zlib inflateInit2 failed";
            }
            abortAndRemove();
            return false;
        }
        m_impl->zStreamInit = true;
    }
#if LEVELUP_UPDATER_WITH_ZSTD
    else if (enc == Encoding::Zstd) {
        m_impl->zstd = ZSTD_createDStream();
        if (!m_impl->zstd) {
            if (errOut) {
                *errOut = "ZSTD_createDStream failed";
            }
            abortAndRemove();
            return false;
        }
        const size_t rc = ZSTD_initDStream(m_impl->zstd);
        if (ZSTD_isError(rc)) {
            if (errOut) {
                *errOut = std::string("ZSTD_initDStream failed: ") + ZSTD_getErrorName(rc);
            }
            abortAndRemove();
            return false;
        }
    }
#endif

    m_opened = true;
    return true;
}

bool StreamDecoderWriter::writeDecompressedChunk(const uint8_t* data,
                                                 size_t len,
                                                 std::string* errOut) {
    if (len == 0) {
        return true;
    }
    if (m_writtenBytes + len > kMaxDecompressedNroBytes) {
        if (errOut) {
            *errOut = "decompressed NRO exceeds size limit";
        }
        return false;
    }
    const size_t written = std::fwrite(data, 1, len, m_impl->file);
    if (written != len) {
        if (errOut) {
            *errOut = "failed writing staged file";
        }
        return false;
    }
    m_impl->sha256.update(data, len);
    m_writtenBytes += len;
    return true;
}

bool StreamDecoderWriter::writeCompressed(const uint8_t* data, size_t len, std::string* errOut) {
    if (!m_opened || m_finished || !m_impl || !m_impl->file) {
        if (errOut) {
            *errOut = "writer not opened";
        }
        return false;
    }
    if (!data || len == 0) {
        return true;
    }

    if (m_encoding == Encoding::Raw) {
        return writeDecompressedChunk(data, len, errOut);
    }

    if (m_encoding == Encoding::Gzip) {
        size_t offset = 0;
        while (offset < len) {
            const size_t slice = std::min<size_t>(len - offset, 1024U * 1024U);
            m_impl->zs.next_in = const_cast<Bytef*>(data + offset);
            m_impl->zs.avail_in = static_cast<uInt>(slice);
            offset += slice;

            while (m_impl->zs.avail_in > 0) {
                if (m_impl->gzipEnded) {
                    if (errOut) {
                        *errOut = "unexpected trailing bytes after gzip stream end";
                    }
                    return false;
                }
                m_impl->zs.next_out = m_impl->outBuf.data();
                m_impl->zs.avail_out = static_cast<uInt>(m_impl->outBuf.size());
                const int rc = inflate(&m_impl->zs, Z_NO_FLUSH);
                if (rc != Z_OK && rc != Z_STREAM_END) {
                    if (errOut) {
                        *errOut = std::string("gzip inflate error: ") +
                                  (m_impl->zs.msg ? m_impl->zs.msg : std::to_string(rc));
                    }
                    return false;
                }
                const size_t produced = m_impl->outBuf.size() - m_impl->zs.avail_out;
                if (!writeDecompressedChunk(m_impl->outBuf.data(), produced, errOut)) {
                    return false;
                }
                if (rc == Z_STREAM_END) {
                    m_impl->gzipEnded = true;
                    break;
                }
            }
        }
        return true;
    }

#if LEVELUP_UPDATER_WITH_ZSTD
    if (m_encoding == Encoding::Zstd) {
        ZSTD_inBuffer inBuf{data, len, 0};
        while (true) {
            ZSTD_outBuffer outBuf{m_impl->outBuf.data(), m_impl->outBuf.size(), 0};
            const size_t ret = ZSTD_decompressStream(m_impl->zstd, &outBuf, &inBuf);
            if (ZSTD_isError(ret)) {
                if (errOut) {
                    *errOut = std::string("zstd decompress error: ") + ZSTD_getErrorName(ret);
                }
                return false;
            }
            if (outBuf.pos > 0 &&
                !writeDecompressedChunk(m_impl->outBuf.data(), outBuf.pos, errOut)) {
                return false;
            }
            m_impl->zstdFrameCompleted = (ret == 0);
            if (inBuf.pos >= inBuf.size && outBuf.pos < outBuf.size) {
                break;
            }
        }
        return true;
    }
#endif

    if (errOut) {
        *errOut = "unsupported encoding";
    }
    return false;
}

bool StreamDecoderWriter::finish(uint64_t& outBytesWritten,
                                 std::string& outSha256Hex,
                                 std::string* errOut) {
    if (!m_opened || m_finished || !m_impl || !m_impl->file) {
        if (errOut) {
            *errOut = "writer not opened";
        }
        return false;
    }

    if (m_encoding == Encoding::Gzip && !m_impl->gzipEnded) {
        if (errOut) {
            *errOut = "truncated gzip stream";
        }
        return false;
    }
#if LEVELUP_UPDATER_WITH_ZSTD
    if (m_encoding == Encoding::Zstd && !m_impl->zstdFrameCompleted) {
        if (errOut) {
            *errOut = "truncated zstd stream";
        }
        return false;
    }
#endif
    if (m_writtenBytes == 0) {
        if (errOut) {
            *errOut = "empty payload";
        }
        return false;
    }

    if (std::fflush(m_impl->file) != 0) {
        if (errOut) {
            *errOut = "failed flushing staged file";
        }
        return false;
    }

    outBytesWritten = m_writtenBytes;
    outSha256Hex = m_impl->sha256.finishHexLower();
    m_finished = true;
    m_opened = false;
    closeResources();
    return true;
}

void StreamDecoderWriter::abortAndRemove() {
    closeResources();
    if (!m_path.empty()) {
        std::error_code ec;
        fs::remove(m_path, ec);
    }
    m_opened = false;
    m_finished = false;
}

bool verifyStagedNro(const std::string& stagingPath,
                     std::string_view expectedSha256Hex,
                     std::string_view actualSha256Hex,
                     uint64_t expectedSize,
                     std::string_view expectedVersion,
                     std::string* errOut) {
    if (!isHex64(expectedSha256Hex) || !equalsIgnoreCaseAscii(expectedSha256Hex, actualSha256Hex)) {
        if (errOut) {
            *errOut = "SHA-256 校验失败";
        }
        return false;
    }

    NroVerifyInfo info;
    if (!inspectNroFile(stagingPath, info, errOut)) {
        return false;
    }

    if (expectedSize > 0 && info.fileSize != expectedSize) {
        if (errOut) {
            *errOut = "文件大小校验失败";
        }
        return false;
    }

    if (info.hasNacpVersion && !expectedVersion.empty()) {
        SemVer actualSv;
        SemVer expectedSv;
        if (parseSemVer(info.nacpVersion, actualSv) && parseSemVer(expectedVersion, expectedSv) &&
            compareSemVer(actualSv, expectedSv) != 0) {
            if (errOut) {
                *errOut = "NRO 内置版本号 (" + actualSv.str() + ") 与清单 (" +
                          expectedSv.str() + ") 不一致";
            }
            return false;
        }
    }

    return true;
}

bool commitStagedNro(const InstallPlan& plan,
                     std::string_view currentVersion,
                     std::string_view newVersion,
                     std::string_view dataDir,
                     std::string* errOut) {
    if (!plan.currentNroPath.empty() && pathsEqualCi(plan.targetNroPath, plan.currentNroPath)) {
        if (errOut) {
            *errOut = "refusing to overwrite currently running NRO";
        }
        return false;
    }

    std::error_code ec;
    fs::create_directories(plan.installDir, ec);
    if (ec) {
        if (errOut) {
            *errOut = "failed creating install directory: " + ec.message();
        }
        return false;
    }

    fs::rename(plan.stagingPartPath, plan.targetNroPath, ec);
    if (ec) {
        fs::remove(plan.targetNroPath, ec);
        ec.clear();
        fs::rename(plan.stagingPartPath, plan.targetNroPath, ec);
    }
    if (ec) {
        if (errOut) {
            *errOut = "failed moving staged NRO into place: " + ec.message();
        }
        return false;
    }

    if (!dataDir.empty()) {
        const std::string nroDirFile = joinDirFile(dataDir, kNroDirFilename);
        writeTextFileAtomic(nroDirFile, plan.installDir + "\n");

        if (!plan.currentNroPath.empty() && !pathsEqualCi(plan.currentNroPath, plan.targetNroPath)) {
            const nlohmann::json pending = {
                {"old_nro_path", plan.currentNroPath},
                {"old_version", std::string(currentVersion)},
                {"new_nro_path", plan.targetNroPath},
                {"new_version", std::string(newVersion)},
            };
            const std::string cleanupFile = joinDirFile(dataDir, kPendingCleanupFilename);
            writeTextFileAtomic(cleanupFile, pending.dump(2));
        }
    }

    return true;
}

void cleanupPreviousVersionOnStartup(std::string_view launchPath,
                                     std::string_view currentVersion,
                                     std::string_view dataDir) {
    if (dataDir.empty()) {
        return;
    }

    const std::string normLaunch = stripQuotesAndNormalizeSlashes(launchPath);
    const std::string cleanupFile = joinDirFile(dataDir, kPendingCleanupFilename);

    std::string raw;
    if (readTextFile(cleanupFile, raw) && !raw.empty()) {
        std::error_code ec;
        bool removeMarker = false;
        try {
            const auto j = nlohmann::json::parse(raw);
            if (j.is_object()) {
                const std::string oldPath = stripQuotesAndNormalizeSlashes(j.value("old_nro_path", ""));
                const std::string oldVer = j.value("old_version", "");
                const std::string oldBase = basenameOf(oldPath);

                if (oldPath.empty() || !endsWithIgnoreCaseAscii(oldBase, ".nro") ||
                    isLauncherBasename(oldBase)) {
                    removeMarker = true;
                } else if (!fs::exists(oldPath, ec)) {
                    removeMarker = true;
                } else if (!normLaunch.empty() && pathsEqualCi(oldPath, normLaunch)) {
                    logInfo("[Updater] still running old NRO (" + oldPath + "), deferring cleanup");
                } else if (!isNewerVersion(currentVersion, oldVer)) {
                    logWarn("[Updater] current version (" + std::string(currentVersion) +
                            ") is not newer than pending old (" + oldVer + "), keeping " + oldPath);
                } else {
                    NroVerifyInfo oldInfo;
                    if (inspectNroFile(oldPath, oldInfo) && oldInfo.hasNacpVersion &&
                        !isNewerVersion(currentVersion, oldInfo.nacpVersion)) {
                        logWarn("[Updater] file NACP version (" + oldInfo.nacpVersion +
                                ") is not older than running (" + std::string(currentVersion) +
                                "), skipping delete of " + oldPath);
                    } else {
                        if (fs::remove(oldPath, ec) && !ec) {
                            logInfo("[Updater] cleaned up previous NRO: " + oldPath);
                            removeMarker = true;
                        } else {
                            logWarn("[Updater] failed removing previous NRO " + oldPath + ": " +
                                    ec.message());
                        }
                    }
                }
            } else {
                removeMarker = true;
            }
        } catch (const std::exception& e) {
            logWarn(std::string("[Updater] pending_cleanup.json parse error: ") + e.what());
            removeMarker = true;
        }
        if (removeMarker) {
            fs::remove(cleanupFile, ec);
        }
    }

    // Remove any leftover hidden .*.nro.part staging files in the install directory.
    std::string scanDir = dirnameOf(normLaunch);
    if (scanDir.empty() || isLauncherBasename(basenameOf(normLaunch))) {
        std::string savedDir;
        if (readTextFile(joinDirFile(dataDir, kNroDirFilename), savedDir)) {
            scanDir = stripTrailingSlashes(stripQuotesAndNormalizeSlashes(savedDir));
        }
    }
    if (!scanDir.empty()) {
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(scanDir, ec)) {
            if (ec) {
                break;
            }
            const std::string name = entry.path().filename().string();
            if (!name.empty() && name.front() == '.' && endsWithIgnoreCaseAscii(name, ".nro.part")) {
                std::error_code rmEc;
                fs::remove(entry.path(), rmEc);
            }
        }
    }
}

bool checkForUpdate(std::string_view currentVersion,
                    UpdateManifest& outManifest,
                    bool& outHasUpdate,
                    std::string* errOut,
                    std::string_view dataDir,
                    const std::atomic<bool>* cancelFlag) {
    outManifest = UpdateManifest{};
    outHasUpdate = false;

#ifdef LEVELUP_NO_CURL
    (void)currentVersion;
    (void)dataDir;
    (void)cancelFlag;
    if (errOut) {
        *errOut = "curl disabled in host test build";
    }
    return false;
#else
    const auto urls = resolveManifestUrls(dataDir);
    std::string lastErr = "no manifest URLs configured";
    for (const auto& url : urls) {
        if (isExiting() || (cancelFlag && cancelFlag->load())) {
            if (errOut) {
                *errOut = "cancelled";
            }
            return false;
        }
        std::string rawJson;
        std::string fetchErr;
        if (!fetchUrlText(url, cancelFlag, rawJson, &fetchErr)) {
            logWarn("[Updater] manifest fetch failed (" + url + "): " + fetchErr);
            lastErr = fetchErr;
            continue;
        }
        UpdateManifest parsed;
        std::string parseErr;
        if (!parseUpdateManifest(rawJson, parsed, &parseErr)) {
            logWarn("[Updater] manifest parse failed (" + url + "): " + parseErr);
            lastErr = parseErr;
            continue;
        }
        parsed.sourceManifestUrl = url;
        outManifest = std::move(parsed);
        outHasUpdate = isNewerVersion(outManifest.version, currentVersion);
        logInfo("[Updater] checked " + url + " -> remote=" + outManifest.version +
                " current=" + std::string(currentVersion) +
                (outHasUpdate ? " (update available)" : " (up to date)"));
        return true;
    }

    if (errOut) {
        *errOut = lastErr;
    }
    return false;
#endif
}

bool downloadAndInstallUpdate(const UpdateManifest& manifest,
                              std::string_view launchPath,
                              std::string_view currentVersion,
                              const ProgressCallback& progressCb,
                              const std::atomic<bool>* cancelFlag,
                              std::string& outInstalledPath,
                              std::string* errOut,
                              std::string_view dataDir) {
    outInstalledPath.clear();
#ifdef LEVELUP_NO_CURL
    (void)manifest;
    (void)launchPath;
    (void)currentVersion;
    (void)progressCb;
    (void)cancelFlag;
    (void)dataDir;
    if (errOut) {
        *errOut = "curl disabled in host test build";
    }
    return false;
#else
    if (manifest.mirrors.empty()) {
        if (errOut) {
            *errOut = "no available download mirrors";
        }
        return false;
    }

    const InstallPlan plan = resolveInstallPlan(launchPath, manifest.filename);
    std::string lastErr = "all mirrors failed";

    for (size_t idx = 0; idx < manifest.mirrors.size(); ++idx) {
        if (isExiting() || (cancelFlag && cancelFlag->load())) {
            lastErr = "已取消下载";
            break;
        }
        const auto& mirror = manifest.mirrors[idx];
        if (progressCb) {
            DownloadProgress p;
            p.stage = "connecting";
            p.mirrorIndex = idx;
            p.mirrorCount = manifest.mirrors.size();
            p.mirrorName = mirror.name;
            p.totalBytes = mirror.downloadSize;
            progressCb(p);
        }

        uint64_t writtenBytes = 0;
        std::string shaHex;
        std::string mirrorErr;
        logInfo("[Updater] trying mirror " + std::to_string(idx + 1) + "/" +
                std::to_string(manifest.mirrors.size()) + " (" + mirror.name + "): " + mirror.url);

        if (!downloadMirrorToStaging(mirror, idx, manifest.mirrors.size(), plan.stagingPartPath,
                                     progressCb, cancelFlag, writtenBytes, shaHex, &mirrorErr)) {
            logWarn("[Updater] mirror failed (" + mirror.name + "): " + mirrorErr);
            lastErr = mirror.name + ": " + mirrorErr;
            if (isExiting() || (cancelFlag && cancelFlag->load())) {
                break;
            }
            if (progressCb && idx + 1 < manifest.mirrors.size()) {
                DownloadProgress p;
                p.stage = "failover";
                p.mirrorIndex = idx + 1;
                p.mirrorCount = manifest.mirrors.size();
                p.mirrorName = manifest.mirrors[idx + 1].name;
                progressCb(p);
            }
            continue;
        }

        if (progressCb) {
            DownloadProgress p;
            p.stage = "verifying";
            p.mirrorIndex = idx;
            p.mirrorCount = manifest.mirrors.size();
            p.mirrorName = mirror.name;
            p.downloadedBytes = mirror.downloadSize > 0 ? mirror.downloadSize : writtenBytes;
            p.totalBytes = p.downloadedBytes;
            progressCb(p);
        }

        if (!verifyStagedNro(plan.stagingPartPath, manifest.sha256, shaHex, manifest.size,
                             manifest.version, &mirrorErr)) {
            std::error_code ec;
            fs::remove(plan.stagingPartPath, ec);
            logWarn("[Updater] staged NRO verification failed (" + mirror.name + "): " + mirrorErr);
            lastErr = mirrorErr;
            continue;
        }

        if (progressCb) {
            DownloadProgress p;
            p.stage = "installing";
            p.mirrorIndex = idx;
            p.mirrorCount = manifest.mirrors.size();
            p.mirrorName = mirror.name;
            p.downloadedBytes = mirror.downloadSize > 0 ? mirror.downloadSize : writtenBytes;
            p.totalBytes = p.downloadedBytes;
            progressCb(p);
        }

        if (!commitStagedNro(plan, currentVersion, manifest.version, dataDir, &mirrorErr)) {
            std::error_code ec;
            fs::remove(plan.stagingPartPath, ec);
            logWarn("[Updater] commit failed: " + mirrorErr);
            lastErr = mirrorErr;
            continue;
        }

        outInstalledPath = plan.targetNroPath;
        logInfo("[Updater] update installed to " + outInstalledPath + " (v" + manifest.version + ")");
        return true;
    }

    if (errOut) {
        *errOut = lastErr;
    }
    return false;
#endif
}

// --- R36S / Gizlet OS package (.gzl) online updates ------------------------

bool isGizletRuntime() {
    for (const char* name : {"GIZLET_APP_ID", "GIZLET_APP_DIR", "GIZLET_SAVE_DIR"}) {
        const char* value = std::getenv(name);
        if (value != nullptr && value[0] != '\0') {
            return true;
        }
    }
    std::error_code ec;
    return fs::is_directory("/run/gizlet/profile", ec) &&
           fs::is_directory("/data/device/runtime/1", ec);
}

std::string sanitizeGizletUpdateFilename(std::string_view candidate, std::string_view fallbackVersion) {
    const std::string trimmed = trimWhitespace(candidate);
    bool valid = !trimmed.empty() && trimmed.front() != '.' && trimmed.size() <= 128 &&
                 endsWithIgnoreCaseAscii(trimmed, ".gzl");
    if (valid) {
        if (trimmed.find('/') != std::string::npos || trimmed.find('\\') != std::string::npos ||
            trimmed.find("..") != std::string::npos || trimmed.find(':') != std::string::npos) {
            valid = false;
        }
        for (unsigned char c : trimmed) {
            if (c < 0x20U) {
                valid = false;
                break;
            }
        }
    }
    if (valid) {
        return trimmed;
    }
    SemVer sv;
    if (parseSemVer(fallbackVersion, sv)) {
        return "LevelUp-R36S-v" + sv.str() + ".gzl";
    }
    return "LevelUp-R36S-update.gzl";
}

bool parseGizletUpdateManifest(std::string_view rawJson, UpdateManifest& out, std::string* errOut) {
    out = UpdateManifest{};
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(rawJson.begin(), rawJson.end());
    } catch (const std::exception& e) {
        if (errOut) {
            *errOut = std::string("manifest JSON parse failed: ") + e.what();
        }
        return false;
    }
    if (!j.is_object()) {
        if (errOut) {
            *errOut = "manifest JSON is not an object";
        }
        return false;
    }

    const std::string rawVersion = j.value("version", "");
    SemVer sv;
    if (!parseSemVer(rawVersion, sv)) {
        if (errOut) {
            *errOut = "invalid manifest version";
        }
        return false;
    }
    out.version = sv.str();
    out.tag = trimWhitespace(j.value("tag", ""));
    if (out.tag.empty()) {
        out.tag = "v" + out.version;
    }

    const std::string sha = trimWhitespace(j.value("sha256", ""));
    if (!isHex64(sha)) {
        if (errOut) {
            *errOut = "invalid or missing manifest sha256";
        }
        return false;
    }
    out.sha256 = toLowerAscii(sha);

    if (j.contains("size") && j["size"].is_number_unsigned()) {
        out.size = j["size"].get<uint64_t>();
    } else if (j.contains("size") && j["size"].is_number_integer() && j["size"].get<int64_t>() >= 0) {
        out.size = static_cast<uint64_t>(j["size"].get<int64_t>());
    }
    if (out.size > kMaxGizletPackageBytes) {
        if (errOut) {
            *errOut = "manifest package size exceeds safety limit";
        }
        return false;
    }

    out.filename = sanitizeGizletUpdateFilename(j.value("filename", ""), out.version);
    out.publishedAt = j.value("published_at", "");
    out.changelog = j.value("changelog", "");

    if (!j.contains("mirrors") || !j["mirrors"].is_array()) {
        if (errOut) {
            *errOut = "missing mirrors array";
        }
        return false;
    }
    for (const auto& item : j["mirrors"]) {
        if (!item.is_object()) {
            continue;
        }
        const std::string url = trimWhitespace(item.value("url", ""));
        if (!isHttpUrl(url)) {
            continue;
        }
        std::string enc = toLowerAscii(trimWhitespace(item.value("encoding", "raw")));
        if (enc.empty()) {
            enc = "raw";
        }
        if (!isSupportedEncoding(enc)) {
            continue;
        }
        UpdateMirror m;
        m.name = trimWhitespace(item.value("name", ""));
        if (m.name.empty()) {
            m.name = "镜像节点 " + std::to_string(out.mirrors.size() + 1);
        }
        m.url = url;
        m.encoding = enc;
        if (item.contains("download_size") && item["download_size"].is_number_unsigned()) {
            m.downloadSize = item["download_size"].get<uint64_t>();
        } else if (item.contains("download_size") && item["download_size"].is_number_integer() &&
                   item["download_size"].get<int64_t>() >= 0) {
            m.downloadSize = static_cast<uint64_t>(item["download_size"].get<int64_t>());
        } else if (enc == "raw") {
            m.downloadSize = out.size;
        }
        out.mirrors.push_back(std::move(m));
    }
    if (out.mirrors.empty()) {
        if (errOut) {
            *errOut = "no usable download mirror in manifest";
        }
        return false;
    }
    return true;
}

std::vector<std::string> defaultGizletManifestUrls() {
    return {
        "https://gh-proxy.com/https://raw.githubusercontent.com/John-L-CN/levelup-linux-handheld/main/update-gizlet.json",
        "https://ghproxy.net/https://raw.githubusercontent.com/John-L-CN/levelup-linux-handheld/main/update-gizlet.json",
        "https://gh-proxy.com/https://github.com/John-L-CN/levelup-linux-handheld/releases/latest/download/update-gizlet.json",
        "https://cdn.jsdelivr.net/gh/John-L-CN/levelup-linux-handheld@main/update-gizlet.json",
        "https://raw.githubusercontent.com/John-L-CN/levelup-linux-handheld/main/update-gizlet.json",
    };
}

std::vector<std::string> resolveGizletManifestUrls(std::string_view dataDir) {
    std::vector<std::string> urls = defaultGizletManifestUrls();
    auto prepend = [&urls](const std::string& line) {
        auto it = std::find(urls.begin(), urls.end(), line);
        if (it != urls.end()) {
            urls.erase(it);
        }
        urls.insert(urls.begin(), line);
    };
    if (const char* env = std::getenv("LEVELUP_GIZLET_UPDATE_URL"); env && env[0] != '\0') {
        const std::string line = trimWhitespace(env);
        if (isHttpUrl(line)) {
            prepend(line);
        }
    }
    if (!dataDir.empty()) {
        std::string raw;
        if (readTextFile(joinDirFile(dataDir, "gizlet_update_url.txt"), raw)) {
            size_t pos = 0;
            while (pos < raw.size()) {
                size_t nl = raw.find_first_of("\r\n", pos);
                if (nl == std::string::npos) {
                    nl = raw.size();
                }
                const std::string line = trimWhitespace(std::string_view(raw).substr(pos, nl - pos));
                pos = nl + 1;
                if (line.empty() || line[0] == '#') {
                    continue;
                }
                if (isHttpUrl(line)) {
                    prepend(line);
                }
                break;
            }
        }
    }
    return urls;
}

std::string gizletUpdateDownloadDir(std::string_view dataDir) {
    for (const char* name : {"GIZLET_SHARED_DIR", "GIZLET_SAVE_DIR"}) {
        const char* value = std::getenv(name);
        if (value != nullptr && value[0] != '\0') {
            return joinDirFile(stripTrailingSlashes(stripQuotesAndNormalizeSlashes(value)), "updates");
        }
    }
    if (dataDir.empty()) {
        return "./levelup-updates";
    }
    return joinDirFile(stripTrailingSlashes(stripQuotesAndNormalizeSlashes(dataDir)), "updates");
}

bool checkGizletUpdate(std::string_view currentVersion,
                       UpdateManifest& outManifest,
                       bool& outHasUpdate,
                       std::string* errOut,
                       std::string_view dataDir,
                       const std::atomic<bool>* cancelFlag) {
    outManifest = UpdateManifest{};
    outHasUpdate = false;
#ifdef LEVELUP_NO_CURL
    (void)currentVersion;
    (void)dataDir;
    (void)cancelFlag;
    if (errOut) {
        *errOut = "curl disabled in host test build";
    }
    return false;
#else
    const auto urls = resolveGizletManifestUrls(dataDir);
    std::string lastErr = "no manifest URLs configured";
    for (const auto& url : urls) {
        if (isExiting() || (cancelFlag && cancelFlag->load())) {
            if (errOut) {
                *errOut = "cancelled";
            }
            return false;
        }
        std::string rawJson;
        std::string fetchErr;
        if (!fetchUrlText(url, cancelFlag, rawJson, &fetchErr)) {
            logWarn("[GizletUpdater] manifest fetch failed (" + url + "): " + fetchErr);
            lastErr = fetchErr;
            continue;
        }
        UpdateManifest parsed;
        std::string parseErr;
        if (!parseGizletUpdateManifest(rawJson, parsed, &parseErr)) {
            logWarn("[GizletUpdater] manifest parse failed (" + url + "): " + parseErr);
            lastErr = parseErr;
            continue;
        }
        parsed.sourceManifestUrl = url;
        outManifest = std::move(parsed);
        outHasUpdate = isNewerVersion(outManifest.version, currentVersion);
        logInfo("[GizletUpdater] checked " + url + " -> remote=" + outManifest.version +
                " current=" + std::string(currentVersion) +
                (outHasUpdate ? " (update available)" : " (up to date)"));
        return true;
    }
    if (errOut) {
        *errOut = lastErr;
    }
    return false;
#endif
}

bool downloadGizletUpdate(const UpdateManifest& manifest,
                          const ProgressCallback& progressCb,
                          const std::atomic<bool>* cancelFlag,
                          std::string& outPackagePath,
                          std::string* errOut,
                          std::string_view dataDir) {
    outPackagePath.clear();
#ifdef LEVELUP_NO_CURL
    (void)manifest;
    (void)progressCb;
    (void)cancelFlag;
    (void)dataDir;
    if (errOut) {
        *errOut = "curl disabled in host test build";
    }
    return false;
#else
    if (manifest.mirrors.empty()) {
        if (errOut) {
            *errOut = "no available download mirrors";
        }
        return false;
    }
    const std::string dir = gizletUpdateDownloadDir(dataDir);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        if (errOut) {
            *errOut = "failed creating update folder: " + ec.message();
        }
        return false;
    }
    const std::string safeName = sanitizeGizletUpdateFilename(manifest.filename, manifest.version);
    const std::string targetPath = joinDirFile(dir, safeName);
    const std::string stagingPath = joinDirFile(dir, "." + safeName + ".part");
    std::string lastErr = "all mirrors failed";

    for (size_t idx = 0; idx < manifest.mirrors.size(); ++idx) {
        if (isExiting() || (cancelFlag && cancelFlag->load())) {
            lastErr = "已取消下载";
            break;
        }
        const auto& mirror = manifest.mirrors[idx];
        if (progressCb) {
            DownloadProgress p;
            p.stage = "connecting";
            p.mirrorIndex = idx;
            p.mirrorCount = manifest.mirrors.size();
            p.mirrorName = mirror.name;
            p.totalBytes = mirror.downloadSize;
            progressCb(p);
        }
        uint64_t writtenBytes = 0;
        std::string shaHex;
        std::string mirrorErr;
        logInfo("[GizletUpdater] trying mirror " + std::to_string(idx + 1) + "/" +
                std::to_string(manifest.mirrors.size()) + " (" + mirror.name + "): " + mirror.url);
        if (!downloadMirrorToStaging(mirror, idx, manifest.mirrors.size(), stagingPath,
                                     progressCb, cancelFlag, writtenBytes, shaHex, &mirrorErr)) {
            logWarn("[GizletUpdater] mirror failed (" + mirror.name + "): " + mirrorErr);
            lastErr = mirror.name + ": " + mirrorErr;
            if (isExiting() || (cancelFlag && cancelFlag->load())) {
                break;
            }
            if (progressCb && idx + 1 < manifest.mirrors.size()) {
                DownloadProgress p;
                p.stage = "failover";
                p.mirrorIndex = idx + 1;
                p.mirrorCount = manifest.mirrors.size();
                p.mirrorName = manifest.mirrors[idx + 1].name;
                progressCb(p);
            }
            continue;
        }
        if (progressCb) {
            DownloadProgress p;
            p.stage = "verifying";
            p.mirrorIndex = idx;
            p.mirrorCount = manifest.mirrors.size();
            p.mirrorName = mirror.name;
            p.downloadedBytes = writtenBytes;
            p.totalBytes = manifest.size > 0 ? manifest.size : writtenBytes;
            progressCb(p);
        }
        if (!equalsIgnoreCaseAscii(manifest.sha256, shaHex)) {
            fs::remove(stagingPath, ec);
            lastErr = "SHA-256 校验失败";
            continue;
        }
        if (manifest.size > 0 && writtenBytes != manifest.size) {
            fs::remove(stagingPath, ec);
            lastErr = "文件大小校验失败";
            continue;
        }
        bool zipMagicOk = false;
        if (std::FILE* f = std::fopen(stagingPath.c_str(), "rb")) {
            unsigned char magic[4]{};
            zipMagicOk = std::fread(magic, 1, 4, f) == 4 && magic[0] == 'P' && magic[1] == 'K' &&
                         magic[2] == 3 && magic[3] == 4;
            std::fclose(f);
        }
        if (!zipMagicOk) {
            fs::remove(stagingPath, ec);
            lastErr = "更新包不是有效的 .gzl (ZIP) 文件";
            continue;
        }
        fs::remove(targetPath, ec);
        ec.clear();
        fs::rename(stagingPath, targetPath, ec);
        if (ec) {
            fs::remove(stagingPath, ec);
            lastErr = "无法保存更新包: " + ec.message();
            continue;
        }
        outPackagePath = targetPath;
        logInfo("[GizletUpdater] verified .gzl saved to " + outPackagePath + " (v" + manifest.version + ")");
        return true;
    }
    if (errOut) {
        *errOut = lastErr;
    }
    return false;
#endif
}

int requestGizletStoreUpgrade(std::string* output) {
#if defined(_WIN32) || defined(__SWITCH__)
    (void)output;
    return -1;
#else
    std::string captured;
    std::FILE* pipe = ::popen("gizlet store upgrade io.github.levelup.levelup 2>&1", "r");
    if (!pipe) {
        if (output) {
            *output = "无法启动 gizlet 命令";
        }
        return -1;
    }
    char buffer[512];
    while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        captured += buffer;
        if (captured.size() > 8192) {
            break;
        }
    }
    const int status = ::pclose(pipe);
    if (output) {
        *output = captured;
    }
    if (status == -1) {
        return -1;
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return -1;
#endif
}

bool canHotRestartToNewNro() {
#ifdef __SWITCH__
#ifndef LEVELUP_NO_RTC
    if (levelup::net::hasActiveRtcRuntime()) {
        return false;
    }
#endif
    return envHasNextLoad();
#else
    return false;
#endif
}

bool scheduleHotRestart(const std::string& targetNroPath, std::string* errOut) {
#ifdef __SWITCH__
    if (!canHotRestartToNewNro()) {
        if (errOut) {
            *errOut = "当前环境不支持直接热重启，请关闭软件后重新打开";
        }
        return false;
    }
    const std::string norm = stripQuotesAndNormalizeSlashes(targetNroPath);
    if (norm.empty()) {
        if (errOut) {
            *errOut = "目标 NRO 路径为空";
        }
        return false;
    }
    const std::string nextArgv =
        (norm.find(' ') != std::string::npos) ? ("\"" + norm + "\"") : norm;
    const Result rc = envSetNextLoad(norm.c_str(), nextArgv.c_str());
    if (R_FAILED(rc)) {
        if (errOut) {
            *errOut = "envSetNextLoad failed (rc=" + std::to_string(rc) + ")";
        }
        return false;
    }
    logInfo("[Updater] scheduled hot restart to " + norm);
    return true;
#else
    (void)targetNroPath;
    if (errOut) {
        *errOut = "hot restart only supported on Nintendo Switch";
    }
    return false;
#endif
}

} // namespace levelup::updater
