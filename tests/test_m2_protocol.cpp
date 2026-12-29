#include "levelup/api_client.hpp"
#include "levelup/crypto_util.hpp"
#include "levelup/proto_lite.hpp"
#include "levelup/ytcx_client.hpp"

#include <cassert>
#include <cstring>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using namespace levelup;
using namespace levelup::api;
using namespace levelup::ytcx;

int main() {
    // 1. MD5 / SHA1 / HMAC-SHA1 / Base64 / URL encoding
    assert(md5HexLower("") == "d41d8cd98f00b204e9800998ecf8427e");
    assert(md5HexLower("abc") == "900150983cd24fb0d6963f7d28e17f72");
    assert(urlEncodeStrict("abc_.-~ /+=") == "abc_.-~%20%2F%2B%3D");
    assert(urlEncodeSlashSafe("a/b+c=d") == "a/b%2Bc%3Dd");

    {
        const std::string bodyStr = R"({"a":1,"b":"hi/there"})";
        const auto m = md5Raw(bodyStr);
        const std::string bmd5 = base64Encode(m.data(), m.size());
        assert(bmd5 == "2ZVsagcf6o49+xzegRgCgg==");

        const std::string sts = "POST&" + urlEncodeStrict("/v3/union/apply") + "&" +
                                urlEncodeStrict(bmd5) + "&" +
                                urlEncodeStrict("AccessKey=k&Timestamp=1700000000123");
        const auto mac = hmacSha1Raw(std::string(kUnionSecretKey) + "&", sts);
        assert(base64Encode(mac.data(), mac.size()) == "qd0gimJhJyyRIrGiDpD9va+ThRA=");

        const auto dec = base64Decode("data:image/jpeg;base64," + bmd5);
        assert(dec.size() == 16 && std::memcmp(dec.data(), m.data(), 16) == 0);
    }

    // 2. API clientInfo exact key order + Go golden signature vector
    {
        const std::string devId = "0123456789abcdef0123456789abcdef";
        const std::string ci = buildClientInfoJson(devId);
        const std::string expectedPrefix =
            R"({"screen":"1280*720","os":"16","sdkVersion":36,"deviceId":"0123456789abcdef0123456789abcdef")";
        assert(ci.rfind(expectedPrefix, 0) == 0);
        assert(ci.find(R"("ipAddressIpv4":"","ipAddress":""})") != std::string::npos);
        // 设备报文里的 model / device 必须是本客户端的机型标识 dxlinuxtv
        assert(ci.find(R"("model":"dxlinuxtv")") != std::string::npos);
        assert(ci.find(R"("device":"dxlinuxtv")") != std::string::npos);

        Credentials cred;
        cred.sessionKey = "test_sess_key";
        cred.ciKey = "test_ci_key";

        // 公共参数 + 固定密钥参与签名：基准向量（改动任何公共参数都会让它失配）
        const auto params = buildSignedParams(
            nlohmann::json{{"gameId", "2zkaqmg1"}}, devId, cred, 1700000000123LL);
        assert(params.at("sig") == "cb03cbec874fc7cd65b76947540bfaea");
        assert(params.at("channelCode") == "daxia");

        const auto payloadJson = nlohmann::json::parse(
            buildSignedPayloadJson(nlohmann::json{{"gameId", "2zkaqmg1"}}, devId, cred, 1700000000123LL));
        assert(payloadJson.at("apiKey") == kApiKey);
        assert(payloadJson.at("appVer") == kAppVer);
        assert(payloadJson.at("sig") == "cb03cbec874fc7cd65b76947540bfaea");

        const std::map<std::string, std::string> prefixCase = {{"a", "9"}, {"a2", "1"}};
        assert(signParams(prefixCase) == "5515236751bece33f340b4e28ed5673a");
    }

    // 3. API UserInfo HP/MP seconds -> minutes conversion
    {
        nlohmann::json envData = {
            {"userInfo", {{"userId", 1001}, {"nickName", "Player"}}},
            {"powerInfo",
             {{"vipExpireTime", "2027-01-01"},
              {"hpPower", 10},
              {"hpPowerDuration", 3600},
              {"mpPower", 15},
              {"mpPowerDuration", 0}}},
        };
        UserInfo ui;
        assert(parseUserInfoEnvelope(envData, ui));
        assert(ui.hpMinutes() == 60);
        assert(ui.mpMinutes() == 15);

        // 闲时/忙时 + 类原生 ×1.5 的当前时段折算分钟
        UserInfo power;
        power.idleTime = true;
        power.hpPower = 200;
        power.hpPowerDuration = 1200;
        power.mpPower = 6000;
        power.mpPowerDuration = 36000;
        auto mins = convertPowerToPeriodMinutes(power, 0);
        assert(mins.hp == 20 && mins.mp == 600);
        power.idleTime = false;
        mins = convertPowerToPeriodMinutes(power, 0);
        assert(mins.hp == 10 && mins.mp == 300);
        mins = convertPowerToPeriodMinutes(power, 1);
        assert(mins.hp == 6 && mins.mp == 200);
        power.idleTime = true;
        mins = convertPowerToPeriodMinutes(power, 1);
        assert(mins.hp == 13 && mins.mp == 400);
        power.hpPowerDuration = 0;
        power.idleTime = true;
        mins = convertPowerToPeriodMinutes(power, 0);
        assert(mins.hp == 20);
        power.hpPower = 0;
        power.idleTime = false;
        mins = convertPowerToPeriodMinutes(power, 0);
        assert(mins.hp == 0);
    }

    // 3b. startGame resolution + userconfig choose parsing
    {
        std::string err;
        GameStartInfo si;
        nlohmann::json startData = {
            {"proData", "opaque"},
            {"gameName", "Test Game"},
            {"resolution", 1},
            {"tid", "tid-123"},
            {"gameDuration", {{"remainDuration", 59700}, {"remainPower", "1234"}}},
            {"platformInfo", {{"userId", "u1"}, {"pkgName", 274}}},
        };
        assert(parseGameStartEnvelope(startData, startData.dump(), si, &err));
        assert(si.resolution == 1);
        assert(si.pkgName == 274 && si.userId == "u1");
        assert(si.tid == "tid-123");
        assert(si.remainDuration == 59700);
        assert(si.remainPower == 1234);

        auto legacyData = startData;
        legacyData.erase("resolution");
        GameStartInfo legacy;
        assert(parseGameStartEnvelope(legacyData, "", legacy, &err));
        assert(legacy.resolution == 0);

        nlohmann::json cfgData;
        cfgData["configList"] = nlohmann::json::array();
        cfgData["configList"].push_back({{"configId", 0}, {"choose", 1}});
        int choose = -1;
        assert(parseUserConfigEnvelope(cfgData, 0, choose, &err));
        assert(choose == 1);

        cfgData["configList"][0]["choose"] = 0;
        assert(parseUserConfigEnvelope(cfgData, 0, choose, &err));
        assert(choose == 0);

        assert(!parseUserConfigEnvelope(nlohmann::json::object(), 0, choose, &err));
        assert(!parseUserConfigEnvelope(cfgData, 1, choose, &err));
    }

    // 3c. consumeData / rechargeQRCode parsing (官方游戏内菜单与续费弹窗数据源)
    {
        ConsumeDataInfo consume;
        nlohmann::json consumeJson = {
            {"duration", "3725"},
            {"power", 40},
            {"hpPower", "0"},
            {"mpPower", 120},
            {"desc", "本次游玩"},
        };
        assert(parseConsumeDataEnvelope(consumeJson, consume));
        assert(consume.duration == 3725);
        assert(consume.power == 40);
        assert(consume.hpPower == 0);
        assert(consume.mpPower == 120);
        assert(consume.desc == "本次游玩");
        std::string err;
        assert(!parseConsumeDataEnvelope(nlohmann::json(nullptr), consume, &err));

        RechargeQRCodeResult qr;
        nlohmann::json qrJson = {
            {"type", 1},
            {"codeId", "abc"},
            {"buffer", "aGVsbG8="},
            {"msg", "ok"},
        };
        assert(parseRechargeQRCodeEnvelope(qrJson, qr));
        assert(qr.type == 1 && qr.codeId == "abc" && qr.buffer == "aGVsbG8=");
        qrJson["buffer"] = "";
        assert(!parseRechargeQRCodeEnvelope(qrJson, qr));
    }

    // 4. ProtoLite CGMessage + BuildLaunchGameProto + GameResource + AllocVPad + HeartbeatRsp
    {
        const auto devJson = buildDeviceInfoJson(1280, 720);
        assert(devJson.find(R"("model":"dxlinuxtv")") != std::string::npos);
        const auto stJson = buildStreamInfoJson(1280, 720, 60, 274, 3, true);
        assert(stJson.find(R"("clientSupportHevc":0)") != std::string::npos);
        assert(stJson.find(R"("vibration":true)") != std::string::npos);
        assert(stJson.find(R"("clientType":"switch-handheld")") != std::string::npos);
        assert(stJson.find(R"("vpadNum":1)") != std::string::npos);
        assert(stJson.find(R"("vpadRequestBody")") != std::string::npos);

        const auto pbLaunch = buildLaunchGameProto(
            "opaque-pro-data", 274, devJson, stJson, 1700000000123LL, "Req_1");
        const auto wireMsg = encodeCGMessage(kCmdReqLaunchGame, pbLaunch);
        assert(wireMsg[0] == 0x0D);
        assert(wireMsg[5] == 0x15);

        CGMessage decoded;
        assert(decodeCGMessage(wireMsg.data(), wireMsg.size(), decoded));
        assert(decoded.cmd == kCmdReqLaunchGame);
        assert(decoded.version == kCGMagicVersion);
        assert(decoded.payload == pbLaunch);

        std::vector<ProtoField> lf;
        assert(parseFields(decoded.payload.data(), decoded.payload.size(), lf));
        assert(getFieldU64(lf, 2) == 274ULL);
        assert(getFieldString(lf, 3) == "opaque-pro-data");
        assert(getFieldString(lf, 7) == devJson);
        assert(getFieldString(lf, 8) == stJson);
        assert(getFieldU64(lf, 10) == 65535ULL);

        // BE cmd=29 CGNtfGameCharge 余额提醒字段解析（field4=left、6=event、7=used、8=oldLeft）
        std::vector<uint8_t> chargePb;
        appendVarintField(chargePb, 2, 202905);
        appendVarintField(chargePb, 3, 274);
        appendVarintField(chargePb, 4, 300);
        appendVarintField(chargePb, 5, 1700000000000LL);
        appendVarintField(chargePb, 6, 0);
        appendVarintField(chargePb, 7, 120);
        appendVarintField(chargePb, 8, 420);
        GameChargeNotify charge;
        assert(parseGameChargeNotify(chargePb.data(), chargePb.size(), charge));
        assert(charge.uid == 202905);
        assert(charge.gid == 274);
        assert(charge.leftDuration == 300);
        assert(charge.effectTimestamp == 1700000000000LL);
        assert(charge.chargeEvent == 0);
        assert(charge.usedDuration == 120);
        assert(charge.oldLeftDuration == 420);

        // Synthetic GameResource: ipv4="203.0.113.10", portBase=123 -> basePort=12300,
        // plus field 9 domain, repeated field 18 spareResourceAddress, and field 23 region
        std::vector<uint8_t> spare1Pb;
        appendStringField(spare1Pb, 1, "198.51.100.20");
        appendVarintField(spare1Pb, 2, 123);
        appendStringField(spare1Pb, 3, "2001:db8::20");
        appendStringField(spare1Pb, 4, "dx-spare1.example.com");
        appendVarintField(spare1Pb, 5, 1);

        std::vector<uint8_t> spare2Pb;
        appendStringField(spare2Pb, 1, "198.51.100.21");
        appendVarintField(spare2Pb, 2, 124);
        appendStringField(spare2Pb, 4, "yd-spare2.example.com");

        std::vector<uint8_t> resPb;
        appendStringField(resPb, 1, "203.0.113.10");
        appendVarintField(resPb, 2, 123);
        appendStringField(resPb, 9, "lt-main.example.com");
        appendStringField(resPb, 10, "a-sess");
        appendStringField(resPb, 11, "v-sess");
        appendStringField(resPb, 12, "c-sess");
        appendBytesField(resPb, 18, spare1Pb);
        appendBytesField(resPb, 18, spare2Pb);
        appendStringField(resPb, 23, "\xE5\x8D\x8E\xE5\x8C\x97\xE5\x9C\xB0\xE5\x8C\xBA");

        GameResource gr;
        assert(parseGameResource(resPb.data(), resPb.size(), gr));
        assert(gr.ipv4 == "203.0.113.10");
        assert(gr.basePort == 12300);
        assert(gr.domain == "lt-main.example.com");
        assert(gr.aSessionId == "a-sess");
        assert(gr.vSessionId == "v-sess");
        assert(gr.cSessionId == "c-sess");
        assert(gr.region == "\xE5\x8D\x8E\xE5\x8C\x97\xE5\x9C\xB0\xE5\x8C\xBA");
        assert(gr.spareAddresses.size() == 2);
        assert(gr.spareAddresses[0].ipv4 == "198.51.100.20");
        assert(gr.spareAddresses[0].basePort == 12300);
        assert(gr.spareAddresses[0].ipv6 == "2001:db8::20");
        assert(gr.spareAddresses[0].domain == "dx-spare1.example.com");
        assert(gr.spareAddresses[0].addressType == 1);
        assert(gr.spareAddresses[1].ipv4 == "198.51.100.21");
        assert(gr.spareAddresses[1].basePort == 12400);
        assert(gr.spareAddresses[1].domain == "yd-spare2.example.com");

        // AllocVPad request & response
        const auto allocReq = buildAllocVPadReq("u-999-tok", "", 0, 2, 1700000000999LL, "AllocVPad_1");
        std::vector<ProtoField> af;
        assert(parseFields(allocReq.data(), allocReq.size(), af));
        assert(getFieldU64(af, 2) == 65535ULL);
        assert(getFieldU64(af, 5) == 2ULL);

        std::vector<uint8_t> errSub;
        appendVarintField(errSub, 1, 0);
        std::vector<uint8_t> allocRspPb;
        appendBytesField(allocRspPb, 2, errSub);
        appendVarintField(allocRspPb, 3, 2);
        const auto allocRsp = parseAllocVPadRsp(allocRspPb.data(), allocRspPb.size());
        assert(allocRsp.ok && allocRsp.errcode == 0 && allocRsp.vpadId == 2);

        // Heartbeat response
        std::vector<uint8_t> hbRspPb;
        appendBytesField(hbRspPb, 2, errSub);
        appendVarintField(hbRspPb, 3, 7500);
        const auto hbRsp = parseHeartbeatRsp(hbRspPb.data(), hbRspPb.size());
        assert(hbRsp.errcode == 0 && hbRsp.periodMs == 7500);
    }

    // 5. UnionApply signing + token extraction + EdgeLaunch JSON
    {
        const auto pbLaunch = buildLaunchGameProto("opaque", 274, "{}", "{}", 1700000000000LL, "Req_1");
        const auto ureq = buildSignedUnionApplyRequest(
            "opaque", 274, "0123456789abcdef0123456789abcdef", "uid_raw", 1280, 720,
            pbLaunch, "sig_1700000000", 1700000000123LL);
        assert(ureq.url.rfind(std::string(kUnionApplyURL) + "?AccessKey=", 0) == 0);
        assert(ureq.url.find("&Signature=") != std::string::npos);
        assert(!ureq.signatureBase64.empty());
        assert(ureq.stringToSign.rfind("POST&%2Fv3%2Funion%2Fapply&", 0) == 0);

        assert(extractRealUserIdFromToken("prefix-12345678-suffix") == "12345678");
        assert(extractRealUserIdFromToken("plain") == "plain");

        EdgeLaunchParams ep;
        ep.edgeIp = "203.0.113.10";
        ep.basePort = 12300;
        ep.flowId = "flow-1";
        ep.userId = "12345678";
        ep.pkgName = 274;
        ep.deviceId = "0123456789abcdef0123456789abcdef";
        ep.aSessionId = "a";
        ep.vSessionId = "v";
        ep.cSessionId = "c";
        ep.width = 1920;
        ep.height = 1080;
        ep.maxFps = 60;
        ep.videoLevel = 3;
        ep.vqFirst = true;
        ep.vibration = true;

        const auto ej = nlohmann::json::parse(buildEdgeLaunchBodyJson(ep));
        assert(ej.at("vibration") == true);
        assert(ej.at("clientSupportHevc") == 0);
        assert(ej.at("clientType") == "switch-handheld");
        assert(ej.at("bitrateGuidanceAdjustMode") == 1);
        assert(ej.at("desiredWidth") == 1920);
        assert(ej.at("desiredHeight") == 1080);

        EdgeLaunchResult er;
        assert(parseEdgeLaunchResponse(R"({"encodedWidth":1920,"encodedHeight":1088})", 12300, er));
        assert(er.signalingPort == 12315); // basePort + 15 fallback
    }

    // 6. Random 32-hex deviceId
    const std::string rnd1 = randomHex32();
    const std::string rnd2 = randomHex32();
    assert(rnd1.size() == 32 && rnd2.size() == 32 && rnd1 != rnd2);

    // 7. Android-aligned vPad lifecycle: GameResource vpadInfo, BE dpadId/free, Edge /addVPad2 & /removeVPad2
    {
        std::vector<uint8_t> pad1Pb;
        appendVarintField(pad1Pb, 1, 1);
        appendVarintField(pad1Pb, 2, 0);
        appendStringField(pad1Pb, 3, "cert-1");
        std::vector<uint8_t> pad2Pb;
        appendVarintField(pad2Pb, 1, 2);
        appendVarintField(pad2Pb, 2, 1);
        appendStringField(pad2Pb, 3, "cert-2");

        std::vector<uint8_t> resPb;
        appendStringField(resPb, 1, "203.0.113.20");
        appendVarintField(resPb, 2, 124);
        appendBytesField(resPb, 13, pad1Pb);
        appendBytesField(resPb, 13, pad2Pb);
        appendVarintField(resPb, 14, 2);

        GameResource gr;
        assert(parseGameResource(resPb.data(), resPb.size(), gr));
        assert(gr.vpadTotal == 2);
        assert(gr.vpadInfo.size() == 2);
        assert(gr.vpadInfo[0].vpadId == 1 && gr.vpadInfo[0].dpadId == 0 && gr.vpadInfo[0].vpadCert == "cert-1");
        assert(gr.vpadInfo[1].vpadId == 2 && gr.vpadInfo[1].dpadId == 1 && gr.vpadInfo[1].vpadCert == "cert-2");

        const auto p2Alloc = buildAllocVPadReq("tok", "", 65535, 0, 1700000000999LL, "AllocP2", 1);
        std::vector<ProtoField> af;
        assert(parseFields(p2Alloc.data(), p2Alloc.size(), af));
        assert(getFieldU64(af, 2) == 65535ULL);
        assert(getFieldU64(af, 4) == 1ULL); // dpadId
        assert(getFieldU64(af, 5) == 0ULL); // usage = Local(0)

        std::vector<uint8_t> errSub;
        appendVarintField(errSub, 1, 0);
        std::vector<uint8_t> rspPb;
        appendBytesField(rspPb, 2, errSub);
        appendVarintField(rspPb, 3, 2);
        appendVarintField(rspPb, 4, 1);
        const auto rsp = parseAllocVPadRsp(rspPb.data(), rspPb.size());
        assert(rsp.ok && rsp.errcode == 0 && rsp.vpadId == 2 && rsp.dpadId == 1);

        const auto freePb = buildFreeVPadReq("tok", 2, 1, 1700000001000LL);
        std::vector<ProtoField> ff;
        assert(parseFields(freePb.data(), freePb.size(), ff));
        assert(getFieldU64(ff, 2) == 2ULL);
        assert(getFieldU64(ff, 3) == 1ULL);

        EdgeLaunchResult er;
        assert(parseEdgeLaunchResponse(
            R"({"cSessionId":"cs-edge","webrtcSignalingPort":12445,"vpadReponseBody":{"vpadCapability":1,"maxVpadNum":2}})",
            12400, er));
        assert(er.cSessionId == "cs-edge");
        assert(er.signalingPort == 12445);
        assert(er.vpadCapability == 1);
        assert(er.maxVpadNum == 2);

        const auto addJson = nlohmann::json::parse(
            buildEdgeAddVPadBodyJson("flow-x", "cs-edge", 1, "Switch-P2"));
        assert(addJson.at("flowId") == "flow-x");
        assert(addJson.at("cSessionId") == "cs-edge");
        assert(addJson.at("dpadId") == 1);
        assert(addJson.at("vpadName") == "Switch-P2");

        EdgeVPadResult vpRes;
        assert(parseEdgeAddVPadResponse(R"({"retCode":0,"codeDesc":"ok","vpadId":2,"dpadId":1})", vpRes));
        assert(vpRes.retCode == 0 && vpRes.vpadId == 2 && vpRes.dpadId == 1);

        const auto remJson = nlohmann::json::parse(
            buildEdgeRemoveVPadBodyJson("flow-x", "cs-edge", 2, 1));
        assert(remJson.at("flowId") == "flow-x");
        assert(remJson.at("cSessionId") == "cs-edge");
        assert(remJson.at("vpadId") == 2);
        assert(remJson.at("dpadId") == 1);
    }

    // 8. Quality tier config, balance time conversion, consumeData, rechargeQRCode & BE cmd29
    {
        int choose = -1;
        const auto cfgJson = nlohmann::json::parse(R"({"configList":[{"configId":0,"choose":1}]})");
        assert(parseUserConfigEnvelope(cfgJson, 0, choose) && choose == 1);

        UserInfo ui;
        ui.idleTime = true;
        ui.hpPower = 600;
        ui.hpPowerDuration = 3600;
        ui.mpPower = 300;
        ui.mpPowerDuration = 1800;
        const auto idle1x = convertPowerToPeriodMinutes(ui, 0);
        assert(idle1x.hp == 60 && idle1x.mp == 30);
        const auto idle15x = convertPowerToPeriodMinutes(ui, 1);
        assert(idle15x.hp == 40 && idle15x.mp == 20);
        ui.idleTime = false;
        const auto busy1x = convertPowerToPeriodMinutes(ui, 0);
        assert(busy1x.hp == 30 && busy1x.mp == 15);
        const auto busy15x = convertPowerToPeriodMinutes(ui, 1);
        assert(busy15x.hp == 20 && busy15x.mp == 10);

        GameStartInfo gsi;
        const auto startJson = nlohmann::json::parse(
            R"({"proData":"p","gameName":"g","resolution":1,"tid":"tid-42","gameDuration":{"remainDuration":300,"remainPower":50},"platformInfo":{"userId":"u1","pkgName":99}})");
        assert(parseGameStartEnvelope(startJson, "", gsi));
        assert(gsi.resolution == 1 && gsi.tid == "tid-42" && gsi.remainDuration == 300 && gsi.remainPower == 50);

        ConsumeDataInfo cdi;
        assert(parseConsumeDataEnvelope(
            nlohmann::json::parse(R"({"duration":125,"power":30,"hpPower":20,"mpPower":10,"desc":"ok"})"), cdi));
        assert(cdi.duration == 125 && cdi.hpPower == 20 && cdi.mpPower == 10);

        RechargeQRCodeResult qr;
        assert(parseRechargeQRCodeEnvelope(
            nlohmann::json::parse(R"({"type":1,"codeId":"c1","buffer":"AAAA","msg":"ok"})"), qr));
        assert(qr.codeId == "c1" && qr.buffer == "AAAA");

        std::vector<uint8_t> chargePb;
        appendVarintField(chargePb, 2, 1001);
        appendVarintField(chargePb, 3, 2002);
        appendVarintField(chargePb, 4, 180);
        appendVarintField(chargePb, 5, 1700000000);
        appendVarintField(chargePb, 6, 0);
        appendVarintField(chargePb, 7, 600);
        appendVarintField(chargePb, 8, 240);
        GameChargeNotify ntf;
        assert(parseGameChargeNotify(chargePb.data(), chargePb.size(), ntf));
        assert(ntf.uid == 1001 && ntf.gid == 2002 && ntf.leftDuration == 180 &&
               ntf.chargeEvent == 0 && ntf.usedDuration == 600 && ntf.oldLeftDuration == 240);
    }

    std::cout << "test_m2_protocol: ALL PASSED\n";
    return 0;
}
