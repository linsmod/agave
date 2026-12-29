# agave 现状：能力、已知限制与验证入口

> 状态：**当前态，最后核对 2026-12-29**。本文只回答"现在能做什么、哪些是已知限制"。
> 架构与所有权见 [arch-overview.md](arch-overview.md)；待办与验收标准见 [plan-roadmap.md](plan-roadmap.md)；
> 历史根因与设计取舍见 [hist-lessons.md](hist-lessons.md)；API 级缺口见
> [arch-capability-gaps.md](arch-capability-gaps.md)；函数级锚点见 [ref-code-index.md](ref-code-index.md)。

## 1. 已具备的能力

| 领域 | 现在具备 | 证据 / 细节 |
|---|---|---|
| 页面与导航 | HTTP(S)/`file:` 加载、HTML/CSS 解析、`defer`/`async`/ESM、301/302、`about:blank`、iframe、`agave://` 内部页、前进后退；文档编码按 **BOM > HTTP `Content-Type` charset > `<meta charset>` > 默认** 决定（R164） | R44–R49；[hist-lessons.md](hist-lessons.md) |
| JS / DOM | ant VM、DOM 桥、事件（鼠标/键盘/IME/输入）、computed style、选择器、`history` state、真实 DOM 集合、每 frame 一个 Window 代理；页面脚本按 **classic script** 语义执行（顶层 `var`/`function` 落到 `window`，R66）；**每 frame 一个 realm**（iframe 独立全局/intrinsics/wrapper，`var` 不串帧；`AGB_PER_FRAME_REALM=0` 回退旧模型）；`location`/`history` 是 document-scoped（R132：子 frame 读自己的 URL/历史，`document.location === window.location`，`parent.location` 读父文档）；文档生命周期 `document.readyState` 是真实状态（`loading`/`interactive`/`complete`，R93），`document.currentScript` 指向正在执行的 `<script>`（R95）；**真 `requestAnimationFrame`**：宿主帧开始、布局/绘制前执行，按刷新间隔合并，隐藏 view 冻结、恢复后继续（`arch-raf.md`） | R27/R31/R34–R37/R45/R66/R67/R93/R95/R132 + [design-per-frame-realm.md](design-per-frame-realm.md)、[arch-raf.md](arch-raf.md) |
| Web Components / Shadow DOM | `customElements`（define/get/whenDefined/upgrade + 构造器执行 + 生命周期）、`HTMLTemplateElement.content`、`attachShadow`/`ShadowRoot`（open/closed）、构造式 `CSSStyleSheet` + `adoptedStyleSheets`；**样式作用域**（页面/组件规则互不进入，`:host`/`:host(...)`/`::slotted()`/`::part()`）；**slot 分发**（`assignedNodes`/`assignedElements`/`assignedSlot`、`slotchange` 微任务合并、未分配 light 节点不渲染；flat-tree 布局：light 节点放入 `<slot>`、文档样式继续命中、`display:contents` 近似为 BLOCK、`name` 属性反射，R216）；`document.createTreeWalker`（SHOW/FILTER/REJECT/SKIP）；`requestFullscreen`/`exitFullscreen`（`fullscreenElement` + `fullscreenchange`，窗口级全屏未接） | R188；限制见 [arch-capability-gaps.md](arch-capability-gaps.md) §1.1；`run_shadow_tests.ps1`（40 断言） |
| 模块加载 | 入口 module 单槽等待（等待期间到达的数据不提前解析，R50）、解析调用栈内求值、延迟模块 flush；三条泳道时序 | [arch-module-loading.md](arch-module-loading.md) |
| CSS | 自定义属性/`var()`（含运行时覆盖驱动后代重算，R215）、`display:flex`/blockify、grid 基础布局、`gap`、`aspect-ratio`、`:is()`/`:where()`、媒体查询与深色模式、`box-shadow`、`calc()`/`min()`/`max()`/`clamp()`（常量与含 `var()` 运行时模板，R214）、`color-mix(in srgb/srgb-linear, …)`（R214）、视口单位含 `vw/vh/vmin/vmax` 与 `dvh/svh/lvh`（R214）、`:focus-visible`（匹配口径暂同 `:focus`，R214）、圆角裁剪、长度单位含 `rem`/`em`（R165），以及 `CSS.supports()` 对 grid/shorthand 不再误报 false（R214）；Session Explorer 排版修复：`grid-column`/`grid-row`、Grid 自动放置/跨度/fr 冻结/item 拉伸（R218）、纵向 flex shrink/basis/百分比高度（R219）、inline-flex 首项基线（R220）、`env()` fallback（R217）、`display:contents` 近似与 slot flat-tree 布局（R216） | R39–R43；能力矩阵见 [arch-capability-gaps.md](arch-capability-gaps.md) §2；回归 `tools/pages/compat_css_fetch.html`（`run_layout_tests.ps1`） |
| 网络 | WinHTTP 后端、HTTP 缓存、代理解析、重定向、MIME/下载决策、`[netlog]` | [dev-debugging.md](dev-debugging.md) |
| Worker / wasm | 真 Worker（独立线程 + isolate）、wasm 解释执行（导入/内存/表/全局/SIMD） | R19/R22 |
| 下载 | 进程级 `DownloadManager`、`.part` 后 rename、三层状态 API、`agave://downloads` 面板 | [arch-downloads.md](arch-downloads.md) |
| 宿主 / UI | 标签页、地址栏、查找、书签、popup、下载面板、**单实例 + 命令接力**（一个 profile 一个壳；第二次启动把 URL 交给已有实例，`--new-tab` 默认 / `--new-window` 同进程新窗口 / 无 URL 激活）、同进程多窗口（关最后一个窗口才退出）、无头探针与无头截图、Unicode/IME、灰度文字抗锯齿（R167，`AGB_FONT_AA=0` 回退 1-bit mono）、默认字体 Noto Sans SC（R168，`fonts/` 随构建拷贝并进程内注册）。**chrome 组件化**：`UiTheme`（亮/暗、每窗口 DPI、GDI+ 抗锯齿）+ `UiWidgets`（按钮/标签条）+ `UiChrome`（工具栏/地址胶囊/查找栏/状态栏/进度线）自绘，工具按钮不再是原生 BUTTON；**自绘菜单** `UiMenu`/`UiMenuHost`（Chrome 形状圆角深色菜单：图标列、右对齐快捷键、hover、禁用/分隔行、子菜单；分层弹窗 + 模态循环，替换 `TrackPopupMenu`；**app 菜单里的 `Theme → System/Light/Dark` 运行时切换 chrome 主题**并写 `<profile>/theme.txt`，勾选当前项，父行右侧显示当前值），暗色 token 对齐 Chrome 无痕截图（strip `#1F2020` / toolbar `#3C3C3C` / 胶囊 `#282828` / 焦点环 `#A8C7FA`）；OS 服务收口到 `shell_ops_t`；`--ui-shot` 离屏渲染五套 PNG（亮/暗/150%/菜单/焦点）并跑 34–61 项布局/命中/事件/像素断言；**tab 条就是标题栏**（客户区顶边 0，右侧自绘 `_ □ X`，`WM_NCHITTEST` 给系统 `HTMINBUTTON/HTMAXBUTTON/HTCLOSE`，`WM_NCLBUTTONDOWN` 按 Chromium `CUSTOM_DRAWN` 转 client 按下，避免 DefWindowProc 再画 classic 按下态；窗框保留 `WS_THICKFRAME|WS_CAPTION`，`WM_NCCALCSIZE` 让客户区盖满整个 window rect，`DwmExtendFrameIntoClientArea(1,1,1,1)` 保阴影，Win11 圆角 + `DWMWA_BORDER_COLOR=NONE` 去白边；最大化走系统默认 overscan，客户区取 work area，并用 `SetWindowRgn` 裁到 work area，frame 被推到屏幕外） | `examples/browser_shell`、[design-shell-ui.md](design-shell-ui.md)、[design-shell-singleton.md](design-shell-singleton.md)、`run_shell_ui_tests.ps1`、`run_singleton_tests.ps1`、[dev-debugging.md](dev-debugging.md) |
| 文本选区与剪贴板 | 鼠标拖选（含拖出窗口）、双击选词、三击选段、Shift+点击/Shift+方向键扩展；Ctrl+A/C/X/V、Ctrl+Insert、Shift+Insert；`window.getSelection()` / `document.getSelection()` / `document.createRange()` / `Range` 一族 / `document.execCommand` / `queryCommandSupported/Enabled`；document 的 `selectionchange`；`user-select`（无前缀与 `-webkit-`，嵌套 `text` 覆盖 `none`）；右键菜单 Copy / Select all；选区配色与 Chrome 一致（active `#3367D1` + 白字，失焦灰） | R175；`tools/run_selection_tests.ps1`（31 例，local + process） |
| 显示 DPI / 页面缩放 | 页面按显示 DPI 渲染：`pageZoomFactor() = 用户缩放 × DPI/96`，布局与字形在设备像素上（150% 屏上 16px 字按 24 设备 px 栅格化，非位图放大）；`window.devicePixelRatio`、`-webkit-device-pixel-ratio`、canvas backing store 同源；`innerWidth`/`clientX`/`elementFromPoint`/`getBoundingClientRect`/`@media width,height` 报 CSS px；缩放与 DPI 互不覆盖（`macross_view_set_device_scale_factor`）；GUI 跟窗口 DPI 走（`WM_DPICHANGED`），无头用 `--device-scale`；`--shot-rect` 按 `zoom × dpr` 换算 | R194、[design-hidpi.md](design-hidpi.md)、`run_hidpi_tests.ps1` |
| Canvas2D / CSS 背景渐进式重绘 | Canvas2D 默认关闭；`AGB_PROGRESSIVE_CANVAS=tile16` 时每帧首个大 `fillRect`（>600×400）按 16×16 tile16 调度渐进更新。CSS 页面背景**默认开启**：视口 >320×480 且根/`body` 有显式背景时，`WebView::paintView` 整帧套 tile16 重绘掩码，首帧及背景/尺寸/滚动变化整帧绘制，周期内外部脏区会补跑一轮；`AGB_PROGRESSIVE_BACKGROUND=0` 关闭，`AGB_PROGRESSIVE_LOG=1` 打 `[progressive]` 日志。像素测试默认注入 `AGB_PROGRESSIVE_BACKGROUND=0`。底层 Picasso `ps_set_repaint_mask` 通用重绘掩码（含 bitblt/shadow 合成支持） | [ref-progressive-repaint.md](ref-progressive-repaint.md)、`run_progressive_canvas_tests.ps1`、`run_progressive_background_tests.ps1` |

**已经被检查过、别再当缺陷重开**：ant 的 Worker 是真的（R22）、wasm 是真的（R19）、
渐变/`var()`/flex 大多可用（R11/R39）、滚动与 hover 重绘正确（R13/R14/R40）、
刷新后 realm/监听器会清理（R9/R10）。全局对象上的能力缺口**不用 Proxy 检测**是评估后的决定（R33）。
ant 的反直觉行为（字面量属性名、`typeof`、`delete` 等）见 [ref-ant-engine.md](ref-ant-engine.md)。

## 2. 已知限制（不是 bug，但接手前要知道）

- **UNC 路径**：`\\server\share` 会规范成 `file://server/share/...`，但 file loader 不认 URL 的 host
  （会变成 `file:///share/...` 而加载失败）。要支持得改 `ResourceHandle` 的 file 分支（R23）。
- **入口模块管线的 4 条限制**：动态插入/async 入口仍走 CachedScript；入口 `<script>` 的 `load`/`error` 不派发；
  `import.meta.url` 对 file: 模块显示伪装 URL（`http://file.ant/...`）；DCL 之后到达的 inline 模块不再执行。
  iframe 的模块入口（inline 与 `src=`）与 frame 内的 `import()` 已能执行（P1-e，2026-11-09）。
  详见 [arch-module-loading.md](arch-module-loading.md)。
- **一个 view 一个 engine，多个 frame 多个 realm**：同一进程的控件共用一条引擎线程；每个 frame 文档
  有自己的 realm（独立全局/intrinsics/wrapper，默认开启），**ES module map 也按 realm**
  （`js->modules` 进了 realm 镜像表：两个 frame import 同一 URL 各求值一次，P1-f 2026-11-09），
  **窗口命名/索引属性**（`frames[0]`、`frames['kid']`、`window[0]`）由装在每个 realm 全局对象上的
  同一个 catch-all getter 回答（R148），`parent`/`top` 是父/顶层 realm 的全局对象而不是 WindowProxy
  （S4 待做）。细节见 [design-per-frame-realm.md](design-per-frame-realm.md)；旧模型用
  `AGB_PER_FRAME_REALM=0` 回退。
- **桥回调是 activate/leave 成对的**：每次 JS→C 桥方法进来先 `contextActivate()`（按当前 realm 切
  view/document 镜像），返回前 `contextLeave()` 把调用方脚本的文档还原（R149，P1-aa）；回调里发生
  导航时只还原仍在的文档记录，teardown 清空保存栈。
- **隐藏 view 不布局不绘制**：后台 tab / 最小化窗口的 view 仍然跑定时器、XHR、网络和标题更新
  （`macross_view_pump()`），但引擎帧泵跳过它的 `paintView()` 与 mirror 拷贝（`AgaveWebView` 的
  `visible` 标志，R150）；回到可见时整幅重绘一次（跳过期间的帧没画过）。布局仍是按需的：hidden 页的
  几何读（`offsetWidth`/`getBoundingClientRect`…）会内部 `updateLayout()`。这是 S3（每 view 一条
  引擎线程）的前置：K 条线程不能都去画看不见的 view。
- **CSS 边界**：grid 基础布局可用（R213 修 auto-fill 缩放/auto-height，R221 补 grid-template-areas/grid-area 命名区域与 grid-template-rows 行轨；完整 Grid 2 语义仍有限，以
  `tools/pages/layout/grid_*.html` 对拍为准，`CSS.supports('display','grid')` 已为 true，R214）；`position:sticky` 已支持（R82，绘制/命中/几何随滚动平移，
  滚动时整视口重绘）；transform 做了
  translate/scale/rotate 的绘制与变换感知的脏矩形（hit-test、stacking context 未做，R52/R55），
  文字字形也跟随同一矩阵（R80，`Font::drawGlyphs()` 走 picasso 的 text matrix）；`vw/vh`、`@media` 断点
  和 `window` 的 `resize` 事件都跟随窗口 resize（R69：vw/vh 是文档级变量，`FrameView::layout` 在尺寸变化时先重建
  selector 再重排）；含 `%` 的混合 `calc()` 已支持（R54，`Length::Calculated`），
  flex 简写/`flex-basis`/`align-content`/`scrollbar-width` 已支持（R54），
  CSS Color 4 色彩函数（`hsl(200 60% 20%)`、`rgb(1 2 3 / 50%)`、百分比分量、`deg` hue）已支持（R83），
  `::-webkit-scrollbar{display:none}` 会在解析期改写成 `scrollbar-width:none`（R56）。
  完整实测值与复测命令见 [arch-capability-gaps.md](arch-capability-gaps.md) §2。
- **SVG**：只有 **JS 建树**的 inline `<svg>`（`createElementNS`）会走 ksvg2 渲染；HTML 静态标记里的
  `<svg>` 仍被当成普通未知元素（HTMLParser 没有外来内容分支，B2）。SVG 根现在参与布局首选宽（R119，
  flex/shrink-to-fit 容器不再塌成 0 宽），但页面缩放 ≠100% 时内容相对盒子仍有偏移；
  `<img src=*.svg>` / CSS `url(*.svg)` 背景仍不渲染（阶段 C）。2026-11-12 起 CSS `background-image`
  的 `url(*.svg)` 声明在解析期被拒，让同一规则里更早的 PNG 声明生效（网易导航图标靠这个回退）；
  只给 SVG、没有 PNG 回退的页面仍然没有背景图。细节见
  [design-ksvg2-revival.md](design-ksvg2-revival.md)。
- **wasm 是解释执行**：导出函数跨界约 3.9µs/次，适合"一次调用跑大循环"（R19）。
- **worker 无网络 / 无 `SharedWorker`/`ServiceWorker`**：worker 里 `fetch`/`XHR` 不可用，
  动态 `importScripts` 只能父侧预取 + 查表（R22）。
- **GC root 只能到 engine 边界**（ant 没有 unpin）：per-document engine 让这一点等价于"每文档释放"（R4）。
  代价是 `antb_retain()` 住的事件监听器/回调即使 `removeEventListener` 也要留到 realm 销毁（R67）。
- **localStorage 不跨文档**：同一进程内 A 文档写入后导航到 B，B 读到 `null`（cookie 正常；跨进程能读到旧值）。
  写盘发生在文档 teardown，可读要等下一次 engine 重建；导航类测试页需要跨文档状态时用 cookie。
- **多控件共用一条引擎线程**：每个控件有独立 JS 上下文，但同一进程的控件不会真正并行；
  回调线程契约见 [arch-embedding.md](arch-embedding.md)。
- **关 view/tab 是引擎线程上的异步拆除**：`agave_webview_destroy()` 只标记 + 入队，引擎线程在
  `event_dispatch()` 之后跑 `documentWillUnload`（pagehide/visibilitychange/unload）→ realm
  teardown → DOM/VM 销毁；宿主线程调用时等一次回收（2 s 上限）。文档级资源的清理挂在
  `Document::detach()` 上（媒体、字体），见 R141 与 [design-tab-teardown.md](design-tab-teardown.md)。
- **默认根字号 14px（Chrome 是 16px）**：`Settings::m_defaultFontSize` 的初始值就是 14。页面自己写了
  `html{font-size:…}` 时没有影响；没写的站点，`rem`/`medium` 相关的尺寸整体比 Chrome 小约 12.5%
  （R165 顺带发现）。`@media` 前导里的 `rem` 不跟这个值走：它按 CSS 初始 16px 折叠（R166，与 Chrome 的
  断点一致）。改默认值会动到所有字体度量与既有 layout 回归，单独排期。
- **选区的已知差异**（与 Chrome 比，R175）：
  拖拽**跨过** `user-select:none` 的文字时选区仍把那段包进来（Chrome 会跳过；起选在 `none` 上则正确拒绝）；
  中文双击按 UAX#29 单字成段（Chrome 用 ICU 词典选 2~3 字词）；`Selection` 只有单 range（2008 不支持不连续选区）；
  `Range.getBoundingClientRect()` 的行盒 top/height 与 Chrome 一致，宽度随字体度量差几个百分点；
  窗口失焦（`WM_KILLFOCUS`）会让选区转灰，但**tab 切换**走的不是这条路径（未见 inactive 配色）。
- **CSS 兼容近似的两处口径（R214）**：`:focus-visible` 暂等同 `:focus`（鼠标点击聚焦也命中，未做键盘/指针输入模态判断）；`color-mix()` 只实现 `in srgb` / `in srgb-linear` 与 hex/rgb/rgba/常用 named/`transparent`（`oklab`/`lch`/`currentColor` 等不支持）。shadow DOM 级联已按外层普通声明优先、内层 `!important` 优先处理（R214）。
- **下载面板仍是普通 realm**（没有独立生命周期），面板每次打开重新读快照；后续见 [plan-roadmap.md](plan-roadmap.md)。

## 3. 怎么验证

```powershell
agave_shell.exe --probe <url> --eval "probeExit(...)" --wait 3000 --settle 1000 --timeout 60000
```

退出码是权威判据（`0` OK / `1` usage / `2..4` 超时或无 exit / `5` 加载错误 / `6` 空文档）。
stderr 默认有 `[evt]`/`[nav]`/`[ui]` 生命周期与导航日志，开关和环境变量全表见
[dev-debugging.md](dev-debugging.md)。回归脚本、`[gap-jsdom]`、A/B 对比法也在那一篇。

