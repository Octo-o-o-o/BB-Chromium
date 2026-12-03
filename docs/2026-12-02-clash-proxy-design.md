# BB-Chromium 内置 Clash 订阅代理

日期：2026-12-02  
状态：已按四份只读评审修订。实施计划见 `2026-12-02-clash-proxy-plan.md`  
产品位置：`bb10-browser-repair`。不使用 `bb10-clash` 作为运行载体。

评审：

- 协议：[协议正确性](0183f9a1-5b88-47cc-b216-84aa8f418ae3)
- 集成：[代码集成](fb84a8a0-48e1-4813-bd73-452a0a684d82)
- 平台：[BB10 平台](e98b1c89-9c2e-46a2-8e9f-404086d4c53e)
- 安全与范围：[安全与范围](5f8e53ca-c7ed-4830-a62c-4d373e94c92a)

## 1. 目标

在 BB-Chromium 工具箱里填写 Clash 订阅，选出一个 Shadowsocks AEAD 节点，让这个浏览器里的非回环 TCP 走该节点。代理是浏览器拉起的子进程，浏览器退出时一起退出。

第一期算完成，必须同时满足：

- 能拉取订阅并列出节点。不支持的节点可见、不可选，并有固定原因。
- 三种 AEAD 都能连：`aes-128-gcm`、`aes-256-gcm`、`chacha20-ietf-poly1305`。没有插件，没有额外传输。
- 打开后，网页 TCP 从选中节点出去。用同一站点的出口地址对照：开和关必须不同。只看到「网页能打开」不算通过。
- 关闭后恢复现在的直连。
- 节点密码、订阅正文、完整订阅 URL、运行配置全文不进入日志、`statusText` 和 QML 模型。

## 2. 不做

- 独立应用，或 BB10 后台长连服务。普通应用进后台会被停掉。
- mihomo / Clash 内核。上游没有 QNX 目标，也没有 BB10 构建记录。`XIAZY/go-qnx` 说明：进程在具名 Unix 套接字的 bind、删除名字或 `SCM_RIGHTS` 尚未返回时退出，会让 `io-pkt` 崩溃，整机网络要重启才恢复；这在 BB10 ARM 上复现过。外部杀掉 Go 进程不在它的保护范围内。再加上二进制体积，以及 GPL-3.0 不能和本仓库的 PolyForm Noncommercial 打进同一个 BAR。这不是「任何 Go 网络程序都会打垮 io-pkt」。
- TUN、系统 VPN、让别的应用走代理。
- 规则、GEOIP、测速、UDP、Hysteria、TUIC、VLESS、VMess、Shadowsocks 2022。
- 把协议写进 `content_shell` 或 `engine.cpp`。

## 3. 进程

```text
bb10browser
  ├─ ProxyController
  └─ Engine::launch() → content_shell.exe
        代理就绪时追加 --proxy-server=socks5://127.0.0.1:17890

bb10proxy          非入口 ELF，路径 app/native/bb10proxy
  只监听 127.0.0.1:17890
  SOCKS5 CONNECT → Shadowsocks AEAD TCP
```

`content_shell` 已有的 `LD_LIBRARY_PATH`（引擎目录在前）和 `LD_PRELOAD=libjianlanembed.so` 只属于内核。`bb10proxy` 使用父进程自己的环境，不设置 `LD_PRELOAD`，不把库路径指到 `engine/`。Chromium 自带的 `libstdc++.so.6` 不能给这个小程序用。

启动使用绝对路径 `QCoreApplication::applicationDirPath() + "/bb10proxy"`。工作目录可以是 `QDir::homePath()`。

父进程用管道读 stdout / stderr，不把子进程的标准流接到 `jianlan-engine.log`。成功绑定后向 stdout 写 `READY\n` 并 `fflush`。失败时向 stderr 写一行固定原因后以非 0 退出，这一行不含密码、URL、主机名和配置正文。

关掉开关、浏览器退出、或改回直连时，按现有 `stopProcess()` 的方式对 `bb10proxy` 先 `terminate` 再 `kill`，把 17890 让出来。

## 4. 内核参数和启动时序

代理打开且子进程已经 `READY` 时，在 `Engine::launch()` 里、`about:blank` 之前追加：

```text
--proxy-server=socks5://127.0.0.1:17890
```

不要加 `--proxy-bypass-list=<-loopback>`。这个记号会取消 Chromium 对回环地址的隐式直连。现有 `--disable-quic` 保留。

上游 Chromium 120 的 `content_shell` 并不读取 `--proxy-server`（那个开关在 Chrome 的 pref store 里）。本仓库的内核是 Berry 的 `content_shell.exe`，二进制不在树里，不能假定它已经接上这个开关。因此：

- 代码仍然传递这个参数。
- `bb10proxy --trace` 不读节点配置。它接受 SOCKS，向管道写一行 `CONNECT host port`（只有目标和端口），然后以「连接被拒绝」结束这条 SOCKS。
- 真机先用 `--trace` 打开一个 https 网页。管道里出现目标主机，才说明这颗内核能把 TCP 送进 SOCKS，随后才接真实节点。
- 若整页加载期间没有 `CONNECT`，停止把「网页打不开」当成节点故障。下一阶段另做只注入 `content_shell` 的 `connect()` 钩子，本设计不把钩子算进第一期完成标准。钩子未经验证前不加载，避免和 `--proxy-server` 叠成两层代理。

`Engine` 只增加 `setProxyLaunchHook` 和 `relaunchForNetwork()`。钩子在 `stopProcess()` 之前调用。

- 代理关，或本会话已经退回直连：立刻允许启动，不追加参数。
- 子进程已 `READY`：立刻允许启动，只追加上面那一个参数。
- 尚未 `READY`：先不许停内核。子进程就绪后，若有待打开的网址或内核本来就在跑，再 `relaunchForNetwork()`。用户只是在冷的起始页打开开关：不调用 `launch()`。
- 失败：开关收回关，已经在跑的内核保持原样。

`relaunchForNetwork()` 只用于「内核正在跑，而且代理参数已经确定」。非起始页时先执行现有 `restartEngine()` 里的 `m_wanted = m_url`，再 `stopProcess()` 和 `launch()`。不清空 `m_tabs`。不走 `m_restart` / `ensureStarted()`，因为起始页的 `m_wanted` 为空，那条路径不会把内核拉起来。

子进程意外退出：置会话级「已退回直连」。之后钩子必须返回空参数，直到用户再次打开开关。然后按直连重启正在跑的内核。不自动再拉起子进程。

`stopProcess()` 会把进行中的下载记成失败。代理开关若重启内核，会碰到同一条既有路径。不为代理去改下载状态机。

等待 `READY` 用异步定时器，上限 3 秒。不在 Cascades 主线程上 `waitForReadyRead`。

现有 `launch()` 打到 `jianlan-engine.log` 的那一行不含 argv。验收要看的那句由 `Engine::log()` 追加，固定为 `proxy-server=socks5://127.0.0.1:17890` 或 `proxy-server=off`。不打印配置、URL 和环境变量。日志实际路径是 `Engine::logPath()`：`/accounts/1000/shared/misc` 可写时在共享目录，这不是私有日志。

## 5. 组件

### 5.1 `app/native/proxy/`

C++11，无 Qt、无 Cascades、无 BB10 头文件。主机和设备编译同一份纯函数。`sidecar_main.cc` 只在设备目标编译。

| 文件 | 职责 |
| --- | --- |
| `yaml_subset.h/.cc` | 第 6 节的 YAML 子集 |
| `subscription.h/.cc` | 原文或 base64，产出有序列表 |
| `profile_json.h/.cc` | 运行配置的读写和校验 |
| `socks5.h/.cc` | SOCKS5 字节，不含套接字 |
| `shadowsocks.h/.cc` | SIP004 分块，不含套接字 |
| `crypto.h/.cc` | MD5、SHA1、HMAC、HKDF-SHA1、AES-GCM、ChaCha20-Poly1305 |
| `sidecar_main.cc` | 套接字循环 |
| `run_host_tests.py` | 用本机 MSVC 编译并运行 `test_proxy.cc` |

父工程 `CMakeLists.txt` 只增加 `add_executable(bb10proxy ...)`，链接 `socket`，只对这个目标设置 `CXX_STANDARD 11`。不要 `add_subdirectory(proxy)`，避免 `build_app.py` 用交叉编译器去编主机测试。不要改全局 C++ 标准。

`bar-descriptor.xml` 的 `Device-Debug` 增加非入口资源，对齐现有 `bb10browser` 那一行，不带 `entry="true"`：

```xml
<asset path="build/cmake/arm/o.le-v7-g/bb10proxy" type="Qnx/Elf">bb10proxy</asset>
```

主机工程是 `proxy/CMakeLists.txt` 或 `run_host_tests.py`。发现 `CMAKE_TOOLCHAIN_FILE` 或交叉编译时直接失败。Windows 不编译 `sidecar_main.cc`。

### 5.2 ProxyController

`app/native/src/proxycontroller.h/.cpp`。`main.cpp` 注入上下文属性 `proxy`。这个名字和现有 `host`、`engine` 不冲突。QML 里 Sheet 的 id 不要叫 `proxy`。

QML 模型 `nodes` 的每一项只拷贝这些键：`name`、`type`、`server`、`port`、`supported`、`reason`、`selected`。禁止把内部节点 map 原样放进 `QVariantList`。

`main.qml` 的工具箱在搜索引擎按钮前增加「代理」按钮，打开独立 Sheet。该 Sheet 必须加入 `sheetOpen`、`closeAllSheets()`，并在 `onClosed` 调用 `root.syncPageInput()`。否则 Q20 的返回键和键盘会穿到网页上。

### 5.3 工具箱文案

- 关：`代理：关`
- 开着且已选节点：`代理：` + 节点名
- 出错：`代理：不可用`

Sheet 顺序：开关、订阅地址、更新、一行 `statusText`、节点列表。

## 6. 订阅

拉取在 Cascades 进程里，用已有的 `QNetworkAccessManager`。不经过 `bb10proxy`。

- 只接受 `http` 和 `https`。`QUrl` 严格解析。用户信息必须为空。
- 拒绝主机：`localhost`（忽略大小写，允许结尾点）、`127.0.0.0/8`、`::1`、IPv4 映射的回环、`0.0.0.0`、`::`。
- 不跟随 3xx。Qt 4.8 默认也不跟随，代码里仍把 3xx 当成失败。
- 超时 20 秒。正文上限 2 MiB。节点数上限 300。
- `User-Agent`：`clash-meta/1.0`。不少面板靠 UA 决定返回 Clash YAML 还是分享链接。URL 本身已经带 `target=clash` 时保持原样。
- TLS 使用系统校验。

`statusText` 只用固定类别：地址无效、超时、证书失败、HTTP 非 2xx、正文过大、解析失败、没有可连接节点、未选择节点、端口被占用、代理进程退出。不拼接 `errorString()`、URL、响应头或正文。

正文解释：

1. 按 YAML 子集解析。读到 `proxies` 序列即成功。
2. 解析失败时，去掉空白做一次 base64（标准字母表和 URL-safe，可有填充），再解析。解码结果若是按行的 `ss://`，类别为「这是分享链接列表，不是 Clash YAML」，不把链接内容放进状态行。
3. YAML 成功但没有 `proxies`：不再尝试 base64，类别为没有节点。

YAML 子集：

- UTF-8。块映射、块序列、流映射、流序列。单引号、双引号、无引号标量。
- 无引号标量一律是字符串。`password: 123456` 的密码是 `123456`。只有端口字段再要求纯十进制，允许端口写成字符串 `"443"`。
- `#` 只有在行首，或前面有空白时，才是注释。`password: abc#def` 的密码是整段 `abc#def`。
- 不把 `yes` / `no` / `on` / `off` 当成布尔。
- 跳过文件开头的 `---`。
- 顶层只完整解析 `proxies` 和 `proxy-groups`。其他顶层值按缩进或括号整段跳过，因此 `rules` 里的锚点不会让已经读到的节点作废。
- 在正在解析的 `proxies` / `proxy-groups` 里遇到锚点、别名、`<<`、标签、`|` 或 `>` 字面块：失败。错误是 `第 N 行：` 加固定类别，不附该行原文。
- 也识别旧键名 `Proxy` 和 `Proxy Group`。

`proxies` 里 `name` 必须有，且整份订阅内唯一。缺名称或重名：整份失败，错误不含名称文本。缺 `type`、`server` 或合法端口的条目保留在列表里，原因是 `节点字段不完整`。

可连接当且仅当：

- `type` 忽略大小写后是 `ss`。
- `cipher` 忽略大小写后是三种 AEAD 之一。保存时写成小写规范名。
- `password` 非空。
- `plugin`、`obfs`、`protocol` 为空或没有。
- `network` 没有，或忽略大小写后是 `tcp`。

原因短句：`暂只支持 Shadowsocks`、`暂不支持插件`、`暂不支持这种加密`、`缺少密码`、`节点字段不完整`。

`proxy-groups`：取第一个 `type` 忽略大小写为 `select` 的组，按组内顺序挑选能对上节点的名字。跳过 `DIRECT`、`REJECT` 和对不上节点的名字。挑完是空的，就按 `proxies` 原始顺序展示全部。没有 select 组时同样展示全部。

解析不访问网络。

## 7. 存储

目录：`QDir::homePath() + "/bbchromium"`。不写到 `shared/`。不写进现有 `library.json`。

| 文件 | 内容 |
| --- | --- |
| `proxy-profile.json` | 订阅 URL、开关偏好、选中名字、节点（含密码）、更新时间 |
| `proxy-runtime.json` | 只含当前选中节点，给子进程读一次 |

写入对齐 authenticator：临时文件、`0600`、再替换。子进程只接受这个绝对路径，拒绝相对路径和 `..`。文件里的 `listen` 必须是 `127.0.0.1`，`port` 必须是 `17890`，否则拒绝启动。只创建 `AF_INET` 套接字。启动时读一次，之后不重读。

刷新后，选中名字还在且仍可连接就保持。否则清空选择；开关若为开，本次改回直连，类别是原来的节点不在订阅里。

## 8. 线路

### 8.1 套接字进程

同时进行的 CONNECT 最多 64 条。再来的以 SOCKS 拒绝，只影响这一条，不关代理。每条连接的待写数据上限 64 KiB，超出就关这条。空闲 90 秒没有任何字节就关这条。

进程开头忽略 `SIGPIPE`。写失败只关这一条连接。

套接字从 accept 到关闭保持非阻塞。连节点时 `connect` 得到 `EINPROGRESS` 后用 `poll` 等可写，再用 `SO_ERROR` 判断。`poll` 返回 `EINTR` 就重试。不用 `alarm`。节点在写出 `READY` 之前解析一次；`getaddrinfo` 的结果逐个尝试。任一结果是回环、未指定地址或 IPv4 映射回环，整次启动失败。解析失败的 stderr 不写主机名。

QNX 6.5 的 `poll` 曾被记录为会丢就绪；BB10 上没有这份复现记录。真机要看多条连接同时传输时没有一条永久停住。若复现，循环改成 `ionotify`，不在第一期事先改写。

### 8.2 SOCKS5

无认证 CONNECT。

- 方法协商成功回复 `05 00`。没有 `00` 时回复 `05 FF` 并关闭。
- 问候和请求可能在同一次读取里。吃掉问候后，剩下的字节继续当请求解析。
- 连上节点并写完 salt 和首块地址之后，立刻回复 `05 00 00 01 00 00 00 00 00 00`。不要等网页服务器先吐数据。
- 命令不是 CONNECT：回复完整失败，`REP=0x07`，然后关闭。
- 拒绝的目标：`127.0.0.0/8`、`::1`、IPv4 映射的 `127.0.0.0/8`、`0.0.0.0`、`::`、忽略大小写并可带结尾点的 `localhost`。`REP=0x02`。不要因为端口是 17890 就拒绝任意地址。
- 域名原样放进 Shadowsocks，子进程不解析网页目标。IPv4 / IPv6 目标按 IP 类型放进 Shadowsocks。Chromium 若已经在本地解析，IP 类型也必须能转发。

`socks5.cc` 用夹具测这些字节，不依赖真实网络。

### 8.3 Shadowsocks AEAD TCP

密钥是 `EVP_BytesToKey(MD5, salt=NULL, count=1)`。`D0` 为空，`Di = MD5(D(i-1) || password 的 UTF-8 字节)`，不含结尾 NUL。只取密钥那么多字节。函数另外写出的 IV 不进入主密钥，也不当 nonce。

密码 `password` 的已知答案：

- `aes-128-gcm`：`5f4dcc3b5aa765d61d8327deb882cf99`
- `aes-256-gcm` 和 `chacha20-ietf-poly1305`：`5f4dcc3b5aa765d61d8327deb882cf992b95990a9151374abd8ff8c5a7a0fe08`

| cipher | 密钥 | salt | nonce | tag |
| --- | --- | --- | --- | --- |
| aes-128-gcm | 16 | 16 | 12 | 16 |
| aes-256-gcm | 32 | 32 | 12 | 16 |
| chacha20-ietf-poly1305 | 32 | 32 | 12 | 16 |

一次连接：随机 salt，HKDF-SHA1 子密钥，info 是 9 字节 `ss-subkey`，不含 NUL。之后每块是 `AEAD(2 字节大端长度) || tag || AEAD(载荷) || tag`，AAD 为空。块载荷最大 `0x3FFF`。长度为 0 的块合法，只推进 nonce。nonce 是 12 字节小端计数器，长度和载荷各加一。收发各用自己的 salt，计数器各自从 0 开始。

请求明文的第一条是目标地址，不含 SOCKS 的 VER、CMD、RSV。域名必须带长度字节。`example.com:443` 是：

```text
03 0b 65 78 61 6d 70 6c 65 2e 63 6f 6d 01 bb
```

IPv4 是 `01` 加 4 字节，IPv6 是 `04` 加 16 字节。块边界可以落在地址和应用数据中间；实现可以把地址单独放在第一块。响应方向没有地址头，解密字节原样写回浏览器。

HKDF-SHA1 锁定 RFC 5869 A.4，不是 A.1 的 SHA-256 向量：

- IKM：`0b` 重复 11 次
- salt：`000102030405060708090a0b0c`
- info：`f0f1f2f3f4f5f6f7f8f9`
- L = 42
- PRK：`9b6c18c432a7bf8f0e71c8eb88f4b30baa2ba243`
- OKM：`085a01ea1b10f36933068b56efa5ad81a4f14b822f5b091568a9cdd4f155fda2c22e422478d305f3f896`

另外用固定 salt、固定明文，对照一份独立实现写出的密文。只做「自己加密再自己解密」不够，因为两边可以一起错。

加密放在 `crypto.cc`。不调用 BB10 的 `libcrypto`，不复制 OpenSSL 源码。设备和主机用同一份实现。

## 9. 错误

| 情况 | 行为 |
| --- | --- |
| 订阅 URL 非法或指向回环 | 不发请求，固定类别 |
| 超时、证书、非 2xx、过大、解析失败 | 保留上一份节点，固定类别 |
| 没有可连接节点或未选择就打开 | 开关保持关 |
| 子进程 3 秒内没有 READY，或端口被占用 | 开关收回关。不改绑到 `0.0.0.0` |
| 子进程中途退出 | 本次直连，不自动重启子进程 |
| 单条网页连接失败 | 只关这一条 |

## 10. 测试

主机测试不需要手机和 Docker。必须覆盖第 6、7、8.2、8.3 节的纯函数，包括：分片喂入 AEAD、QML 键集合的构造函数（不把密码键放进去）、运行配置拒绝错误端口和相对路径、回环地址判断、错误串不含夹具密码和 URL。

真机在主机测试通过之后做：

1. 开关关闭，https 网页与现在一致。
2. `--trace` 时管道出现目标主机。没有则停在这里，不接真实节点。
3. 有真实节点时，开和关访问同一个出口地址回显，结果不同。
4. 关闭开关后恢复直连。
5. 杀掉子进程后出现「代理进程已退出，已改回直连」，且不会自己拉起。浏览器进程退出后 `bb10proxy` 不在。
6. 共享日志里搜不到夹具密码、订阅 token、`proxy-runtime.json` 正文。
7. 冷启动偏好为开但子进程失败时，开关回到关。

功能未通过第 3 步之前，不写入 `README.md` 的核心特性。进包时 `buildId` 从 6 改为 7，`versionNumber` 仍是 `2.0.0`。

## 11. 文件

新增：本文、实施计划、`app/native/proxy/`、`proxycontroller.h/.cpp`。

修改：`CMakeLists.txt`、`bar-descriptor.xml`、`main.cpp`、`engine.h`、`engine.cpp`、`main.qml`。

不修改：`embed.c`、下载和标签逻辑、`content_shell` 的 `LD_PRELOAD` 块。

## 12. 实施顺序

1. YAML 子集、订阅解释、主机测试。
2. 密钥派生、HKDF、三种 AEAD、固定密文夹具、分片往返。
3. SOCKS5 字节夹具，含成功应答和域名长度。
4. 运行配置校验、回环判断、QML 白名单构造。这些都是纯函数。
5. 子进程套接字循环、BAR 打包、`--trace`。
6. `ProxyController`、`Engine` 钩子、工具箱 Sheet。
7. 真机按第 10 节验收。`--trace` 没有 CONNECT 时，不继续装真实节点。
