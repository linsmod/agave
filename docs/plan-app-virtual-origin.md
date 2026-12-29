# 计划：app_host 应用虚拟源（web origin）与 dyTest 适配

> 最后核对：2026-12-29。状态：**已完成实施（M10，2026-12-29）**。实施记录见文末 §9。
> 相关：[arch-app-host-api.md](arch-app-host-api.md)、[plan-app-host-api.md](plan-app-host-api.md)、[dev-app-host-new-app.md](dev-app-host-new-app.md)。
> 背景：Android 版 dyTest 用 `WebViewAssetLoader` 把页面挂在 `https://appassets.androidplatform.net`，页面同源、内部 `/api/*` 由原生拦截；PC 最小闭环目前是 `file://` + `127.0.0.1:17901` 环回服务 + `pc-bridge.js` shim，是过渡方案。

## 1. 结论

**在 app_host 引入通用的「应用虚拟源 / app web origin」能力，页面统一从应用内 HTTPS 源加载；不新增自定义 scheme，不让页面停留在 `file://` 或环回端口。**

- 页面源固定为 **`https://appassets.agave.invalid`**（RFC 2606 保留 `.invalid`，公网永不解析；请求由引擎在出网前拦截，不会产生 DNS/连接）。
- manifest 声明 `web.root`（静态资源根，例如 `web`）后启用；窗口入口 `window.entry` 仍按应用包根相对路径书写（如 `web/index.html`），映射到虚拟源 `/index.html`。
- 静态文件由 app_host 直接返回；未命中静态文件的请求交给 App Realm 的路由处理器（`host.web.route('/api/*', fn)`），与 Android `shouldInterceptRequest` 同构。
- 页面因此获得正常的 `https` same-origin 语义：相对 URL、`fetch`/XHR、iframe、`localStorage`、`postMessage`、CORS 都按浏览器规则工作；不再需要环回端口、CORS `*` 和 `pc-bridge.js` 改写。
- dyTest 电脑版适配后：`main.js` 不再起 `node:http`，`web/` 下的页面直接用 `/api/*`；最小闭环与后续从 Android 移植的多页面统一走虚拟源。

**为什么不是 `app://` 自定义 scheme，也不是放宽 `http://127.0.0.1`：**

| 方案 | 问题 |
|---|---|
| 新增 `app://` 自定义 scheme | 引擎需要额外给自定义 scheme 补安全上下文、同源/存储隔离、相对 URL、fetch/CORS 语义；否则页面行为与浏览器不一致，长期成本高 |
| 放行 `http://127.0.0.1:<port>` | 需要端口协商、占用本机端口、防火墙/代理差异、所有响应要手工 CORS；不同应用/页面共享环回命名空间 |
| `https://appassets.agave.invalid` + 请求拦截 | `https` 是引擎既有的一等 scheme，导航策略、来源计算、存储键、CORS 可直接复用；只加一个通用请求拦截钩子 |

## 2. 现状基线（2026-12-29）

- 导航与入口：`examples/app_host/main.cpp` 的 `isUrlInsideAppRoot()`（约 L304）只放行 `file:///` 包根与 `about:blank`；`onNewStyleBeforeNavigate()`（约 L1511）拒绝其他顶层导航；`createHostWindow()`（约 L3854–3908）把 `window.entry` 转成 `file:///` 后 `agave_webview_navigate()`；`window.loadURL`（约 L3981–4012）只接受 `http(s)://`/`file://`。
- 引擎内部协议能力：
  - `src/webcore/loader/PageScheme.{h,cpp}` 只被 `MainResourceLoader::load()`（约 L406）调用，**仅覆盖主文档**，不覆盖脚本/样式/图片/fetch/XHR；
  - `src/webview/SchemeExtension.cpp` 的 `scheduleScheme()` 只把顶层导航交给宿主回调后直接返回，不负责响应数据，也不覆盖子资源；
  - `src/webcore/platform/network/native/ResourceHandleManagerNet.cpp` 的 `ResourceHandleManager::add()`（约 L282–380）是 `data:` / `file:` 与所有子资源/fetch/XHR 的统一入口，命中本地处理后经 `CachedDelivery`/定时器异步交付；其余请求才交给 `Net::Request`（WinHTTP）。
  - 对应 curl 后端在 `src/webcore/platform/network/curl/ResourceHandleCurl.cpp` / `ResourceHandleManagerCurl.cpp`。
- app_host App Realm：`examples/app_host/runtime/host/host.js` 走异步 broker 信封；`main.cpp` 在 UI 线程 `pumpApp()` 驱动 App Realm，引擎在独立线程运行。跨线程请求必须用队列/异步应答，不能在引擎线程直接执行 JS。
- 当前环境是 `local` 渲染后端（`AgaveWebView` 默认、`AGB_VIEW_BACKEND=local`），engine 与 App Realm 在同一进程；`process` 后端在独立 `agave_render_host.exe` 中运行页面。

## 3. 目标与非目标

**目标**

- 页面主文档、静态子资源（JS/CSS/图片/字体/音视频直链）、`fetch`/XHR、iframe 对虚拟源的请求都由同一拦截层返回。
- 静态文件与动态路由共用同一个源：`https://appassets.agave.invalid/<web.root 相对路径>`。
- 顶层导航只允许虚拟源（或旧模式 `file://` 包根）与 `about:blank`；外部顶层导航仍拒绝并记日志。
- 虚拟源没有真实网络出口；未命中静态文件且没有路由时返回 404，不回落公网。
- 旧应用（manifest 无 `web` 字段）继续走原有 `file://` 行为，全部既有 app_host 测试不回归。
- dyTest 最小闭环改接虚拟源，移除环回 HTTP 与页面 shim，验收脚本继续给出可复核结果。

**非目标（首期不做）**

- 不实现 MSE/HLS（另见 [plan-media-hls.md](plan-media-hls.md)）；不通过虚拟源流式传输大媒体文件（v1 响应整包缓冲，见 §4.5）。
- 不做 `process` 渲染后端支持（M10 先在 `local` 后端落地；配置 `web` 且后端非 local 时启动明确报错，不静默降级，后续另立 M10.x 补 IPC）。
- 不做多应用共享同一宿主进程的多租户隔离；一个 app_host 进程仍只服务一个 manifest 应用（存储目录已按 app id 隔离）。
- 不做 Service Worker 缓存/离线清单、自定义端口/自定义协议、HTTP 明文源。

## 4. 设计

### 4.1 引擎层：通用源请求拦截钩子（不是应用特例）

在引擎增加一层「虚拟源处理器」注册表，按**源（scheme + host + port）**匹配，与 app_host、dyTest 业务无关：

- 匹配到已注册虚拟源且请求 URL 属于该源的任意资源（主文档/子资源/fetch/XHR/iframe/worker）时，在创建 `Net::Request` 之前交给宿主处理器；命中后**不发网络请求**。
- 未命中注册源继续走原网络栈；`data:` / `file:` 等既有路径不变。
- 与 `PageScheme` 的区别：`PageScheme` 只解决主文档替换（`agave://` 内部页），本钩子在 `ResourceHandle` 启动/`ResourceHandleManager` 入口处覆盖全部资源请求，两者不合并、不互相替换。
- 后端落点：Windows `native`（WinHTTP）与 `curl` 后端共用同一个拦截模块与新 C ABI；先在 `native` 落地并补夹具，curl 侧按同一入口接入，避免写成 WinHTTP 特例。

**公共接口（拟命名，待确认）**：在 `include/agave_webview.h` 增加（工作名）：

```c
typedef struct AgaveOriginRequest AgaveOriginRequest;   /* id, method, url, headers, body */
typedef struct AgaveOriginResponse AgaveOriginResponse; /* status, headers, body bytes */

/* handler 在引擎线程调用；返回 0=不处理回落网络，1=已同步写入 response，
 * 2=异步挂起（之后由 agave_webview_complete_origin 回填响应）。 */
typedef int (*AgaveOriginHandler)(const AgaveOriginRequest* req,
                                  AgaveOriginResponse* syncResp, void* user);

AGW_API int  agave_webview_register_origin(const char* origin,
                                           AgaveOriginHandler handler, void* user);
AGW_API void agave_webview_unregister_origin(const char* origin);
AGW_API int  agave_webview_complete_origin(uint64_t requestId,
                                           const AgaveOriginResponse* resp);
```

- `origin` 形如 `https://appassets.agave.invalid`，必须 scheme 为 `https`、host 以 `.invalid` 结尾（引擎侧校验，避免把真实公网域名误当成本地源）。
- 回调只做拷贝/分发，不在引擎线程调用 App Realm JS。异步请求由 app_host 持有 `requestId`，经 UI 线程处理后调用 `complete_origin`；`complete_origin` 线程安全，只写入待交付表，由引擎定时器（复用 `CachedDelivery` 的异步交付路径）送达 `ResourceHandle`。
- 取消/生命周期：handle 取消或页面销毁时丢弃对应挂起项；完成回调返回后不可重复使用同一 `requestId`。超时由宿主路由层先返回 504（默认 30s），引擎侧只做兜底清理。
- 同步 XHR：`ResourceHandle::loadResourceSynchronously` 在引擎线程自旋 `pumpOnce()`，宿主在另一线程处理并回填；`pumpOnce()` 必须能看到并交付虚拟源响应（纳入验收）。
- 观察点：`ResourceHandle::start()`（`native/ResourceHandleNet.cpp`、`curl/ResourceHandleCurl.cpp`）或 `ResourceHandleManager::add()` 入口处匹配；新增独立源注册表模块（建议 `src/webcore/loader/VirtualOrigin.{h,cpp}`），`AgaveWebView.c` 在创建视图前转发注册。

### 4.2 app_host 层：manifest 与静态资源根

manifest 新增可选 `web` 对象：

```json
{
  "web": { "root": "web" },
  "window": { "entry": "web/index.html" },
  "capabilities": { "web": ["route"], "...": "..." }
}
```

- `web.root`：应用包根内相对目录（校验规则复用 `normalizeRelativeEntry`，拒绝绝对路径/`..`/盘符）；只有该目录下的文件可被虚拟源静态读取，`main.js`、`native/*.node`、`assets/tvboxo.db` 等目录外文件一律不可访问。
- `window.entry` / `host.window.open({entry})`：保持包根相对路径；启用 `web` 时必须落在 `web.root` 内，URL 映射为 `https://appassets.agave.invalid/<entry 去掉 web.root/ 后的相对路径>`（上例为 `/index.html`）。`host.window.open({entry})` 同规则。
- 无 `web` 字段的应用保持今天的 `file:///` 入口与导航边界，不改语义。
- 起始页加载：`createHostWindow()` 不再调用 `fileUrlFromPath()`，改为构造虚拟源 URL；`window.loadURL`/`window.loadFile` 在 `web` 模式下只接受同源 URL 或 `web.root` 内相对 entry。
- 启动时把 `<appDir>/<web.root>` 的规范化绝对路径、虚拟源 origin 传入 app_host 的静态服务函数；同时向引擎注册 `https://appassets.agave.invalid` 的源处理器。

**静态文件返回规则**

- 仅 `GET`/`HEAD`；查询串不参与文件路径匹配。
- 路径按 URL 百分号解码后规范化：拒绝 `..`、反斜杠、NUL、盘符/冒号、ADS；规范化后必须仍在 `web.root` 内（大小写不敏感、解析重解析点/junction，沿用 M9.1 的路径校验思路）。目录不列目录，仅允许目录映射到其下 `index.html`（或按明确配置）。
- 复用引擎现有 MIME 表（`mimeForLocalFile` 同类映射），至少覆盖 `.html/.css/.js/.mjs/.json/.svg/.png/.jpg/.jpeg/.gif/.webp/.ico/.woff/.woff2/.ttf/.mp4/.webm/.m3u8`；响应带 `Content-Type`、`Content-Length`、`Cache-Control: no-cache`（开发期）；`HEAD` 不返回 body。
- 静态文件未命中 → 交给 App Realm 的 `host.web` 路由；没有匹配路由或路由未返回 → 404 纯文本。处理器出错/超时 → 500/504 纯文本，错误细节只写 `host.log`，不回显堆栈。

### 4.3 app_host 层：`host.web` 路由 API

仅 App Realm 投影（View 仍只有现有 `host`，不额外暴露路由注册），通过既有 broker 异步信封调用；页面只使用标准 `fetch`/XHR。

拟契约（工作名）：

```js
// main.js（App Realm）
const off = host.web.route('/api/*', async (req) => {
  // req: { method, url, path, query, headers, body }   // body 为 Buffer（无 body 时为空 Buffer）
  return {
    status: 200,
    headers: { 'Content-Type': 'application/json; charset=utf-8' },
    body: JSON.stringify({ ok: true })
  };
});
```

- `host.web.origin`：只读字符串，返回 `https://appassets.agave.invalid`（App Realm 与 View 都可读，便于日志/测试；View 也可直接从 `location.origin` 取）。
- `host.web.route(pattern, handler)`：仅 App Realm；`pattern` 为精确路径（`/api/ping`）或以 `/*` 结尾的前缀（`/api/*`）；返回退订函数（调用后移除）。同一路径重复注册返回 `E_BUSY`；非法 pattern/非函数 handler 返回 `E_BAD_ARG`；未声明 `capabilities.web` 返回 `E_CAPABILITY`。匹配规则：精确优先，其次最长前缀。
- 优先级：**静态文件优先，未命中的请求才进入路由表**（静态资源不依赖 App Realm 是否繁忙；要动态的路径不要与 `web.root` 内文件重名）。
- `req` 字段：`method`（大写）、`url`（完整 URL）、`path`（解码后 pathname）、`query`（对象，重复键取最后一个或数组——首期取最后一个，和 dyTest 现有解析一致）、`headers`（小写名对象）、`body`（Buffer，仅当有请求体，避免把大文件上传进 JSON 信封；首期请求体上限 1 MiB，超过 413）。
- 返回值：`{ status?, headers?, body? }`；`status` 默认 200（1xx/204/3xx 不支持重定向到外部，按原 status 交付但不跟随）；`body` 支持 `string`（UTF-8）或 `Uint8Array`/`Buffer`（base64 过 broker，仅用于小块二进制；静态资源不走此路）；`headers` 补默认 `Content-Type: text/plain; charset=utf-8`，`Content-Length` 由侧端按实际 body 计算。
- 异步与并发：一个路由 Promise 挂起不阻塞其他请求；每个请求独立 id；页面导航/取消时丢弃挂起响应；默认超时 30s（可后续按应用配置），超时返回 504。
- 错误：handler 抛异常 → 500，`host.log.error` 记录一条；`host.app.quit` 开始后拒绝新请求并按退出流程收尾。
- 实现落点：`host.js` 维护路由表并在收到主进程转发的请求事件时执行 handler、用 broker 信封回 `webResp`；`main.cpp` 的静态服务在引擎回调线程完成，动态请求入 UI 线程队列，响应经 `agave_webview_complete_origin` 回填。不新增 Node HTTP 服务，不使用端口。

### 4.4 导航、来源与安全边界

- 顶层导航白名单由 `isUrlInsideAppRoot()` 扩展为 `isAppViewUrlAllowed()`：
  - 启用 `web`：允许 `about:blank` 与 `https://appassets.agave.invalid/...` 同源 URL；`file://` 不再允许；外部 `http(s)` 顶层导航仍拒绝、不发请求、记 `[nav] rejected` 日志（外链继续走 `host.shell.openExternal`）。
  - 未启用 `web`：维持现有 `file:///` 包根 + `about:blank`。
- 子资源/网络请求：虚拟源请求在引擎出网前拦截；其他公网 https/http 子资源仍走网络栈，按页面的跨源规则处理（`<img>`/`<script>` 正常加载，跨源 `fetch` 受既有 CORS 约束）。`host.shell.openExternal` 行为不变。
- `window.open` / `target=_blank`：沿用现行弹窗裁决（默认无 `host`、不继承父能力）；`host.window.open({entry})` 在 `web` 模式下按 §4.2 映射到同源 URL，并继续遵守子集能力规则。
- 来源/存储：页面 `location.origin` 应为 `https://appassets.agave.invalid`；`localStorage` 按源持久化，同源多页面共享（验收夹具必须验证跨 `location.href` 仍读到 `dy_play_history` 等键）。不把 `web.root` 目录外文件纳入静态根，不通过虚拟源暴露 `app.manifest.json`、`main.js`、native addon、`assets/` 数据库。
- 资源路径安全：任何越界尝试（`..`、`%2e%2e`、`..\\`、双编码、NUL、绝对路径、重解析点）都返回 404/400 且记录 warn；不能回落到网络或应用根目录外。

### 4.5 响应大小与性能

- 静态文件直接由 app_host 在引擎回调路径读取并交付（大文件可按上限），避免所有资源走 App Realm JS；首期整包进内存，单响应上限 64 MiB，超过返回 413/500 并记日志；大媒体流走引擎媒体层，不在虚拟源里走代理。
- 路由响应经 broker JSON 信封，首期适合 JSON/文本/小图标；超 1 MiB 请求体或 8 MiB 动态响应建议显式报错，后续如需大二进制响应再开共享内存/blob 通道。
- 并发：引擎可同时挂起多个请求；app_host 按 requestId 关联，不依赖请求顺序；日志记录 `[web] GET /api/search 200 (12ms)` 级别摘要，不打请求体/敏感参数。

## 5. dyTest 电脑版适配

**改动面**

1. `pc/app.manifest.json`：新增 `"web": { "root": "web" }`，`capabilities` 增加 `"web": ["route"]`；`window.entry` 保持 `web/index.html`，id/窗口尺寸不变。
2. `pc/main.js`：
   - 删除 `node:http`、`127.0.0.1:17901`、CORS 逻辑、`server` 状态；
   - 保留 `host.paths.app()/data()`、首启复制 `assets/tvboxo.db`、`host.native.load('native/dysearch.node')`；
   - 用 `host.web.route` 注册现有接口：`/api/ping`、`/api/stats`、`/api/search`、`/api/quit`，返回同样的 JSON 结构与 `Content-Type: application/json; charset=utf-8`；`/api/quit` 先返回 200 再延时调用 `host.app.quit()`（或页面收到响应后自行关闭）；
   - 启动报告 `pc-demo-main` 改记 `origin: host.web.origin`（不再报 `port`）。
3. `pc/web/`：
   - `index.html` 删除 `<script src="pc-bridge.js">`，`fetch('/api/...')` 原样保留；测试模式下 `pc-demo-view` 报告不再含 `bridgeBase`，改记 `origin: location.origin`；
   - 删除 `web/pc-bridge.js`；
   - 后续移植 Android 页面时，将 `search.html`、`search_results.html`、`play_feed.html`、`player.html`、`history.html`、`settings.html`、`plugin_settings.html`、`zip_sources.html`、`hls.min.js` 等按 Android assets 根结构放进 `pc/web/`；页面里的 `/xxx.html`、`/api/*`、`/mediaUrl`、`/probe` 路径保持不变（同源根即 `web.root`）。
4. `pc/tools/run_demo.ps1`：
   - 仍以临时应用包启动 `agave_app.exe`，页面测试模式经 `host.__test.report('pc-demo-view', ...)` 上报；
   - 校验项新增：`location.origin === 'https://appassets.agave.invalid'`、没有 `pc-bridge` 全局、`/api/ping`/stats/search 通过同源 fetch 正常、`/api/quit` 后进程 exit 0；保留数据库复制/字节数/SQLite 版本/搜索首条等原有断言；
   - 运行目录仍按 `run_demo` 处理 Low 完整性标签与 `AGAVE_HOST_PATHS_ROOT`。
5. `pc/README.md` 与 dyTest 文档：
   - 更新 `docs/PC端页面承载与桥接契约.md`：页面承载由 `file:// + 环回 17901 + shim` 改为 `https://appassets.agave.invalid` 虚拟源；41 个 AndroidBridge 方法映射中与 `/api/*` 相关部分改为 `host.web.route` 或保留按后续迁移；
   - 更新 `docs/PC端实现总览与决策记录.md` 的决策表/实测事实，移除“页面只能留 file://”的旧约束，记录 M10 验收数据；
   - 更新 `docs/PC端爬虫与网络层.md`、`PC端播放器与媒体链路.md` 中涉及环回代理/`/mediaUrl`/`/probe` 的承载方式。

**dyTest 侧不迁入框架的业务**：SQLite/FTS5 查询、源管理、爬虫、`/mediaUrl`/`/probe` 业务逻辑、播放器 UI、页面文案仍全部留在 dyTest 的 `main.js`/`web/`/native addon；agave 只提供虚拟源、静态托管与路由协议。

## 6. 阶段与验收（M10）

| 阶段 | 内容 | 验收 |
|---|---|---|
| M10.0 | 本文档落盘并登记 README；待确认项拍板 | 文档索引更新；命名/契约确认 |
| M10.1 | 引擎虚拟源拦截模块 + `agave_webview_register_origin/complete_origin`；`native` 后端接入，`curl` 同入口；资源级夹具 | 夹具页从 `https://appassets.agave.invalid/` 加载；`location.origin` 正确；CSS/脚本/图片/iframe/fetch/XHR/同步 XHR 全部命中本地内容；未注册 origin 仍走网络且不拦截；取消/超时无泄漏 |
| M10.2 | app_host manifest `web`、静态托管（MIME/越界/404/HEAD）、导航白名单与窗口入口映射、`host.web` 路由（broker 异步、错误码、能力校验） | `run_app_host_api_tests.ps1` 新增夹具通过，原有 145 项不回归；无 `web` 的旧 app 仍走 `file://` |
| M10.3 | dyTest `pc/` 适配：manifest/main.js/index.html 移除环回与 shim，重写 `run_demo.ps1`；同步 dyTest 文档 | `run_demo.ps1` 输出 `DYTEST-PC-DEMO=PASS`；窗口源正确、搜索/统计/首启复制/退出全通过；`E:\dytest_INSTALLED` 可运行 |
| M10.4 | 全量回归与发布验证 | `run_app_host_api_tests.ps1` 全绿；重新构建并部署 `E:\dytest_INSTALLED`；实际启动人工/探针复核 |

### 6.1 新增夹具用例（M10.1/M10.2）

- `native-m10-web-origin`：`web.root` 页面由虚拟源加载；校验 `location.origin`、相对路径脚本/样式/图片、`fetch` GET/POST/query、异步路由、静态 MIME、`HEAD`、404、局部路由退订。
- `native-m10-web-deny`：`..`/`%2e%2e`/反斜杠/绝对路径/重解析点越界均不读包外文件；`web.root` 外文件（`app.manifest.json`、`main.js`、native）不可访问；外部顶层导航被拒且无网络请求；未声明 `capabilities.web` 调 `host.web.route` 返回 `E_CAPABILITY`。
- `native-m10-web-state`：`location.href` 跳到同源另一页面后 `localStorage` 保留；`history.back()`/reload 仍从虚拟源取文档。
- 兼容对照：无 `web` 的测试夹具保持 `file://` 行为与 `host` 注入，不回归。

## 7. 风险与边界提醒

- **process 后端缺口**：M10 只在 local 后端工作；app_host 若设置 `AGB_VIEW_BACKEND=process`，配置了 `web` 的 manifest 必须启动失败并明确提示，不能悄悄退回 `file://`。后续补 IPC 命令时再把 origin 注册与请求/响应纳入 `AgwViewProtocol`。
- **App Realm 不在引擎线程**：任何实现都不能在引擎回调里直接 `antb_eval` 或触碰 JS 对象；必须走线程安全队列 + UI 线程 `pumpApp()` + `complete_origin`。静态资源也不要在 App Realm 忙/退出时卡住首屏。
- **CORS 预期变化**：从 `file://` 跨源环回变为同源虚拟源后，页面不再需要 `Access-Control-Allow-Origin: *`；但若页面以后请求第三方 HTTPS，仍按浏览器 CORS 语义处理，不能为过渡在引擎里全局关闭 CORS。
- **路径/重解析点**：Windows 大小写不敏感、junction、短文件名/ADS、百分号双编码都要覆盖测试；只信规范化后的真实路径落在 `web.root` 内。
- **响应大小与并发**：首期整包缓冲与 broker base64 动态响应不面向大文件；超过上限必须显式失败，不静默截断。后续 HLS/媒体经引擎媒体层，不占虚拟源通道。
- **安全边界不是密码学隔离**：虚拟源只用于隔离资源范围和确定来源，不存放密钥；`secrets` 仍走 `host.secrets`，页面不应通过静态根暴露敏感文件。
- **文档同步**：M10 完成后以 [arch-app-host-api.md](arch-app-host-api.md) 与本文档为准更新；dyTest 的 5 份 PC 文档中涉及 `file:// + 17901` 的结论一并改为虚拟源，旧实测记录保留为历史。

## 8. 待确认（推荐默认值已标出）

1. 虚拟源 origin 是否采用固定 **`https://appassets.agave.invalid`**（推荐；`.invalid` 保留、无需按 app id 拼域名/存储天然隔离）。
2. manifest 字段是否采用 `web: { "root": "web" }` + `window.entry` 保持包根相对路径（推荐；无 `web` 的旧应用原地不动）。
3. App Realm API 是否采用 **`host.web.route(pattern, handler)`**，返回退订函数，capability `web: ["route"]`；静态文件优先、路由处理未命中静态文件的请求（推荐）。
4. 引擎公共接口命名是否采用 `agave_webview_register_origin` / `agave_webview_complete_origin`（工作名，仅在 local 后端生效；推荐）。
5. `host.web.route` 返回体的 `body` 首期支持 `string` + `Uint8Array`/`Buffer`（base64 过 broker），是否接受动态响应上限 8 MiB / 请求体上限 1 MiB（推荐，超限显式报错）。

## 9. 实施记录（2026-12-29）

**引擎侧（M10.1）**
- 新增 `src/webcore/loader/VirtualOrigin.{h,cpp}`：规范化 origin 注册表（仅接受 `https://<host>.invalid`）、同步响应直返、异步请求 pending/completed 表（互斥锁，任意线程可完成）、取消与请求 id 自增；自动补齐 `Content-Length`/`Content-Type`。
- 新增 `src/webview_control/AgaveWebViewOrigin.cpp` 与 `include/agave_webview.h` 公共 C ABI：`agave_webview_register_origin` / `unregister_origin` / `complete_origin`（响应头 <=512、响应体 <=64 MiB）。
- `ResourceHandleManagerNet` 在 blocklist/data/file 之前调用 `dispatchVirtualOrigin`：同步响应经 `m_cached` 异步交付；挂起项入 `m_virtualPending`（持有 ref），timer 轮询完成表并调用 `onResponse/onData/onComplete`；`cancel()` 与 `releaseAllResourceJobs()` 清理挂起项。`loadResourceSynchronously` 覆盖同步 XHR（挂起时 5ms 轮询，30s 超时 net 504）。
- `AntRuntime.cpp` + `prelude.js` 的 `fetch` 补齐：响应头读取（`response.headers.get/has/forEach/entries`）、自定义请求头传递（`__agbHttpRequestEx` 可选第 6 参扁平 `[name,value,...]` 数组）、`Uint8Array/ArrayBuffer` 请求体（第 7 参 base64 原始字节）。旧调用保持兼容。

**app_host 侧（M10.2）**
- `app_manifest` 解析 `"web": {"root": "..."}`（相对路径、启用时校验 `window.entry` 在 `web.root` 内），`HostManifest` 增加 `hasWeb/webRoot`。
- `main.cpp`：虚拟源固定 `https://appassets.agave.invalid`；静态托管 `webReadStatic`（百分号解码、控制字符/反斜杠/冒号/Windows 非法字符/`..`/结尾点空格拒绝、逐级 reparse 拒绝、canonical 前缀校验、目录映射 index.html 不列目录、单文件 <=64 MiB、GET/HEAD、MIME、`Cache-Control: no-cache`）；静态未命中交 App Realm 动态路由（`WM_AGAVE_WEB_REQUEST` → UI 线程 → broker `webReq` → App Realm handler → `webResp` → `agave_webview_complete_origin`，30s 超时 504，请求体 >1 MiB 413，响应体 >8 MiB / 非法状态 500）。导航白名单改为虚拟源 + `about:blank`；`window.open`/`loadFile`/`loadURL` 适配；启动时校验 `web.root` 真实目录与 local 后端（非 local 明确报错退出 1），注册/退出注销 origin。
- `host.js`：`host.web.origin` 只读属性、`host.web.route(pattern, handler)`（仅 App Realm、capability `web.route`、精确/最长前缀、重复 E_BUSY、非法 E_BAD_ARG、退订函数）、`handleWebRequest`（请求体 base64→Buffer、小写 headers、query 合并、Promise 支持、响应归一化与上限）、`webReq/webResp` 分发。C++ broker 增加 `web` 模块守卫（View / 未声明能力 `E_CAPABILITY`）。
- 测试脚本新增 `Invoke-NativeM10WebOriginTest`（3 组）：`native-m10-web-origin`（静态 GET/HEAD/目录 index/404/403/64MiB、路由精确优先/退订/请求头/二进制响应/异步/同步 XHR/404/500/413/静态优先）、`native-m10-web-deny`（无能力本地+raw 拒绝、页面仍可静态加载）、`AGB_VIEW_BACKEND=process` 启动拒绝。全量结果 **168 passed / 0 failed**（原基线 145 + 新增 16 项虚拟源用例 + file-manager/Argus 回归 7 项）。

**dyTest 侧（M10.3）**
- `pc/app.manifest.json` 增加 `"web": {"root": "web"}` 与 `"web": ["route"]`；`pc/main.js` 去掉 `node:http` 环回服务，改用 `host.web.route('/api/*', handleApi)` 提供 `/api/ping|stats|search|quit`；删除 `pc/web/pc-bridge.js`，`web/index.html` 直接请求同源 `/api/*` 并容忍路由注册前的重试。
- `pc/tools/run_demo.ps1` 断言改为虚拟源 origin/host/protocol、`/api/ping` mode=virtual-origin、首启复制、SQLite addon、FTS5 搜索、干净退出；实测输出 `DYTEST-PC-DEMO=PASS`。

**已知边界**：HLS/M3U8 仍由 `plan-media-hls.md` 另行推进；虚拟源首期整包缓冲，不用于大媒体流；`process` 后端暂不支持 `web.root`；dyTest 其余业务页面/爬虫/媒体代理迁移仍按既有文档后续推进。