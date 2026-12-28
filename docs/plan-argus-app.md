# 计划：agave 承载 Argus 应用的架构与缺口清单

> 最后核对：2026-12-25。状态：**运行时主链路已跑通，进入 UI 收尾与交互回归**。
> 目标应用：`H:\迅雷下载\山寨版Argus-win32-x64 (1)\resources\app`（Electron 打包的本地系统监控工具，**只读源，不修改**）。
> 实施原则：**框架 = 运行时框架**。只有应用宿主/运行时这一层（App 窗口与生命周期、preload/宿主桥、
> App Realm + 原生模块加载、线程与事件队列、平台服务接入）算框架级。
> HTML/CSS/SVG/Grid/Canvas/属性解析等所有 WebCore 侧缺口与样式打磨统一算 **UI**。
> 本文记录当前状态、已关闭项与剩余工作；内存基线/诊断开关见 [arch-memory-baseline.md](arch-memory-baseline.md)。

## 1. 定位

不另造 canvas-cpp 式页面引擎。agave 复用 `libagave.dll` 的 WebCore DOM/CSS/Layout/ksvg2/Canvas、
ant（含 CommonJS `require`、N-API、Intl）；新增薄宿主可执行文件 `agave_app.exe`
（`examples/app_host`）和若干 WebCore 缺口。

- `agave_app.exe` 是独立应用模型（单 WebView、无 tabstrip、无边框窗口），`agave_shell.exe` 保持浏览器形态不改。
- 单进程：local 后端（UI 线程 + 引擎线程 + native 线程），不开 OS 子进程。
- 页面侧 `renderer.js` / `styles.css` 不改，`window.argus` 由 preload shim（`examples/app_host/runtime/`）提供。
- `window.argus`、`agave` app 模块属于应用适配层，不把 Argus 业务词写进引擎核心。

```
agave_app.exe [appDir]
├─ 无参时在 exe 同级目录 / 当前目录按 resource\app、resources\app、app 顺序查找 package.json
├─ 内置运行图标：examples/app_host/agave_app.ico + agave_app.rc（资源 id 101）
├─ app 模式资源优先从 <exeDir>\agave\ 加载（prelude.js / polyfills.js / app_runtime\ / fonts\），
│  缺失必需资源时显式 MessageBox + 日志 + 退出码 1；构建目录仍兼容 exe 同级平铺
├─ AppWindow：无边框窗口 + 单 AgaveWebView（WM_NCCALCSIZE / WM_NCHITTEST 拖动区命中）
├─ AppHost / Broker（C++，进程内）
│    ├─ services & channels（线程安全队列；sample 用 latest(1) 合并）
│    ├─ PlatformServices：fileIcon / clipboard / reveal / openExternal / version / safeStorage（DPAPI，当前用户作用域）
│    ├─ preload 注入、window.open 拒绝策略、资源根（file://）
├─ App Realm：无 DOM 的 Ant engine，跑 main.js（require('agave') + require('./native/argus.node')）
├─ safeStorage 平台服务（main.cpp + runtime/electron.js）：isEncryptionAvailable / encryptString -> base64 /
│  decryptString；底层 CryptProtectData/CryptUnprotectData（当前 Windows 用户作用域 + 固定 entropy）；
│  key/内容/落盘归应用，agave 不写应用凭据文件
└─ View Realm：libagave / AgaveWebView（AntRuntime + preload shim + WebCore 渲染）
```

关键链路：
- `argus.node` 是标准 N-API addon（7 个导出：`start, stop, listStartup, processAction,
  serviceAction, startupAction, closeConnection`），走 ant N-API loader，不重写、不引入 Node/Electron ABI。
- native 采样回调线程只入队，UI tick 排空后派发 `sample`，页面只保留最新一帧。
- preload 在页面 `<script>` 执行前注入（`AntRuntime::bindDocument()` 中 prelude/polyfills 之后、文档脚本之前）。
- 15 个 `window.argus` 方法映射：4 个事件走 channel；5 个业务调用走 `argus.node`；`getIcon`
  走宿主图标服务（400 条 LRU）；clipboard/reveal/openExternal/version 走平台服务；windowControl 走 AppWindow。

## 2. 当前状态（2026-12-25 实测）

运行验收：`agave_app.exe <appDir>` 默认 JIT 启动，30 秒内日志无 `unresponsive`；进程/性能/服务/启动/
连接/历史/组件/设置/关于 8 个 Tab 均能渲染（组件/设置页是 Argus 自身的“后续版本实现”占位）；
窗口标题栏拖动区命中、搜索框居中、标题栏窗口按钮靠右；进程表每秒刷新且计数为真实值（40 个进程）。

已打通，不需要重做：
- 运行时：薄宿主生命周期、preload/宿主桥、App Realm 跑 main.js、`argus.node` 加载、平台服务、
  单实例/窗口图标、退出停采样。
- DOM/JS：`querySelectorAll` / `classList` / `dataset` / `closest` / `matches` / `innerHTML` /
  `replaceChildren` / `template.content` / `document.createDocumentFragment` / 事件委托；
  `requestAnimationFrame`、`performance.now`、`CSS.escape`。
- CSS/布局：flex + `gap` + **自动外边距**、CSS 变量、`calc()`、`position:sticky`、`box-shadow`、
  渐变、px 圆角、`text-overflow` 等；`getBoundingClientRect` 反映元素自身 transform。
- 页面结构：HTML 内联 `<svg>` 外来内容（图标/chevron）、CSS Grid 子集（服务页卡片）。
- `inset` 绝对定位；`-webkit-app-region: drag/no-drag` 全链路（CSS 解析/computed style → preload 扫描 rect →
  宿主 `WM_NCHITTEST` → `HTCAPTION`/`HTCLIENT`）。
- Canvas 2D：`fillRect`/路径/文本 `fillText`/`measureText`/`setTransform`/`setLineDash`、
  `createLinearGradient` / `createRadialGradient`（`fillStyle`/`strokeStyle` 渐变对象，fill/stroke 路径均可）。
- 内存预加载与 97.6MB 基线调查见 [arch-memory-baseline.md](arch-memory-baseline.md)。

## 3. 已关闭 UI 缺口（本轮新增）

- Canvas 渐变从未接线 → 补齐；GPU 图表区渐变恢复。
- `-webkit-app-region` 空值 → 完整实现并在宿主按 CSS rect 命中拖动区；缺 rect 时保留硬编码回退。
  `AGB_DRAG_DEBUG=1` 打印 `[drag] msg/regions/D*/N*/hit`。
- flex 自动外边距不生效 → `.title-actions { margin-left:auto }` 正确右对齐。
- Canvas 渐变 `stroke()` 仍画成黑线 → `GraphicsContextPS::strokePath(path, gradient)`
  改走 `ps_set_stroke_gradient`（原先 `ps_set_source_gradient` 只设填充 brush）；
  `run_layout_tests.ps1` 的 `canvas_gradient.html` 断言填充/描边渐变像素。
- `getBoundingClientRect` 忽略自身 transform → `.search { transform: translateX(-50%) }` 命中/几何居中。
- flex 项内 `textContent` 更新后残留旧字形（“0 个进程”盖住新值）→ 根因是 flex 布局收尾的
  `repaintAfterLayoutIfNeeded` 只按旧/新 bounds 差量重绘边缘；内容原地替换需整块重绘。
  修复：flex 子项 layout 前记录 `needsLayout`，事后强制 full repaint 旧+新 bounds
  （`RenderObject::repaintAfterLayoutIfNeeded(..., forceFullRepaint)`）。计数/动态文本已恢复正常。
- HTMLParser 对 SVG 外来内容自闭合 `<path/>`/`<rect/>` 不立即闭合、后续兄弟被错误嵌套
  → `insertNode()` 对 SVG 元素识别自闭合 token（`brokenXMLStyle`/`flat`）后不压栈；文档流
  与 `innerHTML` 片段均覆盖于 `webcore_regress.html`。
- `element.matches(':focus-within')` / `querySelector(':focus-within')` 曾返回 false（只有样式引擎
  认识该伪类，JS 桥的 `AgbSelector` 未实现）→ `AgbSelector` 增加 `:focus`/`:focus-within`，
  与 `CSSStyleSelector` 同源判断 focusedNode + frame active；`interaction_regress.js` 断言
  matches/querySelector/closest 在 focus/blur/refocus 下的结果。
- Grid 自动宽度子项的 `margin` 被忽略 → `RenderBox::calcWidth()` 的 grid override 早返回分支
  仍按 style 解析左右 margin（此前直接 return 留下 0）；`grid_regress.html` 的 g8/g9 覆盖固定列/
  `fr` 列、显式宽度子项与多行 auto-row 的 margin。
- flex 显式 `width`/`flex-basis` 项带 `margin-left/right:auto` 时，auto margin 在
  `RenderBox::calcWidth()` 中被提前按容器宽解析成非 0 值 → `outerWidth` 虚大、兄弟被错误
  flex-shrink、auto margin 二次分配失效。修复：flex 子项不再在 `calcWidth()` 解析 auto margin
  （保持 0，由 flex line 在 flexing 后分配），override 分支仍从 style 解析非 auto margin；
  `flex_regress.html` 新增 am3–am9（显式宽度、flex-basis、双 auto 居中、溢出、允许 shrink）。

## 4. 已知剩余差距（按影响排序）

| ID | 工作项 | 现状 / 影响 | 验收 |
|---|---|---|---|
| U1 | 圆点 `border-radius:50%` | 6–8px 状态点当前仍是方形（7 处），不影响功能 | 状态点/按钮圆角按百分比渲染 |
| U2 | 交互深测 | 已覆盖 8 Tab 渲染与标题栏命中；搜索/排序/分组展开/右键/弹窗/窗口按钮行为尚未逐项回归 | 点击/输入/拖动/窗口控制全链路验收并留截图 |
| U3 | 自定义滚动条 / 过渡 | `::-webkit-scrollbar` 宽度、`transition`/`@keyframes`/`backdrop-filter` 未实现或降级；`Segoe Fluent Icons` 依赖字体回退 | 不破坏布局即可，按需打磨 |
| U4 | 性能/内存回归 | 已验证 JIT 无冻结与 40 进程刷新；长期运行 RSS 与刷新 CPU 需在 U2 后复测 | 同环境同口径记录在 memory-baseline |
| U5 | 文档收尾 | 本文件与 `dev-debugging.md` 的 app UI 调试开关已登记；组件/设置页占位不算缺口 | 收尾提交前复核 |

### 回归探针发现的 WebCore 缺口

2026-12-25 回归探针发现并已修复的差异（SVG 自闭合嵌套、`:focus-within` API、Grid item margin、
flex auto margin + 显式宽度）均已登记在 §3；当前无已知未修项。

## 5. 验收与调试入口

- 构建：`pwsh -File tools/build_project.ps1`（Debug）或 `-BuildType Release`（Release）；
  启动：`agave_app.exe`（无参自动找 `resources\app`，兼容 `resource\app`）或
  `build-zig-native\agave_app.exe "<appDir>"`。
- 打包/部署：`pwsh -File tools/build_dist.ps1` → `build-zig-release\dist`；
  `pwsh -File tools/deploy_dist.ps1` 拷贝到 `H:\迅雷下载\山寨版Argus-win32-x64 (1)`
  （只覆盖 dist 内运行文件，不改 `resources\app`）。目标布局：根目录保留
  `agave_app.exe` + `libagave.dll` + `antjsb.dll`，其余 app 模式资源收进 `agave\`
  （`prelude.js` / `polyfills.js` / `app_runtime\` / `fonts\`），不部署浏览器专用资源；
  启动时缺少上述任一必需资源会显式报错退出，不会继续运行。托盘 qcmd 已注册 `agave` 项目下的
  编译 Debug / 编译 Release / 打包 dist / 拷贝 dist 到 Argus 四个独立命令。
- 页面截图：`pwsh -File tools/screenshot.ps1 -Url file:///... -Out build-zig-native\xxx.png -Wait 1200`。
- 调试开关：`AGB_DRAG_DEBUG=1`（拖动区）、`AGB_CURSOR_DEBUG=1`（`--move` 悬停时
  engine 请求 / `WM_SETCURSOR` 应用的光标名）、`AGB_FLEXDBG=1`（flex 布局摘要）、
  `AGB_RECTS_LOG=1` / `AGB_DIRTY_LOG=1` / `AGB_REPAINT_LOG=1`（逐次脏矩形/面积汇总/重绘矩形，含 whichEl 与 `__LINE__`）、
  内存开关见 [dev-debugging.md](dev-debugging.md) 与 [arch-memory-baseline.md](arch-memory-baseline.md)。
- 调试插桩按约定保留，除非用户明确要求移除。

## 6. 不做的事

- 不新建 canvas-cpp 式页面引擎，不在 `browser_shim.js` 模拟 DOM/CSS。
- 不把 `argus.node` 重写成 C++ module ABI，不引入 Node/Electron。
- 不做双进程；桥接口保持异步语义，但当前实现是进程内队列。
- 不把 Electron / Candra / Argus 业务名写进 agave 核心 API。
- 不修改 Argus 只读源目录；探针副本只放 `debug/`（已 gitignore）。