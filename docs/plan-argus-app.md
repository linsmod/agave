# 计划：agave 承载 Argus 应用的架构与缺口清单

> 记录日期：2026-12-24。状态：**待开工**。
> 目标应用：`H:\迅雷下载\山寨版Argus-win32-x64 (1)\resources\app`（Electron 打包的本地系统监控工具）。
> 实施原则：**框架 = 运行时框架**。只有应用宿主/运行时这一层（App 窗口与生命周期、preload/宿主桥、
> App Realm + 原生模块加载、线程与事件队列、平台服务接入）算框架级，优先做。
> HTML/CSS/SVG/Grid/Canvas/属性解析等所有 WebCore 侧缺口与样式打磨统一算 **UI**，等运行时跑起来再看。
> 本文只记录方案、已确认事实与工作项，不包含具体实现进度。

## 1. 定位

不另造 Candra 式页面引擎。agave 直接复用 `libagave.dll` 的 WebCore DOM/CSS/Layout/ksvg2/Canvas、
ant（含 CommonJS `require`、N-API、Intl）；新增的是薄宿主可执行文件 `agave_app.exe`
（`examples/app_host`）和若干 WebCore 缺口。

- 可执行文件：**新增薄宿主 `agave_app.exe`**，`agave_shell.exe` 保持浏览器形态不改。
  app 是独立应用模型（单 WebView、无 tabstrip、独立单实例/AppUserModelID/生命周期），
  塞进 `browser_shell/main.c` 会与全局 `CHROME`/标签页逻辑强耦合；新 exe 只做 Win32 无边框窗口、
  manifest/参数、宿主桥与平台服务，渲染/输入/IME/引擎都走 `libagave.dll`。
  可复用 `shell_ops.c`（profile/DPI/theme/`prepare_frame`）与最小的 `WM_NCCALCSIZE`/`WM_NCHITTEST`
  窗口框代码，不复制浏览器壳逻辑。
- 单进程：沿用 local 后端（UI 线程 + 引擎线程 + native 线程），不开 OS 子进程。
- 页面侧 `renderer.js` / `styles.css` 不改，`window.argus` 由 preload shim 提供。
- `window.argus`、`agave` app 模块属于应用适配层，不把 Argus 业务词写进引擎核心。

```
agave_app.exe <appDir>
├─ AppWindow：无边框窗口 + 单 AgaveWebView（WM_NCCALCSIZE/WM_NCHITTEST + 拖动区命中）
├─ AppHost / Broker（C++，进程内）
│    ├─ services & channels（线程安全队列；sample 用 latest(1) 合并）
│    ├─ PlatformServices：fileIcon / clipboard / reveal / openExternal / version
│    ├─ preload 注入、window.open 拒绝策略、资源根（先 file://，正式用 app://）
├─ App Realm：无 DOM 的 Ant engine，跑 main.js（require('agave') + require('./native/argus.node')）
└─ View Realm：libagave / AgaveWebView（AntRuntime + preload shim + WebCore 渲染）
```

构建上新增 `agave_app` 目标，并把 prelude.js / polyfills.js / fonts / antjsb.dll 的拷贝清单
（`CMakeLists.txt` 里现有的 `foreach (agb_target ...)` 几处）加上它。

启动/事件链路：
- main.js 的 150 行宿主逻辑放 App Realm（若后续想省第二个 realm，可翻成 C++，桥接口不变）。
- `argus.node` 是标准 N-API addon（7 个导出：`start, stop, listStartup, processAction,
  serviceAction, startupAction, closeConnection`）。`H:\ant-v16\build-zig\ant.exe` 已实测可直接
  `require` 它；`antjsb.dll` 导出 134 个 `napi_*`。不重写 native 模块、不引入 Node/Electron ABI。
- native 采样回调线程只入队，绝不直接调 JS；UI tick 排空后派发 `sample`，页面只保留最新一帧。
- 页面脚本末尾立即 `init()` 并调用 `api.onHello/onSample/onStartup`，所以 preload 必须在
  页面 `<script>` 执行前注入（`AntRuntime::bindDocument()` 中 prelude/polyfills 之后、文档脚本之前）。
- 15 个 `window.argus` 方法映射：4 个事件走 channel；5 个业务调用走 `argus.node`；`getIcon`
  走宿主图标服务（400 条 LRU）；clipboard/reveal/openExternal/version 走平台服务；windowControl
  走 AppWindow。

## 2. 已实测的当前能力（2026-12-24，Release 构建探针）

已可用，不需要重做：
- `querySelectorAll` / `classList` / `dataset` / `closest` / `matches` / `innerHTML` /
  `replaceChildren` / `template.content` / `document.createDocumentFragment` / 事件委托；
- flex + `gap`、CSS 变量 `var(--x)`、`calc()`、`position:sticky`、`box-shadow`、渐变、圆角 px；
- `data:` URL 图片；`requestAnimationFrame`、`performance.now`、`CSS.escape`；
- `Intl.NumberFormat`（`1,234,567.8`）、`Intl.Collator('zh-CN',{numeric:true})`（`2,10,a,b`）；
- Canvas 2D 基本 fillRect/路径/填充。

已知缺口（本次架构判断的依据）：
- HTML 内联 `<svg>` 被当成 HTML 元素：`namespaceURI` 是 XHTML，`height = 0`。
- `display:grid` 降级成 `block`，子项纵向堆叠。
- `inset` 不生效：绝对定位子项 `0x0`。
- `-webkit-app-region` 取值为空。
- Canvas `fillText` / `setTransform` / `setLineDash` 是静默空操作；`getImageData` 是桩。
- `border-radius:50%` 不生效；自定义 `::-webkit-scrollbar` 宽度未生效（仍是 16px 系统滚动条）；
  `transition`/`keyframes`/`backdrop-filter` 未实现；`Segoe Fluent Icons` 字形依赖字体回退。

内存基线（PRIV/WS/memmap/heap/cage/JIT 分桶与诊断开关）独立记录在
[arch-memory-baseline.md](arch-memory-baseline.md)；本计划只保留功能/运行时缺口。

## 3. 第一批：运行时框架（现在做）

范围只限宿主/运行时，不动 WebCore。验收标准是 app 能按应用模型起来、事件和服务链路打通；
页面里的布局/图标问题属于 UI，留到下一批。

| ID | 工作项 | 类型 | 验收 |
|---|---|---|---|
| R1 | 新增薄宿主 `agave_app.exe` 及 App 生命周期（无边框窗口、单 WebView、manifest/路径、ready→show、窗口状态事件、退出停采样、拒绝 `window.open`、资源根先 `file://` 后 `app://`） | 应用模型 + 窗口宿主 | `agave_app.exe <appDir>` 可启动到 `src/index.html` |
| R2 | 通用宿主桥：页面 preload 注入钩子（页面脚本前）、service call（Promise）、channel subscribe、线程安全队列、`sample` latest 合并、UI/引擎 tick 派发 | realm 边界 + 异步事件队列 | 页面侧 `window.argus` 15 个方法链路全通；native 线程不直接调 JS |
| R3 | App Realm：无 DOM Ant engine 跑 main.js（`require('agave')` 承接宿主逻辑），`require('./native/argus.node')` 走 ant N-API loader，注册服务/通道并接采样回调 | 模块加载/ABI 边界 + 线程调度 | 先做 agave 进程内 require + `listStartup()` 冒烟，确认 threadsafe 回调能被引擎循环泵送 |
| R4 | 平台服务：fileIcon（data URL + 400 LRU）、clipboard、reveal、openExternal（仅 http/https）、version | 宿主能力接入 | 与 main.js 现有行为一致 |

## 4. UI（等运行时跑起来再看）

WebCore 侧缺口与样式打磨，按实际影响排序：

- 页面结构/渲染缺口：
  - 内联 SVG：index.html 24 处 + renderer.js 44 处；实测 `namespaceURI` 是 XHTML、`height = 0`；
    需 HTML 解析器 foreign content + ksvg2 元素工厂。
  - CSS Grid：14 条规则 / 18 处 minmax；实测降级成 `block`、子项纵向堆叠；需要 `RenderGrid` 子集
    （`grid-template-columns` + `repeat/minmax/fr/auto-fill` + `var()`、`gap`、`align-items`、隐式行；
    app 无 `grid-column/row/area`、`justify-self`）。
- 样式/单 API 补丁：
  - `inset`（4 处，CSS 属性展开，spike 期也可先用 app 侧 CSS 垫片）。
  - `-webkit-app-region`（3 处，CSS 属性 + `WM_NCHITTEST` 命中；窗口交互细节）。
  - Canvas：`setTransform`（DPR 图表缩放，3 处）、`setLineDash`（4 处）、`fillText`（3 处）；
    `getImageData` 是桩但 app 未用。
  - `border-radius:50%`（7 处）、自定义滚动条（19 处）、`Segoe Fluent Icons` 1 处字形换成 SVG。
  - `transition`（3 处规则）、`keyframes`（1 处）、`backdrop-filter`（1 处）降级处理。
- CSP 拦截语义（页面是本地可信 app，安全边界由宿主控制：不给页面 `require/process`、
  `openExternal` 限 http/https、资源根限制在 app 目录）。
- 性能：renderer 已有 `updateRowElement` 行级更新与 fragment 重建两条路径；先实测，再决定是否需要
  虚拟滚动/布局脏区。

## 5. 不做的事

- 不新建 canvas-cpp 式页面引擎，不在 `browser_shim.js` 模拟 DOM/CSS。
- 不把 `argus.node` 重写成 C++ module ABI，不引入 Node/Electron。
- 不做双进程；桥接口保持异步语义，但当前实现是进程内队列。
- 不把 Electron / Candra / Argus 业务名写进 agave 核心 API。