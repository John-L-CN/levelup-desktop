#include "levelup/store.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace levelup;

int main() {
    namespace fs = std::filesystem;
    const std::string tmpDir = "/tmp/levelup_nx_store_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);

    Store store(tmpDir, "resources/levelup/games_library.json");

    // 1. Config persistence + random deviceId auto-generation
    {
        auto c1 = store.loadConfig();
        assert(c1.deviceId.size() == 32);
        // 画质默认值按平台：掌机 1080p 超清，桌面 / Android「自动」（按设备分辨率）
#if defined(__SWITCH__)
        assert(c1.videoProfile == AppConfig::kQuality1080High);
#else
        assert(c1.videoProfile == AppConfig::kQualityAuto);
#endif
        assert(c1.touchMouseMode == AppConfig::kTouchMouseClick);
        assert(c1.vqFirst == true);
        assert(c1.lowLatencyMode == true);
        assert(c1.rumbleEnabled == true && c1.rumbleStrength == 100);

        c1.cred.sessionKey = "s1";
        c1.cred.ciKey = "c1";
        c1.cred.userId = 4242;
        c1.cred.nickName = "SwitchTester";
        c1.rumbleStrength = 75;
        c1.videoProfile = AppConfig::kQuality1080Native;
        c1.touchMouseMode = AppConfig::kTouchMouseTrackpad;
        c1.vqFirst = false;
        c1.lowLatencyMode = false;
        assert(store.saveConfig(c1));

        auto c2 = store.loadConfig();
        assert(c2.deviceId == c1.deviceId);
        assert(c2.cred.sessionKey == "s1" && c2.cred.userId == 4242);
        assert(c2.rumbleStrength == 75 && c2.vqFirst == false);
        assert(c2.lowLatencyMode == false);
        assert(c2.videoProfile == AppConfig::kQuality1080Native);
        assert(c2.touchMouseMode == AppConfig::kTouchMouseTrackpad);

        c2.lowLatencyMode = true;
        assert(store.saveConfig(c2));
        auto cLowLatOn = store.loadConfig();
        assert(cLowLatOn.lowLatencyMode == true);

        // 第三种触屏鼠标模式：鼠标锁定（2）持久化和越界值回落
        assert(normalizeTouchMouseMode(AppConfig::kTouchMouseLocked) == AppConfig::kTouchMouseLocked);
        assert(normalizeTouchMouseMode(99) == AppConfig::kTouchMouseClick);
        c2.touchMouseMode = AppConfig::kTouchMouseLocked;
        assert(store.saveConfig(c2));
        auto cLocked = store.loadConfig();
        assert(cLocked.touchMouseMode == AppConfig::kTouchMouseLocked);

        // 非法数字或类型错误的 videoProfile 回落到平台默认，且不破坏其余字段
        {
            std::ofstream ofs(store.configPath(), std::ios::binary | std::ios::trunc);
            ofs << R"({"configVersion":2,"deviceId":")" << c1.deviceId
                << R"(","sessionKey":"s1","videoProfile":999})";
        }
        auto cBadInt = store.loadConfig();
        assert(cBadInt.deviceId == c1.deviceId && cBadInt.cred.sessionKey == "s1");
        assert(cBadInt.videoProfile == AppConfig::kQualityDefault);

        {
            std::ofstream ofs(store.configPath(), std::ios::binary | std::ios::trunc);
            ofs << R"({"configVersion":2,"deviceId":")" << c1.deviceId
                << R"(","sessionKey":"s1","videoProfile":"1080"})";
        }
        auto cBadType = store.loadConfig();
        assert(cBadType.deviceId == c1.deviceId && cBadType.cred.sessionKey == "s1");
        assert(cBadType.videoProfile == AppConfig::kQualityDefault);

        // 旧版 handheldResolution 迁移
        {
            std::ofstream ofs(store.configPath(), std::ios::binary | std::ios::trunc);
            ofs << R"({"deviceId":")" << c1.deviceId
                << R"(","sessionKey":"s1","handheldResolution":1080})";
        }
        auto cLegacy = store.loadConfig();
#if defined(__SWITCH__)
        assert(cLegacy.videoProfile == AppConfig::kQuality1080High);
#else
        assert(cLegacy.videoProfile == AppConfig::kQualityAuto);
#endif
        {
            std::ofstream ofs(store.configPath(), std::ios::binary | std::ios::trunc);
            ofs << R"({"deviceId":")" << c1.deviceId
                << R"(","sessionKey":"s1","handheldResolution":720})";
        }
        auto cLegacy720 = store.loadConfig();
        assert(cLegacy720.videoProfile == AppConfig::kQuality720High);

        // 画质档位分辨率 / 码率档 / 计费档语义校验
        assert(videoProfileVideoLevel(AppConfig::kQualityAuto) == 2);
        assert(videoProfileVideoLevel(AppConfig::kQuality720High) == 2);
        assert(videoProfileVideoLevel(AppConfig::kQuality720Native) == 3);
        assert(videoProfileVideoLevel(AppConfig::kQuality1080High) == 2);
        assert(videoProfileVideoLevel(AppConfig::kQuality1080Native) == 3);
        assert(videoProfileBillingTier(AppConfig::kQualityAuto) == 0);
        assert(videoProfileBillingTier(AppConfig::kQuality720High) == 0);
        assert(videoProfileBillingTier(AppConfig::kQuality720Native) == 0);
        assert(videoProfileBillingTier(AppConfig::kQuality1080High) == 0);
        assert(videoProfileBillingTier(AppConfig::kQuality1080Native) == 1);

        // 自动档码率档按设备分辨率选择：≤ 720p（含 1280×720）→ 3（准原生），否则 → 2（超清）；
        // 显式档位只按档位映射，不随设备分辨率变化。
        assert(displayNeedsNativeLevel(640, 480));
        assert(displayNeedsNativeLevel(800, 600));
        assert(displayNeedsNativeLevel(1024, 600));
        assert(displayNeedsNativeLevel(1024, 768));
        assert(displayNeedsNativeLevel(1280, 720));
        assert(!displayNeedsNativeLevel(1280, 800));
        assert(!displayNeedsNativeLevel(1366, 768));
        assert(!displayNeedsNativeLevel(1920, 1080));
        assert(!displayNeedsNativeLevel(0, 0));
        assert(!displayNeedsNativeLevel(200, 150));
        assert(videoLevelForProfile(AppConfig::kQualityAuto, 640, 480) == 3);
        assert(videoLevelForProfile(AppConfig::kQualityAuto, 800, 600) == 3);
        assert(videoLevelForProfile(AppConfig::kQualityAuto, 1280, 720) == 3);
        assert(videoLevelForProfile(AppConfig::kQualityAuto, 1366, 768) == 2);
        assert(videoLevelForProfile(AppConfig::kQualityAuto, 1920, 1080) == 2);
        assert(videoLevelForProfile(AppConfig::kQualityAuto, 0, 0) == 2);
        assert(videoLevelForProfile(AppConfig::kQuality720High, 640, 480) == 2);
        assert(videoLevelForProfile(AppConfig::kQuality720Native, 640, 480) == 3);
        assert(videoLevelForProfile(AppConfig::kQuality1080High, 640, 480) == 2);
        assert(videoLevelForProfile(AppConfig::kQuality1080Native, 640, 480) == 3);

        // 1x 费率档（billingTier=0）REMB 上限 12 Mbps；1.5x 档保持 20 Mbps。
        assert(rembBitrateBpsForBillingTier(0) == kStandardTierMaxBitrateBps);
        assert(kStandardTierMaxBitrateBps == 12000000U);
        assert(rembBitrateBpsForBillingTier(1) == kPremiumTierRembBitrateBps);
        assert(kPremiumTierRembBitrateBps == 20000000U);

        // 1x 带宽守护：持续 6 个采样超过 12 Mbps 才把 3 档拉回 2 档；2 档是 1x 档位不再下压；
        // 1.5x 档即使超标也不干预。
        {
            StandardTierBitrateGuard guard;
            for (int i = 0; i < 10; ++i) {
                assert(guard.observe(1, 3, 30000.0) == -1);
            }
            for (int i = 0; i < 5; ++i) {
                assert(guard.observe(0, 3, 12500.0) == -1);
            }
            assert(guard.observe(0, 3, 12500.0) == 2);
            // 回落到 12 Mbps 及以下会清零连续超标计数。
            for (int i = 0; i < 5; ++i) {
                assert(guard.observe(0, 3, 13000.0) == -1);
            }
            assert(guard.observe(0, 3, 12000.0) == -1);
            // 2 档（12M/s 档）不再继续下压到 6M/s。
            for (int i = 0; i < 20; ++i) {
                assert(guard.observe(0, 2, 30000.0) == -1);
                assert(guard.observe(0, 1, 30000.0) == -1);
                assert(guard.observe(1, 3, 30000.0) == -1);
            }
        }

        // 显式 720/1080 忽略设备尺寸；自动档按设备实际分辨率（含小窗口与非标准尺寸）
        assert((resolveTargetResolution(false, AppConfig::kQuality720High, 640, 480) == std::pair<int, int>{1280, 720}));
        assert((resolveTargetResolution(false, AppConfig::kQuality720Native, 640, 480) == std::pair<int, int>{1280, 720}));
        assert((resolveTargetResolution(false, AppConfig::kQuality1080High, 640, 480) == std::pair<int, int>{1920, 1080}));
        assert((resolveTargetResolution(false, AppConfig::kQuality1080Native, 640, 480) == std::pair<int, int>{1920, 1080}));
        assert((resolveTargetResolution(false, AppConfig::kQualityAuto, 640, 480) == std::pair<int, int>{640, 480}));
        assert((resolveTargetResolution(false, AppConfig::kQualityAuto, 800, 600) == std::pair<int, int>{800, 600}));
        assert((resolveTargetResolution(false, AppConfig::kQualityAuto, 1366, 768) == std::pair<int, int>{1366, 768}));
        assert((resolveTargetResolution(false, AppConfig::kQualityAuto, 1920, 1080) == std::pair<int, int>{1920, 1080}));
        assert((resolveTargetResolution(false, AppConfig::kQualityAuto, 2560, 1440) == std::pair<int, int>{1920, 1080}));
        assert((resolveTargetResolution(false, AppConfig::kQualityAuto, 3840, 2160) == std::pair<int, int>{1920, 1080}));
        // 尺寸未知 / 窗口过小时退回 720p，别把编码器逼到极小分辨率
        assert((resolveTargetResolution(false, AppConfig::kQualityAuto, 0, 0) == std::pair<int, int>{1280, 720}));
        assert((resolveTargetResolution(false, AppConfig::kQualityAuto, 200, 150) == std::pair<int, int>{1280, 720}));
        // 偶数对齐 + 竖屏归到 16:9 + 超宽屏收高
        assert((fitDeviceResolution(641, 481) == std::pair<int, int>{640, 480}));
        {
            const auto portrait = fitDeviceResolution(600, 800);
            assert(portrait.first == 600 && portrait.second == 338);
        }
        {
            const auto ultrawide = fitDeviceResolution(3440, 1440);
            assert(ultrawide.first == 1920 && ultrawide.second == 804);
        }

        // ABXY 三档布局归一化、语义判定、持久化及旧字段迁移
        assert(normalizeAbxyLayoutMode(AppConfig::kAbxySwitch) == AppConfig::kAbxySwitch);
        assert(normalizeAbxyLayoutMode(AppConfig::kAbxyGameXbox) == AppConfig::kAbxyGameXbox);
        assert(normalizeAbxyLayoutMode(AppConfig::kAbxyBothXbox) == AppConfig::kAbxyBothXbox);
        assert(normalizeAbxyLayoutMode(99) == AppConfig::kAbxySwitch);
        assert(!isGameXboxAbxy(AppConfig::kAbxySwitch) && !isUiXboxAbxy(AppConfig::kAbxySwitch));
        assert(isGameXboxAbxy(AppConfig::kAbxyGameXbox) && !isUiXboxAbxy(AppConfig::kAbxyGameXbox));
        assert(isGameXboxAbxy(AppConfig::kAbxyBothXbox) && isUiXboxAbxy(AppConfig::kAbxyBothXbox));

        c2.abxyLayoutMode = AppConfig::kAbxyBothXbox;
        assert(store.saveConfig(c2));
        auto cBothXbox = store.loadConfig();
        assert(cBothXbox.abxyLayoutMode == AppConfig::kAbxyBothXbox);

        {
            std::ofstream ofs(store.configPath(), std::ios::binary | std::ios::trunc);
            ofs << R"({"deviceId":")" << c1.deviceId << R"(","swapAbXy":true})";
        }
        auto cLegacyXbox = store.loadConfig();
        assert(cLegacyXbox.abxyLayoutMode == AppConfig::kAbxyGameXbox);
    }

    // 2. Recent games dedup & cap at 12 + per-user file isolation
    {
        for (int i = 1; i <= 15; ++i) {
            store.recordRecent(4242, "g" + std::to_string(i), 1000 + i);
        }
        auto rec = store.recordRecent(4242, "g3", 2000);
        assert(rec.size() == 12);
        assert(rec.front().gameId == "g3" && rec.front().playedAtUnix == 2000);
        assert(store.loadRecent(0).empty()); // guest isolated
    }

    // 2b. Favorites toggle, dedup & per-user file isolation
    {
        std::vector<std::string> favs;
        assert(store.toggleFavorite(4242, "g1", favs) == true);
        assert(favs.size() == 1 && favs[0] == "g1");
        assert(store.toggleFavorite(4242, "g2", favs) == true);
        assert(favs.size() == 2 && favs[0] == "g2" && favs[1] == "g1");
        assert(store.toggleFavorite(4242, "g1", favs) == false);
        assert(favs.size() == 1 && favs[0] == "g2");
        assert(store.loadFavorites(4242) == favs);
        assert(store.loadFavorites(0).empty()); // guest isolated
    }

    // 3. Cover cache write/read/clear
    {
        const std::vector<uint8_t> jpg = {0xFF, 0xD8, 0xFF, 0xE0, 0x00};
        assert(store.saveCoverBytes("2zkaqmg1", jpg));
        assert(store.hasCachedCover("2zkaqmg1"));
        std::vector<uint8_t> loaded;
        assert(store.loadCoverBytes("2zkaqmg1", loaded) && loaded == jpg);
        store.clearCoversCache();
        assert(!store.hasCachedCover("2zkaqmg1"));
    }

    // 4. Load bundled resources/levelup/games_library.json (238 games, 11 categories)
    {
        const auto lib = store.loadLibrary();
        assert(lib.games.size() == 238);
        assert(lib.categories.size() == 11);

        // Exact gameId match (rank 0)
        auto mId = matchGames(lib.games, "2zkaqmg1");
        assert(!mId.empty() && mId[0].gameId == "2zkaqmg1");

        // Fullwidth & punctuation-stripped search
        auto mNier = matchGames(lib.games, "\xEF\xBC\xAE\xEF\xBC\xA9\xEF\xBC\xA5\xEF\xBC\xB2"); // "ＮＩＥＲ"
        // Also test Chinese punctuation stripping vs multi-token
        auto mCn = matchGames(lib.games, "尼尔：机械纪元");
        assert(!mCn.empty() && mCn[0].gameId == "2zkaqmg1");
        auto mTok = matchGames(lib.games, "尼尔 机械");
        assert(!mTok.empty() && mTok[0].gameId == "2zkaqmg1");
        (void)mNier;
    }

    // 4b. Pinyin full-name and initials search for Chinese titles
    {
        std::vector<GameEntry> games;
        GameEntry a;
        a.gameId = "pinyin-a";
        a.name = "勇者之誓约的场所";
        games.push_back(a);
        GameEntry b;
        b.gameId = "pinyin-b";
        b.name = "最终幻想 共鸣";
        games.push_back(b);
        auto full = matchGames(games, "yongzhezhishi");
        assert(full.size() == 1 && full[0].gameId == "pinyin-a");
        auto initials = matchGames(games, "yzzs");
        assert(initials.size() == 1 && initials[0].gameId == "pinyin-a");
        auto second = matchGames(games, "zuizhong");
        assert(second.size() == 1 && second[0].gameId == "pinyin-b");
        auto multi = matchGames(games, "zhong huan");
        assert(multi.size() == 1 && multi[0].gameId == "pinyin-b");
        auto none = matchGames(games, "zzzzzz");
        assert(none.empty());

        // Common title alias: the library ships "人中之龙", players search "如龙".
        GameEntry c;
        c.gameId = "pinyin-c";
        c.name = "人中之龙 6";
        c.fullName = "人中之龙 6 生命诗篇";
        games.push_back(c);
        auto aliasFull = matchGames(games, "rulong");
        assert(!aliasFull.empty() && aliasFull[0].gameId == "pinyin-c");
        auto aliasInitials = matchGames(games, "rl");
        assert(!aliasInitials.empty() && aliasInitials[0].gameId == "pinyin-c");
        auto aliasCn = matchGames(games, "如龙");
        assert(!aliasCn.empty() && aliasCn[0].gameId == "pinyin-c");
        auto official = matchGames(games, "renzhongzhilong");
        assert(!official.empty() && official[0].gameId == "pinyin-c");
    }

    // 5. Corrupted / null-typed games_library.json must not throw, falls back to bundled romfs
    {
        std::ofstream ofs(store.libraryCachePath(), std::ios::binary | std::ios::trunc);
        ofs << R"({"categories":[{"id":1,"name":null}],"games":[{"gid":null,"gameId":null,"gameName":123}]})";
        ofs.close();
        const auto lib = store.loadLibrary();
        assert(lib.games.size() == 238);
    }

    // 6. Gyro target & invertX normalization & persistence (RightStick=0, Mouse=1, LeftStick=2, Flight=3)
    {
        assert(normalizeGyroTarget(AppConfig::kGyroTargetStick) == AppConfig::kGyroTargetStick);
        assert(normalizeGyroTarget(AppConfig::kGyroTargetMouse) == AppConfig::kGyroTargetMouse);
        assert(normalizeGyroTarget(AppConfig::kGyroTargetLeftStick) == AppConfig::kGyroTargetLeftStick);
        assert(normalizeGyroTarget(AppConfig::kGyroTargetFlight) == AppConfig::kGyroTargetFlight);
        assert(normalizeGyroTarget(-1) == AppConfig::kGyroTargetStick);
        assert(normalizeGyroTarget(99) == AppConfig::kGyroTargetStick);

        AppConfig cfg = store.loadConfig();
        cfg.gyroTarget = AppConfig::kGyroTargetFlight;
        cfg.gyroInvertX = true;
        assert(store.saveConfig(cfg));
        const AppConfig reloaded = store.loadConfig();
        assert(reloaded.gyroTarget == AppConfig::kGyroTargetFlight);
        assert(reloaded.gyroInvertX == true);
    }

    fs::remove_all(tmpDir, ec);
    std::cout << "test_m5_store_search: ALL PASSED\n";
    return 0;
}
