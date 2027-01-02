# LevelUP Linux Handheld（ARM64 Linux 掌机）

LevelUP 云游戏客户端的 **ARM Linux 掌机壳仓**（本仓库公开开源）：面向 R36S（RK3326 / Gizlet OS 与 dArkOS / ArkOS）、其他 ARM64 Linux 掌机与 ARM64 小主机。

本仓库以 [levelup-core](https://github.com/John-L-CN/levelup-core) 为上游（fork + 平台 overlay），共享协议栈、会话、媒体管线、UI、资源与根 CMake 来自 core；这里只放 ARM Linux 掌机的打包、启动器、商店配置、CI 与文档。

**本仓库同时是 Gizlet 商店（`io.github.levelup.levelup`）的唯一发布仓库**（Gizlet 条目按 GitHub 仓库 id 绑定）；原 `levelup-linux-handheld` 仓库已归档，不再发布。

## 两种 R36S 产物

同一份 ARM64 构建（`build-gizlet/LevelUP`）会打成两个包，**每次发版两个都要出**：

| 产物 | 目录 | 适用 | 入口 / 安装方式 |
| --- | --- | --- | --- |
| **Gizlet 版** `.gzl` | `dist/io.github.levelup.levelup-<版本>-aarch64-unknown-linux-gnu-lite.gzl` | Gizlet OS / Gizlet Store（`io.github.levelup.levelup`） | 静态启动器 `bin/launcher` + `manifest.json`；商店安装/升级，包目录只读 |
| **Ports 版** `.zip` | `dist-ports/LevelUP-Ports-R36S-v<版本>.zip` | dArkOS / ArkOS 的 Ports（PortMaster 目录） | 解压到 ports 目录，`LevelUP.sh` 启动（`levelup/bin/levelup` + `levelup/lib` + `levelup/resources`） |

另外可产出通用 ARM64 AppImage：`dist-linux-arm64/LevelUP-Handheld-ARM64-v<版本>.AppImage`（`bash scripts/package-arm64-appimage.sh`）。

## 构建

```bash
# 共享主机单测 + 本平台补丁自测
./scripts/dev.sh test

# 构建一次，分别打包
./scripts/dev.sh package   # dist/*.gzl（Gizlet）
./scripts/dev.sh ports     # dist-ports/*.zip（Ports）
./scripts/dev.sh all       # 构建一次，两个包都出

# 本地运行已有构建
./scripts/dev.sh run
```

在 x86_64 上交叉编译需要：

- `GIZLET_ARM64_SYSROOT`：Ubuntu 24.04 ARM64 sysroot
- `GIZLET_ARM64_DEPS_PREFIX`：libdatachannel 等交叉依赖前缀（默认 `~/levelup-r36s-deps`）
- 原生 aarch64 主机直接用系统包。

CI：`.github/workflows/store-ci.yml`（push main / tag `v*`）——每次构建都会同时产出 `.gzl` 与 Ports `.zip`，tag `v*` 时发布到 Gizlet Store 并把 `update-gizlet.json` 与 Ports zip 附到 Release。

## 版本与更新

- 版本唯一来源：`gizlet.toml` 的 `version`（Gizlet 商店 action 会写入 dev 版本号）；构建时以 `-DLEVELUP_VERSION=<版本>` 传给 core。
- `update-gizlet.json` 是 Gizlet 客户端内置更新清单（默认从本仓库读取）；Gizlet 版更新走 `.gzl`，Ports 版随 Release 重下即可。
- 发布 tag：`vX.Y.Z`。
- `store/` 是 Gizlet 商店素材（`icon.png`、`cover.jpg`、4:3 截图、中英文 about 页）；页面渲染器不支持 Markdown 管道表格，请用标题与列表。

## 同步 core

```bash
git fetch upstream
git merge upstream/main
```

上游为 `https://github.com/John-L-CN/levelup-core.git`。

## 许可

GPL-3.0，保留上游 Moonlight-Switch / Borealis 的版权与许可声明，见 `LICENSE` 与 `docs/UPSTREAM_MOONLIGHT_README.md`。

## 变更记录

#### v0.5.13（2027-01-02，修正手柄包字段序，v0.5.12 应升级）

- 恢复官方手柄状态包布局：inner[10..11]=activeControllerCount（单柄 1、双柄 2）、inner[12..13]=vpadId（每只手柄的虚拟编号）。v0.5.12 误按只抓到 controller=1 的参考把两字段对调，导致云端预分配 vpadId≠1 的游戏（如编号 4）在 R36S 上仍不识别手柄。
- 保留 v0.5.11 已修复的「启动时保留预分配 vPad ID」；test_m4 固定 offset 18/20 断言，并覆盖 vpadId=4 单柄与双柄回归。

#### v0.5.12（2026-12-30，修复手柄包 vpadId/掩码字节序）

- 注：该版本的字段序判断有误，已由 v0.5.13 回退修正，请升级到 v0.5.13。

- 恢复手柄状态包正确布局：inner[10..11] 为 vpadId、inner[12..13] 为 activeGamepadMask（单柄 0x0001、双手柄 0x0003）。此前上游 v0.4.23 用重构分支整树替换 main 时，把 v0.4.22/9011 的字节序修复回退了，导致云端预分配 vpadId≠1 的游戏在 R36S/桌面/Switch 上出现「部分游戏手柄无响应」。
- 同步更新 test_m4 断言并新增 vpadId=4 回归用例。

#### v0.5.11（2026-12-29，上游 v0.4.25 延迟/省电/帧池同步）

- 同步上游 levelup-switch v0.4.14–v0.4.25 的共享性能与省电改动：低延迟帧调度（reserve / eager latest-wins pacing）、关键帧恢复合并、SRTP replay 自动恢复、RTT/RX 诊断、零分配帧缓冲池、250Hz 输入采样与解码线程调度、大厅空闲帧率与后台挂起、audren 更新节流。
- 保留 R36S 平台差异：Gizlet 在线更新、Gizlet .gzl + Ports .zip 双产物、Linux GStreamer 解码与 1x 费率 12 Mbps 带宽守护。
#### v0.5.10（2026-12-29，上游 UI 同步）

- 合入上游 levelup-switch 最近共享 UI 改进：大厅快捷菜单新增「常见问题」弹窗，连接失败弹窗内直接给出可能原因与解决方法，操作说明/常见问题焦点即时跟随且仅在列表边缘滚动。
- 保留 R36S 平台差异：1x 费率 12 Mbps 带宽守护、Gizlet 在线更新与双产物（Gizlet .gzl + Ports .zip）发布。

#### v0.5.8（2026-12-22，Gizlet 商店发布仓库切换）

- Gizlet 商店发布仓库切回 levelup-desktop（商店条目按 GitHub 仓库 id 绑定；该仓库内容已替换为 Linux 掌机壳），应用内更新清单、下载镜像与商店链接同步指向 levelup-desktop。
- 包含 v0.5.7 的全部改动：≤720p（含 1280×720）自动档默认 3 档（准原生）、高于 720p 默认 2 档（超清）；1x 费率下行带宽上限 12 Mbps（REMB 上限 + 超限自动降档）；Ports 版与 Gizlet 版同版本发布。

#### v0.5.7（2026-12-22，Gizlet 渠道迁移与画质/带宽策略）

- 发布渠道迁移：Gizlet 版改由 levelup-linux-handheld 仓库构建与发布，应用内更新清单、下载镜像与商店链接同步切换到新仓库。
- 自动画质默认值：按设备显示分辨率选择码率档，≤720p（含 1280×720）默认使用准原生档（videoLevel 3），高于 720p 默认使用超清档（videoLevel 2）；手动选择的档位不变。
- 一倍费率带宽上限：1x 费率下 REMB 上报上限 12 Mbps；实测下行码率持续约 3 秒超过 12 Mbps 时，自动把 3 档降回 2 档（12M/s 档），避免超出成本上限。
- Ports 版（dArkOS / ArkOS）与 Gizlet 版继续同版本同时发布。
