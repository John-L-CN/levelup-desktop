# Linux ARM64 / 掌机（GLES3）构建

面向开源掌机（RK3566 / RK3568 一类，Anbernic、Retroid 的 Linux 侧）、ARM64 小主机与
Raspberry Pi 级别的设备。产物是一个 ARM64 AppImage，UI 走 OpenGL ES 3 + SDL2，
视频走各 SoC 的 V4L2 mem2mem 硬解。

## 产物

| 项 | 值 |
|---|---|
| 文件 | `dist-linux-arm64/LevelUP-aarch64.AppImage` |
| 架构 | `ELF 64-bit LSB pie executable, ARM aarch64`（`file` 可直接核对） |
| UI 后端 | OpenGL ES 3（`USE_GLES3=ON`）+ SDL2 |
| 视频硬解 | 探测链：`h264_nvv4l2dec`/`hevc_nvv4l2dec`（Switch L4T）→ `h264_nvmpi`/`h264_rkmpp` → `VAAPI`/`CUDA`/`VDPAU` → `h264_v4l2m2m`/`hevc_v4l2m2m`（仅非 Tegra 节点自动启用）→ 多线程 `FF_THREAD_FRAME` 软解；可用 `LEVELUP_H264_DECODER` / `LEVELUP_HEVC_DECODER` 显式指定 |
| FFmpeg 加载 | `LevelUP.AppRun` 优先复用宿主 `libavcodec`（保留 Switchroot L4T / Rockchip 硬件解码补丁），不匹配时回退内置 `usr/lib/ffmpeg-fallback`（可通过 `LEVELUP_USE_BUNDLED_FFMPEG=1` 强制回退） |
| WebRTC | `libdatachannel.so.0.24`（交叉构建产物，随 AppImage 一同打包） |

## 构建（在 Ubuntu 主机上交叉编译）

掌机包不在 NAS 上出：NAS 只有 Android 工具链，ARM64 交叉需要 arm64 sysroot 与
`arm64-toolchain.cmake`。

```bash
# 依赖：Ubuntu 主机上的 /home/niu/arm64-sysroot 与 /home/niu/arm64-toolchain.cmake
cd ~/levelup-desktop
bash scripts/ubuntu_cross_build.sh linux-arm64
# 产物：dist-linux-arm64/LevelUP-aarch64.AppImage
```

脚本等价的核心 CMake 选项：

```cmake
-DPLATFORM_DESKTOP=ON
-DMOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES=ON
-DUSE_GLES3=ON
-DUSE_SDL2=ON
-DMOONLIGHT_LINUX_REQUIRE_VAAPI=OFF   # ARM 上没有 VAAPI/CUDA/VDPAU，走 V4L2
-DLEVELUP_ENABLE_WEBRTC=ON
```

## 验证

```bash
file build-linux-arm64/LevelUP
# ELF 64-bit LSB pie executable, ARM aarch64, ... dynamically linked

strings build-linux-arm64/LevelUP | grep -E 'h264_v4l2m2m|hevc_v4l2m2m'
readelf -d build-linux-arm64/LevelUP | grep NEEDED   # libdatachannel.so.0.24 / libSDL2 / libavcodec
```

在 x86_64 主机上执行这个 ARM64 包会报「无法执行二进制文件」，属于正常现象；要真机
（掌机 / ARM64 板子）验证。

## 已知限制

- **系统 FFmpeg 必须带 V4L2 硬解包装器**：Debian/Ubuntu 的 `ffmpeg` 包通常不含
  `h264_rkmpp` / `hevc_rkmpp`，Rockchip 设备需要自编 FFmpeg（`--enable-rkmpp`）或换
  `jellyfin-ffmpeg`；`h264_v4l2m2m` 需要内核暴露 stateful mem2mem 解码节点。
- **AppImage 打包对行尾敏感**：`LevelUP.desktop` 必须是 LF（appimagetool 会拒绝 CRLF），
  `.gitattributes` 已把 `*.desktop` 与 `LevelUP.AppRun` 固定为 LF，避免 Windows 检出的
  工作区在 `git archive` 导出时带上 CRLF 导致打包失败。
- **没有触摸屏的掌机**：用 SDL2 手柄映射，UI 焦点导航可用；触摸相关的「触屏鼠标模式」
  仍会出现在设置里，后续按设备类型隐藏。
- **2GB 内存机型**建议把 `frames_queue_size` 调小（`config.json`），并在 720p 下运行。
- **蓝牙手柄连接时大厅卡死**（SDL2 2.30.0，`power_supply` udev 阻塞）：Linux 构建从
  `LinuxPowerSupplyGuard.cpp` 安装了进程内 udev 守卫，读取
  `/sys/class/power_supply/*/uevent` 会立即返回 `ENOENT`，无需再换 SDL2 或加
  `bwrap` 屏蔽 sysfs。若自建运行时把 SDL2 升级到 2.30.5+（上游 `f05490d0`），守卫
  仍保持启用且无副作用（这些路径本就不会再被扫描）。
