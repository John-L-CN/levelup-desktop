# R36S / Gizlet OS 特化说明

面向 Game Console R36S V30（RK3326，aarch64，640×480）与 Gizlet OS Runtime 1 的构建、打包和在线更新说明。对应 `LevelUP-Gizlet-排查汇总.md` 中的问题逐项修复。

## 修复对照

| 排查项 | 根因 | 本次修复 |
|---|---|---|
| 启动缺 `libjansson.so.4` / 自带库不被搜索 | `gizlet-run` 用 `--library-path "$runtime/lib"` 覆盖了应用设置的 `LD_LIBRARY_PATH` | 新增静态 ELF 入口 `tools/gizlet-launcher/launcher.c`，它直接调用 runtime loader：`ld-linux-aarch64.so.1 --library-path "<app>/lib:<app>/lib/ffmpeg-fallback:<runtime>/lib" bin/levelup`。`scripts/package_gizlet.py` 递归打包全部非 runtime 依赖（含排查里缺的 13 个库） |
| 白屏 / 无字体 / 资源找不到 | 二进制内写死 `/usr/local/share/moonlight-switch/resources` | `scripts/patch_borealis_resource_path.py`（CMake 配置期自动应用）把 `BRLS_RESOURCES` / `BRLS_ASSET` 改为运行时 `brls::getResourcesPath()`：先看 `LEVELUP_RESOURCE_DIR`，再看工作目录、可执行文件相邻的 `resources/`、`../share/LevelUP/resources` 等；启动日志打印实际资源目录 |
| 只有按键音、串流无声 | UI 音效和串流音频各开一个 SDL 设备，占满 rk817 唯一 PCM（无 PulseAudio/PipeWire） | 新增 `levelup::audio::DesktopAudioMixer`：进程内只开一个 48 kHz 立体声 S16 SDL 播放设备，游戏 PCM 与 UI 音效在软件环形缓冲中混音；`audio_player.cpp` / `ui_feedback.cpp` 都改走同一个设备 |
| H.264 只能软解 | R36S 的 Hantro `/dev/video1` 只提供 V4L2 无状态 `S264` 输入；FFmpeg `h264_v4l2m2m` 是有状态接口，且包里没有 `h264_rkmpp` / MPP；v0.5.1 误将 `gst_element_set_state` 成功返回值判为失败；v0.5.2 `dlsym` 检查了不存在的 `gst_app_src_set_do_timestamp` 符号导致初始化前直接回退 | 新增 `GstH264Decoder`，动态 `dlopen` Gizlet Runtime 1 的 GStreamer：`appsrc ! h264parse ! v4l2slh264dec ! video/x-raw,format=NV12 ! appsink`（直出 NV12，支持 `GstVideoMeta` 跨距解包；首帧前自动回退 `videoconvert`）；v0.5.3 移除不存在的 `gst_app_src_set_do_timestamp` 检查（已由管线 `do-timestamp=true` 属性设置）并在 `pullFrame` 补充 `GstBus` 错误排出；缺失插件/打开失败/非 H.264 时回退 FFmpeg 软解。`LEVELUP_H264_DECODER=auto|v4l2sl|v4l2m2m|rkmpp|software` |
| 在线更新只支持 Switch NRO | 原 updater 只认 `.nro` | 新增 `.gzl` 清单解析/下载/校验：`update-gizlet.json`，默认按 gh-proxy → ghproxy.net → ghfast.top → GitHub 直连尝试；校验 SHA-256、大小和 ZIP 头后保存到 `GIZLET_SHARED_DIR/updates`（或保存目录），再调用 `gizlet store upgrade io.github.levelup.levelup` 走商店屏幕确认安装 |
| DarkOS：Select/Start 无效、A/B 反；Gizlet v0.5.1 十字键/Select/Start 错乱 | `GO-Super Gamepad`（dArkOS）与 `r36s_Gamepad`（Gizlet OS）按钮编号不同：dArkOS 为 `back:b12,start:b13,dpup:b8..dpright:b11`，Gizlet 为 `back:b8,start:b9,dpup:b13..dpright:b16`，v0.5.1 把 dArkOS 键位直接套用到 Gizlet 导致错位 | `scripts/patch_borealis_r36s_gamepad.py`（V2）按设备名分流：`GO-Super Gamepad` 保留 dArkOS 键位；`r36s_Gamepad` 先查 `SDL_GameControllerMappingForDeviceIndex` 并仅交换 `a:b0`/`b:b1`（无系统映射时回退 Gizlet 标准 evdev 键位）；启动时忽略 `SDL_JOYSTICK_DEVICE=/dev/input/js0` |
| RTT 抖动 / 软解高负载下声音卡顿 | `audio_player.cpp` 等待抖动窗口时 `jitter.size() > 0` 引起 100% CPU 忙等；30ms 释放延迟叠加 RTT 尖峰；`trimGameTo` 累加扣减在回调前把缓冲清空 | 新增 `JitterBuffer::nextWaitMs()` 精确睡眠消除忙等；桌面取消额外 `releaseDelayMs`，`DesktopAudioMixer` 使用幂等 `requestTrimTo()`、1024 帧（21.3ms）SDL 回调及 60ms 预缓冲（欠载淡出/淡入重蓄水） |
| 启动缺 EGL/GLES 环境（本地安装闪退） | 自定义静态 `bin/launcher` 绕过了 `gizlet-run`，只设置了库路径，没有导出 Runtime 1 的 EGL/GBM/Vulkan/ALSA/GStreamer 环境 | 启动器按 `gizlet-run` 的做法导出 `GIZLET_FONT_DIR`、`__EGL_VENDOR_LIBRARY_DIRS`、`LIBGL_DRIVERS_PATH`、`GBM_BACKENDS_PATH`、`VK_DRIVER_FILES`、`OPENSSL_MODULES`、`ALSA_CONFIG_DIR/PATH`、`GST_PLUGIN_SYSTEM_PATH_1_0`、`GIO_MODULE_DIR` 等；为应用 UID 创建 `XDG_RUNTIME_DIR`；不改 HOME、不强制 `AUDIODEV=dmix` |
| Gizlet OS v0.29.1 升级后启动即闪退（SIGBUS） | Runtime 1 带着 libpipewire 1.6.12，但客户端仍按编译期默认路径加载了 base 系统的 1.4.2 modules / SPA / 配置；SDL 的 ALSA→PipeWire 音频初始化在 libpipewire 内崩掉（main 线程 PC=0x1） | 启动入口 `tools/gizlet-launcher/launcher.c` 在 `setup_runtime_environment()` 中把 `PIPEWIRE_MODULE_DIR`、`SPA_PLUGIN_DIR`、`PIPEWIRE_CONFIG_DIR` 指向当前 Runtime 1（目录存在时），并在 `/run/pipewire/pipewire-0` 存在时设置 `PIPEWIRE_RUNTIME_DIR=/run/pipewire`；音频恢复 `driver=alsa` 并正常进入大厅 |
| 大厅 HUD / 快捷菜单 / 虚拟键盘溢出 | 640×480 下 HUD 追加“软解/硬解”徽标、菜单 8 行固定高度、键盘最小宽度 720 | HUD 保留 `硬解 V4L2SL / 软解 4T` 并自动缩小字号；快捷菜单在短屏用 34px 紧凑行；虚拟键盘面板宽度 `min(1080, max(320, viewW-32))`、高度随屏高收缩，标签/图例动态缩放 |
| 大厅搜索没有输入法、框溢出 | 依赖 `brls::ImeManager`（系统输入法） | 复用 `VirtualKeyboardOverlay` 的本地文本模式（`openForText`），`LobbyKeyboardView` 负责搜索框与绘制；搜索支持中文、全拼和首字母，并对常见别名（`人中之龙`↔`如龙` 等）双向建索引；只在确认输入后重建网格，不再每个字母弹通知造成全屏闪烁。拼音表 `resources/levelup/pinyin_map.txt` 由 `scripts/gen_pinyin_map.py` 生成 |
| 32 位/缺依赖的“旧包” | 排查里临时从 Debian 13 补库、改二进制路径 | 当前由 Ubuntu 24.04 ARM64 sysroot 交叉构建并递归打包传递依赖；启动器使用 Gizlet Runtime 1 的 loader（自带 Debian forky glibc）。GLib/GIO/PCRE2/FFI 等 Runtime 自带基础库不再打包，避免与 Runtime 的 GStreamer 混用旧版本；后续若要彻底消除系统库混用，建议在 Gizlet Runtime 1 的工具链环境重建 |

## 构建与打包

x86_64 宿主机使用原生 `aarch64-linux-gnu-*` 交叉工具链，编译阶段不经过 QEMU：

```bash
# Ubuntu x86_64：指向 Ubuntu 24.04 ARM64 sysroot 与依赖前缀
export GIZLET_ARM64_SYSROOT="$HOME/levelup-r36s-sysroot"
export GIZLET_ARM64_DEPS_PREFIX="$HOME/levelup-r36s-deps"
# 先按固定提交 2afeedc70878043bcd59d2d726e1476824f687c3 用同一 toolchain
# 交叉编译并安装 libdatachannel 到 GIZLET_ARM64_DEPS_PREFIX，然后：
./scripts/dev.sh package

# 原生 aarch64 构建时使用系统包，并生成同一 .gzl
./scripts/dev.sh package

# 主机单测（混音环、解码候选策略、更新清单解析、资源补丁自测）
./scripts/dev.sh test

# 本地启动
./scripts/dev.sh run
```

CMake 通过 `scripts/gizlet_arm64_toolchain.cmake` 指定交叉编译器、sysroot、库搜索根与 pkg-config 目录；
`scripts/dev.sh` 同时导出 `CC` / `CXX` / `AR` / `LD` / `STRIP`。GitHub CI 在 x86_64 runner 上使用同一
toolchain 交叉编译依赖和客户端，不再运行 qemu-user 或 ARM64 容器来编译。

产物：`dist/io.github.levelup.levelup-<version>-aarch64-unknown-linux-gnu-lite.gzl`。

### Ports 版（dArkOS / ArkOS）

同一份 `build-gizlet/LevelUP` 还会打成 Ports 包（`./scripts/dev.sh ports`，或与 Gizlet 包一起用 `./scripts/dev.sh all`）：

- 产物：`dist-ports/LevelUP-Ports-R36S-v<version>.zip`
- 结构：`LevelUP.sh`（启动脚本）+ `levelup/bin/levelup` + `levelup/lib/`（递归打包的非系统库）+ `levelup/resources/`
- 安装：解压到 dArkOS / ArkOS 的 ports 目录，运行 `LevelUP.sh`；不依赖 Gizlet Runtime，不写安装目录之外的包内文件
- 打包脚本：`scripts/package_ports.py`（复用 `package_gizlet.py` 的 NEEDED 递归解析与黑名单）

`./scripts/dev.sh test` 同时覆盖共享主机单测与本平台补丁自测。

包结构：

```
bin/launcher           静态 ELF 启动器（Gizlet 商店检查要求 entry 为 ELF）
bin/levelup            主程序（动态 ELF，由 runtime loader 启动）
lib/*.so*              递归打包的依赖（SDL2、FFmpeg、cURL、fontconfig/FreeType 等）
resources/             字体、i18n、图标、游戏库（运行时解析到 <app>/resources）
icon.png / manifest.json / CHECKSUMS
```

不要修改已安装的包目录：Gizlet OS 以独立非 root 用户运行应用，包目录只读。需要更新时走 Gizlet 商店或“远程连接上传 `.gzl` → `gizlet install`”。

## 在线更新

1. 发布时用 `scripts/ci/publish_gizlet_update.py` 生成 `update-gizlet.json`，与 `.gzl` 一起上传到 GitHub Release。
2. 客户端 `checkGizletUpdate()` 从 `gh-proxy.com` / `ghproxy.net` / `ghfast.top` 等代理读取清单，比较版本。
3. 用户点“立即更新”后，按镜像顺序下载 `.gzl`（支持断点切换节点），校验 SHA-256、文件大小和 ZIP 头。
4. 校验通过后执行 `gizlet store upgrade io.github.levelup.levelup`；Gizlet 会在屏幕上显示确认序列，确认后由商店队列安全替换包，用户数据保留。
5. 不是从 Gizlet 商店安装的副本无法由商店升级时，保留已校验的更新包路径，并提示通过 Gizlet 远程连接/SSH `gizlet install <path>` 安装。

GitHub 仓库的 `.github/workflows/store-ci.yml` 在 tag `vX.Y.Z` 上构建 `.gzl`、生成 `update-gizlet.json`，由 `gizlet/.github` 的 `store-channels.yml` 发布到 Gizlet Store，并把更新清单附加到 Release。

## 验证状态

- 主机单测：`test_m14_desktop_audio_mixer`、`test_m6_audio_jitter`、`test_m13_hw_decoder_policy`、`test_m9_updater`、`test_m5_store_search` 及补丁自测通过。
- ARM64 交叉编译与 `.gzl` 结构校验：见构建日志/ Release。
- 仍需真机确认：R36S 上 `v4l2slh264dec` 实际是否成功打开 `/dev/video1`、GStreamer 插件/扫描器在 Runtime 1 中是否可加载、共享 SDL 混音后扬声器音量与延迟、Gizlet 商店的屏幕确认升级流程。代码均带自动回退与详细日志。
