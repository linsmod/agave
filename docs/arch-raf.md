# requestAnimationFrame（当前实现）

> 状态：**当前态，最后核对 2026-12-29**。rAF 是宿主渲染帧的原生钩子（接口和队列都在 C++，
> 不是 `prelude.js` 垫片）：可见 view 的每帧在布局/绘制之前执行回调，隐藏 view 冻结，并按刷新节拍合并帧。
> 帧泵与多 tab 调度见 [arch-overview.md](arch-overview.md)；渲染管线见 [arch-rendering.md](arch-rendering.md)。

## 1. 调用链

```text
引擎线程循环（AgaveWebView.c / examples/render_host/main.c）
  └─ 可见 view → macross_view_update()
       ├─ AntRuntime::activateContext(view)
       ├─ AntRuntime::runAnimationFrames()      ← 每刷新间隔最多一次
       │    ├─ 跳过：隐藏 view / 未到 interval / 无文档
       │    ├─ 收集当前 view 的 live 文档 realm（按 realm 去重）
       │    ├─ antb_realm_enter + activateDocument
       │    └─ 交换 DocumentRuntime::rafQueue → batch
       │         └─ antb_call(cb, window, ts) 逐个执行（同一帧共用 ts）
       ├─ view->view->paintView()               ← 当帧布局 + 绘制
       └─ pumpAsyncRequests() / 帧统计
```

隐藏 view 只走 `macross_view_pump()`，不调用 `macross_view_update()`，因此 rAF 队列保留但不执行；
`setViewVisible(visible)` 恢复可见时把 `lastRafMs` 清零，回到可见后的第一帧立即跑 rAF。
完整的页面队列随 realm 销毁，导航/iframe teardown 不需要单独清理回调。

## 2. 调度与节拍

- `AntRuntime.cpp` 的 `RuntimeState::lastRafMs` 记录上次执行 rAF 的 QPC 毫秒时间；间隔由
  `rafFrameIntervalMs()` 决定：默认取主显示器 `GetDeviceCaps(VREFRESH)` 换算成整毫秒
  （60 Hz → 16 ms），非 30–240 Hz 或拿不到时回退 16 ms。
- 环境变量 `AGB_FRAME_MS`（1–1000 ms）覆盖间隔，测试用 `16` 固定节拍；`AGB_RAF_LOG=1`
  在 runner 调用出错时向 stderr 打 `[raf] view=... doc=...: ...`。
- 帧节拍依赖引擎循环的实际唤醒粒度：`AgaveWebView.c` 的引擎线程和 `render_host` 主循环用
  `timeBeginPeriod(1)`，控件引擎循环在活跃时 `Sleep(3)`（空闲 12 ms）、`render_host` 每圈 `Sleep(4)`。
  本机约 56 fps（1000 ms 约 55 帧，平均 ~18 ms/帧）。
- 一帧内所有文档 realm 共用同一个 `lastRafMs`，即一个 view 一帧；不是每个回调一帧，也不是
  每个引擎循环迭代一帧。

## 3. 原生接口与队列（C++）

`installGlobalApi()` 在每个 realm 的 window/global 上注册原生方法，`prelude.js` 不再安装 rAF：

- `requestAnimationFrame(cb)`（`globalRequestAnimationFrame`）：非函数用 `antb_throw_type_error` 抛
  `TypeError("Failed to execute 'requestAnimationFrame': parameter 1 is not of type 'Function'.")`；
  成功后返回该 realm 递增的数值 id，回调 retain 后压入当前 `DocumentRuntime::rafQueue`。
- `cancelAnimationFrame(id)`（`globalCancelAnimationFrame`）：先在 `rafQueue` 中移除并释放待执行回调，
  若回调批正在执行则再查 `DocumentRuntime::rafRunning`，把尚未跑到的同批条目标记取消并释放。
- 分发（`runAnimationFrames()`）：把 `rafQueue` 整体换成空（回调内新注册的 rAF 落到下一帧），
  `rafRunning` 指向当前批；整帧（跨所有 realm 的所有回调）共用一个数值时间戳 `now`（QPC 毫秒，
  `rafNowMs()`）；每个回调 `antb_call(engine, fn, windowGlobal, [ts])`，失败时记录
  `[raf] ...`（`AGB_RAF_LOG=1`）并调 `console.error('uncaught (requestAnimationFrame): ...')`，
  然后继续执行同批剩余回调。单回调前后都校验文档 runtime/generation/realm 仍存活，导航或
  隐藏打断时丢弃剩余批。
- `releaseDocumentRuntime()` 释放该文档 `rafQueue` 中 retain 的回调；导航/iframe teardown 因此
  不会把旧页面回调带进新页面。`this` 是页面全局对象（现有全局对象的同一约定）。

## 4. 代码锚点

- `src/javascript/ant_backend/AntRuntime.cpp`：
  - `RafCallback` / `DocumentRuntime::{rafQueue, rafRunning, rafNextId}`；
  - `globalRequestAnimationFrame()` / `globalCancelAnimationFrame()` / `rafReportError()` / `discardRafBatch()`；
  - `installGlobalApi()` 注册 `requestAnimationFrame` / `cancelAnimationFrame`；
  - `lastRafMs`、`rafNowMs()`、`rafFrameIntervalMs()`、`runAnimationFrames()`、`setViewVisible()`；
  - `releaseDocumentRuntime()` 清理 `rafQueue`。
- `src/javascript/ant_backend/prelude.js`：rAF 仅保留一行说明注释，不再有 JS 队列或 `__agbRunAnimationFrames`。
- `src/javascript/ant_backend/AntRuntime.h`：`AntRuntime::runAnimationFrames()` 声明。
- `src/webview/WebEngine.cpp`：`macross_view_update()` 在 `activateContext()` 之后、`paintView()` 之前调用。
- `src/webview_control/AgaveWebView.c`：`timeBeginPeriod(1)` / `timeEndPeriod(1)` 与引擎循环唤醒。
- `examples/render_host/main.c`：process 后端渲染进程主循环的 `timeBeginPeriod(1)` 与 rAF 路径。
- `CMakeLists.txt`：`agave_render_host` 链接 `winmm`。

## 5. 回归

- `tools/run_raf_tests.ps1`（`tools/pages/cap_raf.html`）：语义（`this`、数值单调时间戳、cancel、
  异常隔离、回调内嵌套下一帧、帧合并约 8–45 ms）和首帧 rAF 改色截图像素。
- `tools/run_hidden_view_tests.ps1`：隐藏时 rAF 计数冻结、显示后恢复增长。
- `tools/run_process_backend_tests.ps1`：process 后端帧循环与既有行为不退化。
