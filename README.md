# BB-Chromium (`com.octoooo.bb10browser`)

**中文** · [English](README.en.md) · [多语言贡献 / Translating](TRANSLATING.md)

BlackBerry 10 上的极简 **Chromium 120** 浏览器，采用 Via 风格极简界面，面向 BlackBerry Classic (Q20) / Q10 / Z 系列深度适配物理键盘、光学触控板、标准多媒体解码与下载管理。由 **[OctoLab（千手实验室）](https://octoooo.com)** 开源维护。

- **免编译下载**：
  - **GitHub Releases**：[Octo-o-o-o/BB-Chromium/releases](https://github.com/Octo-o-o-o/BB-Chromium/releases)
  - **国内高速镜像（Cloudflare R2）**：当前仍是 [bb10-browser.bar (v2.0.0.6)](https://bb10-downloads.octoooo.com/bbtools/bb10-browser.bar)。2.2.0 build 5 请从 GitHub Releases 下载。
  - **安装方式**：可通过 Sachesi、Darcy's BlackBerry Tools、`blackberry-deploy` 直接安装，或放入已安装 **[OctoBBTools](https://github.com/Octo-o-o-o/OctoBBTools)** 手机的 `downloads` 目录由工具箱校验 SHA-256 后离线一键安装。
- **许可协议**：[PolyForm Noncommercial License 1.0.0](LICENSE)（个人与非商业用途永久免费，商业用途须另行付费授权）

## 架构概览

- **原生壳层（BB10 Cascades QML + Qt 4.8 C++）**：[app/native/assets/main.qml](app/native/assets/main.qml)、[app/native/src/main.cpp](app/native/src/main.cpp)、[app/native/src/host.cpp](app/native/src/host.cpp)
- **Chromium 120 内核接入**：复用 Berry Browser V3 (build 114) 移植的 QNX ARMv7 `content_shell.exe`，通过 `LD_PRELOAD` 窗口嵌入垫片 [app/native/src/embed.c](app/native/src/embed.c) 挂载到 Cascades `ForeignWindowControl`
- **DevTools 协议客户端**：[app/native/src/devtools.cpp](app/native/src/devtools.cpp)（轻量 HTTP/1.1 + RFC 6455 WebSocket 分片解析与 64 MB 帧长保护），双通道分离页面控制与浏览器级下载事件监听
- **核心引擎与页面桥接**：[app/native/src/engine.cpp](app/native/src/engine.cpp) + 注入脚本 [app/native/assets/page.js](app/native/assets/page.js)
- **中文字体方案**：首次启动时在应用沙箱 `data/fonts` 中将系统 `MHeiM/MHeiB.GB18030_200910.ttf` 家族名重命名为 `sans-serif`（Regular/Bold），配合 `QNX_FONT_DIR` 实现原生 Skia/Blink 中文回退，不破坏网页图标字体与等宽代码字体

## 核心特性

### 极简浏览与硬件适配
- **Via 风格界面**：起始页快捷方式/常用书签、底栏后退 / 地址胶囊（HTTPS 锁标 + 刷新/停止）/ 前进 / 标签计数 / 工具箱菜单、4px 平滑加载进度条
- **多标签页管理**：新建、切换、长按关闭单个标签页、关闭全部标签页，支持 `target="_blank"` / `window.open` 新标签页打开与纯下载页自动回退（不重载原页面）
- **Q20 / Q10 硬件深度适配**：物理键盘与系统中文输入法接入网页输入框、起始页直接按键输入即搜索、光学触控板惯性滚动、实体返回键 / 菜单键映射
- **Via 工具箱**：百度 / 必应 / Google / 搜狗 / DuckDuckGo 搜索引擎切换、地址栏即时书签与历史联想、页内查找（计数+上下跳转）、即时夜间模式（CDP `Emulation.setAutoDarkModeOverride` + 深色界面）、手机版/电脑版切换、页面缩放（80%–150%）、无图省流模式、复制/系统分享网址、缓存/Cookie/历史清理、JS `alert`/`confirm`/`prompt` 原生弹窗、`mailto:`/`tel:`/`sms:` 协议调用系统应用
- **本浏览器订阅代理**：工具箱里有总开关。关闭、未选节点或选「直连」时，网页按原来的方式直连。打开后可以在「全局 / 代理 / 直连」之间切换：全局让本浏览器的 TCP 都走选中节点，代理按规则决定，直连全部不走代理。订阅里的多个节点可以点选。规则来自订阅，也可以在工具箱里改，并随时恢复订阅原文。支持原生 TCP AnyTLS（仅限订阅明确设置 `skip-cert-verify: true` 的节点，此模式无法验证服务端身份）以及 Shadowsocks AEAD（`aes-128-gcm`、`aes-256-gcm`、`chacha20-ietf-poly1305`，无插件）。规则支持 `DOMAIN`、`DOMAIN-SUFFIX`、`DOMAIN-KEYWORD`、`IP-CIDR`、`MATCH`；`DIRECT` 直连，`REJECT` 拒绝，其他策略名走当前选中的节点。不接管系统其他应用。

### 标准多媒体支持（经 Q20 实机验证）
- **静态与动态图片**：完整支持 PNG、JPEG、WebP、AVIF、BMP、ICO、SVG 以及动画 GIF、APNG、Animated WebP、Animated AVIF；遵循 W3C 自动播放策略（`document-user-activation-required`），支持现代网站静音 `<video autoplay loop muted playsinline>` 动图，并内置 `IntersectionObserver` 离屏自动暂停与后台切出省电保护（不劫持 `HTMLMediaElement.prototype.play`）
- **音频播放**：支持 WAV、MP3、AAC/M4A、Opus、Vorbis、FLAC 与 Web Audio API（`AudioManagerOpenAL`）
- **视频播放与全屏体验**：支持 H.264/MP4、VP8/VP9 WebM 与 MSE 流式播放；HTML5 视频全屏自动切换纯黑 92px 底部控制条（保持触控缩放坐标不偏移），支持实体返回键/按钮退出全屏，并支持一键调用 BB10 系统硬件播放器卡片（`sys.mediaplayer.previewer`）播放网络音视频直链
- **增强长按页面操作**：穿透透明遮罩层与开放 Shadow DOM，支持识别 `<img>`/`<picture>`/懒加载 `data-src`/CSS `background-image`/`<video>`/`<audio>` 及其封面 `poster`、超链接（含 `mailto:`/`tel:`/`sms:`），超大内嵌 `data:` 资源安全转存不卡顿

### 下载管理与原生文件上传
- **完整下载链路**：对接浏览器级 `Browser.setDownloadBehavior (allowAndName)`，文件保存至 `/accounts/1000/shared/downloads`；完整支持 `http(s)://`、同源凭证下载、跨域 `Network.loadNetworkResource`、RFC 6266/5987 `Content-Disposition` 中文文件名、UTF-8 按码点安全截断（≤185 字节）、`blob:` 下载与失效 `<img>` Canvas 抢救、`data:` URI 严格 RFC 3986 解码
- **下载管理界面**：节流差量更新不丢滚动与菜单焦点，支持点击打开（`bb.action.OPEN` → `bb.action.VIEW` 自动回退）、进度显示、取消、失败/取消后一键重试、复制链接、仅移除记录或连同磁盘文件删除
- **原生文件上传**：拦截网页 `<input type="file">`（含多选），调用 BB10 原生 `FilePicker` 卡片并通过 `DOM.setFileInputFiles` 回传文件

> 注：内置 Chromium 120 引擎受限于 QNX ARMv7 构建配置，不支持 AV1 (`av01`) 与 HEVC (`hvc1`) 视频解码，建议网页端使用 H.264/VP8/VP9 视频流。

## 从源码构建

### 1. 准备 Chromium 120 内核文件

由于 Chromium 120 内核二进制体积超过 100 MB，未直接提交到 Git 仓库。构建前请将 Berry Browser V3 (`3.0.2-build114`) BAR 包中的内核文件提取至 `app/native/engine/`，包含以下文件：

```text
app/native/engine/
├── content_shell.exe
├── content_shell.pak
├── icudtl.dat
├── libasound.so.2
├── libgcc_s.so.1
├── libm.so.2
├── libstdc++.so.6
├── root_store.certs
├── shell_resources.pak
├── snapshot_blob.bin
└── ui_resources_100_percent.pak
```

### 2. 运行单元测试

```powershell
node tests\address.test.js
node tests\page.test.js
```

### 3. 交叉编译并打包 BAR（需 Docker）

```powershell
python app\build_app.py
```

输出产物为 `dist\bb10-browser.bar`（`com.octoooo.bb10browser`）。

### 4. 部署到 BlackBerry 10 设备

通过 USB（开发模式）或 Wi-Fi 安装：

```powershell
$env:BB10_DEV_PASSWORD = '你的开发模式密码'
$env:BB10_NDK_HOST = 'C:\path\to\bb10-ndk-host'

# 自动检测 Windows 上所有已连接的 BB10 USB 设备（每台设备使用独立回环代理防冲突）
python tools\install_phones.py

# 或指定设备 IP（适用于单设备 / Wi-Fi / macOS / Linux）
python tools\install_phones.py --ip 169.254.0.1
```

## 许可协议与支持

本仓库原创代码、构建脚本、测试与文档采用 **[PolyForm Noncommercial License 1.0.0](LICENSE)（个人非商业免费 + 商业付费双轨授权）**：

- **个人与非商业用途完全免费**：个人自用、学习研究、爱好者之间免费交流修改，以及教育、学术、公益等非商业用途均免费开放。
- **商业用途须事先付费授权**：未经 OctoLab 事先书面付费授权，严禁用于任何商业或营利目的（包括但不限于付费代装/代调试、预装或捆绑出售二手黑莓设备、付费分发等）。如需商业授权，请联系 `octoooo@octoooo.com`。
- 第三方 Chromium 120 / Berry Browser 内核二进制组件仍遵循各自上游开源许可条款。

## 致谢

- 感谢 **Berry Browser (sw7ft)** 团队将 Chromium 120 (`content_shell`) 移植到 BlackBerry 10 / QNX ARMv7 平台
- 感谢 [`xiazy/blackberry10-toolchain`](https://github.com/xiazy/blackberry10-toolchain) 提供容器化 BB10 NDK 交叉编译工具链
- 配合 **[OctoBBTools（bbtools.octoooo.com）](https://bbtools.octoooo.com)** 使用，可一站式管理天气、地图、语音输入、Hub 邮箱、系统字体、通话录音、VoLTE 与 BB-Chromium 浏览器
