#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace levelup::api {

constexpr const char* kBaseURL = "https://client-api.yunshungame.com/api/";
constexpr const char* kSignKey = "84c1f93f61b0c0053952f444853afc4b";
constexpr const char* kApiKey = "8d5e1cf4465e90091ef0029b4618e404";
constexpr const char* kAppVer = "2.2.6";
constexpr const char* kAppVerCode = "35";
constexpr const char* kStreamVer = "1.1.8";
constexpr const char* kStreamVerCode = "18";

struct Credentials {
    std::string sessionKey;
    std::string ciKey;
    std::string secretKey;
    int64_t userId = 0;
    std::string nickName;
    std::string mobile;
};

struct QRCodeResult {
    int type = 0;
    std::string codeId;
    std::string buffer;
};

struct LoginStateResult {
    int state = 0; // 0=unscanned, 1=scanned pending confirm, 2=logged in
    std::string sessionKey;
    std::string ciKey;
    std::string secretKey;
};

struct RechargeQRCodeResult {
    int type = 0;
    std::string codeId;
    std::string buffer; // base64 image
    std::string msg;
};

struct UserInfo {
    int64_t userId = 0;
    std::string nickName;
    std::string mobile;
    std::string headImg;
    std::string vipExpireTime;
    bool idleTime = false;
    int hpTotalPower = 0;
    int mpTotalPower = 0;
    int hpPower = 0;
    int hpPowerDuration = 0; // seconds
    int mpPower = 0;
    int mpPowerDuration = 0; // seconds

    int hpMinutes() const { return hpPowerDuration > 0 ? (hpPowerDuration / 60) : hpPower; }
    int mpMinutes() const { return mpPowerDuration > 0 ? (mpPowerDuration / 60) : mpPower; }
};

/// 当前时段（闲时/忙时）下，HP / MP 余额折算成的可玩分钟数。
/// 官方倍率：闲时 600 点/小时、忙时 1200 点/小时（均按分钟计费）；
/// billingTier=1 对应官方“准原生 ×1.5 消耗”。
struct PowerTimeMinutes {
    int hp = 0;
    int mp = 0;
};
PowerTimeMinutes convertPowerToPeriodMinutes(const UserInfo& info, int billingTier = 0);

struct GameStartInfo {
    std::string proData;
    int64_t pkgName = 0;
    std::string userId;
    std::string gameName;
    int resolution = 0;
    std::string tid;
    int64_t remainDuration = 0; // gameDuration.remainDuration (seconds)
    int64_t remainPower = 0;    // gameDuration.remainPower (points)
    std::string rawJson;
};

/// `v1/app/game/consumeData` 响应：官方“本次游戏时长 / 本次游玩消耗”的数据源。
struct ConsumeDataInfo {
    int64_t duration = 0; // seconds, 本次已游玩时长
    int power = 0;
    int hpPower = 0; // HP consumed in this session
    int mpPower = 0; // MP consumed in this session
    std::string desc;
};

struct GameCategoryTag {
    std::string id;
    std::string name;
};

struct GameListItem {
    int gid = 0;
    std::string gameId;
    std::string gameName;
    std::string gameFullName;
    std::string coverUrl;
    std::string titleUrl;
    std::string description;
    std::vector<GameCategoryTag> categories;
    bool collected = false;
};

struct GameDetailInfo {
    GameListItem game;
    bool collected = false;
    int64_t playedDuration = 0; // seconds
    int64_t remainDuration = 0; // seconds
    std::string lastPlayTime;
    std::string publishTime;
    std::string supportHandle;
    std::vector<std::string> publishers;
    std::vector<std::string> textLang;
    std::vector<std::string> voiceLang;
};

struct PowerProductsInfo {
    std::string periodDesc;
    std::string consumeDesc;
};

struct ListGamesResult {
    std::vector<GameListItem> list;
    int count = 0;
};

// Pure protocol / signing helpers (host-testable without network/curl)
std::string buildClientInfoJson(std::string_view deviceId);
std::string signParams(const std::map<std::string, std::string>& params,
                       std::string_view signKey = kSignKey);
std::map<std::string, std::string> buildSignedParams(const nlohmann::json& body,
                                                     std::string_view deviceId,
                                                     const Credentials& cred,
                                                     int64_t timestampMs = 0);
std::string buildSignedPayloadJson(const nlohmann::json& body,
                                   std::string_view deviceId,
                                   const Credentials& cred,
                                   int64_t timestampMs = 0);
bool parseApiEnvelope(std::string_view rawResp,
                      nlohmann::json& outData,
                      std::string* errOut = nullptr);
bool parseUserInfoEnvelope(const nlohmann::json& data, UserInfo& out, std::string* errOut = nullptr);
bool parseGameStartEnvelope(const nlohmann::json& data,
                            std::string_view rawDataJson,
                            GameStartInfo& out,
                            std::string* errOut = nullptr);
bool parseUserConfigEnvelope(const nlohmann::json& data,
                             int configId,
                             int& outChoose,
                             std::string* errOut = nullptr);
bool parseGameListEnvelope(const nlohmann::json& data,
                           ListGamesResult& out,
                           std::string* errOut = nullptr);
bool parseGameDetailEnvelope(const nlohmann::json& data,
                             GameDetailInfo& out,
                             std::string* errOut = nullptr);
bool parsePowerProductsEnvelope(const nlohmann::json& data,
                                PowerProductsInfo& out,
                                std::string* errOut = nullptr);
bool parseConsumeDataEnvelope(const nlohmann::json& data,
                              ConsumeDataInfo& out,
                              std::string* errOut = nullptr);
bool parseRechargeQRCodeEnvelope(const nlohmann::json& data,
                                 RechargeQRCodeResult& out,
                                 std::string* errOut = nullptr);

struct RequestOptions {
    long timeoutSec = 25;
    long connectTimeoutSec = 8;
    const std::atomic<bool>* cancel = nullptr;
    bool critical = false;
};

class Client {
  public:
    Client() = default;
    Client(std::string deviceId, Credentials cred = {});

    void setDeviceId(std::string deviceId) { m_deviceId = std::move(deviceId); }
    void setCredentials(Credentials cred) { m_cred = std::move(cred); }
    const std::string& deviceId() const { return m_deviceId; }
    const Credentials& credentials() const { return m_cred; }

    bool call(std::string_view path,
              const nlohmann::json& body,
              nlohmann::json* outData,
              std::string* errOut = nullptr,
              std::string* rawDataOut = nullptr,
              RequestOptions opts = {},
              bool* outTransportError = nullptr) const;

    bool getQRCode(QRCodeResult& out, std::string* errOut = nullptr) const;
    bool pollQRCodeState(std::string_view codeId,
                         LoginStateResult& out,
                         std::string* errOut = nullptr) const;
    bool getUserInfo(UserInfo& out,
                     std::string* errOut = nullptr,
                     const std::atomic<bool>* cancel = nullptr,
                     long timeoutSec = 10) const;
    bool listGames(int page,
                   int size,
                   ListGamesResult& out,
                   std::string* errOut = nullptr,
                   const std::atomic<bool>* cancel = nullptr,
                   std::string_view channel = "all") const;
    bool getGameDetail(std::string_view gameId, GameListItem& out, std::string* errOut = nullptr) const;
    bool getGameDetailFull(std::string_view gameId,
                           GameDetailInfo& out,
                           std::string* errOut = nullptr,
                           const std::atomic<bool>* cancel = nullptr) const;
    bool collectGame(std::string_view gameId,
                     std::string* errOut = nullptr,
                     const std::atomic<bool>* cancel = nullptr) const;
    bool uncollectGame(std::string_view gameId,
                       std::string* errOut = nullptr,
                       const std::atomic<bool>* cancel = nullptr) const;
    bool getPowerProducts(PowerProductsInfo& out,
                          std::string* errOut = nullptr,
                          const std::atomic<bool>* cancel = nullptr,
                          long timeoutSec = 10) const;
    bool getConsumeData(std::string_view tid,
                        ConsumeDataInfo& out,
                        std::string* errOut = nullptr,
                        const std::atomic<bool>* cancel = nullptr,
                        long timeoutSec = 10) const;
    bool getRechargeQRCode(RechargeQRCodeResult& out,
                           std::string* errOut = nullptr,
                           const std::atomic<bool>* cancel = nullptr,
                           long timeoutSec = 10) const;
    bool getUserConfig(int configId,
                       int& outChoose,
                       std::string* errOut = nullptr,
                       const std::atomic<bool>* cancel = nullptr,
                       bool* outTransportError = nullptr) const;
    bool setUserConfig(int configId,
                       int choose,
                       std::string* errOut = nullptr,
                       const std::atomic<bool>* cancel = nullptr,
                       bool* outTransportError = nullptr) const;
    bool startGame(std::string_view gameId,
                   GameStartInfo& out,
                   std::string* errOut = nullptr,
                   const std::atomic<bool>* cancel = nullptr,
                   bool* outTransportError = nullptr) const;
    bool stopGame(std::string_view gameId = {},
                  std::string* errOut = nullptr,
                  const std::atomic<bool>* cancel = nullptr,
                  long timeoutSec = 25,
                  bool critical = true) const;

    static bool downloadBinary(std::string_view url,
                               std::vector<uint8_t>& outBytes,
                               std::string* errOut = nullptr,
                               size_t maxBytes = 4 * 1024 * 1024,
                               const std::atomic<bool>* cancel = nullptr);

  private:
    std::string m_deviceId;
    Credentials m_cred;
};

} // namespace levelup::api
