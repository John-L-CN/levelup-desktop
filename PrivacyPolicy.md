# LevelUP 隐私政策 / Privacy Policy

生效日期 / Effective date: 2026-12-15

## 中文

LevelUP（Gizlet 包 ID：`io.github.levelup.levelup`）是一款云游戏客户端。本政策说明 LevelUP 客户端如何处理与用户有关的信息。LevelUP 云游戏账号、游戏库、云端游戏实例和串流服务由 LevelUP 云游戏服务的提供方运营，相关服务端数据处理适用该服务提供方的隐私政策。

### 1. 客户端处理的信息

- **账号与登录**：使用“X → 扫码登录”时，客户端向云游戏服务申请登录二维码并轮询登录结果。登录成功后，客户端会在本机保存云游戏服务返回的会话凭据、用户 ID、昵称、绑定手机号（如账号资料返回）等信息，用于保持登录状态和显示账号信息。
- **设备标识与客户端信息**：首次运行时，客户端会随机生成一个 `deviceId`，并连同客户端版本、串流组件版本、平台等必要技术参数发送给云游戏服务，用于账号会话、实例调度和串流服务。该标识不是硬件序列号；清除应用数据后会重新生成。
- **游戏与串流**：客户端会向云游戏服务发送登录、游戏列表、游戏详情、搜索、收藏、最近游玩、启动或停止云端实例等请求；串流期间会把掌机的按键、摇杆等输入发送给云端游戏，并接收游戏画面和声音。连接过程中，云游戏服务还会处理 IP 地址、网络状况和会话相关信息。
- **在线更新**：检查更新或下载新版 `.gzl` 时，客户端会访问 GitHub、jsDelivr 以及 gh-proxy、ghproxy.net、ghfast.top 等镜像。这些服务会收到发起请求的 IP 地址和常规 HTTP 请求信息。更新包下载后保存在本机，并在安装前校验 SHA-256。
- **本地保存**：客户端在本机保存配置、登录凭据、账号资料、最近游戏、收藏、封面缓存、更新包和 `levelup.log` 诊断日志。诊断日志默认只保存在本机，客户端不会自动上传。
- **不主动收集的内容**：本客户端不读取通讯录、相册、精确位置、麦克风或与云游戏功能无关的文件，也不集成广告或第三方行为分析 SDK。

### 2. 信息共享与第三方

- **云游戏服务**：账号认证、游戏目录、云端实例和串流所必需的信息会发送给 LevelUP 云游戏服务，由其按自身隐私政策处理。
- **Gizlet OS / Gizlet Store**：通过 Gizlet Store 安装或更新时，应用的下载、安装和商店账号交互由 Gizlet 处理，适用 Gizlet 的隐私政策。启用 Gizlet 的设备备份或云同步时，应用数据可能随系统配置一起备份，该行为由 Gizlet 的系统功能和隐私政策管理。
- **更新下载服务**：GitHub、jsDelivr 和上述 GitHub 镜像会收到请求网络信息，以便分发更新清单和安装包。
- 本客户端自身不出售个人信息，也不接入广告或第三方行为分析服务。

### 3. 保存期限与删除

- **本地数据**：会保留在应用数据目录中，直到用户清除应用数据或卸载应用。退出登录会清除本机保存的会话凭据和账号资料；最近游戏、收藏、封面缓存和诊断日志可在清除应用数据或卸载时移除。
- **云端数据**：云游戏账号、游戏记录和云端实例相关数据的查询、更正或删除，请通过 LevelUP 云游戏服务的账号或客服渠道办理。

### 4. 安全

云游戏 API 连接使用 HTTPS，串流媒体通过 WebRTC 安全传输。客户端把登录凭据保存在应用自己的数据目录中，并依赖设备账号和系统权限隔离提供保护。请妥善保管设备；在共享设备上使用后，建议退出登录并清除应用数据。任何传输或存储方式都无法保证绝对安全。

### 5. 儿童

LevelUP 不面向 13 岁以下儿童，也不会主动收集儿童的个人信息。如果发现儿童在未经监护人同意的情况下向云游戏服务提供了个人信息，请通过下方联系方式告知，或同时联系云游戏服务提供方处理。

### 6. 政策更新

本政策可能随客户端功能或数据处理方式变化而更新。更新后的版本会修改本文件顶部的生效日期；涉及重大变化时，会在项目发布说明或应用内提示中说明。

### 7. 联系方式

与本客户端隐私实践有关的问题，请通过项目 GitHub Issues 提交：

<https://github.com/John-L-CN/levelup-desktop/issues>

请勿在公开 Issue 中填写密码、会话凭据、手机号或其他敏感信息。

---

## English

LevelUP (Gizlet package ID `io.github.levelup.levelup`) is a cloud-gaming client. This policy explains how the LevelUP client handles user information. The LevelUP cloud-gaming account, game library, cloud game instances and streaming service are operated by the provider of the LevelUP cloud-gaming service, and data processed by that service is subject to the provider's own privacy policy.

### 1. Information handled by the client

- **Account and sign-in** — When you choose “X → scan to sign in”, the client requests a sign-in QR code from the cloud-gaming service and polls for the result. Once sign-in succeeds, the client stores the session credentials, user ID, nickname and linked phone number (when returned by the account profile) returned by the cloud-gaming service on the device, to keep you signed in and display account information.
- **Device identifier and client information** — On first launch the client generates a random `deviceId` and sends it, together with necessary technical parameters such as the client version, streaming-component version and platform, to the cloud-gaming service for account sessions, instance scheduling and streaming. This identifier is not a hardware serial number and is regenerated after app data is cleared.
- **Games and streaming** — The client sends sign-in, game-list, game-detail, search, favourites, recent-play and start/stop-instance requests to the cloud-gaming service. During streaming it sends controller buttons and sticks to the cloud game and receives game video and audio. The service also processes the IP address, network conditions and session information needed for the connection.
- **Online updates** — To check for or download a new `.gzl`, the client contacts GitHub, jsDelivr and GitHub mirrors such as gh-proxy, ghproxy.net and ghfast.top. Those services receive the requesting IP address and ordinary HTTP request information. Downloaded packages are stored locally and their SHA-256 is verified before installation.
- **Local storage** — The client stores configuration, sign-in credentials, account profile, recent games, favourites, cover cache, update packages and the `levelup.log` diagnostic log on the device. The diagnostic log stays local by default and is not uploaded automatically by the client.
- **What the client does not actively collect** — The client does not read contacts, photos, precise location, the microphone or files unrelated to cloud gaming, and includes no advertising or third-party behavioural analytics SDKs.

### 2. Sharing and third parties

- **Cloud-gaming service** — Information needed for account authentication, the game catalogue, cloud instances and streaming is sent to the LevelUP cloud-gaming service and processed under its privacy policy.
- **Gizlet OS / Gizlet Store** — When you install or update through the Gizlet Store, Gizlet handles downloads, installation and Store-account interaction under Gizlet's privacy policy. If Gizlet device backup or cloud sync is enabled, app data may be included in a system backup under Gizlet's system features and privacy policy.
- **Update download services** — GitHub, jsDelivr and the mirrors listed above receive network request information to deliver update manifests and packages.
- The client itself does not sell personal information or include advertising or third-party behavioural analytics.

### 3. Retention and deletion

- **Local data** — Local data remains in the app data directory until app data is cleared or the app is uninstalled. Signing out clears locally stored session credentials and account profile; recent games, favourites, cover cache and diagnostic logs can be removed by clearing app data or uninstalling.
- **Cloud data** — To access, correct or delete cloud-gaming account, play-history or cloud-instance data, use the LevelUP cloud-gaming service's account or support channels.

### 4. Security

Cloud-gaming API connections use HTTPS, and streaming media is transported securely with WebRTC. The client keeps sign-in credentials in its own app data directory and relies on device-account and system-permission isolation for protection. Keep your device secure; on a shared device, sign out and clear app data after use. No method of transmission or storage is completely secure.

### 5. Children

LevelUP is not directed to children under 13 and does not knowingly collect personal information from children. If you believe a child has provided personal information to the cloud-gaming service without guardian consent, contact us below and the cloud-gaming service provider as appropriate.

### 6. Changes

This policy may change as client features or data handling change. Updates revise the effective date at the top of this file; material changes will be described in project release notes or an in-app notice.

### 7. Contact

For questions about this client's privacy practices, open an issue in the project's GitHub Issues:

<https://github.com/John-L-CN/levelup-desktop/issues>

Please do not include passwords, session credentials, phone numbers or other sensitive information in a public issue.
