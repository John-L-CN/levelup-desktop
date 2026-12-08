# Linux and SteamOS builds

Moonlight-Switch uses the same SDL3 Linux implementation on SteamOS and other
desktop distributions. There is no separate SteamOS input, rendering, or
streaming path.

## Choosing a download

Every release is built for both `x86_64` and `arm64`.

| System | Recommended artifact |
| --- | --- |
| Steam Deck / SteamOS | `Moonlight-SteamOS-x86_64-vX.X.X.tar.gz` |
| Ubuntu, Debian, Linux Mint | `Moonlight-Linux-x86_64-vX.X.X.deb` or `Moonlight-Linux-arm64-vX.X.X.deb` |
| Fedora | `Moonlight-Linux-x86_64-vX.X.X.rpm` or `Moonlight-Linux-arm64-vX.X.X.rpm` |
| Arch, Manjaro, openSUSE, and other desktop distributions | AppImage |
| Systems without AppImage/FUSE support | Portable `Moonlight-Linux-*.tar.gz` |
| ARM64 laptops and Raspberry Pi-class desktops | `arm64` AppImage/tar or `arm64-vX.X.X.deb` |

Steam Deck is an x86_64 device. The ARM64 Steam Runtime artifact is provided for
other ARM64 Linux gaming systems.

The AppImage, portable tarball, DEB, and RPM contain private copies of
application libraries under the application directory. They intentionally do
not bundle OpenGL/EGL, Mesa, libdrm, libva, VDPAU, or GPU video drivers. Those
components must come from the host so hardware decoding remains compatible with
the installed GPU driver. The vendor-neutral OpenCL ICD loader is bundled when
the selected FFmpeg build requires it, but the OpenCL implementation and GPU
driver still come from the host.

## Installing

### SteamOS / Steam Deck

Extract the Steam Runtime archive:

```bash
tar -xzf Moonlight-SteamOS-x86_64-v*.tar.gz
```

In Steam Desktop Mode, open `Moonlight-Switch.AppDir` in the file manager and
double-click **Add-to-Steam.desktop**. Confirm **Execute** if the desktop asks
for permission. The helper uses SteamOS's shortcut command when available, then
falls back to the registered Steam URI handler, native Steam, or Flatpak Steam.
It does not require a keyboard, root access, or the Steam file picker. Return to
Game Mode and find Moonlight-Switch under **Library → Non-Steam**.

If the helper is unavailable on a non-SteamOS distribution, select
**Games → Add a Non-Steam Game**, browse to
`Moonlight-Switch.AppDir/AppRun`, and add it manually.

For a Steamworks depot, upload the *contents* of `Moonlight-Switch.AppDir`, use
`AppRun` as the Linux launch executable, and select **Steam Linux Runtime 4.0**
in the Steamworks Linux Runtime settings.

### AppImage

```bash
chmod +x Moonlight-Linux-x86_64-v*.AppImage
./Moonlight-Linux-x86_64-v*.AppImage
```

Use the `arm64` filename on ARM64. If FUSE is unavailable, AppImage also
supports:

```bash
./Moonlight-Linux-*.AppImage --appimage-extract-and-run
```

### Debian, Ubuntu, and Linux Mint

```bash
sudo apt install ./Moonlight-Linux-x86_64-v*.deb
```

Use the `arm64-vX.X.X.deb` file on ARM64.

### Fedora

```bash
sudo dnf install ./Moonlight-Linux-x86_64-v*.rpm
```

Use the `arm64-vX.X.X.rpm` file on ARM64. On RPM distributions with different
dependency naming, use the AppImage instead.

### Portable tarball

```bash
tar -xzf Moonlight-Linux-x86_64-v*.tar.gz
./Moonlight-Switch.AppDir/AppRun
```

## Building locally

The Linux release preset requires CMake 3.23 or newer, Ninja, a C++20 compiler,
and development packages for FFmpeg, curl, Mbed TLS, Jansson, PNG, Opus, Expat,
zstd, EGL/OpenGL ES, SDL's Linux backends, and libva.

Configure and build:

```bash
cmake --preset linux-release
cmake --build --preset linux-release --parallel
```

The release preset embeds resources and verifies at configure time that the
selected FFmpeg libraries expose VA-API hardware configurations for both H.264
and HEVC. A developer can explicitly disable that requirement with
`-DMOONLIGHT_LINUX_REQUIRE_VAAPI=OFF`, but release artifacts must leave it
enabled.

Create every portable package:

```bash
scripts/package-linux.sh \
  --build-dir build/linux-release \
  --dist-dir build/linux-dist \
  --channel portable
```

The packaging script downloads the architecture-matched `linuxdeploy` tool,
stages private libraries, verifies that no host graphics libraries were
bundled, and produces AppImage, tar, DEB, and RPM files.

## GitHub Actions

`.github/workflows/linux.yml` has four native matrix entries:

- Ubuntu 22.04 portable x86_64
- Ubuntu 22.04 portable ARM64
- Steam Linux Runtime 4 SDK x86_64
- Steam Linux Runtime 4 SDK ARM64

The portable builds use Ubuntu 22.04 as a conservative glibc baseline. The
Steam builds use Valve's official Steam Runtime 4 SDK images. No architecture
is emulated or cross-compiled, so the resource generator and all configure-time
hardware-decoder checks run as native executables.

The workflow is called by `all-builds.yml`; each Linux format is uploaded as a
separate downloadable workflow artifact.

## Hardware decoding validation

Configuration verifies FFmpeg support, but only a machine with a GPU can test
the driver. On a Steam Deck or Linux desktop:

1. Enable **Use hardware decoding** in Moonlight-Switch.
2. Start an H.264 or HEVC stream.
3. Inspect `log.log` in the application data directory.
4. Confirm it reports an initialized Linux `vaapi` hardware decoder rather
   than a software-decoding fallback.

The package must be able to access the host render node, normally
`/dev/dri/renderD128`.

## ARM (aarch64) boards

Only `aarch64` is built. The Linux target selects the OpenGL ES 3.0 path on
every non-Windows desktop build, so a board without ES 3.0 + EGL cannot create
the window at all.

Minimum to start and browse the lobby:

| Item | Requirement |
| --- | --- |
| CPU | ARMv8-A with NEON, 2 cores |
| GPU / driver | OpenGL ES 3.0 + EGL (X11, Wayland, or `SDL_VIDEODRIVER=kmsdrm`) |
| RAM | 512 MB (about 160 MB resident for the lobby, plus decode buffers) |
| Storage | ~200 MB (the AppImage bundles FFmpeg, SDL and libdatachannel) |
| libc | glibc 2.39 for the CI artifact (built in `arm64v8/ubuntu:24.04`); build locally for older distributions, AppImages do not ship glibc |

Streaming is CPU bound unless the video processing unit is used. The LevelUp
stream is always H.264 (High profile, 60 fps) and the default quality asks the
cloud for 1080p at 12 Mbit/s; the lobby setting `720p (省流量 6M/s)` requests
1280x720 instead. Software decoding uses four slice threads, so two-core boards
fall behind quickly.

| Board class | Realistic result |
| --- | --- |
| 4x Cortex-A53/A55 >= 1.8 GHz (S905X4, RK3566) | 720p60 with software decoding |
| 4x Cortex-A76 >= 2.0 GHz (RK3588, Raspberry Pi 5) | 1080p60 with software decoding |
| Raspberry Pi 4 / RK3399 (Cortex-A72) | 720p60 only; use the VPU (below) for 1080p |

### V4L2 hardware decoding

`FFmpegVideoDecoderLinuxHelpers.cpp` only knows VAAPI, CUDA and VDPAU, none of
which exist on ARM SBCs, and FFmpeg reaches the V4L2 mem2mem VPU decoders only
through a codec name. `VideoPipeline::decodeLoop()` therefore tries
`h264_v4l2m2m` first on `__aarch64__`/`__arm__` builds and falls back to the
software decoder when the decoder is missing or the device cannot be opened:

- `LEVELUP_H264_DECODER=<name>` — try another named decoder first
  (`h264_v4l2m2m`, `h264_rkmpp`, ...). Also enables the attempt on x86.
- `LEVELUP_H264_V4L2M2M=0` — keep the ARM build on VAAPI/software only.

The decoder is left on `AV_PIX_FMT_NV12` in system memory, which the OpenGL
renderer uploads directly (it honours `frame->linesize` with
`GL_UNPACK_ROW_LENGTH`). The kernel driver has to expose an H.264 node, e.g.
`bcm2835-codec` on Raspberry Pi, `rkvdec`/`mpp_service` on Rockchip,
`meson-vdec` on Amlogic; check with `v4l2-ctl --list-devices` and
`v4l2-ctl -d /dev/video11 --list-formats-out`.

Confirm from `~/.config/levelup-desktop/levelup.log`:

```
[Video] V4L2 hardware H.264 decoder active: h264_v4l2m2m
[Video] H.264 decoder opened 1920x1080
```

If instead the log shows `hardware H.264 decoder 'h264_v4l2m2m' is not present in
this FFmpeg build` or `could not be opened`, the stream runs on the CPU.

### Building for a board

```bash
cmake --preset linux-arm64-gles-release
cmake --build --preset linux-arm64-gles-release --parallel
```

Build on the board itself (or in an `arm64v8/ubuntu:24.04` container) when the
target runs an older glibc such as Debian 12 / Armbian bookworm. FFmpeg has to be
compiled with `--enable-v4l2-m2m` (the Debian/Ubuntu packages are).
