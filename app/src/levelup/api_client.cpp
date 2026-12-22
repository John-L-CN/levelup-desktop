#include "levelup/api_client.hpp"

#include "levelup/crypto_util.hpp"
#include "levelup/exit_guard.hpp"
#include "levelup/log.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <optional>
#include <vector>

#ifndef LEVELUP_NO_CURL
#include <curl/curl.h>
#endif

namespace levelup::api {
namespace {

// 公共参数的固定取值（服务端用于统计来源），不提供界面或配置入口。
constexpr std::string_view kClientVariant = "daxia";

std::string jsonEscapeInline(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c >= 0x20) {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string jsonScalarToParamString(const nlohmann::json& v) {
    if (v.is_string()) {
        return v.get<std::string>();
    }
    if (v.is_boolean()) {
        return v.get<bool>() ? "true" : "false";
    }
    if (v.is_number_integer()) {
        return std::to_string(v.get<int64_t>());
    }
    if (v.is_number_unsigned()) {
        return std::to_string(v.get<uint64_t>());
    }
    if (v.is_number_float()) {
        return v.dump();
    }
    if (v.is_null()) {
        return {};
    }
    return v.dump();
}

std::string anyIdToString(const nlohmann::json& j) {
    if (j.is_string()) return j.get<std::string>();
    if (j.is_number_integer()) return std::to_string(j.get<int64_t>());
    if (j.is_number_unsigned()) return std::to_string(j.get<uint64_t>());
    return {};
}

std::string truncateMsg(std::string_view s, size_t n = 200) {
    if (s.size() <= n) return std::string(s);
    return std::string(s.substr(0, n)) + "...";
}

#ifndef LEVELUP_NO_CURL
std::atomic<bool> g_preferInsecureTls{false};

struct CurlBuffer {
    std::vector<uint8_t> data;
    size_t maxBytes = 8 * 1024 * 1024;
    bool overflow = false;
};

size_t curlWriteCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const size_t total = size * nmemb;
    auto* buf = static_cast<CurlBuffer*>(userdata);
    if (!buf || total == 0) return total;
    if (buf->data.size() + total > buf->maxBytes) {
        buf->overflow = true;
        return 0;
    }
    const auto* u8 = reinterpret_cast<const uint8_t*>(ptr);
    buf->data.insert(buf->data.end(), u8, u8 + total);
    return total;
}

struct CurlAbortContext {
    const std::atomic<bool>* cancel = nullptr;
    bool critical = false;
};

// 会话/大厅主动取消或系统发出退出请求后立刻中断在途请求：避免退出/停止路径阻塞 UI。
int curlAbortOnExitCallback(void* clientp,
                            curl_off_t dltotal,
                            curl_off_t dlnow,
                            curl_off_t ultotal,
                            curl_off_t ulnow) {
    (void)dltotal;
    (void)dlnow;
    (void)ultotal;
    (void)ulnow;
    const auto* ctx = static_cast<const CurlAbortContext*>(clientp);
    if (ctx && ctx->cancel && ctx->cancel->load(std::memory_order_relaxed)) {
        return 1;
    }
    // 关键请求（如退出且有联网实例时的 stopGame）不因系统退出打断，其余在途请求退出时立即取消。
    const bool isCrit = inCriticalRequest() || (ctx && ctx->critical);
    return (isExiting() && !isCrit) ? 1 : 0;
}

bool performCurlRequest(const std::string& url,
                        const std::string* postBody,
                        const char* userAgent,
                        bool insecureTls,
                        long timeoutSec,
                        long connectTimeoutSec,
                        size_t maxBytes,
                        const std::atomic<bool>* cancel,
                        bool critical,
                        long& outHttpCode,
                        std::vector<uint8_t>& outBody,
                        CURLcode& outCurlCode,
                        std::string* errOut) {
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
    buf.maxBytes = maxBytes;

    CurlAbortContext abortCtx{cancel, critical};

    struct curl_slist* headers = nullptr;
    if (postBody != nullptr) {
        headers = curl_slist_append(headers, "Content-Type: application/json; charset=utf-8");
    }

    const long safeTimeout = std::max<long>(1L, timeoutSec);
    const long safeConnect = std::max<long>(1L, std::min<long>(safeTimeout, connectTimeoutSec));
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
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlAbortOnExitCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &abortCtx);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
    if (userAgent && userAgent[0] != '\0') {
        curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent);
    }
    if (headers) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }
    if (postBody != nullptr) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postBody->data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(postBody->size()));
    }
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
        outBody = std::move(buf.data);
    } else if (errOut) {
        *errOut = buf.overflow ? "response exceeded maxBytes" : curl_easy_strerror(outCurlCode);
    }

    if (headers) {
        curl_slist_free_all(headers);
    }
    curl_easy_cleanup(curl);
    return outCurlCode == CURLE_OK;
}
#endif

} // namespace

// 设备档案（服务端机型判定唯一来源）：
//   - clientInfo 全程按官方 Android 客户端逐字节同构，键顺序不可改（服务端取前 50 字符做签名与风控）
//   - 机型其余字段取自真机联想拯救者 Y700 四代（TB322FC）的 getprop / wm size；
//     model / device 两项上报客户端自身的机型标识 dxlinuxtv（Linux TV 端），
//     manufacturer / product / board 仍为官方统计标识 Nintendo，
//     见 Switch/.devdocs/DEVICE_MODEL_SPOOF.md 的「真机指纹采集」一节
//   - deviceId / androidId 由调用方传入（config.json 首次运行随机 32 hex，即"真机生成"语义），此处不拼接、不覆盖
constexpr const char* kDeviceProfileY700Gen4 =
    "{\"screen\":\"3040*1904\",\"os\":\"16\",\"sdkVersion\":36,\"deviceId\":\"";
constexpr const char* kDeviceProfileY700Gen4Tail =
    "\",\"androidId\":\"";
constexpr const char* kDeviceProfileY700Gen4Tail2 =
    "\",\"brand\":\"Lenovo\",\"model\":\"dxlinuxtv\",\"manufacturer\":\"Nintendo\",\"device\":\"dxlinuxtv\","
    "\"product\":\"Nintendo\",\"board\":\"Nintendo\",\"hardware\":\"qcom\","
    "\"incremental\":\"TB322FC_CN_OPEN_USER_Q00041.1_W_ZUXOS_1.5.10.259_ST_260611\","
    "\"isAdbEnabled\":true,\"isDeviceRooted\":false,\"cpuAbi\":\"arm64-v8a\","
    "\"networkType\":\"WIFI\",\"carrier\":\"\",\"ipAddressIpv4\":\"\",\"ipAddress\":\"\"}";

std::string buildClientInfoJson(std::string_view deviceId) {
    const std::string escaped = jsonEscapeInline(deviceId);
    std::string s;
    s.reserve(480);
    s += kDeviceProfileY700Gen4;
    s += escaped;
    s += kDeviceProfileY700Gen4Tail;
    s += escaped;
    s += kDeviceProfileY700Gen4Tail2;
    return s;
}

std::string signParams(const std::map<std::string, std::string>& params, std::string_view signKey) {
    std::vector<std::string> items;
    items.reserve(params.size());
    for (const auto& [k, val] : params) {
        if (k == "sig" || val.empty()) {
            continue;
        }
        std::string truncated = val.size() > 50 ? val.substr(0, 50) : val;
        items.push_back(k + "=" + truncated);
    }
    std::sort(items.begin(), items.end());
    std::string joined;
    for (const auto& item : items) {
        joined += item;
    }
    joined.append(signKey.data(), signKey.size());
    return md5HexLower(joined);
}

std::map<std::string, std::string> buildSignedParams(const nlohmann::json& body,
                                                     std::string_view deviceId,
                                                     const Credentials& cred,
                                                     int64_t timestampMs) {
    std::map<std::string, std::string> params;
    auto add = [&](const std::string& k, const std::string& v) {
        if (!v.empty()) {
            params[k] = v;
        }
    };

    if (body.is_object()) {
        for (auto it = body.begin(); it != body.end(); ++it) {
            add(it.key(), jsonScalarToParamString(it.value()));
        }
    }

    const int64_t tMs = timestampMs > 0 ? timestampMs : unixMillisNow();
    add("t", std::to_string(tMs));
    add("appVer", kAppVer);
    add("appVerCode", kAppVerCode);
    add("streamingVer", kStreamVer);
    add("streamingVerCode", kStreamVerCode);
    add("clientInfo", buildClientInfoJson(deviceId));
    add("apiKey", kApiKey);
    add("channelCode", std::string(kClientVariant));
    add("sessionKey", cred.sessionKey);
    add("ciKey", cred.ciKey);
    params["sig"] = signParams(params, kSignKey);
    return params;
}

std::string buildSignedPayloadJson(const nlohmann::json& body,
                                   std::string_view deviceId,
                                   const Credentials& cred,
                                   int64_t timestampMs) {
    const auto params = buildSignedParams(body, deviceId, cred, timestampMs);
    nlohmann::json obj = nlohmann::json::object();
    for (const auto& [k, v] : params) {
        obj[k] = v;
    }
    return obj.dump();
}

bool parseApiEnvelope(std::string_view rawResp, nlohmann::json& outData, std::string* errOut) {
    nlohmann::json env;
    try {
        env = nlohmann::json::parse(rawResp.begin(), rawResp.end());
    } catch (const std::exception& e) {
        if (errOut) {
            *errOut = std::string("response parse error: ") + e.what() + " (" + truncateMsg(rawResp) + ")";
        }
        return false;
    }
    if (!env.is_object()) {
        if (errOut) *errOut = "response is not JSON object";
        return false;
    }
    const int code = env.value("code", -1);
    if (code != 0) {
        const std::string msg = env.value("msg", "");
        if (errOut) {
            *errOut = "API error " + std::to_string(code) + ": " + msg;
        }
        return false;
    }
    if (env.contains("data")) {
        outData = env["data"];
    } else {
        outData = nlohmann::json{};
    }
    return true;
}

namespace {

int anyJsonToInt(const nlohmann::json& obj, const char* key, int fallback = 0) {
    if (!obj.contains(key)) return fallback;
    const auto& v = obj[key];
    if (v.is_number_integer()) return v.get<int>();
    if (v.is_number_float()) return static_cast<int>(v.get<double>());
    if (v.is_string()) {
        const auto s = v.get<std::string>();
        if (s.empty()) return fallback;
        return static_cast<int>(std::strtoll(s.c_str(), nullptr, 10));
    }
    return fallback;
}

int64_t anyJsonToInt64(const nlohmann::json& obj, const char* key, int64_t fallback = 0) {
    if (!obj.contains(key)) return fallback;
    const auto& v = obj[key];
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_number_float()) return static_cast<int64_t>(v.get<double>());
    if (v.is_string()) {
        const auto s = v.get<std::string>();
        if (s.empty()) return fallback;
        return std::strtoll(s.c_str(), nullptr, 10);
    }
    return fallback;
}

std::vector<std::string> parseStringArrayOrNames(const nlohmann::json& obj, const char* key) {
    std::vector<std::string> out;
    if (!obj.contains(key) || !obj[key].is_array()) return out;
    for (const auto& item : obj[key]) {
        if (item.is_string()) {
            const auto s = item.get<std::string>();
            if (!s.empty()) out.push_back(s);
        } else if (item.is_object()) {
            std::string name = item.value("name", "");
            if (name.empty()) name = item.value("tagName", "");
            if (!name.empty()) out.push_back(std::move(name));
        }
    }
    return out;
}

} // namespace

bool parseUserInfoEnvelope(const nlohmann::json& data, UserInfo& out, std::string* errOut) {
    if (!data.is_object()) {
        if (errOut) *errOut = "userInfo data is not object";
        return false;
    }
    out = UserInfo{};
    const auto ui = data.contains("userInfo") && data["userInfo"].is_object() ? data["userInfo"] : nlohmann::json::object();
    const auto pi = data.contains("powerInfo") && data["powerInfo"].is_object() ? data["powerInfo"] : nlohmann::json::object();

    out.userId = anyJsonToInt64(ui, "userId", 0);
    out.nickName = ui.value("nickName", "");
    out.mobile = ui.value("mobile", "");
    out.headImg = ui.value("headImg", "");

    out.vipExpireTime = pi.value("vipExpireTime", "");
    out.idleTime = pi.value("idleTime", false);
    out.hpTotalPower = anyJsonToInt(pi, "hpTotalPower", 0);
    out.mpTotalPower = anyJsonToInt(pi, "mpTotalPower", 0);
    out.hpPower = anyJsonToInt(pi, "hpPower", 0);
    out.hpPowerDuration = anyJsonToInt(pi, "hpPowerDuration", 0);
    out.mpPower = anyJsonToInt(pi, "mpPower", 0);
    out.mpPowerDuration = anyJsonToInt(pi, "mpPowerDuration", 0);
    return true;
}

namespace {

int powerToPeriodMinutes(int points,
                         int idleDurationSeconds,
                         bool idleTime,
                         int billingTier) {
    if (points <= 0 && idleDurationSeconds <= 0) {
        return 0;
    }
    // 服务端下发的 *PowerDuration 是官方标注的「折算闲时」秒数（闲时 600 点/小时）。
    // 忙时单价翻倍（1200 点/小时），同样的点数只能玩一半分钟数；
    // 准原生档位按官方 ×1.5 消耗折算（只影响可玩分钟数，不改变服务端余额）。
    int64_t idleSeconds = idleDurationSeconds > 0
                              ? static_cast<int64_t>(idleDurationSeconds)
                              : static_cast<int64_t>(std::max(0, points)) * 6;
    int64_t currentSeconds = idleTime ? idleSeconds : (idleSeconds / 2);
    if (billingTier == 1) {
        currentSeconds = (currentSeconds * 2) / 3;
    }
    return static_cast<int>(std::max<int64_t>(0, currentSeconds) / 60);
}

} // namespace

PowerTimeMinutes convertPowerToPeriodMinutes(const UserInfo& info, int billingTier) {
    PowerTimeMinutes out;
    out.hp = powerToPeriodMinutes(info.hpPower, info.hpPowerDuration, info.idleTime, billingTier);
    out.mp = powerToPeriodMinutes(info.mpPower, info.mpPowerDuration, info.idleTime, billingTier);
    return out;
}

bool parseGameStartEnvelope(const nlohmann::json& data,
                            std::string_view rawDataJson,
                            GameStartInfo& out,
                            std::string* errOut) {
    if (!data.is_object()) {
        if (errOut) *errOut = "startGame data is not object";
        return false;
    }
    out = GameStartInfo{};
    out.proData = data.value("proData", "");
    out.gameName = data.value("gameName", "");
    if (data.contains("resolution") && data["resolution"].is_number_integer()) {
        out.resolution = data["resolution"].get<int>() != 0 ? 1 : 0;
    }
    out.tid = data.value("tid", "");
    if (data.contains("gameDuration") && data["gameDuration"].is_object()) {
        const auto& gd = data["gameDuration"];
        out.remainDuration = anyJsonToInt64(gd, "remainDuration", 0);
        out.remainPower = anyJsonToInt64(gd, "remainPower", 0);
    }
    out.rawJson = rawDataJson.empty() ? data.dump() : std::string(rawDataJson);

    if (data.contains("platformInfo") && data["platformInfo"].is_object()) {
        const auto& pi = data["platformInfo"];
        out.userId = pi.value("userId", "");
        if (pi.contains("pkgName")) {
            const auto& pn = pi["pkgName"];
            if (pn.is_number_integer()) {
                out.pkgName = pn.get<int64_t>();
            } else if (pn.is_string()) {
                out.pkgName = std::strtoll(pn.get<std::string>().c_str(), nullptr, 10);
            }
        }
    }
    return !out.proData.empty();
}

bool parseUserConfigEnvelope(const nlohmann::json& data,
                             int configId,
                             int& outChoose,
                             std::string* errOut) {
    if (!data.is_object()) {
        if (errOut) *errOut = "userconfig data is not object";
        return false;
    }
    const nlohmann::json* list = nullptr;
    if (data.contains("configList") && data["configList"].is_array()) {
        list = &data["configList"];
    } else if (data.contains("configs") && data["configs"].is_array()) {
        list = &data["configs"];
    }
    if (!list) {
        if (errOut) *errOut = "userconfig configList is missing";
        return false;
    }
    for (const auto& item : *list) {
        if (!item.is_object()) continue;
        if (item.value("configId", -1) == configId) {
            if (item.contains("choose") && item["choose"].is_number_integer()) {
                outChoose = item["choose"].get<int>() != 0 ? 1 : 0;
                return true;
            }
            if (errOut) *errOut = "userconfig choose is missing";
            return false;
        }
    }
    if (errOut) *errOut = "userconfig entry not found";
    return false;
}

namespace {

GameListItem parseGameItem(const nlohmann::json& j, bool detailSchema) {
    GameListItem item;
    item.gid = j.value("gid", 0);
    item.gameId = detailSchema ? j.value("id", "") : j.value("gameId", "");
    if (item.gameId.empty()) {
        item.gameId = detailSchema ? j.value("gameId", "") : j.value("id", "");
    }
    item.gameName = j.value("gameName", "");
    item.gameFullName = j.value("gameFullName", "");
    item.coverUrl = j.value("coverUrl", "");
    item.titleUrl = j.value("titleUrl", "");
    item.description = j.value("description", "");
    item.collected = j.value("collected", false);

    if (j.contains("categories") && j["categories"].is_array()) {
        for (const auto& c : j["categories"]) {
            if (!c.is_object()) continue;
            GameCategoryTag tag;
            if (c.contains("id")) tag.id = anyIdToString(c["id"]);
            tag.name = c.value("name", "");
            if (!tag.name.empty()) {
                item.categories.push_back(std::move(tag));
            }
        }
    }
    return item;
}

} // namespace

bool parseGameListEnvelope(const nlohmann::json& data, ListGamesResult& out, std::string* errOut) {
    if (!data.is_object()) {
        if (errOut) *errOut = "game list data is not object";
        return false;
    }
    out = ListGamesResult{};
    out.count = data.value("count", 0);
    if (data.contains("list") && data["list"].is_array()) {
        for (const auto& j : data["list"]) {
            if (j.is_object()) {
                out.list.push_back(parseGameItem(j, false));
            }
        }
    }
    return true;
}

bool parseGameDetailEnvelope(const nlohmann::json& data, GameDetailInfo& out, std::string* errOut) {
    if (!data.is_object()) {
        if (errOut) *errOut = "game detail data is not object";
        return false;
    }
    if (!data.contains("gameInfo") || !data["gameInfo"].is_object()) {
        if (errOut) *errOut = "missing gameInfo in detail response";
        return false;
    }
    out = GameDetailInfo{};
    const auto& gi = data["gameInfo"];
    out.game = parseGameItem(gi, true);
    out.collected = data.value("collected", out.game.collected);
    out.game.collected = out.collected;
    out.playedDuration = anyJsonToInt64(data, "playedDuration", 0);
    out.remainDuration = anyJsonToInt64(data, "remainDuration", 0);
    out.lastPlayTime = data.value("lastPlayTime", "");
    out.publishTime = gi.value("publishTime", "");
    out.supportHandle = gi.value("supportHandle", "");
    out.publishers = parseStringArrayOrNames(gi, "publishers");
    out.textLang = parseStringArrayOrNames(gi, "textLang");
    out.voiceLang = parseStringArrayOrNames(gi, "voiceLang");

    if (out.game.categories.empty() && gi.contains("tags") && gi["tags"].is_array()) {
        for (const auto& t : gi["tags"]) {
            if (!t.is_object()) continue;
            GameCategoryTag tag;
            if (t.contains("id")) tag.id = anyIdToString(t["id"]);
            tag.name = t.value("tagName", "");
            if (tag.name.empty()) tag.name = t.value("name", "");
            if (!tag.name.empty()) out.game.categories.push_back(std::move(tag));
        }
    }
    if (out.game.gameId.empty() && out.game.gameName.empty()) {
        if (errOut) *errOut = "empty game detail";
        return false;
    }
    return true;
}

bool parsePowerProductsEnvelope(const nlohmann::json& data, PowerProductsInfo& out, std::string* errOut) {
    if (!data.is_object()) {
        if (errOut) *errOut = "powerProducts data is not object";
        return false;
    }
    out = PowerProductsInfo{};
    out.periodDesc = data.value("periodDesc", "");
    out.consumeDesc = data.value("consumeDesc", "");
    return true;
}

bool parseConsumeDataEnvelope(const nlohmann::json& data, ConsumeDataInfo& out, std::string* errOut) {
    if (!data.is_object()) {
        if (errOut) *errOut = "consumeData data is empty or not object";
        return false;
    }
    out = ConsumeDataInfo{};
    out.duration = anyJsonToInt64(data, "duration", 0);
    out.power = anyJsonToInt(data, "power", 0);
    out.hpPower = anyJsonToInt(data, "hpPower", 0);
    out.mpPower = anyJsonToInt(data, "mpPower", 0);
    out.desc = data.value("desc", "");
    return true;
}

bool parseRechargeQRCodeEnvelope(const nlohmann::json& data, RechargeQRCodeResult& out, std::string* errOut) {
    if (!data.is_object()) {
        if (errOut) *errOut = "rechargeQRCode data is not object";
        return false;
    }
    out = RechargeQRCodeResult{};
    out.type = anyJsonToInt(data, "type", 0);
    out.codeId = data.value("codeId", "");
    out.buffer = data.value("buffer", "");
    out.msg = data.value("msg", "");
    if (out.buffer.empty()) {
        if (errOut) *errOut = "rechargeQRCode buffer is empty";
        return false;
    }
    return true;
}

Client::Client(std::string deviceId, Credentials cred)
    : m_deviceId(std::move(deviceId)), m_cred(std::move(cred)) {}

bool Client::call(std::string_view path,
                  const nlohmann::json& body,
                  nlohmann::json* outData,
                  std::string* errOut,
                  std::string* rawDataOut,
                  RequestOptions opts,
                  bool* outTransportError) const {
    if (outTransportError) {
        *outTransportError = false;
    }
#ifdef LEVELUP_NO_CURL
    (void)path;
    (void)body;
    (void)outData;
    (void)rawDataOut;
    (void)opts;
    if (errOut) *errOut = "curl disabled in host test build";
    return false;
#else
    const std::string payload = buildSignedPayloadJson(body, m_deviceId, m_cred);
    const std::string url = std::string(kBaseURL) + std::string(path);

    long httpCode = 0;
    std::vector<uint8_t> rawBytes;
    CURLcode curlCode = CURLE_OK;
    std::string transportErr;

    const bool startInsecure = g_preferInsecureTls.load(std::memory_order_relaxed);
    bool ok = performCurlRequest(url, &payload, "okhttp/4.12.0", startInsecure,
                                 opts.timeoutSec, opts.connectTimeoutSec, 8 * 1024 * 1024,
                                 opts.cancel, opts.critical,
                                 httpCode, rawBytes, curlCode, &transportErr);
    auto wasCancelled = [&]() {
        return curlCode == CURLE_ABORTED_BY_CALLBACK ||
               (opts.cancel && opts.cancel->load(std::memory_order_relaxed));
    };
    if (!ok && !wasCancelled() && !startInsecure &&
        (curlCode == CURLE_PEER_FAILED_VERIFICATION ||
         curlCode == CURLE_SSL_CACERT_BADFILE ||
         curlCode == CURLE_SSL_CONNECT_ERROR)) {
        g_preferInsecureTls.store(true, std::memory_order_relaxed);
        logWarn("TLS verify failed for " + url + " (" + transportErr + "), switching to insecure fallback");
        ok = performCurlRequest(url, &payload, "okhttp/4.12.0", true,
                                opts.timeoutSec, opts.connectTimeoutSec, 8 * 1024 * 1024,
                                opts.cancel, opts.critical,
                                httpCode, rawBytes, curlCode, &transportErr);
    }

    if (!ok) {
        if (outTransportError) {
            *outTransportError = !wasCancelled();
        }
        if (errOut) *errOut = transportErr;
        return false;
    }

    std::string rawStr(reinterpret_cast<const char*>(rawBytes.data()), rawBytes.size());
    if (httpCode != 200) {
        if (errOut) *errOut = "HTTP " + std::to_string(httpCode) + ": " + truncateMsg(rawStr);
        return false;
    }

    nlohmann::json data;
    if (!parseApiEnvelope(rawStr, data, errOut)) {
        return false;
    }
    if (rawDataOut) {
        *rawDataOut = data.is_null() ? "" : data.dump();
    }
    if (outData) {
        *outData = std::move(data);
    }
    return true;
#endif
}

bool Client::getQRCode(QRCodeResult& out, std::string* errOut) const {
    nlohmann::json data;
    if (!call("v1/app/login/getQRCode", nlohmann::json::object(), &data, errOut)) {
        return false;
    }
    out.type = data.value("type", 0);
    out.codeId = data.value("codeId", "");
    out.buffer = data.value("buffer", "");
    if (out.codeId.empty()) {
        if (errOut) *errOut = "missing codeId in getQRCode response";
        return false;
    }
    return true;
}

bool Client::pollQRCodeState(std::string_view codeId, LoginStateResult& out, std::string* errOut) const {
    nlohmann::json data;
    if (!call("v1/app/login/getQRCodeState", nlohmann::json{{"codeId", std::string(codeId)}}, &data, errOut)) {
        return false;
    }
    out.state = data.value("state", 0);
    out.sessionKey = data.value("sessionKey", "");
    out.ciKey = data.value("ciKey", "");
    out.secretKey = data.value("secretKey", "");
    return true;
}

bool Client::getUserInfo(UserInfo& out,
                         std::string* errOut,
                         const std::atomic<bool>* cancel,
                         long timeoutSec) const {
    nlohmann::json data;
    RequestOptions opts;
    opts.timeoutSec = timeoutSec;
    opts.connectTimeoutSec = std::min<long>(timeoutSec, 6L);
    opts.cancel = cancel;
    if (!call("v1/app/user/getUserInfo", nlohmann::json::object(), &data, errOut, nullptr, opts)) {
        return false;
    }
    return parseUserInfoEnvelope(data, out, errOut);
}

bool Client::listGames(int page,
                       int size,
                       ListGamesResult& out,
                       std::string* errOut,
                       const std::atomic<bool>* cancel,
                       std::string_view channel) const {
    nlohmann::json data;
    nlohmann::json body = {
        {"channel", std::string(channel)},
        {"categoryId", ""},
        {"searchKey", ""},
        {"rankType", ""},
        {"page", std::to_string(page)},
        {"size", std::to_string(size)},
    };
    RequestOptions opts;
    opts.timeoutSec = 15L;
    opts.connectTimeoutSec = 8L;
    opts.cancel = cancel;
    if (!call("v1/app/game/list", body, &data, errOut, nullptr, opts)) {
        return false;
    }
    return parseGameListEnvelope(data, out, errOut);
}

bool Client::getGameDetail(std::string_view gameId, GameListItem& out, std::string* errOut) const {
    GameDetailInfo full;
    if (!getGameDetailFull(gameId, full, errOut)) {
        return false;
    }
    out = std::move(full.game);
    return true;
}

bool Client::getGameDetailFull(std::string_view gameId,
                               GameDetailInfo& out,
                               std::string* errOut,
                               const std::atomic<bool>* cancel) const {
    nlohmann::json data;
    RequestOptions opts;
    opts.timeoutSec = 12L;
    opts.connectTimeoutSec = 6L;
    opts.cancel = cancel;
    if (!call("v1/app/game/detail", nlohmann::json{{"gameId", std::string(gameId)}}, &data, errOut, nullptr, opts)) {
        return false;
    }
    return parseGameDetailEnvelope(data, out, errOut);
}

bool Client::collectGame(std::string_view gameId,
                         std::string* errOut,
                         const std::atomic<bool>* cancel) const {
    nlohmann::json data;
    RequestOptions opts;
    opts.timeoutSec = 10L;
    opts.connectTimeoutSec = 6L;
    opts.cancel = cancel;
    return call("v1/app/game/collect", nlohmann::json{{"gameId", std::string(gameId)}}, &data, errOut, nullptr, opts);
}

bool Client::uncollectGame(std::string_view gameId,
                           std::string* errOut,
                           const std::atomic<bool>* cancel) const {
    nlohmann::json data;
    RequestOptions opts;
    opts.timeoutSec = 10L;
    opts.connectTimeoutSec = 6L;
    opts.cancel = cancel;
    return call("v1/app/game/uncollect", nlohmann::json{{"gameId", std::string(gameId)}}, &data, errOut, nullptr, opts);
}

bool Client::getPowerProducts(PowerProductsInfo& out,
                              std::string* errOut,
                              const std::atomic<bool>* cancel,
                              long timeoutSec) const {
    nlohmann::json data;
    RequestOptions opts;
    opts.timeoutSec = timeoutSec;
    opts.connectTimeoutSec = std::min<long>(timeoutSec, 6L);
    opts.cancel = cancel;
    if (!call("v1/app/recharge/powerProducts", nlohmann::json::object(), &data, errOut, nullptr, opts)) {
        return false;
    }
    return parsePowerProductsEnvelope(data, out, errOut);
}

bool Client::getConsumeData(std::string_view tid,
                            ConsumeDataInfo& out,
                            std::string* errOut,
                            const std::atomic<bool>* cancel,
                            long timeoutSec) const {
    nlohmann::json data;
    RequestOptions opts;
    opts.timeoutSec = timeoutSec;
    opts.connectTimeoutSec = std::min<long>(timeoutSec, 6L);
    opts.cancel = cancel;
    if (!call("v1/app/game/consumeData", nlohmann::json{{"tid", std::string(tid)}}, &data,
              errOut, nullptr, opts)) {
        return false;
    }
    return parseConsumeDataEnvelope(data, out, errOut);
}

bool Client::getRechargeQRCode(RechargeQRCodeResult& out,
                               std::string* errOut,
                               const std::atomic<bool>* cancel,
                               long timeoutSec) const {
    nlohmann::json data;
    RequestOptions opts;
    opts.timeoutSec = timeoutSec;
    opts.connectTimeoutSec = std::min<long>(timeoutSec, 6L);
    opts.cancel = cancel;
    if (!call("v1/app/user/rechargeQRCode", nlohmann::json::object(), &data, errOut, nullptr, opts)) {
        return false;
    }
    return parseRechargeQRCodeEnvelope(data, out, errOut);
}

bool Client::getUserConfig(int configId,
                           int& outChoose,
                           std::string* errOut,
                           const std::atomic<bool>* cancel,
                           bool* outTransportError) const {
    nlohmann::json data;
    RequestOptions opts;
    opts.timeoutSec = 10L;
    opts.connectTimeoutSec = 6L;
    opts.cancel = cancel;
    nlohmann::json body;
    body["configIds"] = nlohmann::json::array();
    body["configIds"].push_back(configId);
    if (!call("v1/app/userconfig/batchGet", body, &data, errOut, nullptr, opts,
              outTransportError)) {
        return false;
    }
    return parseUserConfigEnvelope(data, configId, outChoose, errOut);
}

bool Client::setUserConfig(int configId,
                           int choose,
                           std::string* errOut,
                           const std::atomic<bool>* cancel,
                           bool* outTransportError) const {
    RequestOptions opts;
    opts.timeoutSec = 10L;
    opts.connectTimeoutSec = 6L;
    opts.cancel = cancel;
    const nlohmann::json body = {{"configId", configId}, {"choose", choose != 0 ? 1 : 0}};
    return call("v1/app/userconfig/update", body, nullptr, errOut, nullptr, opts,
                outTransportError);
}

bool Client::startGame(std::string_view gameId,
                       GameStartInfo& out,
                       std::string* errOut,
                       const std::atomic<bool>* cancel,
                       bool* outTransportError) const {
    nlohmann::json data;
    std::string rawData;
    RequestOptions opts;
    opts.timeoutSec = 25L;
    opts.connectTimeoutSec = 8L;
    opts.cancel = cancel;
    if (!call("v1/app/game/startGame", nlohmann::json{{"gameId", std::string(gameId)}},
              &data, errOut, &rawData, opts, outTransportError)) {
        return false;
    }
    return parseGameStartEnvelope(data, rawData, out, errOut);
}

bool Client::stopGame(std::string_view gameId,
                      std::string* errOut,
                      const std::atomic<bool>* cancel,
                      long timeoutSec,
                      bool critical) const {
    // 只有真正已分配云端实例、且需要退出保底释放时才标记 critical，
    // 预清理或尚未开始时的 stopGame 可被取消。
    std::optional<CriticalRequestScope> critScope;
    if (critical) {
        critScope.emplace();
    }
    nlohmann::json body = nlohmann::json::object();
    if (!gameId.empty()) {
        body["gameId"] = std::string(gameId);
    }
    RequestOptions opts;
    opts.timeoutSec = timeoutSec;
    opts.connectTimeoutSec = std::min<long>(timeoutSec, 6L);
    opts.cancel = cancel;
    opts.critical = critical;
    return call("v1/app/game/ytcx/stopGame", body, nullptr, errOut, nullptr, opts);
}

bool Client::downloadBinary(std::string_view url,
                            std::vector<uint8_t>& outBytes,
                            std::string* errOut,
                            size_t maxBytes,
                            const std::atomic<bool>* cancel) {
#ifdef LEVELUP_NO_CURL
    (void)url;
    (void)outBytes;
    (void)maxBytes;
    (void)cancel;
    if (errOut) *errOut = "curl disabled in host test build";
    return false;
#else
    long httpCode = 0;
    CURLcode curlCode = CURLE_OK;
    std::string transportErr;
    const std::string urlStr(url);

    const bool startInsecure = g_preferInsecureTls.load(std::memory_order_relaxed);
    bool ok = performCurlRequest(urlStr, nullptr, "okhttp/4.12.0", startInsecure,
                                 15L, 8L, maxBytes, cancel, false,
                                 httpCode, outBytes, curlCode, &transportErr);
    const bool cancelledNow =
        (curlCode == CURLE_ABORTED_BY_CALLBACK) ||
        (cancel && cancel->load(std::memory_order_relaxed));
    if (!ok && !cancelledNow && !startInsecure &&
        (curlCode == CURLE_PEER_FAILED_VERIFICATION ||
         curlCode == CURLE_SSL_CACERT_BADFILE ||
         curlCode == CURLE_SSL_CONNECT_ERROR)) {
        g_preferInsecureTls.store(true, std::memory_order_relaxed);
        ok = performCurlRequest(urlStr, nullptr, "okhttp/4.12.0", true,
                                15L, 8L, maxBytes, cancel, false,
                                httpCode, outBytes, curlCode, &transportErr);
    }
    if (!ok) {
        if (errOut) *errOut = transportErr;
        return false;
    }
    if (httpCode != 200) {
        if (errOut) *errOut = "HTTP " + std::to_string(httpCode);
        outBytes.clear();
        return false;
    }
    return true;
#endif
}

} // namespace levelup::api
