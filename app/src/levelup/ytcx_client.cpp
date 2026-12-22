#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include "levelup/ytcx_client.hpp"

#include "levelup/crypto_util.hpp"
#include "levelup/exit_guard.hpp"
#include "levelup/log.hpp"
#include "levelup/store.hpp"

#include "Settings.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <thread>

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#ifndef LEVELUP_NO_CURL
#include <curl/curl.h>
#endif

#ifndef LEVELUP_NO_RTC
#include "levelup/rtc_session.hpp"
#include <rtc/rtc.hpp>
#endif

namespace levelup::ytcx {

std::string dialCachePath() {
#if defined(__SWITCH__)
    return "sdmc:/switch/levelup-nx/dial_rtt.json";
#else
    return Store::defaultDataDir() + "/dial_rtt.json";
#endif
}
namespace {

std::string truncateMsg(std::string_view s, size_t n = 220) {
    if (s.size() <= n) return std::string(s);
    return std::string(s.substr(0, n)) + "...";
}

int jsonIntOr(const nlohmann::json& obj, const char* key, int defVal = 0) {
    if (!obj.is_object() || !obj.contains(key)) return defVal;
    const auto& v = obj[key];
    if (v.is_number_integer()) return v.get<int>();
    if (v.is_number_unsigned()) return static_cast<int>(v.get<uint64_t>());
    if (v.is_string()) {
        const std::string& s = v.get_ref<const std::string&>();
        if (s.empty()) return defVal;
        char* end = nullptr;
        const long parsed = std::strtol(s.c_str(), &end, 10);
        if (end != s.c_str() && *end == '\0') {
            return static_cast<int>(parsed);
        }
    }
    return defVal;
}

int64_t parseInt64Strict(std::string_view s, int64_t defVal = 0) {
    if (s.empty()) return defVal;
    const std::string tmp(s);
    char* end = nullptr;
    const long long parsed = std::strtoll(tmp.c_str(), &end, 10);
    if (end != tmp.c_str() && *end == '\0') {
        return static_cast<int64_t>(parsed);
    }
    return defVal;
}

SignedUnionRequest signUnionRequest(std::string_view path,
                                    std::string_view urlBase,
                                    std::string bodyJson,
                                    std::string_view nonce,
                                    int64_t timestampMs) {
    const int64_t tMs = timestampMs > 0 ? timestampMs : unixMillisNow();
    const std::string nonceStr =
        nonce.empty() ? ("sig_" + std::to_string(tMs / 1000)) : std::string(nonce);

    SignedUnionRequest req;
    req.bodyJson = std::move(bodyJson);

    const auto md5Bytes = md5Raw(req.bodyJson);
    req.bodyMd5Base64 = base64Encode(md5Bytes.data(), md5Bytes.size());

    std::map<std::string, std::string> params = {
        {"AccessKey", kUnionAccessKey},
        {"AppId", kUnionAppID},
        {"BizId", kUnionBizID},
        {"Format", "JSON"},
        {"SignatureMethod", "HMAC-SHA1"},
        {"SignatureNonce", nonceStr},
        {"SignatureVersion", "1.1"},
        {"Timestamp", std::to_string(tMs)},
        {"Version", "2020-11-01"},
    };

    std::string canonical;
    bool first = true;
    for (const auto& [k, v] : params) {
        if (!first) canonical.push_back('&');
        first = false;
        canonical += k;
        canonical.push_back('=');
        canonical += urlEncodeStrict(v);
    }

    req.stringToSign = "POST&" + urlEncodeStrict(path) + "&" +
                       urlEncodeStrict(req.bodyMd5Base64) + "&" +
                       urlEncodeStrict(canonical);

    const std::string hmacKey = std::string(kUnionSecretKey) + "&";
    const auto mac = hmacSha1Raw(hmacKey, req.stringToSign);
    req.signatureBase64 = base64Encode(mac.data(), mac.size());
    params["Signature"] = req.signatureBase64;

    static constexpr std::array<const char*, 10> kOrderedKeys = {
        "AccessKey", "AppId", "BizId", "Format", "SignatureMethod",
        "SignatureNonce", "SignatureVersion", "Timestamp", "Version", "Signature",
    };
    std::string query;
    for (size_t i = 0; i < kOrderedKeys.size(); ++i) {
        if (i > 0) query.push_back('&');
        const char* k = kOrderedKeys[i];
        query += k;
        query.push_back('=');
        query += urlEncodeSlashSafe(params[k]);
    }
    req.url = std::string(urlBase) + "?" + query;
    return req;
}

bool isValidIpv4Literal(std::string_view s) {
    if (s.empty() || s.size() > 15) return false;
    int parts = 0;
    size_t i = 0;
    while (i < s.size()) {
        if (parts >= 4) return false;
        const size_t start = i;
        int val = 0;
        int digits = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            val = val * 10 + (s[i] - '0');
            ++digits;
            ++i;
            if (digits > 3 || val > 255) return false;
        }
        if (digits == 0) return false;
        if (digits > 1 && s[start] == '0') return false;
        ++parts;
        if (i < s.size()) {
            if (s[i] != '.') return false;
            ++i;
            if (i == s.size()) return false;
        }
    }
    return parts == 4;
}

#if defined(_WIN32)
bool ensureWinsock() {
    static const bool ready = []() {
        WSADATA wsa{};
        return ::WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    return ready;
}

bool resolveHostIpv4Win(std::string_view host, struct in_addr& outAddr, std::string* errOut) {
    if (host.empty()) {
        if (errOut) *errOut = "empty host";
        return false;
    }
    if (!ensureWinsock()) {
        if (errOut) *errOut = "WSAStartup failed";
        return false;
    }
    const std::string hostStr(host);
    if (::inet_pton(AF_INET, hostStr.c_str(), &outAddr) == 1) {
        return true;
    }
    struct addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    const int rc = ::getaddrinfo(hostStr.c_str(), nullptr, &hints, &res);
    if (rc != 0 || !res) {
        if (errOut) {
            *errOut = "resolve rc=" + std::to_string(rc);
        }
        if (res) ::freeaddrinfo(res);
        return false;
    }
    bool found = false;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        if (p->ai_family == AF_INET && p->ai_addr &&
            p->ai_addrlen >= sizeof(struct sockaddr_in)) {
            const auto* sin = reinterpret_cast<const struct sockaddr_in*>(p->ai_addr);
            outAddr = sin->sin_addr;
            found = true;
            break;
        }
    }
    ::freeaddrinfo(res);
    if (!found && errOut) {
        *errOut = "no IPv4 address";
    }
    return found;
}

int dialProbeIpv4OnceMsWin(const struct in_addr& addr,
                           int port,
                           int timeoutMs,
                           const std::atomic<bool>* stopFlag,
                           std::string* errOut) {
    if (port <= 0 || port >= 65536) {
        if (errOut) *errOut = "invalid port";
        return -1;
    }
    if (timeoutMs <= 0) timeoutMs = kDialTimeoutMs;
    if ((stopFlag && stopFlag->load()) || isExiting()) {
        if (errOut) *errOut = "aborted";
        return -1;
    }
    if (!ensureWinsock()) {
        if (errOut) *errOut = "WSAStartup failed";
        return -1;
    }

    const SOCKET fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCKET) {
        if (errOut) *errOut = "socket errno=" + std::to_string(::WSAGetLastError());
        return -1;
    }
    u_long nonBlocking = 1;
    if (::ioctlsocket(fd, FIONBIO, &nonBlocking) != 0) {
        if (errOut) *errOut = "ioctlsocket errno=" + std::to_string(::WSAGetLastError());
        ::closesocket(fd);
        return -1;
    }

    struct sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_port = htons(static_cast<uint16_t>(port));
    sin.sin_addr = addr;

    const auto t0 = std::chrono::steady_clock::now();
    const int rc = ::connect(fd, reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin));
    if (rc == 0) {
        const int elapsed = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count());
        ::closesocket(fd);
        return std::clamp(elapsed, 1, kDialFailMs - 1);
    }
    const int connectErr = ::WSAGetLastError();
    if (connectErr != WSAEWOULDBLOCK) {
        if (errOut) *errOut = "connect errno=" + std::to_string(connectErr);
        ::closesocket(fd);
        return -1;
    }

    while (true) {
        if ((stopFlag && stopFlag->load()) || isExiting()) {
            if (errOut) *errOut = "aborted";
            ::closesocket(fd);
            return -1;
        }
        const int elapsedSoFar = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count());
        const int remaining = timeoutMs - elapsedSoFar;
        if (remaining <= 0) {
            if (errOut) *errOut = "timeout >" + std::to_string(timeoutMs) + "ms";
            ::closesocket(fd);
            return -1;
        }
        const int slice = std::min(remaining, 50);
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval tv{};
        tv.tv_sec = slice / 1000;
        tv.tv_usec = (slice % 1000) * 1000;
        const int sel = ::select(0, nullptr, &wfds, nullptr, &tv);
        if (sel < 0) {
            if (errOut) *errOut = "select errno=" + std::to_string(::WSAGetLastError());
            ::closesocket(fd);
            return -1;
        }
        if (sel == 0) {
            continue;
        }
        int soErr = 0;
        int len = sizeof(soErr);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len) != 0) {
            if (errOut) *errOut = "getsockopt errno=" + std::to_string(::WSAGetLastError());
            ::closesocket(fd);
            return -1;
        }
        if (soErr != 0) {
            if (errOut) *errOut = "so_error=" + std::to_string(soErr);
            ::closesocket(fd);
            return -1;
        }
        const int elapsed = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count());
        ::closesocket(fd);
        return std::clamp(elapsed, 1, kDialFailMs - 1);
    }
}

bool resolveHostIpv4(std::string_view host, struct in_addr& outAddr, std::string* errOut) {
    return resolveHostIpv4Win(host, outAddr, errOut);
}

int dialProbeIpv4OnceMs(const struct in_addr& addr,
                        int port,
                        int timeoutMs,
                        const std::atomic<bool>* stopFlag,
                        std::string* errOut) {
    return dialProbeIpv4OnceMsWin(addr, port, timeoutMs, stopFlag, errOut);
}
#else
bool resolveHostIpv4(std::string_view host, struct in_addr& outAddr, std::string* errOut) {
    if (host.empty()) {
        if (errOut) *errOut = "empty host";
        return false;
    }
    const std::string hostStr(host);
    if (::inet_pton(AF_INET, hostStr.c_str(), &outAddr) == 1) {
        return true;
    }
    struct addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    const int rc = ::getaddrinfo(hostStr.c_str(), nullptr, &hints, &res);
    if (rc != 0 || !res) {
        if (errOut) {
            *errOut = "resolve rc=" + std::to_string(rc);
        }
        if (res) ::freeaddrinfo(res);
        return false;
    }
    bool found = false;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        if (p->ai_family == AF_INET && p->ai_addr &&
            p->ai_addrlen >= sizeof(struct sockaddr_in)) {
            const auto* sin = reinterpret_cast<const struct sockaddr_in*>(p->ai_addr);
            outAddr = sin->sin_addr;
            found = true;
            break;
        }
    }
    ::freeaddrinfo(res);
    if (!found && errOut) {
        *errOut = "no IPv4 address";
    }
    return found;
}

int dialProbeIpv4OnceMs(const struct in_addr& addr,
                        int port,
                        int timeoutMs,
                        const std::atomic<bool>* stopFlag,
                        std::string* errOut) {
    if (port <= 0 || port >= 65536) {
        if (errOut) *errOut = "invalid port";
        return -1;
    }
    if (timeoutMs <= 0) timeoutMs = kDialTimeoutMs;
    if ((stopFlag && stopFlag->load()) || isExiting()) {
        if (errOut) *errOut = "aborted";
        return -1;
    }

    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        if (errOut) *errOut = "socket errno=" + std::to_string(errno);
        return -1;
    }

    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        if (errOut) *errOut = "fcntl errno=" + std::to_string(errno);
        ::close(fd);
        return -1;
    }

    struct sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_port = htons(static_cast<uint16_t>(port));
    sin.sin_addr = addr;

    const auto t0 = std::chrono::steady_clock::now();
    const int rc = ::connect(fd, reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin));
    if (rc == 0) {
        const int elapsed = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count());
        ::close(fd);
        return std::clamp(elapsed, 1, kDialFailMs - 1);
    }
    if (errno != EINPROGRESS && errno != EWOULDBLOCK) {
        if (errOut) *errOut = "connect errno=" + std::to_string(errno);
        ::close(fd);
        return -1;
    }

    while (true) {
        if ((stopFlag && stopFlag->load()) || isExiting()) {
            if (errOut) *errOut = "aborted";
            ::close(fd);
            return -1;
        }
        const int elapsedSoFar = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count());
        const int remaining = timeoutMs - elapsedSoFar;
        if (remaining <= 0) {
            if (errOut) *errOut = "timeout >" + std::to_string(timeoutMs) + "ms";
            ::close(fd);
            return -1;
        }
        const int slice = std::min(remaining, 50);
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        const int prc = ::poll(&pfd, 1, slice);
        if (prc < 0) {
            if (errno == EINTR) continue;
            if (errOut) *errOut = "poll errno=" + std::to_string(errno);
            ::close(fd);
            return -1;
        }
        if (prc == 0) {
            continue;
        }
        int soErr = 0;
        socklen_t len = sizeof(soErr);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &len) < 0) {
            if (errOut) *errOut = "getsockopt errno=" + std::to_string(errno);
            ::close(fd);
            return -1;
        }
        if (soErr != 0) {
            if (errOut) *errOut = "so_error=" + std::to_string(soErr);
            ::close(fd);
            return -1;
        }
        const int elapsed = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count());
        ::close(fd);
        return std::clamp(elapsed, 1, kDialFailMs - 1);
    }
}
#endif

#ifndef LEVELUP_NO_CURL
struct CurlBuffer {
    std::vector<uint8_t> data;
    size_t maxBytes = 4 * 1024 * 1024;
};

size_t curlWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const size_t total = size * nmemb;
    auto* buf = static_cast<CurlBuffer*>(userdata);
    if (!buf || total == 0) return total;
    if (buf->data.size() + total > buf->maxBytes) return 0;
    const auto* u8 = reinterpret_cast<const uint8_t*>(ptr);
    buf->data.insert(buf->data.end(), u8, u8 + total);
    return total;
}

// 会话/大厅主动取消或退出请求到达后立刻中断在途请求，避免退出/取消路径阻塞 UI。
int curlAbortOnExitCb(void* clientp,
                      curl_off_t dltotal,
                      curl_off_t dlnow,
                      curl_off_t ultotal,
                      curl_off_t ulnow) {
    (void)dltotal;
    (void)dlnow;
    (void)ultotal;
    (void)ulnow;
    const auto* cancel = static_cast<const std::atomic<bool>*>(clientp);
    if (cancel && cancel->load(std::memory_order_relaxed)) {
        return 1;
    }
    return (isExiting() && !inCriticalRequest()) ? 1 : 0;
}

bool curlPostJson(const std::string& url,
                  const std::string& body,
                  const char* userAgent,
                  bool insecureTls,
                  long timeoutSec,
                  long& outHttpCode,
                  std::string& outResp,
                  CURLcode& outCurlCode,
                  std::string* errOut,
                  const std::atomic<bool>* cancel = nullptr) {
    if (cancel && cancel->load(std::memory_order_relaxed)) {
        outCurlCode = CURLE_ABORTED_BY_CALLBACK;
        outHttpCode = 0;
        if (errOut) *errOut = "request cancelled";
        return false;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        outCurlCode = CURLE_FAILED_INIT;
        outHttpCode = 0;
        if (errOut) *errOut = "curl_easy_init failed";
        return false;
    }

    CurlBuffer buf;
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");

    const long safeTimeout = std::max<long>(1L, timeoutSec);
    const long safeConnect = std::max<long>(1L, std::min<long>(safeTimeout, 8L));
    const long lowSpeedTime = std::max<long>(2L, std::min<long>(safeTimeout, 12L));

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, safeConnect);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, safeTimeout);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, lowSpeedTime);
    curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
#ifdef __SWITCH__
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
#endif
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlAbortOnExitCb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(cancel));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
    if (userAgent) {
        curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent);
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.data());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));

    if (insecureTls) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    }

    outCurlCode = curl_easy_perform(curl);
    outHttpCode = 0;
    if (outCurlCode == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &outHttpCode);
        outResp.assign(reinterpret_cast<const char*>(buf.data.data()), buf.data.size());
    } else if (errOut) {
        *errOut = curl_easy_strerror(outCurlCode);
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return outCurlCode == CURLE_OK;
}

// GET 文本（官方 dialpoints 走明文 http + query，无签名、无 body）
bool curlGetText(const std::string& url,
                 const char* userAgent,
                 long timeoutSec,
                 long& outHttpCode,
                 std::string& outResp,
                 CURLcode& outCurlCode,
                 std::string* errOut,
                 const std::atomic<bool>* cancel = nullptr) {
    if (cancel && cancel->load(std::memory_order_relaxed)) {
        outCurlCode = CURLE_ABORTED_BY_CALLBACK;
        outHttpCode = 0;
        if (errOut) *errOut = "request cancelled";
        return false;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        outCurlCode = CURLE_FAILED_INIT;
        outHttpCode = 0;
        if (errOut) *errOut = "curl_easy_init failed";
        return false;
    }

    CurlBuffer buf;
    const long safeTimeout = std::max<long>(1L, timeoutSec);
    const long safeConnect = std::max<long>(1L, std::min<long>(safeTimeout, 8L));
    const long lowSpeedTime = std::max<long>(2L, std::min<long>(safeTimeout, 12L));

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, safeConnect);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, safeTimeout);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, lowSpeedTime);
    curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
#ifdef __SWITCH__
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
#endif
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlAbortOnExitCb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(cancel));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
    if (userAgent) {
        curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent);
    }

    outCurlCode = curl_easy_perform(curl);
    outHttpCode = 0;
    if (outCurlCode == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &outHttpCode);
        outResp.assign(reinterpret_cast<const char*>(buf.data.data()), buf.data.size());
    } else if (errOut) {
        *errOut = curl_easy_strerror(outCurlCode);
    }

    curl_easy_cleanup(curl);
    return outCurlCode == CURLE_OK;
}
#endif

} // namespace

// 设备档案（CGReqLaunchGame.deviceInfo → protobuf field 7）：四代底子 + 官方统计标识。
// 官方 lp-sdk 在这里报的是「设备本体」字段（Build.* + DisplayMetrics），不是本次编码尺寸；
// 实际编码分辨率仍由 streamInfo.desiredWidth/desiredHeight 决定，二者互不影响。
// model = dxlinuxtv（本客户端机型标识）、manufacturer/product/board = Nintendo 为官方指定统计值；
// 其余（brand/cpu/hardware/屏幕/系统版本）沿用真机 TB322FC 实测值
// （见 .devdocs/DEVICE_MODEL_SPOOF.md）。
std::string buildDeviceInfoJson(int width, int height) {
    // 设备档案里的分辨率就是设备自己的显示尺寸（由调用方按物理窗口/屏幕传入）。
    // 之前写死成真机 Y700 的 3040x1904，机型号改成 dxlinuxtv 之后这个值只会自相矛盾。
    const int resW = (width >= 320 && width <= 7680) ? width : 3040;
    const int resH = (height >= 240 && height <= 4320) ? height : 1904;
    nlohmann::json j = {
        {"board", "Nintendo"},
        {"brand", "Lenovo"},
        {"cpu", "arm64-v8a"},
        {"hardware", "qcom"},
        {"manufacturer", "Nintendo"},
        {"model", "dxlinuxtv"},
        {"network", "Wifi"},
        {"os_version", "16"},
        {"produt", "Nintendo"},
        {"resolution_height", resH},
        {"resolution_width", resW},
        {"screen_size", 8.8},
        {"sdk", "36"},
    };
    return j.dump();
}

std::string buildStreamInfoJson(int width,
                                int height,
                                int maxFps,
                                int64_t gid,
                                int videoLevel,
                                bool vibration) {
    nlohmann::json j = {
        {"clientType", "switch-handheld"},
        {"connectionType", "webrtcVideo"},
        {"desiredWidth", width},
        {"desiredHeight", height},
        {"decoderHeightLimited", 2160},
        {"maxFps", maxFps},
        {"clientSupportHevc", Settings::instance().use_hevc() ? 1 : 0},
        {"videoLevel", videoLevel},
        {"withHWCursor", 0},
        {"sdkVersion", kUnionSDKVersion},
        {"vibration", vibration},
        {"gid", gid},
        {"autoEncoding", 1},
        {"vpadNum", 1},
        {"vpadRequestBody", R"({"vpadId":65535})"},
    };
    return j.dump();
}

SignedUnionRequest buildSignedUnionApplyRequest(std::string_view proData,
                                                int64_t pkgName,
                                                std::string_view deviceId,
                                                std::string_view userId,
                                                int width,
                                                int height,
                                                const std::vector<uint8_t>& pbLaunchGame,
                                                std::string_view nonce,
                                                int64_t timestampMs,
                                                const std::vector<DialSample>& dialHistory,
                                                int areaType,
                                                int tryAreaType) {
    nlohmann::json body = {
        {"app_user_id", std::string(userId)},
        {"account_auth_type", 2},
        {"ugid", pkgName},
        {"utoken", ""},
        {"opaque", std::string(proData)},
        {"dev_type", 2},
        {"dev_id", std::string(deviceId)},
        {"area_type", areaType},
        {"try_area_type", tryAreaType},
        {"roomid", 0},
        {"sdk_version", kUnionSDKVersionNum},
        {"os_type", 1},
        {"host_method", 0},
        {"join_method", 0},
        {"target_uuid", 0},
        {"entry_uuid", 0},
        {"prelaunch_param", base64Encode(pbLaunchGame.data(), pbLaunchGame.size())},
        {"clientDisplayWidth", width},
        {"clientDisplayHeight", height},
        {"lsNativeFullScreen", true},
        {"apply_mode", 0},
        {"vmid", 0},
        {"check_game_state", true},
        {"target_session_id", ""},
    };

    // 官方 GameStatus_prepareArea 会把本地多区域测速历史一起交给调度（dialtest_history_data），
    // ts 为 10 位 Unix 秒级时间戳；首次申请没有历史就与官方一致地只带 area_type=0。
    if (!dialHistory.empty()) {
        nlohmann::json history = nlohmann::json::array();
        for (const auto& s : dialHistory) {
            nlohmann::json item = {
                {"ts", normalizeDialTsSec(s.ts)},
                {"ip", s.clientIp},
                {"isp", s.isp},
                {"country", s.country},
                {"province", s.province},
                {"city", s.city},
                {"area_type", s.areaType},
                {"idc", s.idc},
                {"rtt_95", s.rtt95},
            };
            history.push_back(std::move(item));
        }
        body["dialtest_history_data"] = std::move(history);
    }

    return signUnionRequest("/v3/union/apply", kUnionApplyURL, body.dump(), nonce, timestampMs);
}

SignedUnionRequest buildSignedUnionReleaseRequest(std::string_view flowId,
                                                  std::string_view lpUuid,
                                                  std::string_view deviceId,
                                                  int64_t pkgName,
                                                  bool kickRunning,
                                                  std::string_view nonce,
                                                  int64_t timestampMs) {
    // 官方 GameStatus.prepareArea.a(int,boolean,boolean)：uuid 为整型 long，走同一 18112 union HTTPS 入口
    const int64_t uuidNum = parseInt64Strict(lpUuid, 0);
    nlohmann::json body = {
        {"uuid", uuidNum},
        {"ugid", pkgName},
        {"utoken", ""},
        {"flow_id", std::string(flowId)},
        {"dev_id", std::string(deviceId)},
        {"type", kickRunning ? 1 : 0},
        {"session_id", ""},
    };
    return signUnionRequest("/v3/union/release", kUnionReleaseURL, body.dump(), nonce, timestampMs);
}

bool parseUnionApplyResponse(std::string_view rawJson, ApplyResult& out, std::string* errOut) {
    nlohmann::json env;
    try {
        env = nlohmann::json::parse(rawJson.begin(), rawJson.end());
    } catch (const std::exception& e) {
        if (errOut) *errOut = std::string("union apply JSON error: ") + e.what();
        return false;
    }
    if (!env.is_object() || !env.contains("ret") || !env["ret"].is_object()) {
        if (errOut) *errOut = "union apply missing ret object";
        return false;
    }
    const int retCode = env["ret"].value("code", -1);
    if (retCode != 0) {
        if (errOut) {
            *errOut = "union apply failed " + std::to_string(retCode) + ": " +
                      env["ret"].value("msg", "");
        }
        return false;
    }
    const auto body = env.contains("body") && env["body"].is_object()
                          ? env["body"]
                          : nlohmann::json::object();

    out = ApplyResult{};
    out.rawJson = body.dump();
    out.flowId = body.value("flow_id", "");
    out.token = body.value("token", "");
    out.userId = body.value("uid", int64_t{0});
    if (body.contains("access_info") && body["access_info"].is_object()) {
        const auto& ai = body["access_info"];
        out.accessIp = ai.value("access_ipv4_address", "");
        out.accessPort = ai.value("access_ipv4_port", 0);
        // 调度回显：服务端最终命中的区域/机房，以及该区域专用 STUN 和备用接入地址
        out.areaType = jsonIntOr(ai, "area_type", 0);
        out.idc = jsonIntOr(ai, "idc", 0);
        out.areaStunAddress = ai.value("area_stun_address", "");
        out.areaStunPort = ai.value("area_stun_port", 0);
        if (ai.contains("spare_address") && ai["spare_address"].is_array()) {
            for (const auto& s : ai["spare_address"]) {
                if (!s.is_object()) continue;
                const std::string ip = s.value("access_ipv4_address", "");
                const int port = s.value("access_ipv4_port", 0);
                if (!ip.empty() && port > 0) {
                    out.spareAddresses.emplace_back(ip, port);
                }
            }
        }
    }
    if (out.areaType == 0) {
        out.areaType = jsonIntOr(body, "area_type", 0);
    }
    if (out.idc == 0) {
        out.idc = jsonIntOr(body, "idc", 0);
    }
    if (body.contains("client_info") && body["client_info"].is_object()) {
        out.clientAddress = body["client_info"].value("address", "");
    }
    if (body.contains("queue_info") && body["queue_info"].is_object()) {
        // 排队信息：rank>0 说明目标区域吃紧，选址时作为负信号
        out.queueRank = body["queue_info"].value("rank", 0);
        out.queueTotal = body["queue_info"].value("total", 0);
    }
    if (body.contains("dialpoint") && body["dialpoint"].is_object()) {
        const auto& dp = body["dialpoint"];
        out.currentDialWsUrl = dp.value("rtt_ws_url", "");
        if (out.areaType == 0) {
            out.areaType = jsonIntOr(dp, "area_type", 0);
        }
        if (out.idc == 0) {
            out.idc = jsonIntOr(dp, "idc", 0);
        }
    }
    auto readNumericId = [](const nlohmann::json& j) -> std::string {
        if (j.is_string()) return j.get<std::string>();
        if (j.is_number_integer()) return std::to_string(j.get<long long>());
        if (j.is_number_unsigned()) return std::to_string(j.get<unsigned long long>());
        return {};
    };
    if (body.contains("uuid")) {
        out.lpUuid = readNumericId(body["uuid"]);
    }
    if (out.lpUuid.empty() && body.contains("uid")) {
        out.lpUuid = readNumericId(body["uid"]);
    }
    if (out.token.empty() || out.accessIp.empty() || out.accessPort <= 0) {
        if (errOut) {
            *errOut = "union apply response missing token/access_info: " + truncateMsg(rawJson, 280);
        }
        return false;
    }
    return true;
}

// ---------------- 多区域测速（官方 muti_area_rtt 等价实现） ----------------

int64_t normalizeDialTsSec(int64_t ts) {
    if (ts <= 0) return 0;
    // 1e11 秒 ≈ 公元 5138 年，可无歧义区分旧版 13 位毫秒与官方 10 位秒时间戳
    constexpr int64_t kMillisThreshold = 100000000000LL;
    return ts >= kMillisThreshold ? (ts / 1000) : ts;
}

std::string dialCacheKey(std::string_view clientIp, int areaType, int idc) {
    // 官方：client_info.ip_address + "-" + area_type + "-" + idc
    return std::string(clientIp) + "-" + std::to_string(areaType) + "-" + std::to_string(idc);
}

int dialP95(std::vector<int> samples) {
    // 官方 math.b.a(999, 0.95f)：先丢掉 >=999 的超时样本，再 math.e.a(list, 0.95f)
    // 保留前 size - floor(size*0.05) 个，取最后一个 —— 最近秩 p95。
    samples.erase(std::remove_if(samples.begin(), samples.end(),
                                 [](int v) { return v < 0 || v >= kDialFailMs; }),
                  samples.end());
    if (samples.empty()) return kDialFailMs;
    std::sort(samples.begin(), samples.end());
    const int size = static_cast<int>(samples.size());
    if (size <= 1) return samples.back();
    const int keep = size - static_cast<int>(static_cast<float>(size) * 0.05f);
    if (keep <= 0 || keep >= size) return samples.back();
    return samples[keep - 1];
}

std::vector<DialSample> trimDialCache(std::vector<DialSample> samples, size_t maxEntries) {
    if (samples.size() <= maxEntries) return samples;
    std::sort(samples.begin(), samples.end(),
              [](const DialSample& a, const DialSample& b) {
                  return normalizeDialTsSec(a.ts) < normalizeDialTsSec(b.ts);
              });
    samples.erase(samples.begin(),
                  samples.begin() + static_cast<long>(samples.size() - maxEntries));
    return samples;
}

std::vector<DialSample> mergeDialCache(std::vector<DialSample> cache,
                                      const std::vector<DialSample>& fresh,
                                      size_t maxEntries) {
    for (auto& c : cache) {
        c.ts = normalizeDialTsSec(c.ts);
    }
    for (const auto& f : fresh) {
        const std::string key = dialCacheKey(f.clientIp, f.areaType, f.idc);
        DialSample merged = f;
        merged.ts = normalizeDialTsSec(merged.ts);
        cache.erase(std::remove_if(cache.begin(), cache.end(),
                                   [&key](const DialSample& s) {
                                       return dialCacheKey(s.clientIp, s.areaType, s.idc) == key;
                                   }),
                    cache.end());
        cache.push_back(std::move(merged));
    }
    return trimDialCache(std::move(cache), maxEntries);
}

std::vector<DialSample> prepareDialHistoryForApply(const std::vector<DialSample>& cache,
                                                   int64_t nowSec,
                                                   int64_t maxAgeSec) {
    std::vector<DialSample> out;
    out.reserve(cache.size());
    for (const auto& raw : cache) {
        DialSample s = raw;
        s.ts = normalizeDialTsSec(s.ts);
        if (s.clientIp.empty() || s.areaType <= 0 || s.idc <= 0) continue;
        if (s.rtt95 <= 0 || s.rtt95 > kDialFailMs) continue;
        if (nowSec > 0 && maxAgeSec > 0) {
            if (s.ts <= 0) continue;
            if (nowSec > s.ts && (nowSec - s.ts) > maxAgeSec) continue;
        }
        out.push_back(std::move(s));
    }
    return trimDialCache(std::move(out), kDialCacheEntries);
}

bool shouldSkipDialProbe(const std::vector<DialSample>& cache,
                         const std::vector<DialSample>& points,
                         std::string_view clientIp,
                         int64_t nowSec,
                         int64_t cooldownSec) {
    if (points.empty()) return true;
    if (clientIp.empty() || nowSec <= 0 || cooldownSec <= 0) return false;
    for (const auto& p : points) {
        const std::string key = dialCacheKey(clientIp, p.areaType, p.idc);
        const DialSample* match = nullptr;
        for (const auto& c : cache) {
            if (dialCacheKey(c.clientIp, c.areaType, c.idc) == key) {
                match = &c;
                break;
            }
        }
        if (!match) return false;
        if (match->rtt95 < kDialFailMs) return false;
        const int64_t tsSec = normalizeDialTsSec(match->ts);
        if (tsSec <= 0 || nowSec < tsSec || (nowSec - tsSec) >= cooldownSec) {
            return false;
        }
    }
    return true;
}

std::string dialCacheToJson(const std::vector<DialSample>& samples) {
    // 严格只落盘官方九字段（ts 为 Unix 秒）
    nlohmann::json root = nlohmann::json::object();
    for (const auto& s : samples) {
        root[dialCacheKey(s.clientIp, s.areaType, s.idc)] = {
            {"ts", normalizeDialTsSec(s.ts)},
            {"ip", s.clientIp},
            {"isp", s.isp},
            {"country", s.country},
            {"province", s.province},
            {"city", s.city},
            {"area_type", s.areaType},
            {"idc", s.idc},
            {"rtt_95", s.rtt95},
        };
    }
    return root.dump(2);
}

bool dialCacheFromJson(std::string_view json, std::vector<DialSample>& out) {
    out.clear();
    if (json.empty()) return false;
    try {
        const nlohmann::json root = nlohmann::json::parse(json.begin(), json.end());
        if (!root.is_object()) return false;
        for (auto it = root.begin(); it != root.end(); ++it) {
            const auto& v = it.value();
            if (!v.is_object()) continue;
            DialSample s;
            if (v.contains("ip") && v["ip"].is_string()) s.clientIp = v["ip"].get<std::string>();
            if (v.contains("isp") && v["isp"].is_string()) s.isp = v["isp"].get<std::string>();
            if (v.contains("country") && v["country"].is_string()) s.country = v["country"].get<std::string>();
            if (v.contains("province") && v["province"].is_string()) s.province = v["province"].get<std::string>();
            if (v.contains("city") && v["city"].is_string()) s.city = v["city"].get<std::string>();
            if (v.contains("area_type") && v["area_type"].is_number_integer()) s.areaType = v["area_type"].get<int>();
            if (v.contains("idc") && v["idc"].is_number_integer()) s.idc = v["idc"].get<int>();
            if (v.contains("rtt_95") && v["rtt_95"].is_number_integer()) s.rtt95 = v["rtt_95"].get<int>();
            if (v.contains("ts") && v["ts"].is_number_integer()) {
                s.ts = normalizeDialTsSec(v["ts"].get<int64_t>());
            }
            // 自动清洗旧版 Switch 端启发式合成的假记录（带 live_rtt 且 idc<=0）
            if (v.contains("live_rtt") && s.idc <= 0) {
                continue;
            }
            out.push_back(std::move(s));
        }
    } catch (...) {
        out.clear();
        return false;
    }
    return !out.empty();
}

bool parseWsEndpoint(std::string_view url, std::string& host, int& port) {
    const auto schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos) return false;
    const std::string scheme(url.substr(0, schemeEnd));
    if (scheme != "ws" && scheme != "wss" && scheme != "http" && scheme != "https") {
        return false;
    }
    std::string_view rest = url.substr(schemeEnd + 3);
    const auto slash = rest.find('/');
    if (slash != std::string_view::npos) rest = rest.substr(0, slash);
    const auto colon = rest.rfind(':');
    if (colon == std::string_view::npos) {
        host = std::string(rest);
        port = (scheme == "wss" || scheme == "https") ? 443 : 80;
        return !host.empty();
    }
    host = std::string(rest.substr(0, colon));
    const std::string portStr(rest.substr(colon + 1));
    if (host.empty() || portStr.empty()) return false;
    port = std::atoi(portStr.c_str());
    return port > 0 && port < 65536;
}

bool resolveDialEndpoint(const DialSample& s, std::string& outHost, int& outPort) {
    outHost.clear();
    outPort = 0;

    std::string wsHost;
    int wsPort = 0;
    bool wsHasExplicitPort = false;
    if (parseWsEndpoint(s.rttWsUrl, wsHost, wsPort)) {
        const auto schemeEnd = s.rttWsUrl.find("://");
        std::string_view rest = std::string_view(s.rttWsUrl).substr(schemeEnd + 3);
        const auto slash = rest.find('/');
        if (slash != std::string_view::npos) rest = rest.substr(0, slash);
        wsHasExplicitPort = (rest.rfind(':') != std::string_view::npos);
    } else {
        wsHost.clear();
        wsPort = 0;
    }

    std::string pingHost;
    int pingPort = 0;
    bool pingHasExplicitPort = false;
    {
        std::string_view p = s.rttPingUrl;
        while (!p.empty() && (p.front() == ' ' || p.front() == '\t')) p.remove_prefix(1);
        while (!p.empty() && (p.back() == ' ' || p.back() == '\t')) p.remove_suffix(1);
        if (!p.empty()) {
            if (p.find("://") != std::string_view::npos) {
                std::string tmpHost;
                int tmpPort = 0;
                if (parseWsEndpoint(p, tmpHost, tmpPort)) {
                    pingHost = std::move(tmpHost);
                    const auto schemeEnd = p.find("://");
                    std::string_view rest = p.substr(schemeEnd + 3);
                    const auto slash = rest.find('/');
                    if (slash != std::string_view::npos) rest = rest.substr(0, slash);
                    if (rest.rfind(':') != std::string_view::npos) {
                        pingPort = tmpPort;
                        pingHasExplicitPort = true;
                    }
                }
            } else {
                const auto colon = p.rfind(':');
                if (colon != std::string_view::npos) {
                    pingHost = std::string(p.substr(0, colon));
                    const std::string portStr(p.substr(colon + 1));
                    const int parsed = std::atoi(portStr.c_str());
                    if (parsed > 0 && parsed < 65536) {
                        pingPort = parsed;
                        pingHasExplicitPort = true;
                    }
                } else {
                    pingHost = std::string(p);
                }
            }
        }
    }

    // 优先使用 rtt_ping_address 里的直连 IPv4，跳过 Switch 端域名解析/劫持干扰。
    if (!pingHost.empty() && isValidIpv4Literal(pingHost)) {
        outHost = pingHost;
    } else if (!wsHost.empty()) {
        outHost = wsHost;
    } else {
        outHost = pingHost;
    }

    if (wsPort > 0 && (wsHasExplicitPort || !pingHasExplicitPort)) {
        outPort = wsPort;
    } else if (pingPort > 0) {
        outPort = pingPort;
    } else if (wsPort > 0) {
        outPort = wsPort;
    } else if (!outHost.empty()) {
        outPort = 443;
    }

    return !outHost.empty() && outPort > 0 && outPort < 65536;
}

std::string buildDialPointsUrl(std::string_view uuid, int64_t ugid, std::string_view flowId) {
    return std::string(kUnionDialPointsURL) + "?uuid=" + urlEncodeStrict(uuid) +
           "&ugid=" + std::to_string(ugid) + "&flow_id=" + urlEncodeStrict(flowId);
}

std::string describeApplySchema(std::string_view rawBodyJson) {
    if (rawBodyJson.empty()) return {};
    try {
        const nlohmann::json body = nlohmann::json::parse(rawBodyJson.begin(), rawBodyJson.end());
        if (!body.is_object()) return {};
        std::string out;
        auto appendKeys = [&out](const char* name, const nlohmann::json& obj) {
            if (!obj.is_object()) return;
            if (!out.empty()) out += ' ';
            out += name;
            out += '{';
            bool first = true;
            for (auto it = obj.begin(); it != obj.end(); ++it) {
                if (!first) out += ',';
                first = false;
                out += it.key();
            }
            out += '}';
        };
        if (body.contains("access_info") && body["access_info"].is_object()) {
            const auto& ai = body["access_info"];
            appendKeys("access_info", ai);
            if (ai.contains("area_type")) {
                out += " ai.area_type=" + ai["area_type"].dump();
            }
            if (ai.contains("idc")) {
                out += " ai.idc=" + ai["idc"].dump();
            }
        }
        if (body.contains("dialpoint")) appendKeys("dialpoint", body["dialpoint"]);
        return out;
    } catch (...) {
        return {};
    }
}

std::vector<DialSample> loadDialCache(const std::string& path) {
    std::vector<DialSample> out;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    std::string buf;
    char chunk[512];
    size_t n = 0;
    while ((n = std::fread(chunk, 1, sizeof(chunk), f)) > 0) {
        buf.append(chunk, n);
    }
    std::fclose(f);
    dialCacheFromJson(buf, out);
    return out;
}

bool saveDialCache(const std::string& path, const std::vector<DialSample>& samples) {
    const auto slash = path.find_last_of('/');
    if (slash != std::string::npos) {
        std::error_code ec;
        std::filesystem::create_directories(path.substr(0, slash), ec);
    }
    const std::string tmp = path + ".tmp";
    const std::string json = dialCacheToJson(trimDialCache(samples, kDialCacheEntries));
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const size_t written = std::fwrite(json.data(), 1, json.size(), f);
    const int flushRc = std::fflush(f);
    std::fclose(f);
    if (written != json.size() || flushRc != 0) {
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
    }
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tmp, rmEc);
        return false;
    }
    return true;
}

std::string extractRealUserIdFromToken(std::string_view token) {
    const auto firstDash = token.find('-');
    if (firstDash == std::string_view::npos || firstDash + 1 >= token.size()) {
        return std::string(token);
    }
    const auto secondDash = token.find('-', firstDash + 1);
    if (secondDash == std::string_view::npos) {
        return std::string(token.substr(firstDash + 1));
    }
    return std::string(token.substr(firstDash + 1, secondDash - firstDash - 1));
}

std::string buildEdgeLaunchBodyJson(const EdgeLaunchParams& p) {
    const int64_t cid = p.clientId > 0 ? p.clientId : unixMillisNow();
    nlohmann::json body = {
        {"clientId", cid},
        {"flowId", p.flowId},
        {"sdkVersion", kUnionSDKVersion},
        {"gid", p.pkgName},
        {"userId", p.userId},
        {"connectionType", "webrtcVideo"},
        {"videoLevel", std::clamp(p.videoLevel, 0, 4)},
        {"desiredWidth", p.width},
        {"desiredHeight", p.height},
        {"decoderHeightLimited", 2160},
        {"maxFps", p.maxFps},
        {"gamescreen", "landscape"},
        {"clientSupportHevc", Settings::instance().use_hevc() ? 1 : 0},
        {"withHWCursor", 0},
        {"clientType", "switch-handheld"},
        {"forceAudioDataChannel", 0},
        {"forwardIp", p.edgeIp},
        {"forwardPortType", 0},
        {"forwardPort", p.basePort},
        {"forwardPortV6", p.basePort},
        {"vibration", p.vibration},
        {"hostMethod", 0},
        {"joinMethod", 0},
        {"targetUuid", 0},
        {"aSessionId", p.aSessionId},
        {"vSessionId", p.vSessionId},
        {"cSessionId", p.cSessionId},
        {"deviceId", p.deviceId},
        {"startFlag", 0},
        {"supportVideoCodecProfiles", {4096, 8192, 1, 2, 4}},
        {"requestUseServerCursorData", true},
        {"enableVfr", 0},
        {"enableSEIInfo", 1},
        {"orientationType", 0},
        {"clientNetworkType", "2"},
        {"imeType", 0},
        {"keyboardType", 0},
        {"audioVolume", 100},
        {"screen_density", 320},
        {"localInputType", 0},
        {"recvDownloadDirChange", 0},
        {"bitrateGuidanceAdjustMode", p.vqFirst ? 1 : 0},
        {"supportSR", 0},
        {"supportPath", 1},
        {"supportCodecs", {0, 1}},
    };
    return body.dump();
}

bool parseEdgeLaunchResponse(std::string_view rawJson,
                             int basePort,
                             EdgeLaunchResult& out,
                             std::string* errOut) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(rawJson.begin(), rawJson.end());
    } catch (const std::exception& e) {
        if (errOut) *errOut = std::string("edge /launch JSON error: ") + e.what();
        return false;
    }
    if (!j.is_object()) {
        if (errOut) *errOut = "edge /launch response not JSON object";
        return false;
    }

    out = EdgeLaunchResult{};
    out.signalingPort = j.value("webrtcSignalingPort", 0);
    out.videoPort = j.value("videoPort", 0);
    out.audioPort = j.value("audioPort", 0);
    out.controlPort = j.value("controlPort", 0);
    out.remoteAddr = j.value("remoteAddr", "");
    out.cSessionId = j.value("cSessionId", "");
    if (j.contains("vpadReponseBody") && j["vpadReponseBody"].is_object()) {
        const auto& vp = j["vpadReponseBody"];
        out.vpadCapability = vp.value("vpadCapability", 0);
        out.maxVpadNum = vp.value("maxVpadNum", 0);
    }
    out.disableSctpEncrypt = j.value("disableSctpEncryption", false);
    out.supportRtcAnswerMode = j.value("supportRtcAnswerMode", 0);
    out.encodedWidth = j.value("encodedWidth", 0);
    out.encodedHeight = j.value("encodedHeight", 0);
    out.desktopWidth = j.value("desktopWidth", 0);
    out.desktopHeight = j.value("desktopHeight", 0);
    out.finalCodec = j.value("finalCodec", 0);

    if (j.contains("supportInputLabelList") && j["supportInputLabelList"].is_array()) {
        for (const auto& s : j["supportInputLabelList"]) {
            if (s.is_string()) {
                out.supportInputLabels.push_back(s.get<std::string>());
            }
        }
    }
    if (out.signalingPort == 0 && basePort > 0) {
        out.signalingPort = basePort + 15;
    }
    return true;
}

bool unionApply(std::string_view proData,
                int64_t pkgName,
                std::string_view deviceId,
                std::string_view userId,
                int width,
                int height,
                const std::vector<uint8_t>& pbLaunchGame,
                ApplyResult& out,
                std::string* errOut,
                const std::vector<DialSample>& dialHistory,
                int areaType,
                int tryAreaType,
                const std::atomic<bool>* cancel,
                bool* outTransportError) {
    if (outTransportError) {
        *outTransportError = false;
    }
#ifdef LEVELUP_NO_CURL
    (void)proData;
    (void)pkgName;
    (void)deviceId;
    (void)userId;
    (void)width;
    (void)height;
    (void)pbLaunchGame;
    (void)out;
    (void)dialHistory;
    (void)areaType;
    (void)tryAreaType;
    (void)cancel;
    if (errOut) *errOut = "curl disabled in host test build";
    return false;
#else
    const auto req = buildSignedUnionApplyRequest(proData, pkgName, deviceId, userId, width,
                                                  height, pbLaunchGame, {}, 0, dialHistory,
                                                  areaType, tryAreaType);

    long httpCode = 0;
    std::string respStr;
    CURLcode curlCode = CURLE_OK;
    std::string transportErr;

    bool ok = curlPostJson(req.url, req.bodyJson, "okhttp/3.12.0", false, 15L,
                           httpCode, respStr, curlCode, &transportErr, cancel);
    auto wasCancelled = [&]() {
        return curlCode == CURLE_ABORTED_BY_CALLBACK ||
               (cancel && cancel->load(std::memory_order_relaxed));
    };
    if (!ok && !wasCancelled() &&
        (curlCode == CURLE_PEER_FAILED_VERIFICATION ||
         curlCode == CURLE_SSL_CACERT_BADFILE ||
         curlCode == CURLE_SSL_CONNECT_ERROR)) {
        logWarn("union-access TLS verify failed (" + transportErr + "), retrying insecure fallback");
        ok = curlPostJson(req.url, req.bodyJson, "okhttp/3.12.0", true, 15L,
                          httpCode, respStr, curlCode, &transportErr, cancel);
    }
    if (!ok) {
        if (outTransportError) {
            *outTransportError = !wasCancelled();
        }
        if (errOut) *errOut = "unionApply request failed: " + transportErr;
        return false;
    }
    if (httpCode != 200) {
        if (errOut) *errOut = "unionApply HTTP " + std::to_string(httpCode) + ": " + truncateMsg(respStr);
        return false;
    }
    return parseUnionApplyResponse(respStr, out, errOut);
#endif
}

bool unionRelease(std::string_view flowId,
                  std::string_view lpUuid,
                  std::string_view deviceId,
                  int64_t pkgName,
                  bool kickRunning,
                  std::string* errOut,
                  const std::atomic<bool>* cancel,
                  long timeoutSec) {
#ifdef LEVELUP_NO_CURL
    (void)flowId;
    (void)lpUuid;
    (void)deviceId;
    (void)pkgName;
    (void)kickRunning;
    (void)cancel;
    (void)timeoutSec;
    if (errOut) *errOut = "curl disabled in host test build";
    return false;
#else
    if (flowId.empty()) {
        if (errOut) *errOut = "union release: empty flow id";
        return false;
    }

    const auto req =
        buildSignedUnionReleaseRequest(flowId, lpUuid, deviceId, pkgName, kickRunning);

    long httpCode = 0;
    std::string resp;
    CURLcode curlCode = CURLE_OK;
    std::string transportErr;
    const long safeTimeout = std::max<long>(1L, timeoutSec);
    bool ok = curlPostJson(req.url, req.bodyJson, "okhttp/3.12.0", false, safeTimeout,
                           httpCode, resp, curlCode, &transportErr, cancel);
    auto wasCancelled = [&]() {
        return curlCode == CURLE_ABORTED_BY_CALLBACK ||
               (cancel && cancel->load(std::memory_order_relaxed));
    };
    if (!ok && !wasCancelled() &&
        (curlCode == CURLE_PEER_FAILED_VERIFICATION ||
         curlCode == CURLE_SSL_CACERT_BADFILE ||
         curlCode == CURLE_SSL_CONNECT_ERROR)) {
        logWarn("union-release TLS verify failed (" + transportErr + "), retrying insecure fallback");
        ok = curlPostJson(req.url, req.bodyJson, "okhttp/3.12.0", true, safeTimeout,
                          httpCode, resp, curlCode, &transportErr, cancel);
    }
    if (!ok) {
        if (errOut) *errOut = "union release request failed: " + transportErr;
        return false;
    }
    if (httpCode != 200) {
        if (errOut) {
            *errOut = "union release HTTP " + std::to_string(httpCode) + ": " +
                      truncateMsg(resp);
        }
        return false;
    }
    nlohmann::json env;
    try {
        env = nlohmann::json::parse(resp.begin(), resp.end());
    } catch (...) {
        if (errOut) *errOut = "union release JSON error: " + truncateMsg(resp);
        return false;
    }
    const int code = env.contains("ret") ? env["ret"].value("code", -1) : -1;
    if (code != 0) {
        if (errOut) {
            *errOut = "union release failed " + std::to_string(code) + ": " +
                      (env.contains("ret") ? env["ret"].value("msg", "") : "");
        }
        return false;
    }
    return true;
#endif
}

bool dialFetchPoints(std::string_view lpUuid,
                     int64_t pkgName,
                     std::string_view flowId,
                     std::vector<DialSample>& out,
                     std::string* clientInfoOut,
                     std::string* errOut,
                     const std::atomic<bool>* cancel) {
    out.clear();
    if (clientInfoOut) clientInfoOut->clear();
#ifdef LEVELUP_NO_CURL
    (void)lpUuid;
    (void)pkgName;
    (void)flowId;
    (void)cancel;
    if (errOut) *errOut = "curl disabled in host test build";
    return false;
#else
    if (lpUuid.empty()) {
        if (errOut) *errOut = "dialpoints: empty uuid";
        return false;
    }
    const std::string url = buildDialPointsUrl(lpUuid, pkgName, flowId);
    long httpCode = 0;
    std::string resp;
    CURLcode curlCode = CURLE_OK;
    std::string transportErr;
    if (!curlGetText(url, "okhttp/3.12.0", 8L, httpCode, resp, curlCode, &transportErr, cancel)) {
        if (errOut) *errOut = "dialpoints request failed: " + transportErr;
        return false;
    }
    if (httpCode != 200) {
        if (errOut) *errOut = "dialpoints HTTP " + std::to_string(httpCode) + ": " + truncateMsg(resp);
        return false;
    }
    nlohmann::json env;
    try {
        env = nlohmann::json::parse(resp.begin(), resp.end());
    } catch (...) {
        if (errOut) *errOut = "dialpoints JSON error: " + truncateMsg(resp);
        return false;
    }
    const int code = env.contains("ret") ? env["ret"].value("code", -1) : -1;
    if (code != 0) {
        if (errOut) {
            *errOut = "dialpoints failed " + std::to_string(code) + ": " +
                      (env.contains("ret") ? env["ret"].value("msg", "") : "");
        }
        return false;
    }
    const nlohmann::json body = env.contains("body") && env["body"].is_object()
                                    ? env["body"]
                                    : nlohmann::json::object();
    const nlohmann::json ci = body.contains("client_info") && body["client_info"].is_object()
                                  ? body["client_info"]
                                  : nlohmann::json::object();
    const std::string clientIp = ci.value("ip_address", "");
    const std::string clientIsp = ci.value("isp", "");
    const std::string clientCountry = ci.value("country", "");
    const std::string clientProvince = ci.value("province", "");
    const std::string clientCity = ci.value("city", "");
    if (clientInfoOut) *clientInfoOut = clientIp;
    if (!body.contains("dial_points") || !body["dial_points"].is_array()) {
        if (errOut) *errOut = "dialpoints: missing dial_points";
        return false;
    }
    for (const auto& p : body["dial_points"]) {
        if (!p.is_object()) continue;
        DialSample s;
        s.clientIp = clientIp;
        s.areaType = p.value("area_type", 0);
        s.idc = p.value("idc", 0);
        // 官方 qualityReport/collection/e.java 写的是客户端运营商 client_info.isp
        s.isp = !clientIsp.empty() ? clientIsp : p.value("dial_isp", "");
        s.rttWsUrl = p.value("rtt_ws_url", "");
        s.rttPingUrl = p.value("rtt_ping_address", "");
        if (s.rttWsUrl.empty() && s.rttPingUrl.empty()) continue;
        s.country = clientCountry;
        s.province = clientProvince;
        s.city = clientCity;
        out.push_back(std::move(s));
    }
    return !out.empty();
#endif
}

int dialProbeOnceMs(std::string_view host, int port, int timeoutMs, std::string* errOut) {
    struct in_addr addr{};
    if (!resolveHostIpv4(host, addr, errOut)) {
        return -1;
    }
    return dialProbeIpv4OnceMs(addr, port, timeoutMs, nullptr, errOut);
}

std::vector<DialSample> dialProbe(std::vector<DialSample> points,
                                  int attempts,
                                  int timeoutMs,
                                  const std::atomic<bool>* stopFlag,
                                  int parallel) {
    if (attempts < 1) attempts = 1;
    if (parallel < 1) parallel = 1;

    auto probeOne = [attempts, timeoutMs, stopFlag](DialSample& p) {
        std::string host;
        int port = 0;
        if (!resolveDialEndpoint(p, host, port)) {
            p.rtt95 = kDialFailMs;
            p.ts = unixMillisNow() / 1000;
            logWarn("[Dial] area=" + std::to_string(p.areaType) + " idc=" + std::to_string(p.idc) +
                    " invalid endpoint p95=999ms");
            return;
        }
        std::string lastErr;
        std::vector<int> samples;
        samples.reserve(static_cast<size_t>(attempts));
        struct in_addr addr{};
        if (!resolveHostIpv4(host, addr, &lastErr)) {
            p.rtt95 = kDialFailMs;
            p.ts = unixMillisNow() / 1000;
            logWarn("[Dial] area=" + std::to_string(p.areaType) + " idc=" + std::to_string(p.idc) +
                    " " + host + ":" + std::to_string(port) + " p95=999ms err=" + lastErr);
            return;
        }
        for (int i = 0; i < attempts; ++i) {
            if (stopFlag && stopFlag->load()) break;
            std::string err;
            const int ms = dialProbeIpv4OnceMs(addr, port, timeoutMs, stopFlag, &err);
            const bool sockErr = (ms < 0 && err.rfind("socket errno=", 0) == 0);
            if (ms < 0 && !err.empty()) {
                lastErr = std::move(err);
            }
            samples.push_back(ms < 0 || ms >= kDialFailMs ? kDialFailMs : ms);
            if (i + 1 < attempts) {
                std::this_thread::sleep_for(std::chrono::milliseconds(sockErr ? 200 : 60));
            }
        }
        p.rtt95 = dialP95(std::move(samples));
        p.ts = unixMillisNow() / 1000;
        if (p.rtt95 < kDialFailMs) {
            logInfo("[Dial] area=" + std::to_string(p.areaType) + " idc=" + std::to_string(p.idc) +
                    " " + host + ":" + std::to_string(port) + " p95=" +
                    std::to_string(p.rtt95) + "ms");
        } else {
            logWarn("[Dial] area=" + std::to_string(p.areaType) + " idc=" + std::to_string(p.idc) +
                    " " + host + ":" + std::to_string(port) + " p95=" +
                    std::to_string(p.rtt95) + "ms" +
                    (lastErr.empty() ? std::string() : (" err=" + lastErr)));
        }
    };

    if (parallel == 1 || points.size() <= 1) {
        for (auto& p : points) {
            if (stopFlag && stopFlag->load()) break;
            probeOne(p);
        }
        return points;
    }

    // 并发路数很少（默认 2），直接按步长分片即可，避免给 Wi-Fi 队列加压
    std::vector<std::thread> workers;
    workers.reserve(static_cast<size_t>(parallel - 1));
    auto work = [&points, parallel, &probeOne, stopFlag](size_t offset) {
        for (size_t i = offset; i < points.size(); i += static_cast<size_t>(parallel)) {
            if (stopFlag && stopFlag->load()) return;
            probeOne(points[i]);
        }
    };
    for (int w = 1; w < parallel; ++w) {
        workers.emplace_back(work, static_cast<size_t>(w));
    }
    work(0);
    for (auto& t : workers) {
        if (t.joinable()) t.join();
    }
    return points;
}

int dialPrewarm(std::string_view lpUuid,
                int64_t ugid,
                const std::string& cachePath,
                const std::atomic<bool>* cancel) {
    if (lpUuid.empty() || ugid <= 0) {
        logInfo("[Dial] prewarm skipped (uuid/pkg not learned yet)");
        return 0;
    }
#ifdef LEVELUP_NO_CURL
    (void)cachePath;
    (void)cancel;
    logInfo("[Dial] prewarm skipped (curl disabled)");
    return 0;
#else
    auto cache = loadDialCache(cachePath);
    std::string clientIp;
    std::string err;
    std::vector<DialSample> points;
    if (!dialFetchPoints(lpUuid, ugid, "", points, &clientIp, &err, cancel)) {
        logWarn("[Dial] prewarm fetch failed: " + err);
        return 0;
    }
    if (cancel && cancel->load()) {
        return 0;
    }
    const int64_t nowSec = unixMillisNow() / 1000;
    if (shouldSkipDialProbe(cache, points, clientIp, nowSec)) {
        logInfo("[Dial] prewarm skipped (cooldown active for " + clientIp +
                ", all " + std::to_string(points.size()) + " points failed recently)");
        return 0;
    }
    logInfo("[Dial] prewarm points=" + std::to_string(points.size()) +
            " clientIp=" + clientIp);
    auto probed = dialProbe(std::move(points), kDialAttemptsDefault, kDialTimeoutMs, cancel,
                            kDialParallelDefault);
    if (cancel && cancel->load()) {
        return 0;
    }
    cache = mergeDialCache(std::move(cache), probed);
    if (!saveDialCache(cachePath, cache)) {
        logWarn(std::string("[Dial] prewarm cache save failed: ") + cachePath);
        return 0;
    }
    int reachable = 0;
    for (const auto& s : probed) {
        if (s.rtt95 > 0 && s.rtt95 < kDialFailMs) ++reachable;
    }
    logInfo("[Dial] prewarm done entries=" + std::to_string(cache.size()) +
            " reachable=" + std::to_string(reachable) + "/" + std::to_string(probed.size()));
    return static_cast<int>(cache.size());
#endif
}

bool edgeLaunch(const EdgeLaunchParams& params,
                EdgeLaunchResult& out,
                std::string* errOut,
                const std::atomic<bool>* cancel,
                bool* outTransportError) {
    if (outTransportError) {
        *outTransportError = false;
    }
#ifdef LEVELUP_NO_CURL
    (void)params;
    (void)out;
    (void)cancel;
    if (errOut) *errOut = "curl disabled in host test build";
    return false;
#else
    const std::string url = "https://" + params.edgeIp + ":" +
                            std::to_string(params.basePort + 4) + "/launch";
    const std::string bodyJson = buildEdgeLaunchBodyJson(params);

    long httpCode = 0;
    std::string respStr;
    CURLcode curlCode = CURLE_OK;
    std::string transportErr;

    if (!curlPostJson(url, bodyJson, "okhttp/3.12.0", true, 20L,
                      httpCode, respStr, curlCode, &transportErr, cancel)) {
        if (outTransportError) {
            *outTransportError = (curlCode != CURLE_ABORTED_BY_CALLBACK) &&
                                 !(cancel && cancel->load(std::memory_order_relaxed));
        }
        if (errOut) *errOut = "edge /launch failed: " + transportErr;
        return false;
    }
    if (httpCode != 200) {
        if (errOut) *errOut = "edge /launch HTTP " + std::to_string(httpCode) + ": " + truncateMsg(respStr);
        return false;
    }
    return parseEdgeLaunchResponse(respStr, params.basePort, out, errOut);
#endif
}

std::string buildEdgeAddVPadBodyJson(std::string_view flowId,
                                     std::string_view cSessionId,
                                     int dpadId,
                                     std::string_view vpadName) {
    nlohmann::json body = {
        {"flowId", std::string(flowId)},
        {"cSessionId", std::string(cSessionId)},
        {"dpadId", dpadId},
        {"vpadName", std::string(vpadName)},
    };
    return body.dump();
}

bool parseEdgeAddVPadResponse(std::string_view rawJson,
                              EdgeVPadResult& out,
                              std::string* errOut) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(rawJson.begin(), rawJson.end());
    } catch (const std::exception& e) {
        if (errOut) *errOut = std::string("edge /addVPad2 JSON error: ") + e.what();
        return false;
    }
    if (!j.is_object()) {
        if (errOut) *errOut = "edge /addVPad2 response not JSON object";
        return false;
    }
    out = EdgeVPadResult{};
    out.retCode = j.value("retCode", -1);
    out.codeDesc = j.value("codeDesc", "");
    out.vpadId = j.value("vpadId", 0);
    out.dpadId = j.value("dpadId", 0);
    return true;
}

std::string buildEdgeRemoveVPadBodyJson(std::string_view flowId,
                                        std::string_view cSessionId,
                                        int vpadId,
                                        int dpadId) {
    nlohmann::json body = {
        {"flowId", std::string(flowId)},
        {"cSessionId", std::string(cSessionId)},
        {"vpadId", vpadId},
        {"dpadId", dpadId},
    };
    return body.dump();
}

bool edgeAddVPad(std::string_view edgeIp,
                 int basePort,
                 std::string_view flowId,
                 std::string_view cSessionId,
                 int dpadId,
                 std::string_view vpadName,
                 EdgeVPadResult& out,
                 std::string* errOut,
                 const std::atomic<bool>* cancel) {
#ifdef LEVELUP_NO_CURL
    (void)edgeIp;
    (void)basePort;
    (void)flowId;
    (void)cSessionId;
    (void)dpadId;
    (void)vpadName;
    (void)out;
    (void)cancel;
    if (errOut) *errOut = "curl disabled in host test build";
    return false;
#else
    const std::string url = "https://" + std::string(edgeIp) + ":" +
                            std::to_string(basePort + 4) + "/addVPad2";
    const std::string bodyJson = buildEdgeAddVPadBodyJson(flowId, cSessionId, dpadId, vpadName);
    long httpCode = 0;
    std::string respStr;
    CURLcode curlCode = CURLE_OK;
    std::string transportErr;
    if (!curlPostJson(url, bodyJson, "okhttp/3.12.0", true, 8L,
                      httpCode, respStr, curlCode, &transportErr, cancel)) {
        if (errOut) *errOut = "edge /addVPad2 failed: " + transportErr;
        return false;
    }
    if (httpCode != 200) {
        if (errOut) *errOut = "edge /addVPad2 HTTP " + std::to_string(httpCode) + ": " + truncateMsg(respStr);
        return false;
    }
    if (!parseEdgeAddVPadResponse(respStr, out, errOut)) {
        return false;
    }
    if (out.retCode != 0 || out.vpadId <= 0) {
        if (errOut) {
            *errOut = "edge /addVPad2 retCode=" + std::to_string(out.retCode) +
                      " desc=" + out.codeDesc;
        }
        return false;
    }
    return true;
#endif
}

bool edgeRemoveVPad(std::string_view edgeIp,
                    int basePort,
                    std::string_view flowId,
                    std::string_view cSessionId,
                    int vpadId,
                    int dpadId,
                    std::string* errOut,
                    long timeoutSec) {
#ifdef LEVELUP_NO_CURL
    (void)edgeIp;
    (void)basePort;
    (void)flowId;
    (void)cSessionId;
    (void)vpadId;
    (void)dpadId;
    (void)timeoutSec;
    if (errOut) *errOut = "curl disabled in host test build";
    return false;
#else
    const std::string url = "https://" + std::string(edgeIp) + ":" +
                            std::to_string(basePort + 4) + "/removeVPad2";
    const std::string bodyJson = buildEdgeRemoveVPadBodyJson(flowId, cSessionId, vpadId, dpadId);
    long httpCode = 0;
    std::string respStr;
    CURLcode curlCode = CURLE_OK;
    std::string transportErr;
    if (!curlPostJson(url, bodyJson, "okhttp/3.12.0", true, std::max<long>(1L, timeoutSec),
                      httpCode, respStr, curlCode, &transportErr, nullptr)) {
        if (errOut) *errOut = "edge /removeVPad2 failed: " + transportErr;
        return false;
    }
    if (httpCode != 200) {
        if (errOut) *errOut = "edge /removeVPad2 HTTP " + std::to_string(httpCode) + ": " + truncateMsg(respStr);
        return false;
    }
    return true;
#endif
}

// ---------------- BEClient ----------------

BEClient::~BEClient() {
    m_alive->store(false);
    close();
}

void BEClient::setVPadCallback(VPadCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_vpadCb = std::move(cb);
}

void BEClient::setDisconnectCallback(DisconnectCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_disconnectCb = std::move(cb);
}

void BEClient::setChargeCallback(ChargeCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_chargeCb = std::move(cb);
}

bool BEClient::connect(std::string_view host,
                       int port,
                       std::string_view token,
                       std::string_view deviceId,
                       int timeoutMs,
                       std::string* errOut,
                       const std::atomic<bool>* cancel) {
#ifdef LEVELUP_NO_RTC
    (void)host;
    (void)port;
    (void)token;
    (void)deviceId;
    (void)timeoutMs;
    (void)cancel;
    if (errOut) *errOut = "libdatachannel disabled in host test build";
    return false;
#else
    if (isExiting() || (cancel && cancel->load(std::memory_order_relaxed))) {
        if (errOut) *errOut = "已取消连接";
        return false;
    }
    close();

    m_deviceId = std::string(deviceId);
    m_token = std::string(token);
    m_closing.store(false);
    m_connected.store(false);
    m_openDone.store(false);
    m_openError.clear();
    m_hbPeriodMs.store(5000);
    m_hbAckCount.store(0);
    {
        std::lock_guard lock(m_stateMu);
        m_hasResource = false;
        m_resource = GameResource{};
        m_hasFatalLaunchError = false;
        m_fatalLaunchError.clear();
    }

    const std::string connId = "1_" + std::to_string(unixMillisNow()) + "_99";
    const std::string url = "ws://" + std::string(host) + ":" + std::to_string(port) +
                            "/v1/endpoint?token=" + urlEncodeStrict(m_token) +
                            "&dev_type=2&dev_id=" + urlEncodeStrict(m_deviceId) +
                            "&conn_id=" + connId + "&conn_seq=1";

    levelup::net::markRtcRuntimeActive();

    rtc::WebSocket::Configuration cfg;
    cfg.pingInterval = std::chrono::milliseconds(0); // App sends cmd=5 CGReqHeartbeat manually
    cfg.connectionTimeout = std::chrono::milliseconds(timeoutMs);

    m_ws = std::make_shared<rtc::WebSocket>(cfg);
    std::shared_ptr<std::atomic<bool>> alive = m_alive;

    m_ws->onOpen([this, alive]() {
        if (!alive->load()) return;
        m_connected.store(true);
        m_openDone.store(true);
        m_stateCv.notify_all();
    });

    m_ws->onError([this, alive](std::string err) {
        if (!alive->load()) return;
        {
            std::lock_guard lock(m_stateMu);
            if (!m_openDone.load() && m_openError.empty()) {
                m_openError = err;
            }
        }
        m_openDone.store(true);
        m_stateCv.notify_all();
    });

    m_ws->onClosed([this, alive]() {
        if (!alive->load()) return;
        const bool wasConnected = m_connected.exchange(false);
        const bool expectedClose = m_closing.load();
        if (!m_openDone.load()) {
            std::lock_guard lock(m_stateMu);
            if (m_openError.empty()) {
                m_openError = "WebSocket closed before open";
            }
            m_openDone.store(true);
        }
        {
            std::lock_guard lock(m_stateMu);
            if (!m_hasResource && !m_hasFatalLaunchError) {
                m_hasFatalLaunchError = true;
                m_fatalLaunchError = m_openError.empty() ? "BE WebSocket closed" : m_openError;
            }
        }
        m_stateCv.notify_all();
        m_hbCv.notify_all();

        if (wasConnected && !expectedClose) {
            DisconnectCallback cb;
            {
                std::lock_guard lock(m_cbMu);
                cb = m_disconnectCb;
            }
            if (cb) {
                cb(m_openError.empty() ? "BE WebSocket closed" : m_openError);
            }
        }
    });

    m_ws->onMessage([this, alive](rtc::message_variant msg) {
        if (!alive->load()) return;
        if (std::holds_alternative<rtc::binary>(msg)) {
            const auto& bin = std::get<rtc::binary>(msg);
            handleIncomingBinary(reinterpret_cast<const uint8_t*>(bin.data()), bin.size());
        }
    });

    try {
        m_ws->open(url);
    } catch (const std::exception& e) {
        if (errOut) *errOut = std::string("BE WebSocket open exception: ") + e.what();
        levelup::net::retireRtcObject(std::move(m_ws));
        m_ws.reset();
        return false;
    }

    std::unique_lock lock(m_stateMu);
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(1, timeoutMs));
    bool cancelled = false;
    while (!m_openDone.load()) {
        if (isExiting() || (cancel && cancel->load(std::memory_order_relaxed))) {
            cancelled = true;
            break;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            break;
        }
        const auto slice = std::min<std::chrono::steady_clock::duration>(
            std::chrono::milliseconds(100), deadline - now);
        m_stateCv.wait_for(lock, slice);
    }
    if (cancelled || (cancel && cancel->load(std::memory_order_relaxed))) {
        if (errOut) *errOut = "已取消连接";
        lock.unlock();
        close();
        return false;
    }
    if (!m_openDone.load()) {
        if (errOut) *errOut = "BE WebSocket connect timeout";
        lock.unlock();
        close();
        return false;
    }
    if (!m_connected.load()) {
        if (errOut) *errOut = m_openError.empty() ? "BE WebSocket connect failed" : m_openError;
        lock.unlock();
        close();
        return false;
    }
    return true;
#endif
}

void BEClient::close() {
    m_closing.store(true);
    stopHeartbeat();
#ifndef LEVELUP_NO_RTC
    std::shared_ptr<rtc::WebSocket> ws;
    {
        std::lock_guard lock(m_writeMu);
        ws = std::move(m_ws);
    }
    if (ws) {
        try {
            ws->onOpen(nullptr);
            ws->onError(nullptr);
            ws->onClosed(nullptr);
            ws->onMessage(nullptr);
            ws->forceClose();
        } catch (...) {
        }
        levelup::net::retireRtcObject(std::move(ws));
    }
#endif
    m_connected.store(false);
    m_stateCv.notify_all();
}

bool BEClient::sendCommand(uint32_t cmd, const std::vector<uint8_t>& payload, std::string* errOut) {
#ifdef LEVELUP_NO_RTC
    (void)cmd;
    (void)payload;
    if (errOut) *errOut = "libdatachannel disabled";
    return false;
#else
    std::lock_guard lock(m_writeMu);
    if (!m_ws || !m_connected.load()) {
        if (errOut) *errOut = "BE WebSocket not connected";
        return false;
    }
    const auto packet = encodeCGMessage(cmd, payload);
    try {
        return m_ws->send(reinterpret_cast<const std::byte*>(packet.data()), packet.size());
    } catch (const std::exception& e) {
        if (errOut) *errOut = e.what();
        return false;
    }
#endif
}

bool BEClient::sendLaunch(const std::vector<uint8_t>& pbLaunchGame, std::string* errOut) {
    return sendCommand(kCmdReqLaunchGame, pbLaunchGame, errOut);
}

bool BEClient::sendHeartbeat(int64_t seq) {
    return sendCommand(kCmdReqHeartbeat, buildHeartbeatReq(seq, m_token));
}

void BEClient::startHeartbeat() {
    stopHeartbeat();
    m_hbStop.store(false);
    m_hbThread = std::thread([this]() { heartbeatLoop(); });
}

void BEClient::stopHeartbeat() {
    m_hbStop.store(true);
    m_hbCv.notify_all();
    if (m_hbThread.joinable()) {
        m_hbThread.join();
    }
}

void BEClient::heartbeatLoop() {
    int64_t seq = 0;
    while (!m_hbStop.load() && !m_closing.load()) {
        ++seq;
        if (!sendHeartbeat(seq)) {
            logWarn("[BE] heartbeat send failed");
            break;
        }
        int64_t ms = m_hbPeriodMs.load();
        if (ms < 2000) ms = 5000;
        if (ms > 30000) ms = 30000;

        std::unique_lock lock(m_hbMu);
        m_hbCv.wait_for(lock, std::chrono::milliseconds(ms),
                        [this]() { return m_hbStop.load() || m_closing.load(); });
    }
}

void BEClient::handleIncomingBinary(const uint8_t* data, size_t len) {
    CGMessage msg;
    std::string decodeErr;
    const bool decoded = decodeCGMessage(data, len, msg, &decodeErr);
    if (!decoded && msg.cmd == 0) {
        return;
    }

    if (msg.cmd == kCmdRspHeartbeat) {
        const auto rsp = parseHeartbeatRsp(msg.payload.data(), msg.payload.size());
        const int64_t count = m_hbAckCount.fetch_add(1) + 1;
        if (rsp.periodMs >= 1000 && rsp.periodMs <= 60000) {
            m_hbPeriodMs.store(rsp.periodMs);
        }
        if (count == 1 || rsp.errcode != 0 || count % 12 == 0) {
            logInfo("[BE] heartbeat ACK #" + std::to_string(count) +
                    " err=" + std::to_string(rsp.errcode) +
                    " period=" + std::to_string(rsp.periodMs) + "ms");
        }
        return;
    }

    if (msg.cmd == kCmdCfmStreamStatus) {
        const auto rsp = parseHeartbeatRsp(msg.payload.data(), msg.payload.size());
        logInfo("[BE] StreamStatus ACK (cmd=38) err=" + std::to_string(rsp.errcode));
        return;
    }

    if (msg.cmd == kCmdRspAllocVPad) {
        const auto rsp = parseAllocVPadRsp(msg.payload.data(), msg.payload.size());
        logInfo("[BE] AllocVPad Rsp (cmd=34) ok=" + std::to_string(rsp.ok ? 1 : 0) +
                " vpadId=" + std::to_string(rsp.vpadId) +
                " dpadId=" + std::to_string(rsp.dpadId) +
                " err=" + std::to_string(rsp.errcode));
        if (rsp.ok) {
            VPadCallback cb;
            {
                std::lock_guard lock(m_cbMu);
                cb = m_vpadCb;
            }
            if (cb) {
                cb(rsp.vpadId, rsp.dpadId, rsp.errcode);
            }
        }
        return;
    }

    if (msg.cmd == kCmdRspFreeVPad) {
        const auto rsp = parseHeartbeatRsp(msg.payload.data(), msg.payload.size());
        logInfo("[BE] FreeVPad Rsp (cmd=36) err=" + std::to_string(rsp.errcode));
        return;
    }

    if (msg.cmd == kCmdNtfGameCharge) {
        ytcx::GameChargeNotify notify;
        std::string parseErr;
        if (!parseGameChargeNotify(msg.payload.data(), msg.payload.size(), notify, &parseErr)) {
            logWarn("[BE] cmd=29 GameCharge parse failed: " + parseErr);
            return;
        }
        logInfo("[BE] cmd=29 GameCharge event=" + std::to_string(notify.chargeEvent) +
                " left=" + std::to_string(notify.leftDuration) +
                " used=" + std::to_string(notify.usedDuration) +
                " oldLeft=" + std::to_string(notify.oldLeftDuration) +
                " effectTs=" + std::to_string(notify.effectTimestamp) +
                " uid=" + std::to_string(notify.uid) + " gid=" + std::to_string(notify.gid));
        ChargeCallback cb;
        {
            std::lock_guard lock(m_cbMu);
            cb = m_chargeCb;
        }
        if (cb) {
            cb(notify);
        }
        return;
    }

    if (msg.cmd == kCmdNtfGameStatus) {
        std::vector<ProtoField> fields;
        if (!parseFields(msg.payload.data(), msg.payload.size(), fields)) {
            return;
        }
        const uint64_t st = getFieldU64(fields, 3, 0);
        const auto* resBytes = getFieldBytes(fields, 6);
        logDebug("[BE] cmd=17 gameStatus=" + std::to_string(st) +
                 " resLen=" + std::to_string(resBytes ? resBytes->size() : 0));
        if (resBytes && !resBytes->empty()) {
            GameResource res;
            if (parseGameResource(resBytes->data(), resBytes->size(), res) &&
                !res.ipv4.empty() && res.basePort > 0) {
                std::lock_guard lock(m_stateMu);
                if (!m_hasResource) {
                    m_resource = std::move(res);
                    m_hasResource = true;
                    m_stateCv.notify_all();
                }
            }
        }
        return;
    }

    if (msg.cmd == kCmdRspLaunchGame) {
        const std::string text(reinterpret_cast<const char*>(msg.payload.data()), msg.payload.size());
        if (text.find("another game running") != std::string::npos ||
            text.find("running") != std::string::npos) {
            logWarn("[BE] cmd=8 indicates another game running; sending ExitGame");
            sendExit(0);
            {
                std::lock_guard lock(m_stateMu);
                m_hasFatalLaunchError = true;
                m_fatalLaunchError = "云端已有游戏在运行 (another game running)";
            }
            m_stateCv.notify_all();
        }
        return;
    }
}

bool BEClient::waitResource(int timeoutMs,
                            GameResource& out,
                            std::string* errOut,
                            const std::atomic<bool>* cancel) {
    std::unique_lock lock(m_stateMu);
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(1, timeoutMs));
    bool cancelled = false;
    while (!m_hasResource && !m_hasFatalLaunchError && !m_closing.load()) {
        if (isExiting() || (cancel && cancel->load(std::memory_order_relaxed))) {
            cancelled = true;
            break;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            break;
        }
        const auto slice = std::min<std::chrono::steady_clock::duration>(
            std::chrono::milliseconds(100), deadline - now);
        m_stateCv.wait_for(lock, slice);
    }
    if (m_hasResource) {
        out = m_resource;
        return true;
    }
    if (m_hasFatalLaunchError) {
        if (errOut) *errOut = m_fatalLaunchError;
        return false;
    }
    if (cancelled || (cancel && cancel->load(std::memory_order_relaxed))) {
        if (errOut) *errOut = "已取消连接";
        return false;
    }
    if (!m_closing.load()) {
        if (errOut) *errOut = "等待边缘节点资源超时";
        return false;
    }
    if (errOut) *errOut = "BE 连接已关闭";
    return false;
}

bool BEClient::sendStreamStatus(bool playing) {
    return sendCommand(kCmdNtfStreamStatus, buildStreamStatusNtf(playing, m_token));
}

bool BEClient::sendAllocVPad(std::string_view vpadCert, int padIndex, int usage, int dpadId) {
    return sendCommand(kCmdReqAllocVPad, buildAllocVPadReq(m_token, vpadCert, padIndex, usage, 0, {}, dpadId));
}

bool BEClient::freeVPad(int vpadId, int dpadId) {
    return sendCommand(kCmdReqFreeVPad, buildFreeVPadReq(m_token, vpadId, dpadId));
}

bool BEClient::releaseVPad(int vpadId) {
    return sendCommand(kCmdReqRecycleVPad, buildRecycleVPadReq(m_token, vpadId));
}

bool BEClient::sendExit(int64_t pkgName) {
    return sendCommand(kCmdReqExitGame, buildExitGameReq(m_token, pkgName));
}

} // namespace levelup::ytcx
