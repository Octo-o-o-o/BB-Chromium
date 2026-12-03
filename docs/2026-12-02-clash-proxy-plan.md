# BB-Chromium Clash 订阅代理实施计划

> **For agentic workers:** 按任务顺序做。每项都有主机可运行的检查。不要提交 git，除非用户明确要求。

**Goal：** 在 BB-Chromium 里订阅 Clash，用选中的 Shadowsocks AEAD 节点转发这个浏览器的非回环 TCP。

**Architecture：** 纯 C++ 核心放在 `app/native/proxy/`，主机用 MSVC 测。Cascades 的 `ProxyController` 只负责订阅、开关和拉起 `bb10proxy`。`content_shell` 先通过 `--proxy-server=socks5://127.0.0.1:17890` 接入；真机 `--trace` 看不到 CONNECT 就停，不把失败当成节点故障。

**Tech Stack：** C++11、现有 Cascades / Qt 4.8、`ghcr.io/xiazy/blackberry10-toolchain@sha256:60ce49510a37ed92368cca010bbaabf97b12d209b9fab179e8491b266bb2578f`、本机 MSVC 2022 Build Tools。

## Global Constraints

- 规范以 `docs/2026-12-02-clash-proxy-design.md` 为准。
- 不引入 mihomo，不复制 OpenSSL 源码，不把 GPL 代码打进 BAR。
- `bb10proxy` 不继承 `content_shell` 的 `LD_PRELOAD` 和引擎目录 `LD_LIBRARY_PATH`。
- 不追加 `--proxy-bypass-list=<-loopback>`。
- 节点密码、订阅正文、完整订阅 URL、`proxy-runtime.json` 全文不进入日志、`statusText`、QML。
- 只绑定 `127.0.0.1:17890`。
- 父 CMake 只对 `bb10proxy` 设置 C++11，不 `add_subdirectory(proxy)`。
- 不改 `embed.c`、下载状态机和标签列表的清空行为。

---

### Task 1: 订阅解释

**Files:**

- Create: `app/native/proxy/yaml_subset.h`
- Create: `app/native/proxy/yaml_subset.cc`
- Create: `app/native/proxy/subscription.h`
- Create: `app/native/proxy/subscription.cc`
- Create: `app/native/proxy/test_proxy.cc`
- Create: `app/native/proxy/run_host_tests.py`

**Interfaces:**

- Consumes: 无
- Produces:
  - `bool parseYamlSubset(const std::string& input, YamlValue* out, YamlError* error)`
  - `bool interpretSubscription(const std::string& body, Subscription* out, YamlError* error)`
  - `ProxyNode` 字段：`name` `type` `server` `cipher` `password` `reason` `port` `supported`

- [ ] **Step 1:** 写会失败的主机测试，覆盖设计第 6 节：无引号数字密码、`abc#def`、select 组滤空后回退、锚点错误不含原文、base64、不可连接原因。
- [ ] **Step 2:** 运行 `python app/native/proxy/run_host_tests.py`，确认链接失败。
- [ ] **Step 3:** 实现解析器。
- [ ] **Step 4:** 同一命令退出码为 0。

### Task 2: 加密和 Shadowsocks 分块

**Files:** `crypto.h/.cc`、`shadowsocks.h/.cc`，测试加进 `test_proxy.cc`。

**Interfaces:**

- `bool deriveKey(const std::string& password, int keyLen, unsigned char* out)`
- `bool hkdfSha1(...)` 锁定设计第 8.3 节的 A.4 向量
- `bool aeadEncrypt / aeadDecrypt`，AAD 为空
- 分片喂入的往返，以及一份固定 salt 的独立密文

密码 `password` 的 AES-128 密钥必须是 `5f4dcc3b5aa765d61d8327deb882cf99`。

### Task 3: SOCKS5 字节

**Files:** `socks5.h/.cc`。

成功路径要断言回复 `05 00` 和 `05 00 00 01 00 00 00 00 00 00`。域名 `example.com:443` 送进 Shadowsocks 的地址块必须是 `03 0b 65 78 61 6d 70 6c 65 2e 63 6f 6d 01 bb`。

### Task 4: 运行配置、回环、QML 白名单

纯函数。拒绝相对路径、错误端口、回环和 IPv4 映射回环。白名单构造结果里不能有 `password`。

### Task 5: 子进程和打包

`sidecar_main.cc`：忽略 `SIGPIPE`，非阻塞 `connect`，`READY\n` 后 fflush，`--trace`，只听 `127.0.0.1:17890`。父 CMake 和 `bar-descriptor.xml` 按设计增加非入口 ELF。

### Task 6: 控制器和工具箱

`ProxyController`、`Engine` 钩子、`relaunchForNetwork()` 里的 `m_wanted = m_url`、Sheet 接入 `sheetOpen` 和 `closeAllSheets()`。等待 READY 不得阻塞 UI 线程。

### Task 7: 真机

先 `--trace`。没有 CONNECT 就停。有节点后再做出口地址对照。通过之前不改 README 的核心特性列表。
