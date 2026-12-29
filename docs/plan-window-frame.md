# 计划：app_host 窗口外框形态（window.frame）与 dyTest 适配

> 最后核对：2026-12-29。状态：**已完成实施（M11，2026-12-29）**。实施记录见文末 §9。
> 相关：[arch-app-host-api.md](arch-app-host-api.md)、[plan-app-host-api.md](plan-app-host-api.md)、[dev-app-host-new-app.md](dev-app-host-new-app.md)。
> 背景：app_host 目前所有窗口都走无边框自绘路径（`WM_NCCALCSIZE` 返回 0、`WM_NCHITTEST` 自算缩放/拖拽），页面必须自己画标题栏并调用 `host.window.current.*`。dyTest 电脑版最小页面没有自绘标题栏，因此窗口没有关闭/最大化入口。

## 1. 结论

**在 app_host 引入通用的窗口外框形态配置：窗口创建时选择 `system`（原生标题栏/边框/系统按钮）或 `custom`（现有无边框自绘路径，默认值）。**

- manifest 的 `window` 对象新增：
  - `frame: "system" | "custom"`，默认 `"custom"`，保持既有应用行为不变；
  - `resizable`、`minimizable`、`maximizable`、`closable` 四个布尔约束，默认均为 `true`。
- `system`：宿主按约束组装 `WS_OVERLAPPEDWINDOW` 子样式，交给 Windows 默认非客户区/命中测试/系统菜单；不挂 webview 的 `WM_NCHITTEST` 转发子类，不调用自定义 DWM 扩展。系统标题栏按钮由 Windows 直接生效，不受 `capabilities.window` 控制。
- `custom`：保持现有 `WM_NCCALCSIZE` 去非客户区、`WM_NCHITTEST` 自算缩放与拖拽的路径；`resizable:false` 时不再返回缩放命中，其余约束同样限制系统命令与编程调用。
- 两种模式共用：`closing` 握手、`resize/minimize/restore/maximize/title/enter-fullscreen/leave-fullscreen` 事件、`setTitle`、`setFullscreen`、最小尺寸（`WM_GETMINMAXINFO`）、退出状态机。
- `window.open(options)` 可对子窗口覆盖 `frame` 与四个约束；未写字段继承 manifest 默认值。子窗口仍保持既有行为：不继承 manifest 的 `minSize`/`icon`/`backgroundColor`。
- 窗口句柄/状态只读暴露 `frame`：`host.window.current.frame`、`window.open()` 返回值 `handle.frame`、`host.window.get/list()` 返回的 handle 以及 broker 描述对象。页面据此决定是否需要自绘标题栏。
- 约束字段同时约束系统入口与编程入口：不满足时编程调用返回 `E_CAPABILITY`（消息说明是窗口约束，不静默成功）；窗口销毁/应用退出流程不受 `closable:false` 阻挡。
- **不在 v1 做**运行时 `setFrame()` 动态切换，也不新增 `frameless` 等别名；窗口形态只在创建时确定。

## 2. 现状基线（2026-12-29）

- `examples/app_host/app_manifest.h/.cpp` 的 `window` 仅解析 `entry/title/size/minSize/icon/backgroundColor`，无 `frame` 与约束字段。
- `examples/app_host/main.cpp`：
  - `createAppWindow()` 以 `WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN` 创建窗口，但 `appWndProc` 的 `WM_NCCALCSIZE` 无条件返回 0、`WM_NCACTIVATE` 返回 TRUE、`WM_NCHITTEST` 调用 `appWindowHitTest()`；`prepareDwmFrame()` 扩展 DWM 客户区；`attachViewHitTest()` 给 webview 子窗口挂 `WM_NCHITTEST` 转发子类。
  - broker `window.open` 只解析 `entry/title/size/capabilities`，子窗口 `createHostWindow()` 不传 manifest 默认值。
  - broker `window` 的 `close/minimize/maximize/restore` 只检查 `capabilities.window` 白名单，没有窗口约束检查。
  - `windowStateJson()` / `windowHandleDescriptor()` / `MakeHostConfigJson()` 不暴露 frame。
- `examples/app_host/runtime/host/host.js`：`makeWindowHandle()` 返回 `{id, windowId, title, state}` 及方法；`host.window.current` 由 `CFG.window` 构造。
- dyTest `pc/app.manifest.json` 未声明 `window.frame`；`pc/web/index.html` 是最小搜索页，无自绘标题栏。

## 3. 目标与非目标

**目标**

- 新应用只需在 manifest 写 `"window": { ..., "frame": "system" }` 即可获得原生标题栏、边框、关闭/最小化/最大化按钮与系统菜单。
- 默认不写 `frame` 的旧应用继续无边框自绘，既有测试全部不回归。
- `window.open` 支持 `frame` 与约束覆盖，返回 handle 可直接读到 `frame`；非法值在创建前以 `E_BAD_ARG` 拒绝。
- `host.window.current.frame` / `handle.frame` 只读；窗口句柄和 `window.open` 描述均包含该字段。
- 约束为 false 时，系统按钮/菜单与编程方法都不可用；失败的编程调用返回 `E_CAPABILITY`，不产生“调用成功但窗口没变”的假象。
- dyTest 电脑版只改 manifest 与验收脚本（不写特例、不补自绘标题栏）即切换到 system frame；重新构建安装到 `E:\dytest_INSTALLED` 验证。
- app_host 测试套件新增 M11 夹具，覆盖 system/custom 布局差异、约束、子窗口覆盖、非法 manifest、closing 握手与退出。

**非目标（首期不做）**

- 不提供 `host.window.current.setFrame()` / `setResizable()` 等运行期切换 API。
- 不实现 macOS/Linux 原生标题栏适配（当前 app_host 窗口层仅 Windows 实现；字段契约保持平台中立）。
- 不改 Electron 兼容层 `window.create` 的既有参数语义（新式应用统一通过 manifest + `host.window` 配置）。
- 不调整页面布局/标题栏 CSS，也不处理无边框窗口的自绘标题栏模板。

## 4. 设计

### 4.1 manifest 契约

```json
{
  "window": {
    "entry": "web/index.html",
    "title": "dyTest",
    "size": [980, 680],
    "minSize": [720, 480],
    "frame": "system",
    "resizable": true,
    "minimizable": true,
    "maximizable": true,
    "closable": true
  }
}
```

- `frame` 必须是字符串 `"custom"` 或 `"system"`；其他值/类型在 manifest 校验阶段失败并报 `window.frame must be "custom" or "system"`。
- `resizable` / `minimizable` / `maximizable` / `closable` 必须是布尔值；省略取 `true`。
- `HostManifest` 新增 `windowFrame`（`WindowFrameCustom`/`WindowFrameSystem`）与四个布尔值，默认 `custom` + `true`。

### 4.2 窗口创建与 Win32 消息分流

`AppWindow` 增加 `systemFrame` 与四个约束字段，创建时确定、运行期不变。

- **system 模式样式**（`createAppWindow`）：
  - 基础仍是 `WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN`；
  - `resizable:false` 去掉 `WS_THICKFRAME`；
  - `minimizable:false` 去掉 `WS_MINIMIZEBOX`；
  - `maximizable:false` 去掉 `WS_MAXIMIZEBOX`；
  - `closable:false` 去掉 `WS_SYSMENU`（关闭按钮与系统菜单的关闭项随之消失）；
  - 窗口位置/尺寸仍按 manifest `size`/`minSize` 与现有居中逻辑；客户区由 Windows 自动扣除标题栏/边框，webview 按 `GetClientRect` 填满客户区。
- **system 模式消息**：
  - `WM_NCCALCSIZE` / `WM_NCACTIVATE` / `WM_NCHITTEST` 交 `DefWindowProcW`，不使用自定义裁切与命中；
  - `prepareDwmFrame()` 跳过（不扩展客户区、不做自定义圆角/边框色/DWM 无动画）；
  - `attachViewHitTest()` 不挂子类，webview 子窗口不转发 `WM_NCHITTEST`；
  - `WM_SYSCOMMAND`：`SC_SIZE` 在 `resizable:false`、`SC_MINIMIZE` 在 `minimizable:false`、`SC_MAXIMIZE` 在 `maximizable:false`、`SC_CLOSE` 在 `closable:false` 时直接忽略；
  - `WM_CLOSE`：`closable:false` 且非退出/销毁流程时忽略；应用退出（`host.app.quit`/退出状态机）直接 `DestroyWindow`，不受阻。
- **custom 模式**：保留现有创建样式、`prepareDwmFrame`、`attachViewHitTest`、`WM_NCCALCSIZE`/`WM_NCHITTEST` 逻辑；`windowFrameHitTest()` 在 `resizable:false` 时跳过边框缩放命中；顶部拖拽区逻辑照旧。`WM_SYSCOMMAND`/`WM_CLOSE` 约束同样生效，避免热键绕过。
- **共用**：`WM_GETMINMAXINFO` 最小尺寸限制、`WM_SIZE`/`WM_SHOWWINDOW`/`WM_SETFOCUS` 事件、`WM_CLOSE` 的新式 `closing` 握手、`setFullscreen` 保存/恢复样式。`setFullscreen` 保存的 `savedStyle` 包含当前约束样式，恢复后保持创建时约束。

### 4.3 `window.open` 覆盖与继承

- 选项新增：
  - `frame?: "system" | "custom"`；
  - `resizable? / minimizable? / maximizable? / closable?: boolean`。
- 子窗口默认形态 = manifest 的 `window.frame` 与四个约束；显式选项逐项覆盖。
- 非对象/类型非法（如 `frame:"native"`、`resizable:"yes"`）返回 `E_BAD_ARG`，不创建窗口。
- 子窗口 `capabilities` 省略时仍按现有规则继承 manifest；本次不改变子窗口的 `minSize`/`icon`/`backgroundColor` 继承行为。
- `createHostWindow()` 增加可选窗口形态参数（主窗口直接取 manifest；子窗口由 broker 传入继承+覆盖后的形态）。

### 4.4 只读 `frame` 描述与 host.js

- C++ `windowHandleDescriptor()` / `windowStateJson()` / `MakeHostConfigJson()` 的窗口对象增加 `"frame": "system" | "custom"`。
- `host.js` `makeWindowHandle(info)` 用 `Object.defineProperty(handle, 'frame', { value: normalizeFrame(info.frame), enumerable: true })` 定义只读字段（默认 `writable:false`）；`CFG.window.frame` 传入 `host.window.current`。
- `host.window.open()` 原样透传 `frame` 与四个约束到 broker；返回 handle 的 `handle.frame` 可直接读取。
- `frame` 只是只读信息，不影响 `capabilities.window` 的权限判定。

### 4.5 约束与编程调用

- broker `window` 方法执行前检查目标窗口约束：
  - `minimize`：`minimizable:false` 拒绝；
  - `maximize`：`maximizable:false` 拒绝；
  - `restore`：在 `minimizable:false` 且当前最小化、或 `maximizable:false` 且当前最大化时拒绝？——**简化并明确**：`restore` 属于恢复窗口状态，不作为独立用户能力约束；但当目标处于被禁止状态时不应出现（最小化/最大化已在入口禁止），因此 `restore` 始终允许；对 system 标题栏按钮而言 Windows 已按样式隐藏按钮；
  - `close`：`closable:false` 拒绝（`window.close()` 返回 `E_CAPABILITY`）；退出流程不受阻；
  - `setFullscreen`: 两种模式均可用；进入全屏不受 `resizable` 约束，退出恢复创建样式。
  - `focus`、`setTitle`、`getState` 不受四个约束影响。
- 拒绝时统一返回 `E_CAPABILITY`，错误消息形如 `window is not closable` / `window is not minimizable` / `window is not maximizable`。
- 系统标题栏按钮/系统菜单/热键入口（`WM_SYSCOMMAND`）与服务端 broker 使用同一组约束，避免 UI 与 API 行为不一致。
- `WM_SYSCOMMAND` 的 `SC_RESTORE`、`SC_MAXIMIZE` 等按上面同样映射；`SC_CLOSE` 走 `requestCloseWindow()` 前先检查 `closable`。

### 4.6 事件与生命周期

- `WM_SIZE` 的 minimize/restore/maximize 判定与事件发送沿现有逻辑；system 模式由 Windows 默认处理产生的 `WM_SIZE`/`WM_SYSCOMMAND` 仍进入 `appWndProc`。
- `WM_CLOSE` 对 `closable:false` 在非退出状态直接忽略；`window.close()` 在 broker 层先拒绝，不会触发 `closing`。
- `host.app.quit` / `WM_QUERYENDSESSION` / 退出超时销毁继续使用直接销毁窗口路径，确保 `closable:false` 不会让应用无法退出。
- `setFullscreen(true)` 保存创建时的完整 style/exStyle/rect；`setFullscreen(false)` 原样恢复，不重新套用约束样式，避免约束在退出全屏后漂移。

## 5. dyTest 电脑版适配

- `pc/app.manifest.json`：`window` 增加 `"frame": "system"`；其余字段不变（`capabilities.window` 不声明也不影响原生系统按钮）。
- `pc/web/index.html`：不需要自绘标题栏；页面仍保持最小搜索页。
- `pc/tools/run_demo.ps1`：验收报告增加 `windowFrame`（读取 `host.window.current.frame`，以及用 Win32 检查主窗口存在 `WS_CAPTION`/`WS_THICKFRAME`/`WS_MINIMIZEBOX`/`WS_MAXIMIZEBOX`/`WS_SYSMENU` 且客户区小于窗口高度）。README/文档记录窗口形态决策。
- 部署：重新构建 `agave_app.exe`/`libagave.dll` 等并部署到 `E:\dytest_INSTALLED`（改名 `dyTest.exe`），保留安装目录 `config.json` 与数据；从安装目录运行 `run_demo.ps1` 验证系统外框与搜索闭环。

## 6. 测试计划（tools/run_app_host_api_tests.ps1 新增 M11）

新增夹具（`examples/app_host/tests/`）：

1. `native-m11-window-system`：manifest `window.frame="system"`，主页面报告 `host.window.current.frame`；App Realm 主进程用 `host.window.open` 打开一个 `frame:"custom"` 子窗口并检查 `handle.frame === "custom"`、子页面 `host.window.current.frame === "custom"`；非法 `frame` 覆盖返回 `E_BAD_ARG`；随后正常关闭并退出。
2. `native-m11-window-constrained`：manifest `frame:"system"` 且 `resizable/minimizable/maximizable/closable=false`；页面报告 `frame==="system"`，调用 `minimize()/maximize()/close()` 均得到 `E_CAPABILITY`；`getState()` 仍可用；完成后通过 `host.app.quit` 退出（验证 `closable:false` 不阻塞退出）。
3. `native-m11-window-custom`：manifest `frame:"custom"`，页面报告 `frame==="custom"`，验证默认自绘路径仍可用 `minimize/maximize/restore` 与 `closing` 握手。
4. 非法 manifest 校验：复制 `native-m11-window-system`，把 `window.frame` 改为 `"native"` 或把 `resizable` 改为字符串，启动应非 0 退出并输出明确校验错误（至少覆盖 frame 非法值）。

PowerShell 检查（P/Invoke `GetWindowLong`/`GetClientRect`/`GetWindowRect`）：

- system 主窗口：style 含 `WS_CAPTION(0x00C00000)`、`WS_THICKFRAME(0x00040000)`、`WS_MINIMIZEBOX(0x00020000)`、`WS_MAXIMIZEBOX(0x00010000)`、`WS_SYSMENU(0x00080000)`；客户区高度 < 窗口高度 - 20。
- constrained 主窗口：style 不含 `WS_THICKFRAME/WS_MINIMIZEBOX/WS_MAXIMIZEBOX/WS_SYSMENU`，但仍含 `WS_CAPTION`；客户区高度同样小于窗口高度。
- custom 主窗口：客户区宽高约等于窗口外框（无系统标题栏扣减），页面报告 `frame:"custom"`。
- 既有 168 项全部保持通过。

## 7. 影响文件清单

- `examples/app_host/app_manifest.h` / `app_manifest.cpp`
- `examples/app_host/main.cpp`
- `examples/app_host/runtime/host/host.js`
- `tools/run_app_host_api_tests.ps1` + 新夹具 `examples/app_host/tests/native-m11-window-*`
- `docs/arch-app-host-api.md`（manifest schema、`host.window` 表、错误语义）
- `docs/dev-app-host-new-app.md`（无边框默认说明改为可配置，给出 system 示例）
- `docs/README.md`（索引新增本计划）
- dyTest：`pc/app.manifest.json`、`pc/tools/run_demo.ps1`、`pc/README.md`、`docs/PC端实现总览与决策记录.md`

## 8. 验收标准

- 默认/`custom` 应用行为与现有测试完全一致，无回归。
- 配置 `frame:"system"` 后窗口出现 Windows 原生标题栏与系统按钮，可直接关闭/最小化/最大化/拖动/缩放；约束为 false 时对应系统入口与编程调用都不可用（编程调用 `E_CAPABILITY`）。
- 子窗口 `window.open({frame:"custom"})` 在 system 宿主上得到无边框窗口，`handle.frame` 与子页面 `host.window.current.frame` 一致为 `"custom"`。
- 非法 manifest 与非法 `window.open` 参数明确报错，不静默降级。
- app_host 全量测试通过（原 168 项 + 新增 M11 项）；dyTest 端到端脚本 `DYTEST-PC-DEMO=PASS` 且报告 `windowFrame:"system"`，从 `E:\dytest_INSTALLED` 启动实测正常。

## 9. 实施记录

**2026-12-29，M11 已完成。**

- **manifest**：`examples/app_host/app_manifest.h` 新增 `WindowFrameMode { WindowFrameCustom, WindowFrameSystem }` 与 5 个窗口形态字段（默认 `custom` + 四个 `true`）；`app_manifest.cpp` 校验 `window.frame` 枚举与四个约束布尔类型，非法值在启动阶段报错（`window.frame must be "custom" or "system"` / `window.<name> must be a boolean`）。
- **窗口创建/消息**：`examples/app_host/main.cpp` 的 `WindowShape` 加入 `AppWindow`；`system` 模式按约束裁剪 `WS_THICKFRAME/WS_MINIMIZEBOX/WS_MAXIMIZEBOX/WS_SYSMENU`，跳过 `prepareDwmFrame` 与 `attachViewHitTest`，`WM_NCCALCSIZE/WM_NCACTIVATE/WM_NCHITTEST` 交 `DefWindowProcW`；两种模式都在 `WM_SYSCOMMAND`/`WM_CLOSE` 检查约束（`closable:false` 只阻止运行期用户关闭，`host.app.quit` 等退出流程仍直接销毁）；`custom` 模式保持原路径，`resizable:false` 不再命中缩放边框。
- **broker/句柄**：`window.open` 新增 `frame/resizable/minimizable/maximizable/closable` 选项，默认继承 manifest，非法值 `E_BAD_ARG`；`window.minimize/maximize/close` 在对应约束为 false 时返回 `E_CAPABILITY`（`restore/focus/setTitle/setFullscreen` 不变）；`windowHandleDescriptor`/`windowStateJson`/`MakeHostConfigJson` 均带 `"frame"`；`host.js` 用 `Object.defineProperty` 暴露只读 `handle.frame`，`host.window.current.frame` 直接可用。`window.open` 子窗口仍按既有行为不继承 `minSize/icon/backgroundColor`，但继承窗口形态并被显式选项覆盖。
- **测试**：新增夹具 `examples/app_host/tests/native-m11-window-system`、`native-m11-window-constrained`、`native-m11-window-custom` 与 `tools/run_app_host_api_tests.ps1` 的 `Invoke-NativeM11WindowFrameTest`（含 Win32 `GetWindowLong/GetClientRect/GetWindowRect` 检查、系统窗口 `WM_CLOSE` 进入 `closing` 握手/`closable:false` 忽略 `WM_CLOSE`，以及非法 manifest 用例）。全量结果：**184 passed / 0 failed**（原 168 项 + 16 项 M11；`native-m11 system` style=0x16CF0000、window=640x420/client=625x382；constrained style=0x16C00000、window=560x360/client=545x322；custom window=520x340/client=520x340）。
- **dyTest 适配**：`pc/app.manifest.json` 的 `window` 增加 `"frame": "system"`；`pc/web/index.html` 报告 `windowFrame`；`pc/tools/run_demo.ps1` 增加 `host.window.current.frame === "system"` 与原生窗口样式/非客户区检查（`style=0x16CF0000 window=980x680 client=965x642`），`DYTEST-PC-DEMO=PASS`。
- **部署验证**：新 `agave_app.exe`（改名 `dyTest.exe`）、`libagave.dll`、`antjsb.dll`、`prelude.js`、`polyfills.js`、`agave/app_runtime/host/host.js` 与 dyTest `resources/app`（manifest/main.js/index.html）已部署到 `E:\dytest_INSTALLED`（保留安装目录运行数据，安装文件为 Medium 完整性）。从安装目录以 `E:\dytest_INSTALLED\resources\app` 启动实测：窗口 `style=0x16CF0000 window=980x680 client=965x642`，页面报告 `windowFrame:"system"`、`origin:"https://appassets.agave.invalid"`，搜索“爱情” total=28 / shown=20，`/api/quit` 后退出码 0。
- **文档同步**：`docs/arch-app-host-api.md`、`docs/dev-app-host-new-app.md`、`docs/README.md` 已更新窗口形态契约、字段与索引。