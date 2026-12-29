#include "levelup/store.hpp"

#include "levelup/crypto_util.hpp"
#include "levelup/log.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <unordered_set>
#include <utility>
#if defined(USE_LIBROMFS) && !defined(__SWITCH__)
#include <romfs/romfs.hpp>
#endif
#if !defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
#include <borealis/core/assets.hpp>
#if defined(__SDL3__)
#include <SDL3/SDL.h>
#elif defined(__SDL2__)
#include <SDL.h>
#endif
#endif

namespace fs = std::filesystem;

namespace levelup {
namespace {

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | ((cp >> 6U) & 0x1FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | ((cp >> 12U) & 0x0FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | ((cp >> 18U) & 0x07U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

uint32_t nextUtf8Codepoint(std::string_view s, size_t& i) {
    const unsigned char b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80U) {
        ++i;
        return b0;
    }
    if ((b0 & 0xE0U) == 0xC0U && i + 1 < s.size()) {
        const unsigned char b1 = static_cast<unsigned char>(s[i + 1]);
        if ((b1 & 0xC0U) == 0x80U) {
            i += 2;
            return (static_cast<uint32_t>(b0 & 0x1FU) << 6U) | static_cast<uint32_t>(b1 & 0x3FU);
        }
    }
    if ((b0 & 0xF0U) == 0xE0U && i + 2 < s.size()) {
        const unsigned char b1 = static_cast<unsigned char>(s[i + 1]);
        const unsigned char b2 = static_cast<unsigned char>(s[i + 2]);
        if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U) {
            i += 3;
            return (static_cast<uint32_t>(b0 & 0x0FU) << 12U) |
                   (static_cast<uint32_t>(b1 & 0x3FU) << 6U) |
                   static_cast<uint32_t>(b2 & 0x3FU);
        }
    }
    if ((b0 & 0xF8U) == 0xF0U && i + 3 < s.size()) {
        const unsigned char b1 = static_cast<unsigned char>(s[i + 1]);
        const unsigned char b2 = static_cast<unsigned char>(s[i + 2]);
        const unsigned char b3 = static_cast<unsigned char>(s[i + 3]);
        if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U) {
            i += 4;
            return (static_cast<uint32_t>(b0 & 0x07U) << 18U) |
                   (static_cast<uint32_t>(b1 & 0x3FU) << 12U) |
                   (static_cast<uint32_t>(b2 & 0x3FU) << 6U) |
                   static_cast<uint32_t>(b3 & 0x3FU);
        }
    }
    ++i;
    return b0;
}

std::string trimSpaces(std::string_view s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

std::vector<std::string> splitWhitespace(std::string_view s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size()) break;
        const size_t start = i;
        while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        out.emplace_back(s.substr(start, i - start));
    }
    return out;
}

bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string sanitizeFilenameComponent(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    return out.empty() ? "unknown" : out;
}

GamesLibrary parseLibraryJson(std::string_view raw) {
    GamesLibrary lib;
    if (raw.empty()) return lib;
    try {
        const nlohmann::json j = nlohmann::json::parse(raw.begin(), raw.end());
        if (!j.is_object()) return lib;

        if (j.contains("categories") && j["categories"].is_array()) {
            for (const auto& c : j["categories"]) {
                if (!c.is_object()) continue;
                CategoryEntry ce;
                if (c.contains("id")) {
                    if (c["id"].is_string()) ce.id = c["id"].get<std::string>();
                    else if (c["id"].is_number_integer()) ce.id = std::to_string(c["id"].get<int64_t>());
                }
                if (c.contains("name") && c["name"].is_string()) {
                    ce.name = c["name"].get<std::string>();
                }
                if (!ce.name.empty()) {
                    lib.categories.push_back(std::move(ce));
                }
            }
        }

        if (j.contains("games") && j["games"].is_array()) {
            for (const auto& g : j["games"]) {
                if (!g.is_object()) continue;
                GameEntry ge;
                if (g.contains("gid") && g["gid"].is_number_integer()) {
                    ge.gid = g["gid"].get<int>();
                }
                if (g.contains("gameId") && g["gameId"].is_string()) {
                    ge.gameId = g["gameId"].get<std::string>();
                }
                if (g.contains("gameName") && g["gameName"].is_string()) {
                    ge.name = g["gameName"].get<std::string>();
                }
                if (g.contains("gameFullName") && g["gameFullName"].is_string()) {
                    ge.fullName = g["gameFullName"].get<std::string>();
                }
                if (g.contains("coverUrl") && g["coverUrl"].is_string()) {
                    ge.coverUrl = g["coverUrl"].get<std::string>();
                }
                if (g.contains("description") && g["description"].is_string()) {
                    ge.description = g["description"].get<std::string>();
                }
                if (g.contains("categories") && g["categories"].is_array()) {
                    for (const auto& cat : g["categories"]) {
                        if (cat.is_string()) {
                            ge.categories.push_back(cat.get<std::string>());
                        } else if (cat.is_object() && cat.contains("name") && cat["name"].is_string()) {
                            ge.categories.push_back(cat["name"].get<std::string>());
                        }
                    }
                }
                // 没有 id 或没有标题的条目视为损坏数据（例如缓存写坏、字段类型被改成数字）：
                // 收进来只会在大厅里显示一格空白卡片，也会让 loadLibrary 误判「缓存可用」而
                // 不回落到内置游戏库。
                if (!ge.gameId.empty() && !ge.name.empty()) {
                    lib.games.push_back(std::move(ge));
                }
            }
        }
    } catch (const std::exception& e) {
        logWarn(std::string("[Store] library JSON parse failed: ") + e.what());
        return GamesLibrary{};
    }
    return lib;
}

} // namespace

namespace {

const std::unordered_map<uint32_t, std::string>& pinyinTable() {
    static const std::unordered_map<uint32_t, std::string> table = []() {
        std::unordered_map<uint32_t, std::string> out;
        std::ifstream in;
#if defined(__SWITCH__) || defined(USE_LIBROMFS)
        in.open("romfs:/levelup/pinyin_map.txt", std::ios::binary);
#endif
        if (!in.is_open()) {
#if !defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST) && !defined(USE_LIBROMFS)
            in.open(brls::getResourcesPath() + "levelup/pinyin_map.txt", std::ios::binary);
#endif
        }
        if (!in.is_open()) {
            in.open("resources/levelup/pinyin_map.txt", std::ios::binary);
        }
        if (!in.is_open()) {
            return out;
        }
        std::string line;
        while (std::getline(in, line)) {
            if (line.size() < 3) {
                continue;
            }
            size_t pos = 0;
            const uint32_t cp = nextUtf8Codepoint(line, pos);
            if (pos >= line.size() || line[pos] != '\t') {
                continue;
            }
            std::string py = line.substr(pos + 1);
            while (!py.empty() && (py.back() == '\r' || py.back() == '\n')) {
                py.pop_back();
            }
            if (cp >= 0x4E00U && cp <= 0x9FFFU && !py.empty()) {
                out.emplace(cp, std::move(py));
            }
        }
        return out;
    }();
    return table;
}

bool isAsciiAlnumQuery(std::string_view s) {
    if (s.empty()) {
        return false;
    }
    for (unsigned char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
            return false;
        }
    }
    return true;
}

void buildPinyinForms(std::string_view text, std::string& fullOut, std::string& initialsOut) {
    fullOut.clear();
    initialsOut.clear();
    const auto& table = pinyinTable();
    size_t i = 0;
    while (i < text.size()) {
        const uint32_t cp = nextUtf8Codepoint(text, i);
        if (cp < 0x80U) {
            if (std::isalnum(static_cast<unsigned char>(cp))) {
                const char lower = static_cast<char>(std::tolower(static_cast<unsigned char>(cp)));
                fullOut.push_back(lower);
                initialsOut.push_back(lower);
            }
            continue;
        }
        const auto it = table.find(cp);
        if (it == table.end() || it->second.empty()) {
            continue;
        }
        fullOut += it->second;
        initialsOut.push_back(it->second.front());
    }
}

// Common Chinese title aliases (official name <-> the name players actually
// type). The bundled/online library uses "人中之龙", while many players search
// "如龙" (or its pinyin "rulong" / initials "rl").
constexpr std::pair<std::string_view, std::string_view> kTitleAliases[] = {
    {"人中之龙", "如龙"},
    {"人中之龍", "如龍"},
    {"如龙", "人中之龙"},
    {"如龍", "人中之龍"},
    {"太空战士", "最终幻想"},
    {"太空戰士", "最終幻想"},
    {"最终幻想", "太空战士"},
    {"最終幻想", "太空戰士"},
    {"恶灵古堡", "生化危机"},
    {"惡靈古堡", "生化危機"},
    {"生化危机", "恶灵古堡"},
    {"生化危機", "惡靈古堡"},
    {"潜龙谍影", "合金装备"},
    {"潛龍諜影", "合金裝備"},
    {"合金装备", "潜龙谍影"},
    {"合金裝備", "潛龍諜影"},
    {"决胜时刻", "使命召唤"},
    {"決勝時刻", "使命召喚"},
    {"使命召唤", "决胜时刻"},
    {"使命召喚", "決勝時刻"},
    {"恶魔猎人", "鬼泣"},
    {"惡魔獵人", "鬼泣"},
    {"鬼泣", "恶魔猎人"},
};

std::vector<std::string> expandTitleAliases(std::string_view text) {
    std::vector<std::string> out;
    for (const auto& [from, to] : kTitleAliases) {
        std::string s(text);
        bool changed = false;
        size_t pos = 0;
        while ((pos = s.find(from.data(), pos, from.size())) != std::string::npos) {
            s.replace(pos, from.size(), to.data(), to.size());
            pos += to.size();
            changed = true;
        }
        if (changed) {
            out.push_back(std::move(s));
        }
    }
    return out;
}

struct SearchAliasForm {
    std::string lower;
    std::string compact;
    std::string pinyin;
    std::string initials;
};

std::vector<SearchAliasForm> buildAliasForms(const GameEntry& g, bool pinyinQuery) {
    std::vector<SearchAliasForm> out;
    auto add = [&](std::string_view source) {
        for (const std::string& alias : expandTitleAliases(source)) {
            SearchAliasForm form;
            form.lower = normalizeSearchStr(alias);
            form.compact = compactSearchStr(alias);
            if (pinyinQuery) {
                buildPinyinForms(alias, form.pinyin, form.initials);
            }
            out.push_back(std::move(form));
        }
    };
    add(g.name);
    if (!g.fullName.empty() && g.fullName != g.name) {
        add(g.fullName);
    }
    return out;
}

} // namespace

std::string normalizeSearchStr(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        uint32_t cp = nextUtf8Codepoint(s, i);
        if (cp >= 0xFF01U && cp <= 0xFF5EU) {
            cp -= 0xFEE0U;
        } else if (cp == 0x3000U) {
            cp = ' ';
        }
        if (cp >= 'A' && cp <= 'Z') {
            cp += ('a' - 'A');
        }
        appendUtf8(out, cp);
    }
    return out;
}

std::string compactSearchStr(std::string_view s) {
    const std::string norm = normalizeSearchStr(s);
    std::string out;
    out.reserve(norm.size());
    size_t i = 0;
    while (i < norm.size()) {
        const uint32_t cp = nextUtf8Codepoint(norm, i);
        switch (cp) {
        case ' ':
        case '\t':
        case '\r':
        case '\n':
        case 0x2122U: // ™
        case 0x00AEU: // ®
        case ':':
        case 0xFF1AU: // ：
        case '-':
        case '_':
        case 0x00B7U: // ·
        case 0x30FBU: // ・
        case '/':
            continue;
        default:
            appendUtf8(out, cp);
            break;
        }
    }
    return out;
}

std::vector<GameEntry> matchGames(const std::vector<GameEntry>& games, std::string_view query) {
    const std::string q = trimSpaces(normalizeSearchStr(query));
    if (q.empty()) {
        return games;
    }
    const auto tokens = splitWhitespace(q);
    if (tokens.empty()) {
        return games;
    }

    std::vector<std::string> compactTokens;
    compactTokens.reserve(tokens.size());
    for (const auto& tok : tokens) {
        compactTokens.push_back(compactSearchStr(tok));
    }
    const std::string qCompact = compactSearchStr(q);
    const bool pinyinQuery = isAsciiAlnumQuery(qCompact);

    struct Scored {
        const GameEntry* game = nullptr;
        int rank = 0;
    };
    std::vector<Scored> hits;

    for (const auto& g : games) {
        const std::string nameLower = normalizeSearchStr(g.name);
        const std::string fullLower = normalizeSearchStr(g.fullName);
        const std::string nameComp = compactSearchStr(g.name);
        const std::string fullComp = compactSearchStr(g.fullName);

        const std::string joinedLower = nameLower + " " + fullLower;
        const std::string joinedComp = nameComp + " " + fullComp;

        std::string namePy;
        std::string nameInitials;
        std::string fullPy;
        std::string fullInitials;
        std::string joinedPinyin;
        if (pinyinQuery) {
            buildPinyinForms(g.name, namePy, nameInitials);
            buildPinyinForms(g.fullName, fullPy, fullInitials);
            joinedPinyin = namePy + " " + nameInitials + " " + fullPy + " " + fullInitials;
        }

        const auto aliasForms = buildAliasForms(g, pinyinQuery);
        std::string aliasesLower;
        std::string aliasesComp;
        bool aliasPrefixMatch = false;
        for (const auto& form : aliasForms) {
            aliasesLower += " " + form.lower;
            aliasesComp += " " + form.compact;
            if (pinyinQuery) {
                joinedPinyin += " " + form.pinyin + " " + form.initials;
            }
            if (!qCompact.empty() &&
                (form.compact.rfind(qCompact, 0) == 0 ||
                 (pinyinQuery && (form.pinyin.rfind(qCompact, 0) == 0 ||
                                  form.initials.rfind(qCompact, 0) == 0)))) {
                aliasPrefixMatch = true;
            }
        }

        int rank = -1;
        if (equalsIgnoreCaseAscii(g.gameId, q) ||
            (!qCompact.empty() &&
             (nameComp.rfind(qCompact, 0) == 0 || fullComp.rfind(qCompact, 0) == 0)) ||
            (pinyinQuery && !qCompact.empty() &&
             (namePy.rfind(qCompact, 0) == 0 || nameInitials.rfind(qCompact, 0) == 0 ||
              fullPy.rfind(qCompact, 0) == 0 || fullInitials.rfind(qCompact, 0) == 0)) ||
            aliasPrefixMatch) {
            rank = 0;
        } else {
            bool allMatch = true;
            for (size_t i = 0; i < tokens.size(); ++i) {
                const bool rawOk = joinedLower.find(tokens[i]) != std::string::npos ||
                                   aliasesLower.find(tokens[i]) != std::string::npos;
                const bool compOk = !compactTokens[i].empty() &&
                                    (joinedComp.find(compactTokens[i]) != std::string::npos ||
                                     aliasesComp.find(compactTokens[i]) != std::string::npos);
                const bool pinyinOk = pinyinQuery && !compactTokens[i].empty() &&
                                      joinedPinyin.find(compactTokens[i]) != std::string::npos;
                if (!rawOk && !compOk && !pinyinOk) {
                    allMatch = false;
                    break;
                }
            }
            if (allMatch) {
                rank = 1;
            }
        }

        if (rank >= 0) {
            hits.push_back(Scored{&g, rank});
        }
    }

    std::stable_sort(hits.begin(), hits.end(),
                     [](const Scored& a, const Scored& b) { return a.rank < b.rank; });

    std::vector<GameEntry> out;
    out.reserve(hits.size());
    for (const auto& h : hits) {
        out.push_back(*h.game);
    }
    return out;
}

int normalizeVideoProfile(int profile) {
    if (profile >= AppConfig::kQuality720High && profile <= AppConfig::kQuality1080Native) {
        return profile;
    }
#if !defined(__SWITCH__)
    if (profile == AppConfig::kQualityAuto) {
        return AppConfig::kQualityAuto;
    }
#endif
    return AppConfig::kQualityDefault;
}

int normalizeTouchMouseMode(int mode) {
    if (mode == AppConfig::kTouchMouseTrackpad || mode == AppConfig::kTouchMouseLocked) {
        return mode;
    }
    return AppConfig::kTouchMouseClick;
}

int normalizeAbxyLayoutMode(int mode) {
    if (mode == AppConfig::kAbxyGameXbox || mode == AppConfig::kAbxyBothXbox) {
        return mode;
    }
    return AppConfig::kAbxySwitch;
}

int normalizeGyroMode(int mode) {
    if (mode == AppConfig::kGyroOnZL || mode == AppConfig::kGyroAlways) {
        return mode;
    }
    return AppConfig::kGyroOff;
}

int normalizeGyroTarget(int target) {
    if (target == AppConfig::kGyroTargetMouse ||
        target == AppConfig::kGyroTargetLeftStick ||
        target == AppConfig::kGyroTargetFlight) {
        return target;
    }
    return AppConfig::kGyroTargetStick;
}

int normalizeGyroSensitivity(int percent) {
    return std::clamp(percent, 25, 300);
}

int normalizeGyroAntiDeadzone(int percent) {
    return std::clamp(percent, 0, AppConfig::kGyroAntiDeadzoneMax);
}

int normalizeUiScalePercent(int percent) {
    if (percent <= 0) {
        return 0;
    }
    return std::clamp(percent, 75, 200);
}

std::pair<int, int> fitDeviceResolution(int deviceW, int deviceH) {
    if (deviceW < 320 || deviceH < 240) {
        // 拿不到真实尺寸（或窗口小到没有参考价值）→ 退回 720p，别把编码器逼到极小分辨率。
        return {1280, 720};
    }
    double w = static_cast<double>(deviceW);
    double h = static_cast<double>(deviceH);
    if (w / h < 1.2) {
        // 竖屏 / 近正方形：视频本身是横屏，按 16:9 取高，避免上下大片黑边。
        h = w * 9.0 / 16.0;
    }
    const double scale = std::min(1.0, std::min(1920.0 / w, 1080.0 / h));
    int outW = static_cast<int>(std::lround(w * scale));
    int outH = static_cast<int>(std::lround(h * scale));
    // 编码器要偶数宽高（H.264/H.265 的宏块对齐）。
    outW &= ~1;
    outH &= ~1;
    outW = std::clamp(outW, 320, 1920);
    outH = std::clamp(outH, 240, 1080);
    return {outW, outH};
}

std::pair<int, int> resolveTargetResolution(bool docked,
                                            int videoProfile,
                                            int deviceW,
                                            int deviceH) {
    const int profile = normalizeVideoProfile(videoProfile);
#ifdef __SWITCH__
    if (docked || profile == AppConfig::kQuality1080High ||
        profile == AppConfig::kQuality1080Native) {
        return {1920, 1080};
    }
    return {1280, 720};
#else
    (void)docked;
    if (profile == AppConfig::kQuality720High || profile == AppConfig::kQuality720Native) {
        return {1280, 720};
    }
    if (profile == AppConfig::kQuality1080High || profile == AppConfig::kQuality1080Native) {
        return {1920, 1080};
    }
    return fitDeviceResolution(deviceW, deviceH);
#endif
}

int videoProfileVideoLevel(int videoProfile) {
    const int profile = normalizeVideoProfile(videoProfile);
    if (profile == AppConfig::kQuality720Native || profile == AppConfig::kQuality1080Native) {
        return 3;
    }
    return 2;
}

bool displayNeedsNativeLevel(int displayW, int displayH) {
    if (displayW < 320 || displayH < 240) {
        return false;
    }
    // 与自动档实际申请的编码尺寸保持一致：竖屏/近方形按 16:9 折算、超 1080p 收拢。
    const auto [w, h] = fitDeviceResolution(displayW, displayH);
    // 低于 720p（宽或高任一项不足，如 1024×768、1280×600）或恰好 720p（1280×720）→ 3 档。
    return w < 1280 || h < 720 || (w == 1280 && h == 720);
}

int videoLevelForProfile(int videoProfile, int displayW, int displayH) {
    const int profile = normalizeVideoProfile(videoProfile);
    if (profile == AppConfig::kQualityAuto) {
        return displayNeedsNativeLevel(displayW, displayH) ? 3 : 2;
    }
    return videoProfileVideoLevel(profile);
}

uint32_t rembBitrateBpsForBillingTier(int billingTier) {
    return billingTier == 1 ? kPremiumTierRembBitrateBps : kStandardTierMaxBitrateBps;
}

int StandardTierBitrateGuard::observe(int billingTier, int currentLevel, double bitrateKbps) {
    // 只有一倍费率（billingTier=0）受 12 Mbps 上限约束。
    if (billingTier != 0) {
        m_overTicks = 0;
        return -1;
    }
    const double capKbps = static_cast<double>(kStandardTierMaxBitrateBps) / 1000.0;
    if (bitrateKbps <= capKbps) {
        m_overTicks = 0;
        return -1;
    }
    // 6 个采样 × 约 500ms ≈ 持续 3 秒超标才降档，避免关键帧突发误触发。
    if (++m_overTicks < 6) {
        return -1;
    }
    m_overTicks = 0;
    // 2 档（12M/s）本身就是一倍费率的档位，不再往下压到 6M/s；守护只负责把
    // 3 档（30M/s）在一倍费率下超出的码率拉回 2 档。
    if (currentLevel <= 2) {
        return -1;
    }
    return currentLevel - 1;
}

int videoProfileBillingTier(int videoProfile) {
    return normalizeVideoProfile(videoProfile) == AppConfig::kQuality1080Native ? 1 : 0;
}

bool videoProfileIsNative(int videoProfile) {
    const int profile = normalizeVideoProfile(videoProfile);
    return profile == AppConfig::kQuality720Native || profile == AppConfig::kQuality1080Native;
}

std::string Store::defaultDataDir() {
#if defined(__SWITCH__)
    return "sdmc:/switch/levelup-nx";
#elif defined(_WIN32)
    if (const char* appdata = std::getenv("APPDATA"); appdata && appdata[0] != '\0') {
        std::string dir(appdata);
        std::replace(dir.begin(), dir.end(), '\\', '/');
        while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
        return dir + "/levelup-desktop";
    }
    return "./levelup-data";
#else
#if defined(ANDROID) && !defined(LEVELUP_HOST_TEST) && (defined(__SDL3__) || defined(__SDL2__))
#if defined(__SDL3__)
    if (const char* internalDir = SDL_GetAndroidInternalStoragePath(); internalDir && internalDir[0] != '\0') {
#else
    if (const char* internalDir = SDL_AndroidGetInternalStoragePath(); internalDir && internalDir[0] != '\0') {
#endif
        std::string dir(internalDir);
        while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
        return dir + "/levelup";
    }
#endif
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] != '\0') {
        std::string dir(xdg);
        while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
        return dir + "/levelup-desktop";
    }
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        std::string dir(home);
        while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
        return dir + "/.config/levelup-desktop";
    }
    return "./levelup-data";
#endif
}

std::string Store::defaultLibraryPath() {
#if defined(__SWITCH__) || defined(USE_LIBROMFS)
    return "romfs:/levelup/games_library.json";
#else
    constexpr const char* kRel = "resources/levelup/games_library.json";
    std::error_code ec;
    if (fs::exists(kRel, ec)) {
        return kRel;
    }
#if !defined(LEVELUP_HOST_TEST)
    {
        const std::string installed = brls::getResourcesPath() + "levelup/games_library.json";
        if (fs::exists(installed, ec)) {
            return installed;
        }
    }
#if defined(__SDL3__) || defined(__SDL2__)
    if (const char* base = SDL_GetBasePath(); base && base[0] != '\0') {
        std::string candidate = std::string(base) + kRel;
#if !defined(__SDL3__)
        SDL_free(const_cast<char*>(base));
#endif
        if (fs::exists(candidate, ec)) {
            return candidate;
        }
    }
#endif
    return brls::getResourcesPath() + "levelup/games_library.json";
#else
    return kRel;
#endif
#endif
}


Store::Store(std::string rootDir, std::string romfsLibraryPath)
    : m_rootDir(std::move(rootDir)),
      m_romfsLibraryPath(std::move(romfsLibraryPath)) {
    while (m_rootDir.size() > 1 && m_rootDir.back() == '/') {
        m_rootDir.pop_back();
    }
}

std::string Store::configPath() const { return m_rootDir + "/config.json"; }
std::string Store::libraryCachePath() const { return m_rootDir + "/games_library.json"; }
std::string Store::recentPath(int64_t userId) const {
    const std::string key = userId > 0 ? std::to_string(userId) : "guest";
    return m_rootDir + "/recent_" + key + ".json";
}
std::string Store::favoritesPath(int64_t userId) const {
    const std::string key = userId > 0 ? std::to_string(userId) : "guest";
    return m_rootDir + "/favorites_" + key + ".json";
}
std::string Store::coversDir() const { return m_rootDir + "/covers"; }
std::string Store::coverFilePath(std::string_view gameId) const {
    return coversDir() + "/" + sanitizeFilenameComponent(gameId) + ".jpg";
}

bool Store::ensureDirectories() const {
    std::error_code ec;
    fs::create_directories(m_rootDir, ec);
    if (ec) return false;
    fs::create_directories(coversDir(), ec);
    return !ec;
}

bool Store::readTextFile(const std::string& path, std::string& out) const {
#if defined(USE_LIBROMFS) && !defined(__SWITCH__)
    constexpr std::string_view kRomfsPrefix = "romfs:/";
    if (path.rfind(kRomfsPrefix.data(), 0) == 0) {
        const std::string rel = path.substr(kRomfsPrefix.size());
        try {
            const auto& f = romfs::get(rel);
            out.assign(reinterpret_cast<const char*>(f.data()), f.size());
            return true;
        } catch (...) {
            return false;
        }
    }
#endif
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    ifs.seekg(0, std::ios::end);
    const auto sz = ifs.tellg();
    if (sz < 0) return false;
    ifs.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) {
        ifs.read(out.data(), sz);
    }
    return static_cast<bool>(ifs) || ifs.eof();
}

bool Store::writeTextFileAtomic(const std::string& path, std::string_view content) const {
    ensureDirectories();
    const std::string tmp = path + ".tmp";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) return false;
        if (!content.empty()) {
            ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        }
        ofs.flush();
        if (!ofs) return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmp, path, ec);
    }
    if (ec) {
        std::error_code rmEc;
        fs::remove(tmp, rmEc);
    }
    return !ec;
}

AppConfig Store::loadConfig() const {
    AppConfig cfg;
    std::string raw;
    if (readTextFile(configPath(), raw) && !raw.empty()) {
        try {
            const auto j = nlohmann::json::parse(raw);
            if (j.is_object()) {
                cfg.deviceId = j.value("deviceId", "");
                cfg.cred.sessionKey = j.value("sessionKey", "");
                cfg.cred.ciKey = j.value("ciKey", "");
                cfg.cred.secretKey = j.value("secretKey", "");
                cfg.cred.userId = j.value("userId", int64_t{0});
                cfg.cred.nickName = j.value("nickName", "");
                cfg.cred.mobile = j.value("mobile", "");
                cfg.lpUuid = j.value("lpUuid", "");
                cfg.lastPkgName = j.value("lastPkgName", int64_t{0});
                cfg.videoProfile = AppConfig::kQualityDefault;
                const int configVersion = j.value("configVersion", 1);
                if (j.contains("videoProfile") && j["videoProfile"].is_number_integer()) {
                    cfg.videoProfile = normalizeVideoProfile(j["videoProfile"].get<int>());
                } else if (j.contains("handheldResolution") &&
                           j["handheldResolution"].is_number_integer()) {
                    const int hhRes = j["handheldResolution"].get<int>();
#if !defined(__SWITCH__)
                    if (hhRes == AppConfig::kHandheldResAuto ||
                        (configVersion < 2 && hhRes != AppConfig::kHandheldRes720)) {
                        cfg.videoProfile = AppConfig::kQualityAuto;
                    } else if (hhRes == AppConfig::kHandheldRes720) {
                        cfg.videoProfile = AppConfig::kQuality720High;
                    } else {
                        cfg.videoProfile = AppConfig::kQuality1080High;
                    }
#else
                    cfg.videoProfile = hhRes == AppConfig::kHandheldRes720
                                           ? AppConfig::kQuality720High
                                           : AppConfig::kQuality1080High;
#endif
                }
                cfg.vqFirst = j.value("vqFirst", true);
                cfg.lowLatencyMode = j.value("lowLatencyMode", true);
                cfg.rumbleEnabled = j.value("rumbleEnabled", true);
                cfg.rumbleStrength = std::clamp(j.value("rumbleStrength", 100), 0, 100);
                cfg.uiSoundEnabled = j.value("uiSoundEnabled", true);
                cfg.uiHapticEnabled = j.value("uiHapticEnabled", true);
                cfg.invertStickY = j.value("invertStickY", false);
                if (j.contains("abxyLayoutMode") && j["abxyLayoutMode"].is_number_integer()) {
                    cfg.abxyLayoutMode = normalizeAbxyLayoutMode(j["abxyLayoutMode"].get<int>());
                } else if (j.contains("swapAbXy") && j["swapAbXy"].is_boolean()) {
                    cfg.abxyLayoutMode = j["swapAbXy"].get<bool>()
                                             ? AppConfig::kAbxyGameXbox
                                             : AppConfig::kAbxySwitch;
                } else {
                    cfg.abxyLayoutMode = AppConfig::kAbxySwitch;
                }
                cfg.showStatsHud = j.value("showStatsHud", false);
                cfg.lowLatencyMode = j.value("lowLatencyMode", true);
                cfg.audioVolume = std::clamp(j.value("audioVolume", 100), 0, 100);
                int tmMode = AppConfig::kTouchMouseClick;
                if (j.contains("touchMouseMode") && j["touchMouseMode"].is_number_integer()) {
                    tmMode = j["touchMouseMode"].get<int>();
                }
                cfg.touchMouseMode = normalizeTouchMouseMode(tmMode);
                cfg.gyroMode = normalizeGyroMode(j.value("gyroMode", AppConfig::kGyroOff));
                cfg.gyroTarget = normalizeGyroTarget(j.value("gyroTarget", AppConfig::kGyroTargetStick));
                cfg.gyroSensitivity = normalizeGyroSensitivity(j.value("gyroSensitivity", 100));
                cfg.gyroAntiDeadzone = normalizeGyroAntiDeadzone(
                    j.value("gyroAntiDeadzone", AppConfig::kGyroAntiDeadzoneDefault));
                cfg.gyroInvertX = j.value("gyroInvertX", false);
                cfg.gyroInvertY = j.value("gyroInvertY", false);
                cfg.dualPadAuto = j.value("dualPadAuto", true);
                cfg.autoCheckUpdate = j.value("autoCheckUpdate", true);
                if (j.contains("uiScalePercent") && j["uiScalePercent"].is_number_integer()) {
                    cfg.uiScalePercent = normalizeUiScalePercent(j["uiScalePercent"].get<int>());
                }
                if (j.contains("ignoredUpdateVersion") && j["ignoredUpdateVersion"].is_string()) {
                    cfg.ignoredUpdateVersion = j["ignoredUpdateVersion"].get<std::string>();
                }
            }
        } catch (const std::exception& e) {
            logWarn(std::string("[Store] config.json parse failed: ") + e.what());
        }
    }

    if (cfg.deviceId.empty()) {
        cfg.deviceId = randomHex32();
        saveConfig(cfg);
    }
    return cfg;
}

bool Store::saveConfig(const AppConfig& cfg) const {
    const nlohmann::json j = {
        {"configVersion", 2},
        {"deviceId", cfg.deviceId.empty() ? randomHex32() : cfg.deviceId},
        {"sessionKey", cfg.cred.sessionKey},
        {"ciKey", cfg.cred.ciKey},
        {"secretKey", cfg.cred.secretKey},
        {"userId", cfg.cred.userId},
        {"nickName", cfg.cred.nickName},
        {"mobile", cfg.cred.mobile},
        {"lpUuid", cfg.lpUuid},
        {"lastPkgName", cfg.lastPkgName},
        {"videoProfile", normalizeVideoProfile(cfg.videoProfile)},
        {"vqFirst", cfg.vqFirst},
        {"lowLatencyMode", cfg.lowLatencyMode},
        {"rumbleEnabled", cfg.rumbleEnabled},
        {"rumbleStrength", std::clamp(cfg.rumbleStrength, 0, 100)},
        {"uiSoundEnabled", cfg.uiSoundEnabled},
        {"uiHapticEnabled", cfg.uiHapticEnabled},
        {"invertStickY", cfg.invertStickY},
        {"abxyLayoutMode", normalizeAbxyLayoutMode(cfg.abxyLayoutMode)},
        {"swapAbXy", isGameXboxAbxy(cfg.abxyLayoutMode)},
        {"showStatsHud", cfg.showStatsHud},
        {"lowLatencyMode", cfg.lowLatencyMode},
        {"audioVolume", std::clamp(cfg.audioVolume, 0, 100)},
        {"touchMouseMode", normalizeTouchMouseMode(cfg.touchMouseMode)},
        {"gyroMode", normalizeGyroMode(cfg.gyroMode)},
        {"gyroTarget", normalizeGyroTarget(cfg.gyroTarget)},
        {"gyroSensitivity", normalizeGyroSensitivity(cfg.gyroSensitivity)},
        {"gyroAntiDeadzone", normalizeGyroAntiDeadzone(cfg.gyroAntiDeadzone)},
        {"gyroInvertX", cfg.gyroInvertX},
        {"gyroInvertY", cfg.gyroInvertY},
        {"dualPadAuto", cfg.dualPadAuto},
        {"autoCheckUpdate", cfg.autoCheckUpdate},
        {"uiScalePercent", normalizeUiScalePercent(cfg.uiScalePercent)},
        {"ignoredUpdateVersion", cfg.ignoredUpdateVersion},
    };
    return writeTextFileAtomic(configPath(), j.dump(2));
}

std::vector<RecentEntry> Store::loadRecent(int64_t userId) const {
    std::vector<RecentEntry> out;
    std::string raw;
    if (!readTextFile(recentPath(userId), raw) || raw.empty()) {
        return out;
    }
    try {
        const auto j = nlohmann::json::parse(raw);
        if (j.is_array()) {
            for (const auto& item : j) {
                if (!item.is_object()) continue;
                RecentEntry e;
                e.gameId = item.value("gameId", "");
                e.playedAtUnix = item.value("at", int64_t{0});
                if (!e.gameId.empty()) {
                    out.push_back(std::move(e));
                }
            }
        }
    } catch (...) {
    }
    if (out.size() > kMaxRecentGames) {
        out.resize(kMaxRecentGames);
    }
    return out;
}

bool Store::saveRecent(int64_t userId, const std::vector<RecentEntry>& list) const {
    nlohmann::json arr = nlohmann::json::array();
    const size_t n = std::min(list.size(), kMaxRecentGames);
    for (size_t i = 0; i < n; ++i) {
        arr.push_back({{"gameId", list[i].gameId}, {"at", list[i].playedAtUnix}});
    }
    return writeTextFileAtomic(recentPath(userId), arr.dump(2));
}

std::vector<RecentEntry> Store::recordRecent(int64_t userId,
                                             std::string_view gameId,
                                             int64_t nowUnix) const {
    auto list = loadRecent(userId);
    list.erase(
        std::remove_if(list.begin(), list.end(),
                       [&](const RecentEntry& e) { return e.gameId == gameId; }),
        list.end());

    const int64_t ts = nowUnix > 0 ? nowUnix : unixSecondsNow();
    list.insert(list.begin(), RecentEntry{std::string(gameId), ts});
    if (list.size() > kMaxRecentGames) {
        list.resize(kMaxRecentGames);
    }
    saveRecent(userId, list);
    return list;
}

std::vector<std::string> Store::loadFavorites(int64_t userId) const {
    std::vector<std::string> out;
    std::string raw;
    if (!readTextFile(favoritesPath(userId), raw) || raw.empty()) {
        return out;
    }
    try {
        const auto j = nlohmann::json::parse(raw);
        if (j.is_array()) {
            for (const auto& item : j) {
                if (!item.is_string()) continue;
                const std::string id = item.get<std::string>();
                if (!id.empty() &&
                    std::find(out.begin(), out.end(), id) == out.end()) {
                    out.push_back(id);
                }
            }
        }
    } catch (...) {
    }
    return out;
}

bool Store::saveFavorites(int64_t userId, const std::vector<std::string>& ids) const {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& id : ids) {
        if (!id.empty()) {
            arr.push_back(id);
        }
    }
    return writeTextFileAtomic(favoritesPath(userId), arr.dump(2));
}

bool Store::toggleFavorite(int64_t userId,
                           std::string_view gameId,
                           std::vector<std::string>& outList) const {
    auto list = loadFavorites(userId);
    const auto it = std::find(list.begin(), list.end(), gameId);
    bool added = false;
    if (it != list.end()) {
        list.erase(it);
    } else if (!gameId.empty()) {
        list.insert(list.begin(), std::string(gameId));
        added = true;
    }
    saveFavorites(userId, list);
    outList = std::move(list);
    return added;
}

GamesLibrary Store::loadLibrary() const {
    std::string raw;
    if (readTextFile(libraryCachePath(), raw)) {
        auto lib = parseLibraryJson(raw);
        if (!lib.games.empty()) {
            return lib;
        }
    }
    if (!m_romfsLibraryPath.empty() && readTextFile(m_romfsLibraryPath, raw)) {
        auto lib = parseLibraryJson(raw);
        if (!lib.games.empty()) {
            return lib;
        }
    }
    return GamesLibrary{};
}

bool Store::saveLibrary(const GamesLibrary& lib) const {
    nlohmann::json cats = nlohmann::json::array();
    for (const auto& c : lib.categories) {
        cats.push_back({{"id", c.id}, {"name", c.name}});
    }
    nlohmann::json games = nlohmann::json::array();
    for (const auto& g : lib.games) {
        games.push_back({
            {"gid", g.gid},
            {"gameId", g.gameId},
            {"gameName", g.name},
            {"gameFullName", g.fullName},
            {"coverUrl", g.coverUrl},
            {"description", g.description},
            {"categories", g.categories},
        });
    }
    const nlohmann::json root = {{"categories", cats}, {"games", games}};
    return writeTextFileAtomic(libraryCachePath(), root.dump());
}

GamesLibrary Store::mergeOnlineGames(const GamesLibrary& existing,
                                     const std::vector<api::GameListItem>& online) {
    GamesLibrary out;
    std::unordered_set<std::string> seenCats;
    for (const auto& c : existing.categories) {
        if (!c.name.empty() && seenCats.insert(c.name).second) {
            out.categories.push_back(c);
        }
    }

    std::unordered_set<std::string> seenGameIds;
    for (const auto& og : online) {
        if (og.gameId.empty() || !seenGameIds.insert(og.gameId).second) continue;
        GameEntry ge;
        ge.gid = og.gid;
        ge.gameId = og.gameId;
        ge.name = og.gameName;
        ge.fullName = og.gameFullName.empty() ? og.gameName : og.gameFullName;
        ge.coverUrl = og.coverUrl;
        ge.description = og.description;
        for (const auto& c : og.categories) {
            if (!c.name.empty()) {
                ge.categories.push_back(c.name);
                if (seenCats.insert(c.name).second) {
                    out.categories.push_back(CategoryEntry{c.id, c.name});
                }
            }
        }
        out.games.push_back(std::move(ge));
    }
    for (const auto& eg : existing.games) {
        if (!eg.gameId.empty() && seenGameIds.insert(eg.gameId).second) {
            out.games.push_back(eg);
        }
    }
    return out;
}

bool Store::hasCachedCover(std::string_view gameId) const {
    std::error_code ec;
    return fs::is_regular_file(coverFilePath(gameId), ec) &&
           fs::file_size(coverFilePath(gameId), ec) > 0;
}

bool Store::loadCoverBytes(std::string_view gameId, std::vector<uint8_t>& outBytes) const {
    std::ifstream ifs(coverFilePath(gameId), std::ios::binary);
    if (!ifs.is_open()) return false;
    ifs.seekg(0, std::ios::end);
    const auto sz = ifs.tellg();
    if (sz <= 0) return false;
    ifs.seekg(0, std::ios::beg);
    outBytes.resize(static_cast<size_t>(sz));
    ifs.read(reinterpret_cast<char*>(outBytes.data()), sz);
    return static_cast<bool>(ifs);
}

bool Store::saveCoverBytes(std::string_view gameId, const std::vector<uint8_t>& bytes) const {
    if (bytes.empty()) return false;
    ensureDirectories();
    const std::string path = coverFilePath(gameId);
    const std::string tmp = path + ".tmp";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) return false;
        ofs.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        ofs.flush();
        if (!ofs) return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmp, path, ec);
    }
    if (ec) {
        std::error_code rmEc;
        fs::remove(tmp, rmEc);
    }
    return !ec;
}

void Store::clearCoversCache() const {
    std::error_code ec;
    fs::remove_all(coversDir(), ec);
    ensureDirectories();
}

} // namespace levelup
