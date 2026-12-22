# LevelUP Core — 开发约定

本仓库是 LevelUP 的共享核心，上游是 `John-L-CN/levelup-switch`（`upstream` remote）。
三个平台壳仓（`levelup-pc`、`levelup-desktop`、`levelup-android-tv`）以 fork + overlay 的方式消费本仓库。`levelup-desktop` 是公开的 Linux 掌机壳仓库，同时是唯一的 Gizlet 商店发布仓（原 `levelup-linux-handheld` 已归档，其 `main` 与 `levelup-desktop` 同历史，不再发布）。

## 边界

- 这里只放**所有平台共享**的代码、资源和构建逻辑：`app/` 共享源、`resources/`、`extern/` 子模块、`tests/`、公共 `CMakeLists.txt` 与共享脚本。
- 平台壳专属内容放各自壳仓：Android Gradle 工程与构建脚本、Windows/Linux 打包脚本、Gizlet 商店配置与产物、Ports 打包、各平台 CI/发布工作流与平台 README。
- 平台差异继续留在共享源码的 `#ifdef` 条件编译里；不要把某个平台的整段代码复制成独立分叉。
- 两个已移除的入口（`scripts/dev.sh`、`.github/workflows/*` 的平台工作流）由壳仓各自维护；不要在 core 里恢复 Gizlet/PC 打包脚本。

## 上游同步

- `git fetch upstream && git merge upstream/main`：把 Switch 上游的共享更新合进 core。
- 同步后必须跑 `bash scripts/host-tests.sh`，并至少在一个壳仓验证构建。
- 下游壳仓同步 core 时，冲突应只出现在壳仓自己改过的文件；**不要**修改 core 已占用的文件路径。

## 版本

- `LEVELUP_VERSION` 是默认回退值，壳仓 configure 时用 `-DLEVELUP_VERSION=<版本>` 覆盖。
- 应用内「关于」/更新用的版本号跟壳仓的发布 tag 走，不要把壳仓版本写回 core。

## 更新源

- Gizlet 客户端更新清单默认源指向 `John-L-CN/levelup-desktop`（Gizlet 商店条目按仓库 id 绑定，`levelup-desktop` 仓库内容已替换为 Linux 掌机壳；`app/src/levelup/updater.cpp` 的 `defaultGizletManifestUrls()`，单测 `tests/test_m9_updater.cpp` 有断言）。
- Switch 更新源仍指向 `John-L-CN/levelup-switch`。

## 测试

- `bash scripts/host-tests.sh` 必须通过（协议/音频/解码策略/更新/搜索 + borealis 补丁自测）。
- 共享行为改动要补/改 `tests/` 用例。

## 许可

- 所有新增文件保持 GPL-3.0 兼容；保留上游 Borealis / Moonlight-Switch 版权与 `LICENSE`。
- 不分发第三方游戏封面/商标素材，除非项目已有授权。
