// M9: 程序内自更新模块主机端单测
//
// 编译（host，Linux）：
//   g++ -std=c++20 -Wall -Wextra -DLEVELUP_NO_CURL -Iapp/src -Ibuild/deps/switch/include tests/test_m9_updater.cpp app/src/levelup/updater.cpp app/src/levelup/crypto_util.cpp app/src/levelup/store.cpp -lz -lpthread -o /tmp/t_m9 && /tmp/t_m9
#include "levelup/crypto_util.hpp"
#include "levelup/store.hpp"
#include "levelup/updater.hpp"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <zlib.h>

namespace fs = std::filesystem;
using namespace levelup;
using namespace levelup::updater;

namespace {

void writeU32Le(std::vector<uint8_t>& buf, size_t offset, uint32_t v) {
    buf[offset + 0] = static_cast<uint8_t>(v & 0xFFU);
    buf[offset + 1] = static_cast<uint8_t>((v >> 8) & 0xFFU);
    buf[offset + 2] = static_cast<uint8_t>((v >> 16) & 0xFFU);
    buf[offset + 3] = static_cast<uint8_t>((v >> 24) & 0xFFU);
}

void writeU64Le(std::vector<uint8_t>& buf, size_t offset, uint64_t v) {
    for (size_t i = 0; i < 8; ++i) {
        buf[offset + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFU);
    }
}

std::vector<uint8_t> makeSyntheticNro(const std::string& nacpDisplayVersion,
                                      uint8_t fillSeed = 0x5A) {
    constexpr uint32_t kNroSize = 0x100;
    constexpr uint64_t kNacpOffset = 0x38;
    constexpr uint64_t kNacpSize = 0x4000;
    std::vector<uint8_t> data(kNroSize + kNacpOffset + kNacpSize, 0);

    for (size_t i = 0x20; i < kNroSize; ++i) {
        data[i] = static_cast<uint8_t>((fillSeed + i * 7U) & 0xFFU);
    }
    std::memcpy(data.data() + 0x10, "NRO0", 4);
    writeU32Le(data, 0x18, kNroSize);

    std::memcpy(data.data() + kNroSize + 0x00, "ASET", 4);
    writeU32Le(data, kNroSize + 0x04, 0);
    writeU64Le(data, kNroSize + 0x18, kNacpOffset);
    writeU64Le(data, kNroSize + 0x20, kNacpSize);

    if (!nacpDisplayVersion.empty()) {
        const size_t copyLen = std::min<size_t>(nacpDisplayVersion.size(), 15);
        std::memcpy(data.data() + kNroSize + kNacpOffset + 0x3060,
                    nacpDisplayVersion.data(),
                    copyLen);
    }
    return data;
}

void writeFileBytes(const fs::path& p, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    assert(ofs.good());
    ofs.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    assert(ofs.good());
}

std::vector<uint8_t> gzipCompressBytes(const std::vector<uint8_t>& raw) {
    z_stream zs{};
    assert(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8,
                        Z_DEFAULT_STRATEGY) == Z_OK);
    zs.next_in = const_cast<Bytef*>(raw.data());
    zs.avail_in = static_cast<uInt>(raw.size());

    std::vector<uint8_t> out;
    uint8_t chunk[4096];
    int rc = Z_OK;
    do {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        rc = deflate(&zs, Z_FINISH);
        assert(rc == Z_OK || rc == Z_STREAM_END);
        const size_t produced = sizeof(chunk) - zs.avail_out;
        out.insert(out.end(), chunk, chunk + produced);
    } while (rc != Z_STREAM_END);
    deflateEnd(&zs);
    return out;
}

} // namespace

int main() {
    // 1. Streaming SHA-256 vs NIST test vectors & multi-chunk consistency
    {
        assert(sha256HexLower("") ==
               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        assert(sha256HexLower("abc") ==
               "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        const std::string nistLong =
            "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
        assert(sha256HexLower(nistLong) ==
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

        Sha256 streamed;
        for (size_t i = 0; i < nistLong.size(); i += 7) {
            streamed.update(std::string_view(nistLong).substr(i, 7));
        }
        assert(streamed.finishHexLower() ==
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    }

    // 2. SemVer parsing & version comparison
    {
        SemVer sv;
        assert(parseSemVer("v0.3.4", sv) && sv.major == 0 && sv.minor == 3 && sv.patch == 4);
        assert(parseSemVer("0.10.2", sv) && sv.major == 0 && sv.minor == 10 && sv.patch == 2);
        assert(!parseSemVer("1.2.3.4", sv));
        assert(!parseSemVer("LevelUp-NX.nro", sv));

        assert(isNewerVersion("0.3.5", "0.3.4"));
        assert(isNewerVersion("v0.3.10", "0.3.4"));
        assert(isNewerVersion("1.0.0", "0.99.99"));
        assert(!isNewerVersion("0.3.4", "0.3.4"));
        assert(!isNewerVersion("0.3.3", "0.3.4"));
        assert(!isNewerVersion("invalid", "0.3.4"));
    }

    // 3. Manifest parsing, mirror filtering, filename sanitization, rejection of bad manifests
    {
        const std::string rawSha(64, 'A');
        const std::string goodJson = R"({
            "version": "v0.3.5",
            "tag": "v0.3.5",
            "filename": "LevelUp-NX-v0.3.5.nro",
            "size": 20659881,
            "sha256": ")" + rawSha + R"(",
            "changelog": "OTA self update",
            "mirrors": [
                {"name": "CF Zstd", "url": "https://levelup.niujuyan.de5.net/releases/v0.3.5/LevelUp-NX-v0.3.5.nro.zst", "encoding": "zstd", "download_size": 8500000},
                {"name": "CF Gzip", "url": "https://levelup.niujuyan.de5.net/releases/v0.3.5/LevelUp-NX-v0.3.5.nro.gz", "encoding": "gzip", "download_size": 9500000},
                {"name": "GH Raw", "url": "https://gh-proxy.com/https://github.com/John-L-CN/levelup-switch/releases/download/v0.3.5/LevelUp-NX-v0.3.5.nro", "encoding": "raw", "download_size": 20659881},
                {"name": "Bad Scheme", "url": "ftp://example.com/a.nro", "encoding": "raw"}
            ]
        })";

        UpdateManifest m;
        std::string err;
        assert(parseUpdateManifest(goodJson, m, &err));
        assert(m.version == "0.3.5");
        assert(m.tag == "v0.3.5");
        assert(m.filename == "LevelUp-NX-v0.3.5.nro");
        assert(m.sha256 == std::string(64, 'a'));
        assert(m.size == 20659881);
        assert(m.mirrors.size() == (zstdSupported() ? 3U : 2U));

        // Filename traversal & launcher.nro must be sanitized safely
        assert(sanitizeUpdateFilename("../../etc/passwd", "0.3.5") == "LevelUp-NX-v0.3.5.nro");
        assert(sanitizeUpdateFilename("launcher.nro", "0.3.5") == "LevelUp-NX-v0.3.5.nro");
        assert(sanitizeUpdateFilename(".hidden.nro", "0.3.5") == "LevelUp-NX-v0.3.5.nro");
        assert(sanitizeUpdateFilename("LevelUp-NX-v0.3.5.nro", "0.3.5") == "LevelUp-NX-v0.3.5.nro");

        UpdateManifest bad;
        assert(!parseUpdateManifest("{not json", bad, &err));
        assert(!parseUpdateManifest(R"({"version":"0.3.5","sha256":"short","mirrors":[{"url":"https://a/b"}]})", bad, &err));
        assert(!parseUpdateManifest(R"({"version":"bad","sha256":")" + rawSha + R"(","mirrors":[{"url":"https://a/b"}]})", bad, &err));
        assert(!parseUpdateManifest(R"({"version":"0.3.5","sha256":")" + rawSha + R"(","mirrors":[]})", bad, &err));
    }

    // 4. Safe install path planning (never overwrites running file)
    {
        auto p1 = resolveInstallPlan("sdmc:/switch/LevelUp-NX/LevelUp-NX-v0.3.4.nro",
                                     "LevelUp-NX-v0.3.5.nro");
        assert(p1.installDir == "sdmc:/switch/LevelUp-NX");
        assert(p1.currentNroPath == "sdmc:/switch/LevelUp-NX/LevelUp-NX-v0.3.4.nro");
        assert(p1.targetNroPath == "sdmc:/switch/LevelUp-NX/LevelUp-NX-v0.3.5.nro");
        assert(p1.stagingPartPath == "sdmc:/switch/LevelUp-NX/.LevelUp-NX-v0.3.5.nro.part");
        assert(!p1.renamedToAvoidRunningOverwrite);

        auto p2 = resolveInstallPlan("sdmc:/switch/LevelUp-NX/LevelUp-NX.nro",
                                     "LevelUp-NX-v0.3.5.nro");
        assert(p2.targetNroPath == "sdmc:/switch/LevelUp-NX/LevelUp-NX-v0.3.5.nro");
        assert(p2.targetNroPath != p2.currentNroPath);

        // Collision with currently running NRO must rename target
        auto p3 = resolveInstallPlan("sdmc:/switch/LevelUp-NX/LevelUp-NX-v0.3.5.nro",
                                     "LevelUp-NX-v0.3.5.nro");
        assert(p3.renamedToAvoidRunningOverwrite);
        assert(p3.targetNroPath != p3.currentNroPath);
        assert(p3.targetNroPath == "sdmc:/switch/LevelUp-NX/LevelUp-NX-v0.3.5-update.nro");

        // Running from launcher.nro falls back cleanly
        auto p4 = resolveInstallPlan("sdmc:/switch/levelup-nx/launcher.nro",
                                     "LevelUp-NX-v0.3.5.nro");
        assert(p4.currentNroPath.empty());
        assert(p4.installDir == "sdmc:/switch/LevelUp-NX");
        assert(p4.targetNroPath == "sdmc:/switch/LevelUp-NX/LevelUp-NX-v0.3.5.nro");
    }

    // 5. StreamDecoderWriter (raw + gzip + corrupt rejections) + verifyStagedNro + commit/cleanup
    const fs::path tmpRoot = fs::temp_directory_path() / "levelup_m9_updater_test";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);

    const fs::path installDir = tmpRoot / "switch" / "LevelUp-NX";
    const fs::path dataDir = tmpRoot / "switch" / "levelup-nx";
    fs::create_directories(installDir, ec);
    fs::create_directories(dataDir, ec);

    const std::vector<uint8_t> oldNroBytes = makeSyntheticNro("0.3.4", 0x11);
    const std::vector<uint8_t> newNroBytes = makeSyntheticNro("0.3.5", 0x22);
    const std::string newSha = sha256HexLower(newNroBytes.data(), newNroBytes.size());

    const fs::path oldNroPath = installDir / "LevelUp-NX-v0.3.4.nro";
    writeFileBytes(oldNroPath, oldNroBytes);

    // 5a. Raw stream + verify pass
    {
        const fs::path partPath = installDir / ".raw_test.nro.part";
        StreamDecoderWriter writer;
        std::string err;
        assert(writer.open(partPath.string(), Encoding::Raw, &err));
        for (size_t i = 0; i < newNroBytes.size(); i += 193) {
            const size_t n = std::min<size_t>(193, newNroBytes.size() - i);
            assert(writer.writeCompressed(newNroBytes.data() + i, n, &err));
        }
        uint64_t written = 0;
        std::string sha;
        assert(writer.finish(written, sha, &err));
        assert(written == newNroBytes.size());
        assert(sha == newSha);
        assert(verifyStagedNro(partPath.string(), newSha, sha, newNroBytes.size(), "0.3.5", &err));
        // Wrong SHA-256 and wrong NACP version must be rejected
        assert(!verifyStagedNro(partPath.string(), std::string(64, '0'), sha, newNroBytes.size(), "0.3.5", &err));
        assert(!verifyStagedNro(partPath.string(), newSha, sha, newNroBytes.size(), "0.3.6", &err));
        fs::remove(partPath, ec);
    }

    // 5b. Corrupted gzip stream must fail and abortAndRemove() must delete .part
    {
        const fs::path badPart = installDir / ".bad_gz.nro.part";
        StreamDecoderWriter writer;
        std::string err;
        assert(writer.open(badPart.string(), Encoding::Gzip, &err));
        const std::vector<uint8_t> garbage = {'N', 'O', 'T', 'G', 'Z', 'I', 'P'};
        assert(!writer.writeCompressed(garbage.data(), garbage.size(), &err));
        writer.abortAndRemove();
        assert(!fs::exists(badPart, ec));
    }

    // 5c. Bad NRO0 magic must be rejected even if SHA-256 matches
    {
        std::vector<uint8_t> notNro(256, 0x42);
        const std::string notNroSha = sha256HexLower(notNro.data(), notNro.size());
        const fs::path notNroPart = installDir / ".bad_magic.nro.part";
        writeFileBytes(notNroPart, notNro);
        std::string err;
        assert(!verifyStagedNro(notNroPart.string(), notNroSha, notNroSha, notNro.size(), "0.3.5", &err));
        fs::remove(notNroPart, ec);
    }

    // 5d. Gzip compressed stream -> verify -> atomic commit -> deferred cleanup lifecycle
    {
        const auto plan = resolveInstallPlan(oldNroPath.string(), "LevelUp-NX-v0.3.5.nro", installDir.string());
        const std::vector<uint8_t> gzBytes = gzipCompressBytes(newNroBytes);

        StreamDecoderWriter writer;
        std::string err;
        assert(writer.open(plan.stagingPartPath, Encoding::Gzip, &err));
        for (size_t i = 0; i < gzBytes.size(); i += 137) {
            const size_t n = std::min<size_t>(137, gzBytes.size() - i);
            assert(writer.writeCompressed(gzBytes.data() + i, n, &err));
        }
        uint64_t written = 0;
        std::string sha;
        assert(writer.finish(written, sha, &err));
        assert(written == newNroBytes.size());
        assert(sha == newSha);
        assert(verifyStagedNro(plan.stagingPartPath, newSha, sha, newNroBytes.size(), "0.3.5", &err));
        assert(commitStagedNro(plan, "0.3.4", "0.3.5", dataDir.string(), &err));

        // Old running file must remain untouched until restarted into the new binary
        assert(!fs::exists(plan.stagingPartPath, ec));
        assert(fs::exists(oldNroPath, ec));
        assert(fs::exists(plan.targetNroPath, ec));
        assert(fs::exists(dataDir / "nro_dir.txt", ec));
        assert(fs::exists(dataDir / "pending_cleanup.json", ec));

        // Drop a stale .part file to verify cleanup removes leftovers
        const fs::path stalePart = installDir / ".LevelUp-NX-stale.nro.part";
        writeFileBytes(stalePart, {1, 2, 3});

        // Booting the OLD version (rollback or user re-ran old file) must NOT delete oldNroPath
        cleanupPreviousVersionOnStartup(oldNroPath.string(), "0.3.4", dataDir.string());
        assert(fs::exists(oldNroPath, ec));
        assert(fs::exists(plan.targetNroPath, ec));
        assert(fs::exists(dataDir / "pending_cleanup.json", ec));

        // Booting the NEW version deletes oldNroPath, stale .part, and pending_cleanup.json
        cleanupPreviousVersionOnStartup(plan.targetNroPath, "0.3.5", dataDir.string());
        assert(!fs::exists(oldNroPath, ec));
        assert(fs::exists(plan.targetNroPath, ec));
        assert(!fs::exists(stalePart, ec));
        assert(!fs::exists(dataDir / "pending_cleanup.json", ec));
    }

    // 6. Store persistence of autoCheckUpdate & ignoredUpdateVersion
    {
        Store store((tmpRoot / "store_cfg").string(), "");
        auto cfg1 = store.loadConfig();
        assert(cfg1.autoCheckUpdate == true);
        assert(cfg1.ignoredUpdateVersion.empty());

        cfg1.autoCheckUpdate = false;
        cfg1.ignoredUpdateVersion = "0.3.5";
        assert(store.saveConfig(cfg1));

        auto cfg2 = store.loadConfig();
        assert(cfg2.autoCheckUpdate == false);
        assert(cfg2.ignoredUpdateVersion == "0.3.5");
    }

    // 7. Gizlet / R36S .gzl manifest parsing & safe filename rules
    {
        const std::string rawSha(64, 'B');
        const std::string goodGzlJson = R"({
            "version": "0.5.0",
            "tag": "v0.5.0",
            "filename": "io.github.levelup.levelup-0.5.0-aarch64-unknown-linux-gnu-lite.gzl",
            "size": 73400320,
            "sha256": ")" + rawSha + R"(",
            "changelog": "R36S",
            "mirrors": [
                {"name": "gh-proxy", "url": "https://gh-proxy.com/https://github.com/John-L-CN/levelup-linux-handheld/releases/download/v0.5.0/pkg.gzl", "encoding": "raw", "download_size": 73400320},
                {"name": "bad", "url": "file:///etc/passwd", "encoding": "raw"}
            ]
        })";
        UpdateManifest m;
        std::string err;
        assert(parseGizletUpdateManifest(goodGzlJson, m, &err));
        assert(m.version == "0.5.0");
        assert(m.filename == "io.github.levelup.levelup-0.5.0-aarch64-unknown-linux-gnu-lite.gzl");
        assert(m.sha256 == std::string(64, 'b'));
        assert(m.size == 73400320);
        assert(m.mirrors.size() == 1);
        assert(sanitizeGizletUpdateFilename("../../evil.gzl", "0.5.0") == "LevelUp-R36S-v0.5.0.gzl");
        assert(sanitizeGizletUpdateFilename("Launcher.NRO", "0.5.0") == "LevelUp-R36S-v0.5.0.gzl");
        assert(sanitizeGizletUpdateFilename("LevelUp-R36S-v0.5.0.gzl", "0.5.0") == "LevelUp-R36S-v0.5.0.gzl");
        assert(!parseGizletUpdateManifest("{not json", m, &err));
        assert(!parseGizletUpdateManifest(R"({"version":"0.5.0","sha256":"bad","mirrors":[{"url":"https://a/b.gzl"}]})", m, &err));
        assert(!parseGizletUpdateManifest(R"({"version":"0.5.0","sha256":")" + rawSha + R"(","mirrors":[]})", m, &err));
        auto urls = defaultGizletManifestUrls();
        assert(!urls.empty());
        bool ghProxyFirst = urls[0].rfind("https://gh-proxy.com/https://raw.githubusercontent.com/John-L-CN/levelup-linux-handheld/", 0) == 0;
        assert(ghProxyFirst);
    }

    fs::remove_all(tmpRoot, ec);
    std::cout << "test_m9_updater: all assertions passed\n";
    return 0;
}
