# requestAnimationFrame（当前实现）

> 状态：**当前态，最后核对 2026-12-29**。rAF 不是 `setTimeout(16)` 垫片，而是宿主渲染帧的钩子：
> 可见 view 的每帧在布局/绘制之前执行回调，隐藏 view 冻结，并按刷新节拍合并帧。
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
       │    └─ __agbRunAnimationFrames()
       │         └─ 交换该 realm 的 rAF 队列，逐个 cb.call(window, ts)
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

## 3. 页面侧队列（`prelude.js`）

只在有 `g.document` 的 realm 安装：

- `requestAnimationFrame(cb)`：非函数抛 `TypeError`；返回递增 id；回调进入当前 realm 的待执行队列。
- `cancelAnimationFrame(id)`：可取消待执行队列里的回调，也可在回调批执行期间取消尚未跑到的同批回调。
- `__agbRunAnimationFrames()`：宿主帧入口。重入保护；把待执行队列整体交换出来作为当前批
  （回调内注册的 rAF 落到下一帧）；整批共用一个数值时间戳（`performance.now()`，缺失时
  `Date.now()`）；每个回调 `cb.call(window, ts)`，用 `try/catch` 隔离异常并
  `console.error('uncaught (requestAnimationFrame): ...')`；`finally` 清空当前批。
- 已知边界：`prelude.js` 当前的 `performance.now()` 仍是回退实现（epoch 毫秒），因此 rAF 时间戳
  是单调数值但不是相对 time origin 的 `DOMHighResTimeStamp`；`this` 是页面全局对象而不是
  WindowProxy 包装（本引擎现有全局对象的同一约定）。

## 4. 代码锚点

- `src/javascript/ant_backend/prelude.js`：`_agbRafQueue` / `__agbRunAnimationFrames`（约 1338 行起）。
- `src/javascript/ant_backend/AntRuntime.cpp`：`lastRafMs`、`rafNowMs()`、`rafFrameIntervalMs()`、
  `runAnimationFrames()`、`setViewVisible()`（约 20960–21120 行）。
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
