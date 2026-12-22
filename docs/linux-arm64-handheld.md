# Linux ARM64 / 鎺屾満锛圙LES3锛夋瀯寤?

闈㈠悜寮€婧愭帉鏈猴紙RK3566 / RK3568 涓€绫伙紝Anbernic銆丷etroid 鐨?Linux 渚э級銆丄RM64 灏忎富鏈轰笌
Raspberry Pi 绾у埆鐨勮澶囥€備骇鐗╂槸涓€涓?ARM64 AppImage锛孶I 璧?OpenGL ES 3 + SDL2锛?
瑙嗛璧板悇 SoC 鐨?V4L2 mem2mem 纭В銆?

## 浜х墿

| 椤?| 鍊?|
|---|---|
| 鏂囦欢 | `dist-linux-arm64/LevelUP-aarch64.AppImage` |
| 鏋舵瀯 | `ELF 64-bit LSB pie executable, ARM aarch64`锛坄file` 鍙洿鎺ユ牳瀵癸級 |
| UI 鍚庣 | OpenGL ES 3锛坄USE_GLES3=ON`锛? SDL2 |
| 瑙嗛纭В | 鎺㈡祴閾撅細`h264_nvv4l2dec`/`hevc_nvv4l2dec`锛圫witch L4T锛夆啋 `h264_nvmpi`/`h264_rkmpp` 鈫?`VAAPI`/`CUDA`/`VDPAU` 鈫?`h264_v4l2m2m`/`hevc_v4l2m2m`锛堜粎闈?Tegra 鑺傜偣鑷姩鍚敤锛夆啋 澶氱嚎绋?`FF_THREAD_FRAME` 杞В锛涘彲鐢?`LEVELUP_H264_DECODER` / `LEVELUP_HEVC_DECODER` 鏄惧紡鎸囧畾 |
| FFmpeg 鍔犺浇 | `LevelUP.AppRun` 浼樺厛澶嶇敤瀹夸富 `libavcodec`锛堜繚鐣?Switchroot L4T / Rockchip 纭欢瑙ｇ爜琛ヤ竵锛夛紝涓嶅尮閰嶆椂鍥為€€鍐呯疆 `usr/lib/ffmpeg-fallback`锛堝彲閫氳繃 `LEVELUP_USE_BUNDLED_FFMPEG=1` 寮哄埗鍥為€€锛?|
| WebRTC | `libdatachannel.so.0.24`锛堜氦鍙夋瀯寤轰骇鐗╋紝闅?AppImage 涓€鍚屾墦鍖咃級 |

## 鏋勫缓锛堝湪 Ubuntu 涓绘満涓婁氦鍙夌紪璇戯級

鎺屾満鍖呬笉鍦?NAS 涓婂嚭锛歂AS 鍙湁 Android 宸ュ叿閾撅紝ARM64 浜ゅ弶闇€瑕?arm64 sysroot 涓?
`arm64-toolchain.cmake`銆?

```bash
# 渚濊禆锛歎buntu 涓绘満涓婄殑 /home/niu/arm64-sysroot 涓?/home/niu/arm64-toolchain.cmake
cd ~/levelup-linux-handheld
bash scripts/ubuntu_cross_build.sh linux-arm64
# 浜х墿锛歞ist-linux-arm64/LevelUP-aarch64.AppImage
```

鑴氭湰绛変环鐨勬牳蹇?CMake 閫夐」锛?

```cmake
-DPLATFORM_DESKTOP=ON
-DMOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES=ON
-DUSE_GLES3=ON
-DUSE_SDL2=ON
-DMOONLIGHT_LINUX_REQUIRE_VAAPI=OFF   # ARM 涓婃病鏈?VAAPI/CUDA/VDPAU锛岃蛋 V4L2
-DLEVELUP_ENABLE_WEBRTC=ON
```

## 楠岃瘉

```bash
file build-linux-arm64/LevelUP
# ELF 64-bit LSB pie executable, ARM aarch64, ... dynamically linked

strings build-linux-arm64/LevelUP | grep -E 'h264_v4l2m2m|hevc_v4l2m2m'
readelf -d build-linux-arm64/LevelUP | grep NEEDED   # libdatachannel.so.0.24 / libSDL2 / libavcodec
```

鍦?x86_64 涓绘満涓婃墽琛岃繖涓?ARM64 鍖呬細鎶ャ€屾棤娉曟墽琛屼簩杩涘埗鏂囦欢銆嶏紝灞炰簬姝ｅ父鐜拌薄锛涜鐪熸満
锛堟帉鏈?/ ARM64 鏉垮瓙锛夐獙璇併€?

## 宸茬煡闄愬埗

- **绯荤粺 FFmpeg 蹇呴』甯?V4L2 纭В鍖呰鍣?*锛欴ebian/Ubuntu 鐨?`ffmpeg` 鍖呴€氬父涓嶅惈
  `h264_rkmpp` / `hevc_rkmpp`锛孯ockchip 璁惧闇€瑕佽嚜缂?FFmpeg锛坄--enable-rkmpp`锛夋垨鎹?
  `jellyfin-ffmpeg`锛沗h264_v4l2m2m` 闇€瑕佸唴鏍告毚闇?stateful mem2mem 瑙ｇ爜鑺傜偣銆?
- **AppImage 鎵撳寘瀵硅灏炬晱鎰?*锛歚LevelUP.desktop` 蹇呴』鏄?LF锛坅ppimagetool 浼氭嫆缁?CRLF锛夛紝
  `.gitattributes` 宸叉妸 `*.desktop` 涓?`LevelUP.AppRun` 鍥哄畾涓?LF锛岄伩鍏?Windows 妫€鍑虹殑
  宸ヤ綔鍖哄湪 `git archive` 瀵煎嚭鏃跺甫涓?CRLF 瀵艰嚧鎵撳寘澶辫触銆?
- **娌℃湁瑙︽懜灞忕殑鎺屾満**锛氱敤 SDL2 鎵嬫焺鏄犲皠锛孶I 鐒︾偣瀵艰埅鍙敤锛涜Е鎽哥浉鍏崇殑銆岃Е灞忛紶鏍囨ā寮忋€?
  浠嶄細鍑虹幇鍦ㄨ缃噷锛屽悗缁寜璁惧绫诲瀷闅愯棌銆?
- **2GB 鍐呭瓨鏈哄瀷**寤鸿鎶?`frames_queue_size` 璋冨皬锛坄config.json`锛夛紝骞跺湪 720p 涓嬭繍琛屻€?
