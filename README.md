# LevelUP Linux Handheld（ARM64 Linux 掌机）

LevelUP 云游戏客户端的 **ARM Linux 掌机壳仓**（本仓库公开开源）：面向 R36S（RK3326 / Gizlet OS 与 dArkOS / ArkOS）、其他 ARM64 Linux 掌机与 ARM64 小主机。

本仓库以 [levelup-core](https://github.com/John-L-CN/levelup-core) 为上游（fork + 平台 overlay），共享协议栈、会话、媒体管线、UI、资源与根 CMake 来自 core；这里只放 ARM Linux 掌机的打包、启动器、商店配置、CI 与文档。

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
