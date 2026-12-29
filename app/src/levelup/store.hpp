#pragma once

#include "levelup/api_client.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace levelup {

struct GameEntry {
    int gid = 0;
    std::string gameId;
    std::string name;
    std::string fullName;
    std::string coverUrl;
    std::string description;
    std::vector<std::string> categories;
};

struct CategoryEntry {
    std::string id;
    std::string name;
};

struct RecentEntry {
    std::string gameId;
    int64_t playedAtUnix = 0;
    bool operator==(const RecentEntry&) const = default;
};

struct GamesLibrary {
    std::vector<CategoryEntry> categories;
    std::vector<GameEntry> games;
};

struct AppConfig {
    static constexpr int kQuality720High = 0;
    static constexpr int kQuality720Native = 1;
    static constexpr int kQuality1080High = 2;
    static constexpr int kQuality1080Native = 3;
    static constexpr int kQualityAuto = 4; // 自动：按设备实际分辨率申请实例
#ifdef __SWITCH__
    static constexpr int kQualityDefault = kQuality1080High;
#else
    static constexpr int kQualityDefault = kQualityAuto;
#endif
    static constexpr int kHandheldResAuto = 0; // 兼容旧配置字段值
    static constexpr int kHandheldRes720 = 720;
    static constexpr int kHandheldRes1080 = 1080;
    /// 串流触屏鼠标模式：0=点击模式（绝对坐标直点），1=触控板模式（相对移动+轻触点击），2=鼠标锁定（触屏不传递到游戏，仅响应悬浮按钮）。
    static constexpr int kTouchMouseClick = 0;
    static constexpr int kTouchMouseTrackpad = 1;
    static constexpr int kTouchMouseLocked = 2;
    /// ABXY 按键布局模式：0=NS 原生（游戏/软件均原生），1=仅游戏 Xbox（软件仍 NS），2=游戏与软件均 Xbox。
    static constexpr int kAbxySwitch = 0;
    static constexpr int kAbxyGameXbox = 1;
    static constexpr int kAbxyBothXbox = 2;
    /// 陀螺仪辅助瞄准模式：0=关闭，1=仅按住 ZL 激活，2=常开。
    static constexpr int kGyroOff = 0;
    static constexpr int kGyroOnZL = 1;
    static constexpr int kGyroAlways = 2;
    /// 陀螺仪输出目标：0=叠加到右摇杆，1=相对鼠标移动，2=叠加到左摇杆，3=飞行模式（翻转/俯仰->左摇杆，偏航->LB/RB）。
    static constexpr int kGyroTargetStick = 0;
    static constexpr int kGyroTargetMouse = 1;
    static constexpr int kGyroTargetLeftStick = 2;
    static constexpr int kGyroTargetFlight = 3;
    /// 陀螺仪去死区百分比（参考官方 2.0.3 / DS4Windows，0..50，默认 40）。
    static constexpr int kGyroAntiDeadzoneDefault = 40;
    static constexpr int kGyroAntiDeadzoneMax = 50;

    std::string deviceId;
    api::Credentials cred;
    // union 选址用：LP 侧用户号（apply 响应 body.uuid）与最近一次开过的游戏 pkgName。
    // 两者都是大厅预热测速（/v1/speed/dialpoints）的必要参数，学到后持久化。
    std::string lpUuid;
    int64_t lastPkgName = 0;
    int videoProfile = kQualityDefault;
    bool vqFirst = true;         // default true (VQ_FIRST)
    bool lowLatencyMode = true;  // default true (低延迟渲染：Smart Latest-Frame-Wins)
    bool rumbleEnabled = true;   // default true
    int rumbleStrength = 100;    // 0..100
    bool uiSoundEnabled = true;  // default true (Switch 系统界面音效)
    bool uiHapticEnabled = true; // default true (界面微震动反馈)
    bool invertStickY = false;   // default false (libnx +Y is up)
    int abxyLayoutMode = kAbxySwitch; // 0=NS, 1=Game Xbox / UI NS, 2=Both Xbox
    bool showStatsHud = false;   // default false
    int audioVolume = 100;       // 0..100
    int touchMouseMode = kTouchMouseClick;
    int gyroMode = kGyroOff;
    int gyroTarget = kGyroTargetStick;
    int gyroSensitivity = 100;   // 25..300 (%)
    int gyroAntiDeadzone = kGyroAntiDeadzoneDefault; // 0..50 (%)
    bool gyroInvertX = false;
    bool gyroInvertY = false;
    bool dualPadAuto = true;       // true=自动双手柄(双无线或掌机+外接自动分1P/2P), false=单人(全合并为1P)
    bool autoCheckUpdate = true;
    int uiScalePercent = 0;        // 0=自动, 75..200=手动缩放百分比
    std::string ignoredUpdateVersion;
};

/// Exact port of go-client MatchGames() search semantics.
std::string normalizeSearchStr(std::string_view s);
std::string compactSearchStr(std::string_view s);
std::vector<GameEntry> matchGames(const std::vector<GameEntry>& games, std::string_view query);

/// 归一化画质档位（0=720p超清, 1=720p准原生, 2=1080p超清, 3=1080p准原生, 4=按设备分辨率）。
int normalizeVideoProfile(int profile);

/// 归一化触屏鼠标模式（仅接受 0=点击 / 1=触控板 / 2=鼠标锁定，其余值回落为 0）。
int normalizeTouchMouseMode(int mode);

/// 归一化 ABXY 按键布局模式（0=NS / 1=仅游戏Xbox / 2=游戏与软件均Xbox，其余值回落为 0）。
int normalizeAbxyLayoutMode(int mode);

/// 归一化陀螺仪辅助瞄准模式（0=关闭 / 1=按住ZL激活 / 2=常开，其余值回落为 0）。
int normalizeGyroMode(int mode);

/// 归一化陀螺仪输出目标（0=右摇杆 / 1=相对鼠标 / 2=左摇杆 / 3=飞行模式，其余值回落为 0）。
int normalizeGyroTarget(int target);

/// 归一化陀螺仪灵敏度百分比（限制在 25..300）。
int normalizeGyroSensitivity(int percent);

/// 归一化 UI 缩放百分比（0=自动，非零限制在 75..200）。
int normalizeUiScalePercent(int percent);
/// 归一化陀螺仪去死区百分比（限制在 0..50）。
int normalizeGyroAntiDeadzone(int percent);

inline bool isGameXboxAbxy(int mode) {
    return normalizeAbxyLayoutMode(mode) != AppConfig::kAbxySwitch;
}

inline bool isUiXboxAbxy(int mode) {
    return normalizeAbxyLayoutMode(mode) == AppConfig::kAbxyBothXbox;
}

/// 设备实际分辨率 → 可申请的编码分辨率。
///
/// 「自动」档下向云端申请的就是设备自己的分辨率（小窗口 640×480、非标准 1366×768 都照实报），
/// 只做三件必要的收拢：宽高对齐到偶数（编码器宏块对齐）、竖屏/近正方形归到 16:9 横屏、
/// 超过 1920×1080 时等比缩到 1080p 以内（云端档位与解码预算上限）。
std::pair<int, int> fitDeviceResolution(int deviceW, int deviceH);

/// 根据是否底座模式、画质档位与设备实际分辨率，决定向云端申请的目标分辨率。
std::pair<int, int> resolveTargetResolution(bool docked,
                                            int videoProfile,
                                            int deviceW = 0,
                                            int deviceH = 0);

/// 档位对应的码率档（2=超清, 3=准原生）。
int videoProfileVideoLevel(int videoProfile);

/// 「自动」档是否应使用准原生码率档（videoLevel=3）：低于 720p 或恰好 1280×720 都算；
/// 先按自动档同一套规则归一成编码分辨率。宽高未知 / 过小时按「否」处理（回落 2 档）。
bool displayNeedsNativeLevel(int displayW, int displayH);

/// 本次串流实际使用的码率档：显式档位沿用 videoProfileVideoLevel；
/// 「自动」档按设备显示分辨率选择：≤ 720p（含 1280×720）→ 3（准原生），否则 → 2（超清）。
int videoLevelForProfile(int videoProfile, int displayW, int displayH);

/// 1x 费率档（billingTier=0）的下行媒体带宽上限：12 Mbps。
inline constexpr uint32_t kStandardTierMaxBitrateBps = 12000000U;
/// 1.5x 费率档（及其它非 1x 档）的 REMB 上限，沿用原值 20 Mbps。
inline constexpr uint32_t kPremiumTierRembBitrateBps = 20000000U;

/// 按费率档返回客户端 REMB 上报的下行带宽上限（1x → 12 Mbps，其余 → 20 Mbps）。
uint32_t rembBitrateBpsForBillingTier(int billingTier);

/// 1x 费率带宽守护：实测下行媒体码率持续高于 12 Mbps 时把码率档 3 拉回 2
/// （2 档 12M/s 本身就是 1x 档位，不再继续下压）；1.5x 档不干预。采样周期约 500ms。
/// 用来兜底云端不严格遵循 REMB 的情况。
class StandardTierBitrateGuard {
  public:
    /// 喂入一次平滑后的下行码率（kbps）与当前码率档；返回需要切换的新档位，-1 表示不变。
    int observe(int billingTier, int currentLevel, double bitrateKbps);
    void reset() { m_overTicks = 0; }

  private:
    int m_overTicks = 0;
};

/// 档位对应的账号计费档（仅 1080p 准原生为 1，其余为 0）。
int videoProfileBillingTier(int videoProfile);

/// 档位是否为准原生（2=超清, 3=准原生）。
bool videoProfileIsNative(int videoProfile);

class Store {
  public:
    static constexpr size_t kMaxRecentGames = 12;

    static std::string defaultDataDir();
    static std::string defaultLibraryPath();

    explicit Store(std::string rootDir = defaultDataDir(),
                   std::string romfsLibraryPath = defaultLibraryPath());

    const std::string& rootDir() const { return m_rootDir; }
    std::string configPath() const;
    std::string libraryCachePath() const;
    std::string recentPath(int64_t userId) const;
    std::string favoritesPath(int64_t userId) const;
    std::string coversDir() const;
    std::string coverFilePath(std::string_view gameId) const;

    bool ensureDirectories() const;

    AppConfig loadConfig() const;
    bool saveConfig(const AppConfig& cfg) const;

    std::vector<RecentEntry> loadRecent(int64_t userId) const;
    bool saveRecent(int64_t userId, const std::vector<RecentEntry>& list) const;
    std::vector<RecentEntry> recordRecent(int64_t userId, std::string_view gameId, int64_t nowUnix = 0) const;

    std::vector<std::string> loadFavorites(int64_t userId) const;
    bool saveFavorites(int64_t userId, const std::vector<std::string>& ids) const;
    bool toggleFavorite(int64_t userId, std::string_view gameId, std::vector<std::string>& outList) const;

    GamesLibrary loadLibrary() const;
    bool saveLibrary(const GamesLibrary& lib) const;
    static GamesLibrary mergeOnlineGames(const GamesLibrary& existing, const std::vector<api::GameListItem>& online);

    bool hasCachedCover(std::string_view gameId) const;
    bool loadCoverBytes(std::string_view gameId, std::vector<uint8_t>& outBytes) const;
    bool saveCoverBytes(std::string_view gameId, const std::vector<uint8_t>& bytes) const;
    void clearCoversCache() const;

  private:
    bool readTextFile(const std::string& path, std::string& out) const;
    bool writeTextFileAtomic(const std::string& path, std::string_view content) const;

    std::string m_rootDir;
    std::string m_romfsLibraryPath;
};

} // namespace levelup

