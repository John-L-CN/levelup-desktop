# LevelUP Linux Handheld — 开发约定

ARM Linux 掌机平台壳仓，上游是 `John-L-CN/levelup-core`（`upstream` remote）。本仓库公开开源。

本仓库（`levelup-desktop`）是 Gizlet 商店 `io.github.levelup.levelup` 的**唯一发布仓**；原 `levelup-linux-handheld` 已归档，不要向其推送或发布。

## 边界

- 只放 ARM Linux 掌机的平台代码、启动器、打包脚本、商店素材与 CI：`gizlet.toml`、`store/`、`tools/gizlet-launcher/`、`ports/`、`scripts/dev.sh`、`scripts/package_*.py`、`.github/workflows/store-ci.yml` 等。
- 共享协议、会话、媒体管线、UI、资源、根 `CMakeLists.txt` 属于 core；需要改动先在 `levelup-core` 提交，再从 core 合入。
- 不要恢复 PC / Android 的打包与工作流。

## R36S 双产物（硬性要求）

每次构建/发版必须同时产出：

1. **Gizlet 版**：`./scripts/dev.sh package` → `dist/*.gzl`（`io.github.levelup.levelup`，Gizlet Store）
2. **Ports 版**：`./scripts/dev.sh ports` → `dist-ports/LevelUP-Ports-R36S-v<版本>.zip`（dArkOS / ArkOS，`LevelUP.sh` 启动）

两者共用同一份 `build-gizlet/LevelUP`。`./scripts/dev.sh all` 一次构建、两个包都出；CI 也是 `package` + `ports` 都跑，Release 需同时附上 `.gzl`、`update-gizlet.json` 与 Ports zip。

## Gizlet 规则（保持与已发布版本兼容）

- `gizlet.toml` 的 `io.github.levelup.levelup`、`aarch64-unknown-linux-gnu`、`lite` tier 与存档布局保持不变；`version` 不带 `-`/`+`（dev 版本号由 gizlet action 写入）。
- Gizlet OS 以非 root 运行、包目录只读；个人状态写到平台提供的目录，不写安装目录。
- 入口是静态 ELF `tools/gizlet-launcher/launcher.c`，它用 Runtime 1 的 loader 启动 `bin/levelup`；`scripts/package_gizlet.py` 的运行时环境变量导出与递归库打包不可破坏。
- 640×480 屏幕、手柄优先导航；A/B 确认/返回跟随平台设置。
- Store 素材：`store/icon.png` 512×512、`cover.jpg` 16:9 ≥1280×720、4:3 截图 ≥1024×768；中英文 about 页同步，不用 Markdown 管道表格。

## 测试

- `./scripts/dev.sh test`：先跑共享 `scripts/host-tests.sh`，再跑 `patch_borealis_r36s_gamepad.py --selftest`。
- 改动打包脚本后，至少验证 `package`（`.gzl`）与 `ports`（`.zip`）两个产物都生成且结构正确。

## 版本与发布

- 版本唯一来源 `gizlet.toml` 的 `version`；发布 tag `vX.Y.Z`。
- 产物文件名必须带版本号；禁止裸名或 `latest`。
- 更新说明同步写 README 变更记录与 `store/about.*.md`。
