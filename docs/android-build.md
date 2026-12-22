# Android 构建（armeabi-v7a / 32 位）

本仓库的 Android 产物来自 `app/platforms/android-project`（borealis 的 SDL3 Android 工程），
由仓库根的 CMake 工程交叉编译出 `libMoonlight.so` + `libSDL3.so`。

当前交付形态：

| 项 | 值 |
|---|---|
| applicationId | `ru.xitrix.Moonlight` |
| 应用名 | LevelUP |
| ABI | `armeabi-v7a` + `arm64-v8a`（universal APK，32/64 位都装得上） |
| minSdk | 21（Android 5.0）：5.0 / 5.1 / 6 / 7 / 8 / 9 / 15 均可装 |
| targetSdk | 35 |
| native API | `android-21`（与 minSdk 一致，依赖库也按 21 编译） |
| native 打包 | `extractNativeLibs=true`（useLegacyPackaging）：5.0/5.1 不能直接从 APK 映射 .so |
| 应用形态 | LevelUp 云游戏客户端（大厅 + YT 云串流 + WebRTC），`LEVELUP_ENABLE_WEBRTC` 默认为 ON；不是 Moonlight 界面 |
| JNI 入口 | `SDL_main`（libMoonlight.so，由 SDLActivity 加载） |
| 电视主屏 | `LEANBACK_LAUNCHER` 分类 + `android:banner="@drawable/tv_banner"`（320×180） |
| 屏幕方向 | `sensorLandscape`：电视 / 盒子固定横屏，手机只在 0°/180° 之间翻转 |

> 只做 32 位 APK 装不上 Android 15：新机（小米/Pixel 等）多数是 **arm64-only**，`INSTALL_FAILED_NO_MATCHING_ABIS`
> 就是「此应用与最新版安卓不兼容」最常见的真实原因。因此本工程同时打包两个 ABI。

## 一键构建

```powershell
pwsh -File scripts/build-android-apk.ps1              # 手机/通用 release（已签名）
pwsh -File scripts/build-android-apk.ps1 -Variant debug
pwsh -File scripts/build-android-apk.ps1 -SkipVcpkg   # 复用 build/vcpkg-android-api21 + build/vcpkg-android-arm64-api21
pwsh -File scripts/build-android-apk.ps1 -Tv          # Android TV 专用 release（GLES2 渲染器）
```

`-SkipVcpkg` 不是"跳过检查"：脚本会读两个安装根里的 `LibDataChannelConfigVersion.cmake`，
版本低于 **0.24.0** 直接报错（0.21 的 RTCP 实现会让云端把码率压到极低，见下文常见坑位）。

产物：`dist-android/LevelUP-Android-v<版本>-<universal|tv>-<variant>.apk`
（通用包 `universal`，`-Tv` 为 `tv`）。
release 变体在 Gradle 的 unsigned 包上用 `apksigner` 追加签名（默认用 `~/.android/debug.keystore`）。

### TV 版为什么单独用 GLES2

`-Tv` 会给 Gradle 传 `-PlevelupAndroidGles2=ON`，`build.gradle` 再把它作为
`-DLEVELUP_ANDROID_GLES2=ON` 传给 CMake；根目录 `extern/cmake/toolchain.cmake`
据此选择 `USE_GLES2`（不传则仍是原来的 `USE_GLES3`）。

原因：Mali-450（Amlogic S905 系列）、PowerVR SGX（部分海思/老盒子）这类便宜的电视盒子
**只支持 OpenGL ES 2.0**。ES3 构建在 `SDL_GL_SetAttribute(..., MAJOR_VERSION, 3)` 之后
`eglChooseConfig`（`EGL_OPENGL_ES3_BIT_KHR`）找不到配置 → `SDL_GL_CreateContext` 失败 →
`brls::fatal` 抛异常从 `main()` 退出。APK 能正常安装、图标也能出现在电视主屏，但点开即退出
（反馈里的「能安装但是闪退」）。ES2 上下文在支持 ES3 的设备上同样可用，所以 TV 包全量走 ES2；
Borealis/nanovg 与 `GLVideoRenderer` 都有现成的 GLES2 分支（10-bit P010 软解在 ES2 下会回退，
TV 硬解 Surface 主路径不受影响）。通用包保持 ES3 不变。

ES2 分支在 Android 上还必须申请 **8-bit alpha 的 EGL 配置**（`SDL_GL_RED/GREEN/BLUE/ALPHA_SIZE=8`，
上游 ES2 分支只写了 `ALPHA_SIZE 0`）。零拷贝 Surface 模式会把 GL 层清成全透明、露出下面的
MediaCodec `SurfaceView`；`ALPHA_SIZE=0` 时「清透明」实际写入不透明黑，在手机上表现为进入游戏后
整屏黑（大厅界面不受影响，所以只在串流时暴露）。该属性由
`scripts/patch_borealis_display_and_font.py` 的 `patch_sdl_video_android_gles2_alpha` 幂等打到
`extern/borealis/library/lib/platforms/sdl/sdl_video.cpp`，`scripts/build-android-apk.ps1` 构建前会自动执行：

```powershell
python scripts/patch_borealis_display_and_font.py extern/borealis/library
```

## 依赖链（本机实测）

1. **host libromfs-generator**：仓库根的 `libromfs-generator.exe`，由
   `extern/borealis/library/lib/extern/libromfs/generator` 用 MSVC 编译（脚本自动完成）。
   Windows 上必须带 `.exe` 后缀，否则 cmd 无法执行。
2. **vcpkg 交叉依赖**（每个 ABI 一套，装到 `build/vcpkg-android-api21` 与
   `build/vcpkg-android-arm64-api21`）：curl 8.7.1 / ffmpeg 7.0.2 / jansson / libpng / opus /
   expat / zstd / openssl 3.3.1。安装根由 `app/platforms/android-project/app/jni/CMakeLists.txt`
   按 `ANDROID_ABI` 选择（Gradle 给所有 ABI 传同一份参数列表，无法在 Gradle 侧分支）。
   vcpkg 仓库固定在 `extern/vcpkg` 子模块（需要完整历史，`git fetch --unshallow` 才能解析
   manifest 里 2024 基线指定的端口版本）。
3. **CMake/NDK**：Gradle 通过 `local.properties` 的 `cmake.dir` 指向 `tools/cmake`（CMake 4.5.1 +
   Ninja），NDK 为 `28.2.13676358`，`ANDROID_PLATFORM=android-21`、`ANDROID_STL=c++_static`。
   依赖装到 `build/vcpkg-android-api21`。

## 与 Switch 的差异

Android 产物就是 **LevelUp 云游戏客户端**（大厅 / 云串流 / WebRTC），不是 Moonlight 界面：
`LEVELUP_ENABLE_WEBRTC` 在根 `CMakeLists.txt` 里默认 **ON**，Android 工程没有覆盖它
（`app/platforms/android-project/app/jni/CMakeLists.txt` 只在注释里说明可以显式传 OFF 退回 Moonlight UI）。

- 只有 libnx 专属实现被 `__SWITCH__` 守卫：`audren` 音频、HID 手柄直通、HD 震动、`.nro` 自更新；
- Android 侧走对应的 SDL3 分支（SDL 音频、SDL 手柄、`PlatformUtils` 震动、应用私有目录），所以同一份
  `app/src/levelup/**` 在 Android 上可编可跑；
- `app/platforms/android-project/app/jni/vcpkg.json` 已带 `libdatachannel`（`srtp` 特性）与 `nlohmann-json`；
- 需要纯 Moonlight 界面（主机发现 / GameStream 串流 PC）时，显式传 `-DLEVEUP_ENABLE_WEBRTC=OFF`。

交叉编译缓存与产物侧的核对方法（NAS 实测）：

```bash
grep LEVELUP_ENABLE_WEBRTC app/.cxx/RelWithDebInfo/*/arm64-v8a/CMakeCache.txt
# LEVELUP_ENABLE_WEBRTC:BOOL=ON

unzip -p <apk> lib/arm64-v8a/libMoonlight.so | strings | grep -c -E 'ytcx|union/apply|dialpoints'
```

`libMoonlight.so` 里能查到 `client-api` / `ytcx` / `union/apply` / `dialpoints` / `libdatachannel`
（本机实测 40,516,328 字节的 arm64 产物：`ytcx` 命中 110 次、`libdatachannel` 11 次），即 LevelUp 协议栈已链入。

## 电视 / 电视盒子 / 掌机（Android）

同一份 universal APK 覆盖手机、Android 电视、电视盒子与 Android 掌机（AYN Odin、Retroid 等）。

| 项 | 实现 |
|---|---|
| 电视主屏图标 | `<category android:name="android.intent.category.LEANBACK_LAUNCHER" />` + 应用级 `android:banner="@drawable/tv_banner"`；缺任意一项，APK 装得上但电视主屏看不到图标 |
| Banner 资源 | `res/drawable-xhdpi/tv_banner.png`（320×180，Android TV 规定尺寸），由 `python scripts/make-android-icons.py` 从 `resources/img/levelup_icon.jpg` 生成 |
| 屏幕方向 | `android:screenOrientation="sensorLandscape"`；`configChanges` 已含 `orientation\|screenSize`，旋转不重建 Activity |
| 无触摸设备 | `android.hardware.touchscreen` / `android.hardware.gamepad` / `android.software.leanback` 全部 `required="false"`，没有触摸屏的盒子也能安装 |
| 遥控器映射 | 遥控器发的是 Android keycode，SDL3 转成 scancode 后由 Borealis 消费：`DPAD_UP/DOWN/LEFT/RIGHT → 方向键`、`DPAD_CENTER → SDL_SCANCODE_RETURN → 确认`、`BACK / ESCAPE → 返回`、`MENU → X`。因此遥控器无需额外适配 |
| 硬解 | LevelUp 串流链路走 `video_pipeline` 的 `h264_mediacodec` / `hevc_mediacodec`，默认 **MediaCodec Surface 零拷贝**：`video_pipeline` 将 `AV_PIX_FMT_MEDIACODEC` 帧推入 `AVFrameHolder`，由 `AndroidMediaCodecVideoRenderer` 调用 `av_mediacodec_release_buffer(buffer, 1)` 直接渲染到 `PlatformUtils` 安装的 `SurfaceView`；拿不到 Surface 或开启失败时自动回退 ByteBuffer 模式（VPU 解出 NV12 → GL 上传），再失败则回退多线程 `FF_THREAD_FRAME` 软解。用 `config.json` 的 `android_surface_direct: false` 或环境变量 `LEVELUP_ANDROID_SURFACE=0` 可强制回退 |

侧载方式（电视上一般没有 Play 商店）：

```bash
adb connect <电视IP>:5555          # 电视需在开发者选项里打开网络调试
adb install -r dist-android/LevelUP-Android-v<版本>-universal-release.apk
```

或在电视自带「文件管理 / U 盘安装」里直接点 APK。

已知限制：

- **无 x86 / x86_64 ABI**：少数 x86 芯片机顶盒装不上（实体电视盒子基本都是 ARM）。
- **零拷贝要求 GL 覆盖层能正确合成**：画面由 SurfaceView 呈现，Borealis 的 GL 层靠 `SDLSurface.enableMediaCodecOverlay()`（`setZOrderMediaOverlay` + `TRANSLUCENT`）叠在上面，`LevelUpStreamView` 在零拷贝模式下每帧清到全透明。个别盒子的 GPU/驱动若不支持透明覆盖，会表现为「UI 正常、画面黑」，此时把 `config.json` 的 `android_surface_direct` 改成 `false`（或 `LEVELUP_ANDROID_SURFACE=0`）即可回到 ByteBuffer 模式。
- **只解 H.264**：`video_pipeline` 目前硬编码 `AV_CODEC_ID_H264`，4K HEVC 需要补 `hevc_mediacodec` 分支。

## 常见坑位

- **启动报 `SDL C/Java version mismatch (expected 3.4.10, got 3.4.20)`**：`app/platforms/android-project`
  里的 Java 层是旧 SDL3（3.4.10）的拷贝，而 `extern/borealis/library/lib/extern/SDL3` 子模块已升到
  3.4.20，`SDLActivity.java` 顶部的 `SDL_MICRO_VERSION` 必须跟子模块的 `SDL_version.h` 对齐
  （已改为 20）。升级 SDL3 子模块后要重新核对这三行常量。

- **「此应用与最新版安卓不兼容」**（Android 14/15 实测）：64 位设备上只带 32 位库的 APK 会被系统直接拒绝，
  这不是 minSdk/targetSdk 问题。必须同时提供 `arm64-v8a`。可用
  `adb shell getprop ro.product.cpu.abilist` 确认设备 ABI 列表。
- **`__memchr_chk` / `__sendto_chk` undefined**：vcpkg 端口默认按 API 28 编译并开启
  `_FORTIFY_SOURCE`，而 `__memchr_chk`、`__sendto_chk` 这类 fortified 入口在 API 21 的 libc 里没有。
  `extern/cmake/vcpkg-triplets/arm-neon-android.cmake` 已把 `VCPKG_CMAKE_SYSTEM_VERSION`
  固定为 **21**（此时 NDK 改用 inline fortify，不再产生新的 `__*_chk` 调用；残余的
  `__memcpy_chk` / `__FD_SET_chk` 等老符号 API 21 本来就有，已逐条比对确认）。
  改这个 triplet 会触发依赖全量重编（约 22 分钟）。
- **低版本无法加载 .so**：`useLegacyPackaging false` 生成的 APK 带 `extractNativeLibs=false`，
  Android 5.0/5.1 不支持从 APK 直接映射共享库 → 启动即崩。现已固定 `useLegacyPackaging true`
  （代价：APK 内 .so 压缩存放，体积从 ~31 MB 降到 ~20 MB，安装时解压）。
- **能安装但点开闪退（电视盒子，只支持 OpenGL ES 2.0）**：通用包按 `USE_GLES3` 编译，
  在 Mali-450 / PowerVR SGX 等只有 ES2 的设备上创建 EGL 上下文直接失败，`main()` 退出。
  用 `scripts/build-android-apk.ps1 -Tv` 编译 TV 专用 ES2 包
  （`dist-android/LevelUP-Android-v<版本>-tv-release.apk`）。设备日志在应用私有目录
  `/data/user/0/ru.xitrix.Moonlight/files/levelup/levelup.log`，同时 `adb logcat -s SDL`
  能看到 `SDL_GL_CreateContext` 相关报错。

- **`LibDataChannel` 找不到**：`LEVELUP_ENABLE_WEBRTC` 默认 ON，Android 侧依赖来自
  `app/platforms/android-project/app/jni/vcpkg.json` 的 `libdatachannel`（`srtp` 特性）+ `nlohmann-json`；
  依赖没装好（或 `-SkipVcpkg` 跳过了安装）就会在 CMake 的
  `find_package(LibDataChannel 0.24 CONFIG REQUIRED)` 处失败。
  只想要 Moonlight 界面时传 `-DLEVEUP_ENABLE_WEBRTC=OFF` 可以绕过这条依赖。
- **码率被压到极低 / 画面糊（旧安装根遗留 0.21.1）**：`build/vcpkg-android-*` 是**增量**安装根，
  以前装过的 `libdatachannel_0.21.1_*.list` 不会因为 manifest 里 override 到 0.24.9 就自动换掉——
  必须在仓库根重新执行一次 vcpkg install（`scripts/build-android-apk.ps1` 不带 `-SkipVcpkg`），
  会重建 `libdatachannel` / `libjuice` / `usrsctp` 三个 overlay 包（arm-neon + arm64 各一遍，约 2~5 分钟），
  装完 `share/LibDataChannel/LibDataChannelConfigVersion.cmake` 里的 `PACKAGE_VERSION` 应 ≥ 0.24。
  0.21 的坑有两处：`RtcpReportBlock::preparePacket()` 把 fraction/丢包计数标成 `[[maybe_unused]]`
  直接丢弃（RR 里永远"零丢包"），且不支持 TWCC/RRTR 却仍在 SDP answer 里回 `transport-cc`。
- **libromfs 生成器 launch 失败**：确认仓库根存在 `libromfs-generator.exe`，并且 `.cxx` 缓存里
  `LIBROMFS_PREBUILT_GENERATOR` 指向带后缀的路径。
- **32 位提示 CXX5202**：仅 Play 商店对 64 位的要求，侧载不受影响。
