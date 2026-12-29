# agave 文档索引

先读 [`../AGENTS.md`](../AGENTS.md)（铁律 + 最常用命令），再按本文跳。
**一级目录即全部文档**：前缀表示文档类型，避免把"现状"和"设计记录/历史"混读。

## 前缀约定

| 前缀 | 类型 | 内容规则 |
|---|---|---|
| `arch-` | 当前架构 / 现状 | 现在时；只写现在是什么；不写 R 历史；文件顶部标"最后核对" |
| `design-` | 设计记录 | 冻结在决策时；顶部必须写"不是现状"，当前态链到 `arch-` |
| `dev-` | 开发指南 | 命令、路由、规范；不重复架构叙事 |
| `hist-` | 历史 | 只追加 R 条目（现象/根因/修法/验证）；不描述现状 |
| `plan-` | 计划 | 待办 + 验收标准；向前看 |
| `ref-` | 参考 | 查表：跨仓库真源、函数/机制锚点 |

## 全部文档

| 文档 | 写什么 | 什么时候看 |
|---|---|---|
| [arch-overview.md](arch-overview.md) | **当前架构总图**：进程/线程/模块、代码分层、realm 与所有权、导航、下载/内部页、边界 | 第一次需要完整图，或怀疑某篇文档过时 |
| [arch-status.md](arch-status.md) | **现状**：已具备能力、已知限制、验证入口 | 想知道"现在能做什么、哪些不是 bug" |
| [arch-memory-baseline.md](arch-memory-baseline.md) | **内存基线调查**：`agave_app`/Argus 的 PRIV/WS/memmap/heap/cage/JIT 分桶、诊断结论与未归因项 | 查内存占用、优化前定基线、解释 97.6MB/63.8MB 口径 |
| [arch-rendering.md](arch-rendering.md) | **内核渲染管线**：DOM → 样式 → 渲染树 → 布局 → 绘制；布局内部、几何读取、症状→文件 | 布局/间距/0×0/命中不对，或第一次改 WebCore 渲染 |
| [arch-module-loading.md](arch-module-loading.md) | 模块加载与求值：三条泳道时序图 + 代码锚点 | 改模块加载/解析时序 |
| [arch-raf.md](arch-raf.md) | **requestAnimationFrame**：宿主帧钩子调用链、刷新节拍节流、隐藏 view 冻结、C++ 原生接口与 per-DocumentRuntime 队列、锚点与回归 | 改帧泵/JS 帧调度/页面 rAF 行为 |
| [arch-downloads.md](arch-downloads.md) | 下载子系统：决策点、所有权、状态机、三层 API、线程模型、面板 | 改下载 / 加下载 UI |
| [arch-embedding.md](arch-embedding.md) | 宿主接入契约：控件 API、线程模型、多控件 | 集成 agave / 写宿主 |
| [arch-capability-gaps.md](arch-capability-gaps.md) | JS/DOM/CSS 不支持/半实现清单：实测值、影响、复测命令 | 页面用了某 API 行为不对 / 评估工作量 |
| [arch-media.md](arch-media.md) | **媒体元素**：`<video>`/`<audio>`/`<track>` 的类、UA 版式与尺寸、播放状态机、元数据解析、可选 ffmpeg 抽帧 | 改媒体元素 / 页面视频音频行为不对 |
| [arch-web-font.md](arch-web-font.md) | `@font-face` 链路与坑 | 字体问题 |
| [design-per-view-js-context.md](design-per-view-js-context.md) | 每 view 独立 JS 上下文（设计记录，已实现） | 改 realm / 多 view / iframe |
| [design-frame-window.md](design-frame-window.md) | iframe 与 window 对象（设计记录）：规范差距、方案对比、实施 | 改 frame / window 身份 / 跨 frame 通信 |
| [design-per-frame-realm.md](design-per-frame-realm.md) | **每 frame 一个 realm**（设计记录）：ant realm 机制、影响面、S0–S5 迁移与验收 | 改 realm / iframe 隔离 / window 身份 |
| [design-realm-document-binding.md](design-realm-document-binding.md) | **realm 级 document 绑定**（设计记录，未实施）：`g_document` 环境读错、按对象解析、location/history 对象化、B0–B4 迁移 | 改 iframe 里的 document/location/history，或同类“跨 realm 读错文档” |
| [design-elem-fastpath.md](design-elem-fastpath.md) | **元素访问快路径**（设计记录）：稀疏下标/字符串键 140–200 ns 实测、shape 索引表与站点 IC、验收阈值 | 改 `obj[key]` 性能 / VM 卡死 / P1-g |
| [design-select-popup.md](design-select-popup.md) | **`<select>` 下拉菜单**（设计记录）：为什么画在 view 自己的 surface 上、PopupMenu 双模式、输入路由、已知限制 | 改下拉菜单 / 表单控件输入 / 加原生 popup |
| [design-tab-teardown.md](design-tab-teardown.md) | **关 tab / view 拆除生命周期**（设计记录）：引擎线程独占、reap 队列、realm teardown 统一入口、文档级资源清理（字体） | 改关闭/销毁路径、页面资源清理、`agave_webview_destroy` |
| [design-render-backend.md](design-render-backend.md) | **S3：多 tab 并行与可插拔渲染后端**（设计记录）：local/进程/RVVM 三后端、渲染后端协议 v1（命令/事件/帧/服务）、逐调用 GL 转发实测（`bench_ecall`）、B0–B5 分批与验收 | 做多 tab 并行/隔离、跨进程或 RVVM 渲染后端、评估 GL 合成 |
| [design-shell-singleton.md](design-shell-singleton.md) | **单实例 shell**（设计记录）：一个 profile 一个浏览器进程、第二次启动的命令接力协议（`--new-tab`/`--new-window`）、同进程多窗口模型、失败模式 | 改启动流程/多窗口/`--userdata` 语义、加第二个实例才发现的行为 |
| [design-shell-ui.md](design-shell-ui.md) | **壳 UI 组件化 + 平台 ops**（设计记录）：`UiChrome/UiWidgets/UiTheme` 分层、自绘 `UiMenu`/`UiMenuHost`（Chrome 形状菜单、分层弹窗）、`shell_ops_t` OS 缝合口、亮暗/DPI 主题、无头 `--ui-shot` 验证 | 改工具栏/标签栏/主题/DPI、改菜单、加壳 UI 控件、把 OS 调用从 shell 里挪走 |
| [design-css-background-layers.md](design-css-background-layers.md) | **CSS 多背景层 + 逐层渐变**（设计记录）：渐变从 `RenderStyle` 单值迁到 `BackgroundLayer`、`background` 简写 `<box>` 语义、圆角渐变填充、box-shadow spread、textarea 占位符；只做百度输入框可用的标准子集 | 改背景绘制 / 渐变 / box-shadow / 控件占位符 |
| [design-hidpi.md](design-hidpi.md) | **显示 DPI：页面按 devicePixelRatio 渲染**（设计记录）：`pageZoomFactor = pageZoom × deviceScale`、布局 px = 设备 px、为什么不加绘制变换、各层改动、`--device-scale`、已知边界 | 改 DPI/缩放/`devicePixelRatio`/`@media` 断点/`--shot-rect` 换算 |
| [dev-onboarding.md](dev-onboarding.md) | 代码在哪、**我要改 X 去哪**、症状→先查哪 | 第一次改代码，或换子系统 |
| [dev-app-host-new-app.md](dev-app-host-new-app.md) | **从零新建 app_host 应用**：hello-native 模板、manifest/能力、View-only 与 App Realm 形态、窗口/路径约定、调试与发布清单 | 新建桌面应用 / 写最小 host 页面 / 自查配置 |
| [dev-build-and-run.md](dev-build-and-run.md) | 工具链、构建路径、改什么重编什么、产物拓扑、环境坑 | 编不动 / 跑不起来 |
| [dev-exe-cli.md](dev-exe-cli.md) | **各 exe 命令行参考**：`agave_shell` / `agave_app` / `agave_view_host` / `agave_render_host` / `agave_multiview_probe` / `agave` 启动器 / 辅助探针的参数、退出码、环境变量速查 | 想查某个 exe 支持哪些参数 |
| [dev-debugging.md](dev-debugging.md) | 无头探针、日志、环境变量全表、cdb、噪音对照、A/B、Chrome 对拍 | 页面不对、崩了、卡住、想查 Chrome 怎么算 |
| [dev-tests.md](dev-tests.md) | **测试清单**：29 个 `run_*.ps1` 套件的覆盖/依赖/判据、改动→该跑哪些、加回归页的写法、fixture 在哪 | 改完代码要验证 / 想知道有没有现成测试 |
| [dev-conventions.md](dev-conventions.md) | 提交信息、回归页、文档更新、代码风格 | 提交前 |
| [hist-lessons.md](hist-lessons.md) | R 系列经验库：现象 → 根因 → 修法 → 验证 | 遇到眼熟的 bug、想推翻旧结论 |
| [plan-roadmap.md](plan-roadmap.md) | 待办与验收标准（P0/P1/P2） | 想知道"接下来做什么" |
| [plan-argus-app.md](plan-argus-app.md) | **agave 承载 Argus 应用**：薄宿主/运行时链路、已关闭 UI 缺口、剩余项与验收入口 | 继续 Argus 兼容/收尾验收 |
| [plan-app-host-api.md](plan-app-host-api.md) | **app_host 原生 API 体系改进计划**：新应用走全局 `host` + manifest 能力 + 句柄/服务/任务，Electron 兼容层保留；M0/M0.5 引擎硬关卡 + M1–M8 已落地验收，M9 待实现接口按 dyTest 电脑版需求驱动 | 实施/评审 app_host 新接口体系 |
| [plan-app-virtual-origin.md](plan-app-virtual-origin.md) | **app_host 应用虚拟源（web origin）设计与实施记录**：`https://appassets.agave.invalid` 内部 HTTPS 源、引擎资源拦截钩子、`web.root` + `host.web.route`、dyTest 去环回/shim 适配（M10 已完成） | 做应用内虚拟源 / 把页面从 file://+环回迁到同源 HTTPS |
| [plan-window-frame.md](plan-window-frame.md) | **app_host 窗口外框形态（window.frame）设计与实施记录**：`custom` 无边框自绘 vs `system` 原生标题栏/系统按钮、四个窗口约束、`window.open` 覆盖与只读 `frame`、dyTest 适配（M11 已完成） | 需要原生窗口外框 / 自绘标题栏 / 禁用关闭或最大化 |
| [plan-app-host-sdk.md](plan-app-host-sdk.md) | **app_host 本机 npm SDK 计划**：仓库内 `npm run build/link/package/test`、仓库外 `agave-app` dev/pack、包结构与验收 | 仓库外应用集成 app_host / 用 npm 方式开发与打包 |
| [plan-app-host-sdk-v02.md](plan-app-host-sdk-v02.md) | **app_host SDK v0.2 文件管理器产品化能力**：fs.openRoot/volumes/knownRoots/trash、rich stat/list、结构化错误码、shell.openPath、clipboard 文件读写；file-manager 对接 | 推进 SDK 增量 / file-manager 产品化 |
| [plan-app-host-sdk-v03.md](plan-app-host-sdk-v03.md) | **app_host SDK v0.3 异步文件任务**：copy/move/remove 后台执行、进度事件、AbortSignal 取消与部分目标清理；file-manager 进度条/取消/冲突策略 | 推进 SDK 增量 / file-manager 产品化 |
| [plan-app-host-sdk-v04.md](plan-app-host-sdk-v04.md) | **app_host SDK v0.4 多位置**：目录句柄跨根 copyTo/moveTo；file-manager 左侧位置栏/快速访问盘符/跨盘历史与剪贴板 | 推进 SDK 增量 / file-manager 整机浏览 |
| [plan-file-manager-windows-ui.md](plan-file-manager-windows-ui.md) | **file-manager Windows 11 风格 UI 改造**：命令栏+地址栏+单导航窗格+按需详情/日志抽屉、行内重命名/新建、拖放与键盘对齐（W0 骨架 / W1 交互 / W2 视觉） | 改 file-manager 布局与交互 / 验收 Windows 风格 |
| [plan-electron-to-host-api-migration.md](plan-electron-to-host-api-migration.md) | **Electron 应用渐进迁移计划**：逐应用盘点/补契约/新入口验收/切换默认入口/兼容层收敛，含 API 映射表与验收清单 | 存量 Electron 应用升级到新 API |
| [arch-app-host-api.md](arch-app-host-api.md) | **app_host 原生 API 参考（契约 v1）**：D1–D15（含通用能力/agave 自有风格总纲）、manifest、全局 `host`、错误码/取消、broker 信封、服务清单、退出状态机、Electron 兼容映射表 | 写/评审新 app_host 应用、核对接口契约 |
| [plan-media-live.md](plan-media-live.md) | **直播/RTSP 媒体支持计划**：通用 live 语义、测试夹具、验收与进度 | 做 PC 端 RTSP 预览/回放，或改 `<video>` 直播能力 |
| [plan-media-hls.md](plan-media-hls.md) | **HLS/M3U8 媒体支持计划**：`<video>` 原生 HLS（无 MSE）、引擎侧抓取/本地合成播放列表、VOD/live、AES-128/fMP4、夹具与进度 H0–H4 | 做 HLS 播放/排查 m3u8，或改 `<video>` 媒体层 |
| [plan-realm-document-binding.md](plan-realm-document-binding.md) | **realm document 绑定实施计划 B0–B4**（自包含、断点续做）：文件拆分、步骤、命令、进度表 | 接手/继续 R130 之后的 realm 修复 |
| [ref-virtpass-browser.md](ref-virtpass-browser.md) | **virtpass_browser v1**（跨仓库接口规格，交付 RVVM 侧）：两跳拓扑、共享控制块、ecall 表、中断/帧搬运、RVVM 侧待实现清单、验收 | 做 S3 B3（RVVM 渲染后端）/ 与 RVVM 侧对接 |
| [ref-ant-engine.md](ref-ant-engine.md) | ant/桥接**哪份是真的**、改引擎链路、ant 的反直觉 | 碰到 JS 引擎、桥接、worker、wasm |
| [ref-code-index.md](ref-code-index.md) | 函数/机制锚点索引 | 知道机制名、要找函数 |
| [ref-progressive-repaint.md](ref-progressive-repaint.md) | 渐进式重绘（progressive repaint，tile16）：Canvas2D 与 CSS 背景的开关、行为、代码锚点、限制、回归 | 改 Canvas/背景渐进重绘、用 `AGB_PROGRESSIVE_CANVAS` / `AGB_PROGRESSIVE_BACKGROUND` |

## 常见路径

- **新人**：`AGENTS.md` → [arch-overview.md](arch-overview.md) → [dev-onboarding.md](dev-onboarding.md) → [arch-status.md](arch-status.md)。
- **新建 app_host 应用**：[dev-app-host-new-app.md](dev-app-host-new-app.md) → `examples/app_host/hello-native/` → [arch-app-host-api.md](arch-app-host-api.md)。
- **改代码**：[dev-onboarding.md](dev-onboarding.md) §3 → [arch-rendering.md](arch-rendering.md)（布局/绘制）→ [ref-code-index.md](ref-code-index.md) → [dev-build-and-run.md](dev-build-and-run.md)。
- **查 bug**：[dev-debugging.md](dev-debugging.md) → [arch-capability-gaps.md](arch-capability-gaps.md) → [hist-lessons.md](hist-lessons.md)（布局问题先看 [arch-rendering.md](arch-rendering.md) §7）。
- **查内存**：[arch-memory-baseline.md](arch-memory-baseline.md) → [dev-debugging.md](dev-debugging.md) §3（诊断开关与坑）→ `tools/measure_app_memory.ps1`（场景测量脚本）。
- **验证改动**：[dev-tests.md](dev-tests.md)（该跑哪个套件 + 怎么加回归页）→ [dev-debugging.md](dev-debugging.md) §4（Chrome 对拍）。
- **做设计**：[design-frame-window.md](design-frame-window.md) / [design-per-view-js-context.md](design-per-view-js-context.md) → [hist-lessons.md](hist-lessons.md)。

## 维护规则

- 修掉一个缺陷 → [hist-lessons.md](hist-lessons.md) 追加 `R<n>`（现象/根因/修法/验证，带代码锚点）。
- 能力变了 → 更新 [arch-status.md](arch-status.md) + [arch-capability-gaps.md](arch-capability-gaps.md) 的实测值。
- 线程 / 所有权 / realm / 模块 / 下载边界变了 → 改对应的 `arch-*.md`，不要只改设计记录。
- 新的设计决策 → 新建 `design-*.md`，顶部写"设计记录，不是现状"。
- 新的待办 → [plan-roadmap.md](plan-roadmap.md)；完成项保留验收记录。
- 操作手法（命令、环境变量、坑）→ 只写在 `dev-*.md`；`AGENTS.md` 不重复细节。
- 命名：全小写 kebab-case；只有 `README.md` / `AGENTS.md` 大写；不要 `handover`、日期、`final`。
