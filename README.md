# levelup-core

LevelUP 云游戏客户端的**共享核心**：协议栈（client-api / YTCX / BE）、会话编排、WebRTC 与媒体管线、Borealis 大厅 UI、资源、主机侧单测与公共构建脚本。

## 仓库关系

```
John-L-CN/levelup-switch          上游：Switch 1 原生客户端（公开）
        │  merge / 同步
        ▼
John-L-CN/levelup-core            本仓库：共享核心（私有）
        │  fork + 平台 overlay
        ├── levelup-pc                x86 PC：Windows x64 / Linux x64（私有）
        ├── levelup-desktop          ARM Linux 掌机壳（原 levelup-linux-handheld，公开）
        │                            唯一 Gizlet 商店发布仓：Ports 版 + Gizlet 版
        └── levelup-android-tv        Android / Android TV（私有）
```

- `upstream` 指向 `John-L-CN/levelup-switch`，本仓库跟它同步共享代码更新。
- 三个平台壳仓是 core 的 fork，只追加平台打包、CI、发布与平台专属代码；同步方式是从本仓库 `merge`。
- 本仓库**不放**各平台的打包脚本、应用商店配置、发布清单与平台 CI。

## 目录

- `app/src/levelup/`：LevelUp 协议栈与 UI（共享核心主体）
- `app/src/` 其余：上游 Moonlight-Switch / Borealis 界面与流式骨架
- `resources/`：共享资源（字体、布局、游戏库、拼音表）
- `extern/`：上游子模块（borealis / moonlight-common-c / CImg / mdns / vcpkg）
- `tests/`：主机侧单测（协议/音频/解码策略/更新/搜索等）
- `scripts/`：共享构建与 borealis 补丁脚本、Switch 构建入口
- `CMakeLists.txt`：多平台根构建（平台选择由壳仓传入）

## 构建与测试

根 CMake 仍支持多平台目标，构建入口与依赖准备由各壳仓负责。主机侧单测（无需 Borealis/FFmpeg）：

```bash
bash scripts/host-tests.sh
```

`LEVELUP_VERSION` 在 configure 时可由壳仓用 `-DLEVELUP_VERSION=<版本>` 覆盖，默认值仅作回退。

## 许可

GPL-3.0，派生自 [`XITRIX/Moonlight-Switch`](https://github.com/XITRIX/Moonlight-Switch)，保留上游与 Borealis 的版权声明。完整许可见 `LICENSE`，原上游说明见 `docs/UPSTREAM_MOONLIGHT_README.md`。
