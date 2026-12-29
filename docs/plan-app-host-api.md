# 计划：app\_host 原生 API 体系（新应用接口）

> 最后核对：2026-12-28。状态：
>
> **M0–M8 已落地并验收（v1 主契约可对外使用）；下一组接口按 dyTest 电脑版需求驱动，见 §4 M9（待实现）。**
>
> （已按架构评审修订；旧 Electron 兼容层继续保留，Argus 完整迁移样板见迁移计划）。
> 范围：
>
> `agave`
>
>  的 
>
> `examples/app_host`
>
> （
>
> `agave_app`
>
> ）新应用接口体系；旧 Electron 兼容层保留。
> 关联：
>
> [plan-argus-app.md](plan-argus-app.md)
>
> （旧应用兼容与 UI 缺口）、
>
> [arch-media.md](arch-media.md)
>
> （引擎媒体能力）、
> `E:\gitee-repos\hikLanPreview\docs\plan-pc-app-host.md`
>
> （新 API 的真实应用样例）。
> 本次修订（2026-12-28）：新增 M0.5 引擎硬关卡；broker 异步传输原语入契约（§2.6）；
> 关闭拦截提前到 M2；M6 拆成 M6a/M6b；M8 LanPreview 改为 “验收子集” 而非替换已发布版。
> 评审补充（2026-12-28）：明确 App Realm 是受信边界；M0.5 覆盖弹窗 / 重定向 / 后续导航与 iframe/Worker；
> M8 明确 “验收子集 → 主路径切换” 两阶段及退出条件。

## 1. 目标与锁定决策

新应用走 app\_host 自有 API：一个全局 `host`、manifest 声明能力、句柄化资源、main 可选；

旧 Electron 应用继续走 `runtime/electron.js` + preload 兼容层，两者在运行时内部共用服务，但新 API 不依赖 Electron 语义。

以下决策已拍板，实施中不回退：



| #   | 决策                                                                                                                                                                                                          |
| --- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| D1  | **main（App Realm）可选**。只有后台任务、原生扩展、多窗口编排才需要 `main.js`；单窗口应用只放页面 + manifest。                                                                                                                                  |
| D2  | **页面可以直接调平台能力**。`host` 在 View 顶层文档与 App Realm 都是同一个全局 `host`，不是 `window.host`；新应用不 `require`/`import` app\_host，避免 CJS/ESM 双轨。                                                                              |
| D3  | **新应用不需要 preload**。`host` 由宿主在顶层文档脚本执行前注入；preload /contextBridge 只属于 Electron 兼容层，不再叫 “自动生成的 preload”。                                                                                                      |
| D4  | **权限两层只留一层半**：manifest 是应用级总授权；`host.window.open({ capabilities })` 只能对子窗口做子集化，单窗口应用不用写。不做 “窗口 services 白名单” 的正交维度。未授权调用统一 `HostError`，`code = "E_CAPABILITY"`。                                             |
| D5  | **平台能力直接走&#x20;**`host.<service>`**；应用私有模块走&#x20;**`host.services.provide`**&#x20;/ 调用 / 事件**。service 层只叫 `provide`，不用 `register`；平台能力不绕进 service。                                                          |
| D6  | **取消语义分开**：dialog / 选择类返回 `{ canceled: true }` 结果（调用点本来就要分支）；长操作 / 任务通过 `AbortSignal` 取消并抛 `E_CANCELLED`。禁止混用。                                                                                              |
| D7  | **文件资源句柄化**：`dialog` 返回 handle；`handle.path` 只读供 UI 展示；读写 / 列目录 / 监听走 handle 方法，不把裸路径当权限。                                                                                                                   |
| D8  | **secrets 两级密钥**：per-app 随机密钥由 Windows DPAPI 保护；多值使用 AES-256-GCM 存储，格式版本化，为备份 / 迁移留余地；密钥不暴露给页面。                                                                                                             |
| D9  | **注入范围由引擎保证**：`host` 只注入顶层应用窗口文档；iframe 与 worker 默认没有 `host`；顶层导航限制在资源根内，外链由 `host.shell.openExternal` 打开。该约束由引擎层实现，不是 host JS 模块自己过滤。                                                                      |
| D10 | **lifecycle、tasks、log 是一等能力**：`second-instance`、`before-quit`、`host.tasks`、`host.log` 第一版就要有；关闭 / 退出时后台任务如何等待与取消必须明确，不能 “以后再说”。                                                                             |
| D11 | **引擎能力不包进 host**：`-webkit-app-region`、`videoWidth/videoHeight`、`streamMode` 等仍归引擎；`host.http` 第一版不做，HTTP 走标准 `fetch`，日后确实缺代理 / 证书时做配置而不是新 API。                                                              |
| D12 | **路径按应用隔离**：`host.paths` 提供 `data/cache/logs/temp/resources`，全部落在按 app id 隔离的目录下；`temp` 使用应用私有目录，不使用系统 `GetTempPathW`。                                                                                      |
| D13 | **兼容层建在同一套服务之上，可退役**：旧 Electron 映射表（如 `safeStorage` → 加解密原语、`app.getPath` → `paths.*`）写进文档；兼容层不得反向决定新 API 形状。                                                                                               |
| D14 | **受信边界在 App Realm，不在 View**：能力授权约束 View / 远程内容与跨 realm 请求；`main.js` 是应用自带受信代码，可 `require` Node 内置模块（`node:http` 等）及随包原生模块（`host.native.load` 是规范入口与生命周期协调，不是防 main 的沙箱）。平台能力的安全边界由 View 注入隔离、句柄权限、宿主来源判定保证。 |
| D15 | **通用能力、agave 自有风格（总纲）**：app_host 接口按通用能力设计和抽象，命名与分组清晰稳定，由真实应用需求驱动增补；agave 是独立品牌，有自己的 API 风格形态，设计上不得有意拟合 Electron。旧 Electron 兼容层只作为存量应用适配器，不得反向决定新 API 形状。 |

## 2. 对外契约基线

### 2.1 Manifest

新应用主入口为 `app.manifest.json`；`package.json` 的 `appHost` 段作为兼容入口（同一 schema，用于已有 package.json 的项目）。

`package.json` 无 `appHost` 且存在 Electron `main`/`preload` 时仍走旧兼容路径，行为不变。



```
{
  "id": "com.example.lanpreview",
  "name": "LanPreview 电脑版",
  "version": "0.4.2",
  "apiVersion": 1,
  "main": "main.js",
  "window": {
    "entry": "web/index.html",
    "title": "LanPreview",
    "size": [1120, 720],
    "minSize": [900, 600],
    "icon": "web/icon.png",
    "backgroundColor": "#f3f3f3"
  },
  "capabilities": {
    "app": ["info", "quit"],
    "window": ["state", "minimize", "maximize", "restore", "close", "open"],
    "paths": ["data", "logs", "temp"],
    "secrets": true,
    "dialog": ["openFile", "openFolder"],
    "fs": ["root", "list", "readText", "write", "mkdir", "rename", "remove"],
    "native": ["native/lanpreview.node"],
    "lifecycle": ["before-quit", "second-instance"],
    "tasks": true,
    "log": true,
    "services": true,
    "shell": ["openExternal", "reveal", "getFileIcon"],
    "clipboard": ["writeText"]
  }
}
```



* `main` 可省略；省略时按 `window` 直接加载页面。
* `window.minSize`（整数 >=100）、`window.icon`（资源根内 .png/.ico）、`window.backgroundColor`（`#RRGGBB`）可选；新式窗口隐藏创建，导航完成且首帧就绪后显示，1.5s 超时兜底；不暴露 Electron 的 `show`/`ready-to-show`。宿主按 manifest `id` 自动设置 AppUserModelId。
* M11 起 `window.frame` 可选 `"custom"`（默认，无边框自绘）/`"system"`（原生 Windows 标题栏与系统按钮），并有 `resizable`/`minimizable`/`maximizable`/`closable` 约束；`host.window.open` 可覆盖、`WindowHandle.frame` 只读，详见 [plan-window-frame.md](plan-window-frame.md)。

* `capabilities` 按服务 / 方法声明；`true` 表示该服务 v1 全部方法，数组为白名单，未声明即未授权。数组写的是**方法名**（如 `paths: ["data","logs"]`、`fs: ["root","list"]`、`window: ["state","open"]`），不是路径/资源名；`services` 支持 `"*"`、`"service"`、`"service.method"`、`"service.event"`；`native` 必须是相对 `.node` 文件白名单数组，`true` 不授予原生加载权限。

* manifest 解析使用递归 JSON 解析器 `app_json.cpp` 并带错误定位，禁止扁平 key 扫描。

* `apiVersion` 是契约版本；运行时拒绝高于自身支持的 `apiVersion` 并给出明确错误。

### 2.2 统一原语与错误



* **query / command**：Promise；长操作支持 `AbortSignal`。

* **resource handle**：自带方法 + `close()`；关闭后调用返回 `E_HANDLE_CLOSED`。

* **subscription**：注册返回取消函数；窗口关闭 / 应用退出时自动清理。

* **错误**：`HostError { code, message, detail? }`；固定错误码见 `arch-app-host-api.md` §4（含 `E_CAPABILITY`、`E_BAD_ARG`、`E_CANCELLED`、`E_HANDLE_CLOSED`、`E_TIMEOUT`、`E_SERVICE_NOT_FOUND`、`E_NATIVE_DENIED`、`E_NATIVE_LOAD`、`E_SECRET_DECRYPT`、`E_IO`、`E_BUSY`、`E_SERVICE`、`E_TASK`）。

* **序列化边界**：跨 App Realm / View Realm 只传 JSON 可表示数据；handle 不跨 realm 传递，跨窗口访问由 main 通过同一授权重新打开或由 service 代办。

### 2.3 `host.services`（应用私有模块）



```
// main.js（可选）
const addon = await host.native.load('native/lanpreview.node');
const records = host.services.provide('records', {
  query: async ({ date }, { signal }) => addon.queryRecords(date),
  events: ['progress'],
});
records.emit('progress', { done: 3, total: 10 });

// view
const rows = await host.services.records.query({ date: '2026-12-28' });
const off = host.services.records.on('progress', (p) => { /* ... */ });
```



* main 入口先于初始窗口加载执行；window 启动时已 `provide` 的 service 可直接调用；动态 `provide` 之前调用返回 `E_SERVICE_NOT_FOUND`。

* 重名 `provide` 报错；`dispose()` 撤销服务并让 view 侧挂起 / 拒绝的调用返回 `E_SERVICE_NOT_FOUND`；`AbortSignal` 透传到 main 处理器；handler 抛错归一化为 `E_SERVICE`（或原样透传 `HostError.code`）；事件默认广播到本应用所有窗口，窗口关闭自动退订；进度类事件按 `(service, event)` 合并最新值后再投递。

* service 是业务模块通道；平台能力测试与样例必须直接调用 `host.<service>`，不得借用 services 当 IPC 替代品。

### 2.4 生命周期、任务与退出



* `host.lifecycle`：v1 提供 `second-instance`（manifest `singleInstance: true` 时，第二次启动把 argv/cwd 交给首实例）与 `before-quit`。

* 窗口关闭：`host.window.current.on('closing')` 是宿主发出的关闭请求，处理器可同步 / 异步确认、阻止或延迟；**宿主收到&#x20;**`WM_CLOSE`**&#x20;不再直接&#x20;**`DestroyWindow`，先走 closing 请求，确认或超时后才销毁。

* `host.tasks`：后台长任务必须登记，任务命名、可取消（`AbortSignal`）、可等待完成；`before-quit` 处理器可异步准备、请求等待或阻止本次退出。

* 退出流程固定：退出请求（最后窗口关闭 / `host.app.quit()` / 系统关机）→ `before-quit` → 对未完成任务发取消信号并按超时等待（默认 5s，可由 app 配置）→ 超时强制结束并写 warn 日志 → 销毁窗口退出。

* 退出由宿主显式状态机驱动（详见 M6a），不再依赖 `WM_CLOSE` 同步销毁 + 容错兜底的隐式行为。

* `host.log`：`info/warn/error` 写 `<logs>/<appId>.log`，带轮转；不自动 dump 敏感参数。

### 2.5 注入与导航边界



* App Realm：运行时在加载 `main.js` 前创建全局 `host`；没有 main 时不创建 App Realm 业务脚本。

* View Realm：`host` 只在应用顶层窗口文档注入；`iframe`、`Worker`、非资源根 URL 均拿不到；页面导航出资源根被拒绝并记日志。

* **注入与导航约束由引擎层保证**：


  * `host` 只注入应用顶层窗口文档（`document_start`，页面脚本前）；iframe、Worker、非资源根 URL 均拿不到。

  * 导航前裁决作用于**每一次顶层导航提交**，包括初始 `loadURL`、页面内 `location.href` /link 点击 / `history`、HTTP 重定向后的目标 URL；越界在发起网络请求前拒绝并记日志。

  * 弹窗（`window.open` / `target=_blank` / 引擎 `on_new_window`）默认不注入 `host`、不继承能力；确需窗口只通过 `host.window.open({ capabilities })` 做 manifest 子集授权。`on_new_window` 裁决异步投递到 UI 线程，不阻塞引擎线程。

  * 同源 iframe 也不注入；父子窗口通信不走 DOM 全局，走 `host.services` 或 `postMessage` 应用自有逻辑。

* `host.shell.openExternal` 作为唯一提前到 M1 的最小外链出口；其余 shell/clipboard/notification/system 后置。

### 2.6 Broker 传输原语（跨 realm 异步层）

现有 `globalThis.__agaveAppNative.call(op, json)` 是**同步字符串**调用，只够旧兼容层；新 API 的 Promise、`AbortSignal`、长任务、事件都建立在下列异步原语上，必须在 M1 定型：



* **信封**：请求 `{ id, kind: 'req', module, method, args }`；取消 `{ id, kind: 'cancel', reason? }`；应答 `{ id, ok: true, result }` / `{ id, ok: false, error: { code, message, detail? } }`；事件 `{ kind: 'event', name, payload }`。所有 `id` 由发起侧单调递增，宿主维护 pending 表。

* **View → Host**：页面经 `agavePostMessage` 发信封；宿主应答经 `agave_webview_eval` 定向到**来源窗口**（不是第一个窗口）。取消可映射为宿主侧 `AbortSignal` 并转发给 main 处理器。

* **App Realm → Host**：经异步 native 调用（请求入队、宿主处理完回调 / 轮询把应答送回 App Realm 的 pending Promise），**不得**让 App Realm 同步阻塞 UI 线程等待长操作；旧 `native.call` 只留给 legacy `electron.js` 兼容 op。

* **窗口身份由宿主绑定**：宿主从来源 view 元数据确定窗口与能力集，不信任页面自报 `id`/ 窗口号；页面不能伪造别的窗口的身份调用。

* **背压**：命令 / 查询默认 1 请求 1 应答；事件可选合并（最新值）与节流，避免刷爆页面。

## 3. 分层与代码落点



| 层         | 职责                                                                                                                | 不改的边界                                 |
| --------- | ----------------------------------------------------------------------------------------------------------------- | ------------------------------------- |
| agave 引擎  | 顶层文档脚本注入入口（按 view 配置）、iframe/worker 隔离、来源 view 身份回传、导航前钩子、`videoWidth` 等 Web 标准、`-webkit-app-region`、`streamMode` | 不出现应用业务词与 host 服务名                    |
| app\_host | manifest / 能力投影、`host` 注入、broker、窗口 / 路径 / 密钥 / 文件 / 任务 / 日志 / 兼容层                                                | 不把 DOM / 媒体 / Canvas/HTTP 包成 host API |
| 应用        | 业务协议（SADP/ISAPI 等）、配置与数据格式、UI 与状态、原生协议 addon                                                                      | 不需要自己实现 DPAPI、窗口句柄、任务退出等待             |

预计落点：



* `examples/app_host/main.cpp`：保留窗口 / 消息循环 / 现有 `nativeHandle`；新增 manifest 识别、host 运行脚本注入、导航策略、broker 分发、退出状态机。为避免继续膨胀，先拆：


  * `examples/app_host/host/host_manifest.{h,cpp}`：manifest 读取、递归 JSON 解析、能力表与校验。

  * `examples/app_host/host/host_broker.{h,cpp}`：异步信封收发、pending 表、能力检查、请求路由、handle 注册表、取消、任务 / 退出协调。

  * 后续按需拆 `host_secrets` / `host_fs`，不要一次性大搬 `main.cpp`。

* `examples/app_host/runtime/host/`（新目录）：


  * `inject.js`（View 顶层文档的 `host` 对象 / 服务投影 / 错误类型 / 信封收发）

  * `app.js`（App Realm 的 `host` 全局、services、lifecycle、tasks、native、异步 native 调用封装）

  * `compat/` 保持 `runtime/electron.js` 与 `runtime/view_bridge.js` 原位置、原行为；M1–M7 不改它们。

* `CMakeLists.txt`：把 `host/*.cpp` 加入 `agave_app`；`app_runtime` 拷贝列表加入 `runtime/host/*.js`。

* `examples/app_host/runtime/bootstrap.js`：按 manifest 模式分支；新应用装 `host`，旧应用仍走 Electron 入口。

* 引擎侧（M0.5 先做的通用能力，机制见 §4 M0.5；legacy 全局 preload 行为保持不变）。

* 测试与夹具：`examples/app_host/tests/`（最小 native 夹具、legacy 夹具、引擎门控夹具）；脚本 `tools/run_app_host_api_tests.ps1`，纳入 `dev-tests.md`。

* 文档：`docs/arch-app-host-api.md`（M1 起维护接口参考，含 Electron 兼容映射表）；`docs/README.md` 登记本计划与参考文档。

## 4. 分阶段实施计划

### M0 契约冻结与测试骨架



* 将 §1 决策与 §2 契约写成 `docs/arch-app-host-api.md` 初版（含服务清单、错误码、取消语义、broker 信封、生命周期 / 任务退出时序、兼容映射表）。

* 建立 `examples/app_host/tests/` 夹具目录与 `tools/run_app_host_api_tests.ps1` 入口；先放一个 legacy 夹具确认旧路径基线可跑。

* 验收：文档评审通过；测试脚本当前至少确认 legacy Argus / 旧 file-manager 不受影响。

### M0.5 引擎硬关卡：按 view 注入 + 来源身份 + 导航前拦截

> **硬关卡：本阶段验收不过，不写 host JS（契约文档与夹具除外）。**
>
>  这是 D4/D9 的地基，不是普通平台服务。

现状核准（2026-12-28 代码核对）：



* preload 是**进程级全局**（`AntRuntime.cpp` 的 `g_preloadScriptSource`），多窗口互相覆盖，不能按窗口注入不同 `host`/ 能力集。

* preload 在**每个 frame realm** 都执行（`bindFrameRealm` 也调 `loadPreloadScript`，per-frame realm 默认开）→ 现在 iframe 也会拿到注入。

* 页面消息没有来源 view 身份：`AgaveWebView.c` 的 `agwOnPostMessage` 用 `g_lastActive` 猜（注释自认 engine 不说来自哪个 view）；host→view 注入只发给第一个有 view 的窗口；view→app 消息不带 sender 窗口。

* 没有导航前钩子：`AgaveWebViewCallback` 只有事后 `on_url` 和弹窗 `on_new_window`（且 `on_new_window` 在引擎线程同步回调）；`loadURL` 目前接受任意 http (s)。

* 无 main 模式还踩一个坑：`pumpApp` 在 `appEngine == NULL` 时会因 `lastWindowClosedTick == 0` 第一帧就发退出（M1 无 main 启动前要修）。

本阶段交付（引擎通用能力，不出现 host 业务词）：



1. **按 view 的注入配置**：每 view 可设置自己的注入源与 “仅顶层文档” 标志；未设置时回退现有全局 preload 行为（legacy 不变）。

2. **子 frame 隔离**：带 “仅顶层” 标志的注入，在 iframe/worker 一律不执行。

3. **来源 view 身份回传**：`on_message` 路径能识别来源 view（不再用最后激活猜）；host→view 的 eval 能定向指定 view。

4. **导航前裁决钩子**：引擎在开始加载前同步 / 异步询问宿主是否允许；覆盖初始导航、页面内导航（`location.href`/ 链接 /`history`）及 HTTP 重定向后的目标，拒绝时不发起请求、记日志；弹窗 `on_new_window` 裁决异步投递到 UI 线程，不阻塞引擎线程，且弹窗默认不注入 `host`（除非宿主显式按 manifest 子集授权）。

5. **无 main 探针**：`appEngine == NULL` 时宿主可正常创建窗口、跑消息循环、按窗口生命周期退出（最小探针才验）。

验收（用带编号的探针 / 回归夹具，纳入 `run_app_host_api_tests.ps1`）：



* 双窗口夹具：两个窗口注入不同标记 / 不同能力，window B 在 window A 激活状态下调用时，宿主看到的来源仍是 B（`g_lastActive` 不再影响归属）；发给 B 的事件不落到 A。

* iframe 与 Worker 内 `typeof host === 'undefined'`；顶层文档有 `host`（含同源 iframe 也不注入）。

* 顶层导航到 `https://example.com` 在发起前被拒（无网络请求、无 `on_url` 变化）；资源根内 `location.href`/ 链接导航正常；重定向到资源根外同样被拒。

* `window.open` / `target=_blank` 弹窗默认无 `host` 且不继承父能力；`on_new_window` 裁决期间引擎线程仍能跑脚本 / 计时器；显式 `host.window.open` 子集授权另行覆盖（M2）。

* legacy 全局 preload 路径零行为变化：Argus 启动链、旧 file-manager 回归通过。

> **进展（2026-12-28）**：已完成并通过 `tools/run_app_host_api_tests.ps1`（legacy-min、引擎门控探针 `examples/app_host/tests/engine_gate_probe.c`、file-manager 回归、Argus 冒烟共 9 项全绿）。门控实测覆盖：双窗口独立注入、同源 iframe 无注入、A 视图 Worker 无注入、越界导航与 HTTP 重定向目标拒绝且服务器无请求、弹窗异步裁决不阻塞引擎且默认无注入、来源 view 归属。发现既有引擎问题（非本次改动）：同一进程第二个 view 使用 Worker 偶发崩溃/丢消息，已记入 `arch-app-host-api.md` §9，留待专项修复。

### M1 manifest + broker 传输 + 能力投影 + `host` 注入



* 实现 `app.manifest.json` 发现（优先级：显式参数 / 默认目录 → `app.manifest.json` → `package.json#appHost` → 旧 Electron 入口）；递归 JSON 解析与 manifest 校验；错误 manifest 明确报错退出。

* 修 `pumpApp` 空引擎分支，支持无 main（只按 manifest 开窗）；有 main 时照旧启 App Realm。

* 落 §2.6 broker 传输原语（Host 侧 pending 表 + 两个 realm 的 JS 信封层）；`host.app.info` 只作为最小验证服务跑在这套原语上。

* 创建 `runtime/host/*.js`：View 顶层文档与 App Realm 注入全局 `host`；服务对象按 manifest 能力投影，未授权方法返回 `E_CAPABILITY`；实现 `HostError`。

* `host.window.open` 只能开资源根内入口；`host.shell.openExternal`（仅 http/https 等白名单 scheme）作为被拦外链的最小出口。

* 验收测试：


  * native 夹具无 preload 可直接用全局 `host`（View 与 main 均是 `host`，无 `window.host`）；无 main 的纯页面应用能开窗、关窗退出。

  * 未声明能力调用返回 `E_CAPABILITY`，不产生宿主副作用；页面自报的窗口号 / 能力无效（宿主按来源 view 判）。

  * 长操作（模拟 500ms）经 broker 不阻塞 UI 线程与页面计时器；取消信封能传到宿主并得到 `E_CANCELLED`。

  * 旧 Electron 夹具（Argus 启动链 / 旧 file-manager）行为不变。

> **进展（2026-12-28）**：M1 已落地并通过 `tools/run_app_host_api_tests.ps1` 全量 16 项（含 legacy-min、引擎门控 5 项、M1 native 7 项、file-manager 回归、Argus 冒烟，0 失败）。实现：
> - 新增递归 JSON 解析/序列化 `examples/app_host/app_json.{h,cpp}`、manifest schema 校验与发现 `app_manifest.{h,cpp}`；`app.manifest.json` 严格校验（错误 manifest 非零退出并输出明确错误），`package.json#appHost` 走同一 schema 并可用 package 字段补缺，否则回落 legacy。无 main 的纯页面应用直接建初始窗口；有 main 时先启 App Realm 再由宿主创建初始窗口。
> - `runtime/host/host.js` 注入 View 顶层文档（preload source）与 App Realm（全局 `host`，支持 object/string 配置）；broker 信封经 `agavePostMessage` / `__agaveAppNative.call('host.broker')` 入队，宿主以来源窗口配置为权威校验能力（页面自报无效），`app.info` 恒可用，其余必须声明；`window.open` 校验入口相对路径且必须为 manifest 能力子集，`shell.openExternal` 仅允许 http/https；取消信封移除挂起延迟任务并回 `E_CANCELLED`，延迟任务由 `pumpApp` 驱动、页面定时器持续推进。
> - 测试夹具 `examples/app_host/tests/native-min`（无 main 纯页面）、`native-main-min`（App Realm main 开子窗）、`bad-manifest`，以及测试专用 `host.__test.{report,delay,rawCall}`（仅 `AGAVE_HOST_TEST_API` 开启，报告写入 `AGAVE_HOST_TEST_REPORT`）。

### M2 `host.app` / `host.window` / `host.paths`



* `host.app`：`info`、`quit()`、启动参数；`singleInstance` 开关字段与 `second-instance` 事件骨架（锁与唤醒通道在 M6a 落）。

* `host.window`：`current`（id/title/state、focus/blur/resize/minimize/maximize/enter-fullscreen/leave-fullscreen/closing 等事件、close/minimize/maximize/focus/setTitle）；`open({ entry, title, size, capabilities })` 返回窗口 handle；`capabilities` 必须是应用 manifest 的子集，超集直接拒绝；窗口 handle、事件取消与销毁清理。

* 事件补齐：全屏能力（不只是事件）要在宿主端实现并维护状态；`isMinimized/isFullScreen` 等查询反映真实状态，不再硬编码 false。

* **关闭拦截**：`WM_CLOSE` 改为发给应用 `closing` 请求 → 应用确认 / 阻止 / 延迟 → 宿主再销毁；确认握手走 broker 异步原语。没有 main 且没有 `closing` 订阅时直接关闭。

* `host.paths`：`data/cache/logs/temp/resources` 按 app id 隔离目录（`SHGetKnownFolderPath` + app id，替代现在全部落 `GetTempPathW` 的行为），启动时创建并验证可写；测试环境可覆盖根目录。

* 验收：


  * 多窗口夹具：主窗口打开子窗口并子集化能力，子窗口未继承父窗口未声明能力；关闭子窗口事件正确、无句柄泄漏；多窗口消息与事件归属正确（依赖 M0.5）。

  * `closing` 订阅可阻止关闭；异步延迟确认生效；不订阅时关窗行为与旧一致。

  * `paths.*` 每个值在独立子目录且以 app id 隔离；不出现系统 temp 路径和 `%TEMP%\agave_app.log`。

  * 窗口拖动区、媒体尺寸仍由 CSS / 引擎负责，不新增 host API。

> **进展（2026-12-28）**：M2 已落地并通过 `tools/run_app_host_api_tests.ps1` 全量 27 项（含 M2 新增 11 项、legacy、引擎门控、M1、file-manager、Argus，0 失败）。实现：
> - `host.app`：`singleInstance` 与 `args` 从 manifest/宿主启动参数进入配置并暴露为 `host.app.args` / `host.app.singleInstance`；`host.app.on('second-instance')` 与 `host.lifecycle.on('second-instance')` 事件别名骨架就位（named mutex 唤醒通道仍在 M6a）。
> - `host.window.current`：宿主按来源窗口注入 id/title/size/state；实现 `state/getState`、`close/minimize/maximize/restore/focus/setTitle/setFullscreen`，并维护 minimized/maximized/fullscreen/focused/visible/closed 状态；向 View 与 App Realm 投递 `window.focus/blur/resize/minimize/restore/maximize/unmaximize/enter-fullscreen/leave-fullscreen/title/closed` 事件（按 windowId 精确路由；App Realm 用 `host.window.on` 监听全部窗口）。窗口关闭先发 `window.closing` 请求，页面 `host.window.current.on('closing', ev => { ... })` 可 `preventDefault()` 阻止或返回 Promise 延迟确认；宿主 5s 超时兜底，无监听时立即放行；旧应用仍直接 DestroyWindow。
> - `host.paths`：按 app id 在 `%LOCALAPPDATA%\<appId>\{data,cache,logs,temp,resources}` 创建并验证可写（测试用 `AGAVE_HOST_PATHS_ROOT` 覆盖根目录；不插入框架名，不做旧目录迁移）；新式应用宿主日志改写到私有 `logs\host.log`，不再落系统临时目录；broker 返回各自目录并按 manifest `paths` 能力投影。
> - 测试夹具：`native-m2`（无 main 页面验证 current 状态/控件/事件/全屏/paths/args）、`native-main-m2`（App Realm 验证 args/paths、子窗口能力子集、`closing` 阻止与 320ms 异步延迟、`closed` 事件归属）。

### M3 `host.secrets`



* 新格式：`<data>/secrets/key.dat` 存 DPAPI 保护的 per-app 随机 32 字节密钥；`secrets.v1.json` 存 AES-256-GCM 密文条目（随机 nonce、AAD 绑定 app id 与条目 key、版本号）；原子写入 + 单进程串行化；CNG/bcrypt（`bcrypt.lib`）实现 AES-GCM。

* API：`get/set/delete/has/clear`（只操作 key 与字符串值），不暴露密钥与 DPAPI 细节；`get` 缺失返回 `null`；解密 / 认证失败返回 `E_SECRET_DECRYPT` 并保留损坏文件供诊断，不静默清空。

* 兼容：旧 Electron `safeStorage` 仍走原 DPAPI 路径，不强制迁移旧应用；新应用样例用新 `host.secrets`。

* 验收：磁盘无明文；同用户可取回；换用户 / 损坏 key 或篡改密文失败关闭；并发写后文件完整；包内不出现明文测试口令。

> **进展（2026-12-28）**：M3 已落地并通过 `tools/run_app_host_api_tests.ps1` 全量 39 项（含 M3 新增 12 项、M0/M0.5/M1/M2、file-manager、Argus，0 失败）。实现：
> - 宿主 `examples/app_host/main.cpp` 增加 secrets 存储与 broker 分发（链接 `bcrypt`）：per-app 密钥为 32 字节随机数，文件 `<data>/secrets/key.dat` 以 `AGK1` 魔数 + DPAPI（entropy 绑定 app id）保护；`secrets.v1.json` 记录 `version/appId/entries`，每条目随机 12B nonce + AES-256-GCM 密文（16B tag），AAD 绑定 `agave-host-secrets:v1|<appId>|<entryKey>`；写盘统一临时文件 + `FlushFileBuffers` + `MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH)` 原子替换；broker 请求在宿主泵中串行处理，不存在同进程并发写盘竞态。
> - `host.secrets.get/set/delete/has/clear`（View 与 App Realm 均可用，需 manifest 声明 `secrets`）；`get` 缺失返回 `null`，`set` 仅接受字符串 key/value（空或超过 512B 的 key 返回 `E_BAD_ARG`）；读取/写入前校验整个 store 所有条目，密钥缺失/损坏、store JSON 结构异常、任一密文认证失败统一返回 `E_SECRET_DECRYPT` 且不改动磁盘文件（失败关闭）。
> - 测试夹具：`native-secrets`（CRUD、缺失 null、10 键并发写读、delete 幂等、clear、坏参数、最终留存值）、`native-secrets-read`（同用户新进程解密读取持久化值）、`native-secrets-fail`（篡改密文后 get/set/has/clear/delete 全部 `E_SECRET_DECRYPT` 且 store/key 字节不变）、`native-secrets-keyfail`（损坏 key 失败关闭且保留 key.dat）；磁盘扫描确认无明文测试口令、无残留 `.tmp.*` 文件。

### M4 `host.dialog` + `host.fs` 句柄



* dialog：`openFile` / `openFolder` / `saveFile`（按 manifest 方法授权），取消统一返回 `{ canceled: true }`，不抛错；成功返回 handle；原生对话框归属当前窗口；COM 对话框不可重入（同一时刻一个模态对话框，重入返回 `E_BUSY` 或排队）。

* fs handle：


  * 根 handle 来源：dialog 选择结果，或 `host.fs.root(name)`（`name` 取 `data/cache/logs/temp/resources/app`，对应 `host.paths` 声明目录；`app` 为只读包根句柄）；

  * 文件：`readText/readBytes/write/append/stat/close`；目录：`list/stat/watch/close`；

  * `handle.path` 只读展示属性，IO 只接受相对句柄根的路径；拒绝 `..` 逃逸与通过符号链接 / 重解析点逃出授权根（`realpath` 校验，Windows 重解析点专门测）；

  * 句柄绑定 issuing realm/window，窗口销毁自动失效；不跨 `host.services` 序列化传递；长读写支持 `AbortSignal`，取消抛 `E_CANCELLED` 并停止写入。

* 验收：


  * 取消选择返回 `{ canceled: true }`，无异常；

  * 授权目录外读写、`..` 逃逸、符号链接 / 重解析点逃逸均失败且返回 `E_CAPABILITY` 或 `E_IO`；

  * 只读展示 `handle.path` 可行；关闭后操作返回 `E_HANDLE_CLOSED`；

  * watch 事件可取消，窗口关闭后无回调和句柄泄漏。

> **进展（2026-12-28）**：M4 已落地并通过 `tools/run_app_host_api_tests.ps1` 全量 54 项（含 M4 新增 15 项、M0/M0.5/M1/M2/M3、file-manager、Argus，0 失败）。实现：
> - `host.dialog`：宿主用 `IFileDialog`（`openFile`/`openFolder` 的 `FOS_PICKFOLDERS`/`saveFile`）提供系统原生对话框，归属请求来源窗口（App Realm 取当前可见窗口）；支持 `title`/`filters`/`defaultPath`；取消统一返回 `{canceled:true}` 不抛错；成功返回 `{canceled:false, handle}`；同一时刻仅一个对话框，重入返回 `E_BUSY`；测试环境（仅 `AGAVE_HOST_TEST_API=1`）可用 `AGAVE_HOST_TEST_DIALOG=<dir>`/`cancel` 确定性替换模态 UI。
> - `host.fs`：`host.fs.root('data'|'cache'|'logs'|'temp'|'resources')` 以及 dialog 返回的句柄；文件句柄提供 `readText/readBytes/write/append/stat/close`（`path/kind/name` 为只读属性），目录句柄提供 `list/stat/watch/close` 及相对路径版本 `readText/readBytes/write/append`；目录句柄的每次解析（包括根目录自身）都做 canonical path 校验：拒绝 `..`、绝对路径、盘符/ADS，拒绝经 junction/symlink/重解析点逃出授权根；写操作在打开后再次用 `GetFinalPathNameByHandleW` 验证句柄实际落点仍在根内。
> - 长读写：`readText/readBytes/write/append` 在宿主泵中按 64KB 分块异步推进，支持 `AbortSignal` 透传取消（`E_CANCELLED`），取消/失败时停止写入并把文件截回原大小；目录 watch 以 300ms 轮询快照产生 `fs.change` 事件（按句柄绑定 realm/window），`watch()` 返回取消函数并发送 `unwatch`；窗口销毁时宿主自动关闭该窗口全部句柄、取消 watch 并清理挂起读写；已关闭/随窗口销毁的句柄统一返回 `E_HANDLE_CLOSED`，跨 realm/window 冒用返回 `E_CAPABILITY`。
> - 测试夹具：`native-m4`（dialog 打开文件/文件夹/保存，文件/目录句柄全方法、`fs.root(data)`、`..`/反斜杠/绝对路径/junction 逃逸拒绝、`AbortSignal` 排队与中途取消、watch 触发与退订停止、磁盘结果与根目录外无写入）、`native-m4-cancel`（三个 dialog 方法取消均返回 `{canceled:true}`）、`native-main-m4`（App Realm 打开子窗，子窗 dialog 取目录句柄并 watch，子窗关闭后宿主使句柄失效返回 `E_HANDLE_CLOSED`，App Realm 自身句柄仍可用）。

### M5 `host.services`



* 基于 M1 的 broker 原语实现 main `provide`（方法处理器 + `events` 声明 + 返回 `{ emit, dispose }`）与 View `host.services.<name>.<method>` / `.on(event, fn)`；调用支持 `{ signal }`；AbortSignal 跨 realm 透传到 main 处理器；关闭窗口清理订阅；事件广播与进度合并。

* 错误与取消遵循 §2.2/§2.3；平台能力不经过 services。

* 验收：


  * 查询 / 事件 / 取消 / 超时 / 重复 provide / 不存在 service / 处理器抛错均有契约测试；

  * main 侧收到 abort 并停止工作；view 侧收到 `E_CANCELLED`；main handler 很慢时 UI 线程不卡；

  * 窗口关闭后事件不再投递。

> **进展（2026-12-28）**：M5 已落地并通过 `tools/run_app_host_api_tests.ps1` 全量回归。实现：
> - `host.services`：App Realm `provide(name, impl)` 返回 `{ emit, dispose }`，校验服务名/方法/事件声明，重名 `E_SERVICE_EXISTS`、非法参数 `E_BAD_ARG`；View 侧 `host.services.<name>.<method>(arg, opts?)` 与 `.on(event, fn)`，`capabilities.services` 支持 `true | ["*" | "service" | "service.method" | "service.event"]`，本地与宿主双重校验 `E_CAPABILITY`。
> - 调用/事件/取消/超时：`signal` 透传到 main handler 并在取消/dispose/窗口销毁时 abort；`timeoutMs` 超时回 `E_TIMEOUT` 并取消 handler；view 侧 `E_CANCELLED`；handler 未知异常归一化 `E_SERVICE`，`HostError.code` 原样透传；事件默认广播所有存活窗口，进度类（`progress`/`*.progress`）按 `(service,event)` 合并最新值；窗口关闭后不再投递。
> - 双视图引擎修复：`AntRuntime` 的 `apiRealms` 改为每 view state 独立；`antjsb` 桥接在每个执行 JS 的入口绑定/恢复线程局部 `ant_cfunc_intern_realm`，销毁 engine 时清理失效绑定；`KJSProxy::evaluate/evaluateModule` 先激活所属 view context 再判断 `AntRuntime::isRunning()`，避免子窗口销毁后的短暂空 context 使根视图 eval 被误丢弃。
> - 测试夹具：`native-main-m5`（查询/错误码/动态 provide/重复 provide/进度合并/取消/超时/UI 不卡/dispose/受限子窗广播与关闭后不投递）、`native-m5-nomain`（无 main 时 `E_SERVICE_NOT_FOUND`）、`native-m5-nocap`（方法/事件白名单本地与宿主执行）。

### M6a 生命周期与退出状态机（硬关卡）

> 现状：
>
> `WM_CLOSE`
>
>  直接 
>
> `DestroyWindow`
>
> ；最后窗口关闭后 
>
> `pumpApp`
>
>  有 1.5s 兜底自动退出；
>
> `main.cpp`
>
>  没有单实例锁 / 唤醒通道（
>
> `plan-argus-app.md`
>
>  中 “单实例已打通” 的描述与 host 代码不符，实施前核准来源）。



* 宿主显式退出状态机：`running → quitting（before-quit）→ waiting-tasks（取消 + 超时倒计时）→ destroying → exited`；每条入口（最后窗口关闭 / `host.app.quit()` / 系统关机 `WM_QUERYENDSESSION` / 外部强杀）都收敛到同一条路径。

* `before-quit` 完整接线：可异步准备、请求等待、阻止本次退出；阻止时状态回 `running`。

* `second-instance`：named mutex 单实例锁 + 唤醒通道（如 `WM_COPYDATA` 或命名管道），第二次启动把 argv/cwd 交给首实例并退出自身；`singleInstance: false` 不建锁。

* 与 M2 `closing` 的关系：窗口关闭请求先走 `closing`，最后一个窗口关闭后再进退出状态机。

* 验收：


  * 状态机单测式日志逐条可对；`before-quit` 阻止退出后应用继续运行、窗口可交互；

  * `WM_QUERYENDSESSION` 走同一路径；超时强退前写 warn；

  * 第二次启动首实例收到 `second-instance` 与 argv/cwd，无重复窗口；无 main 模式与 legacy 模式退出行为不回归。

> **进展（2026-12-28）**：M6a 已落地并通过 `tools/run_app_host_api_tests.ps1` 全量 81 项（0 失败）。实现：
> - 退出状态机显式枚举 `running → quitting → waiting-tasks → destroying → exited`；`host.app.quit`、最后窗口关闭、`WM_QUERYENDSESSION`、`WM_ENDSESSION` 全部走同一路径；每步写 `[lifecycle] state` 日志，超时写 warn；before-quit 阻止回 `running`。
> - `before-quit` 完整接线：App Realm 与已注入且具备 `lifecycle.before-quit` 能力的 View 收到事件；`ctx.{reason, requestId, preventDefault(), wait(promise)}`，handler 返回 Promise 与 ctx.wait 均等待；manifest 新增可选 `quitTimeoutMs`（1..60000，默认 5000）。View 新增 `hostReady` 握手避免页面未加载时把丢弃的 eval 当作待应答。
> - 单实例：`singleInstance:true` 创建 named mutex 与消息专用窗，第二次启动通过 `WM_COPYDATA` 转发 `{args,cwd}` 并退出 0；首实例经 `app.second-instance` 同时支持 `host.lifecycle.on('second-instance')` / `host.app.on('second-instance')`；协议事件注册需 manifest `capabilities.lifecycle` 声明，否则 `E_CAPABILITY`；`singleInstance:false` 不建锁。
> - 兼容处理：新式模式不再走 1.5s 自动退出兜底；legacy 模式保持原兜底；`native-main-m4` 夹具补充 `before-quit` 等待以覆盖最后窗口关闭后主进程收尾。
> - 测试夹具：`native-m6a-quit-prevent`（阻止退出后窗口/心跳可交互、ctx.wait 生效、状态日志齐全）、`native-m6a-quit-timeout`（350ms 超时 warn 后退出）、`native-m6a-system`（`WM_QUERYENDSESSION` 走同一路径）、`native-m6a-single`（二启转发 argv/cwd、单窗口）、`native-m6a-nosingle`（无单实例锁 + 能力缺失 `E_CAPABILITY`）。

### M6b `host.native` + `host.tasks` + `host.log`



* `host.native.load(name)`：仅 App Realm 可用（页面 realm 没有 node `require`）；必须列入 manifest `native` 白名单且位于应用目录内；路径 / 扩展名校验；加载失败返回 `E_NATIVE_DENIED` / 明确错误；View 侧未投影（拿不到）。

* `host.tasks`：后台任务登记 / 状态 / 进度 / 取消（`AbortSignal`）/ 等待完成；progress 事件按任务合并最新值；退出与关窗的协调按 §2.4 与 M6a 状态机接线；无归属裸后台线程不豁免。

* `host.log`：应用日志写 `<logs>/<appId>.log`，带轮转；日志路径来自 `host.paths.logs`；不自动 dump 敏感参数。

* 验收：


  * 长任务运行中退出：按 M6a 状态机先发 `before-quit`，任务收到取消并可完成，未超时不被强杀；超时记录 warn 后退出；

  * 未声明 addon 被拒；声明后可在 main 成功加载并回调；

  * 日志轮转与写入位置正确，旧应用日志行为不回归。

> **进展（2026-12-28）**：M6b 已落地并通过 `tools/run_app_host_api_tests.ps1` 全量 97 项（0 失败）。实现：
> - `host.native.load(name)`：仅 App Realm 投影/可调用（View 上 `host.native`、`host.tasks` 均为 `undefined`，伪造 raw 调用被拒）；宿主校验 manifest `capabilities.native` 文件白名单、相对路径/无 `..`/`.node` 扩展名、应用目录内真实路径（解析重解析点后仍须在 appDir 内）；通过后返回 `{path}` 由 App Realm 加载 addon exports；未声明/越界/非法扩展名 `E_NATIVE_DENIED`，加载失败 `E_NATIVE_LOAD`。
> - `host.tasks`（仅 App Realm，`capabilities.tasks` 门控）：`run/register/list/cancel/wait/on('progress')`；`run(name, fn)` 传递 `{signal, progress, task}`，`register` 支持手动 `progress/complete/fail/cancel`；`wait` 支持句柄/id/任务名或批量等待当前全部活动任务；进度按任务在同一微任务合并最新值；任务状态同步到宿主任务注册表。
> - 退出接线：`advanceQuitState()` 进入 `waiting-tasks` 时若存在 active 任务，向 App Realm 发 `lifecycle.tasks-cancel` 事件取消（`AbortSignal` abort）并等待 `tasks.end`；全部结束后再进 `destroying`，超过 `quitTimeoutMs` 仍 active 写 `[lifecycle] warn task wait timeout after <N>ms active=<n>; continuing quit` 后继续退出，不强杀任务。
> - `host.log`：`info/warn/error` 写 `<logs>/<appId>.log`，行带本地时间戳、级别、`app` / `view #id` 来源；单行截断 12000 字节、替换换行；超过 256KiB 轮转 `.log.1`..`.log.3`；与宿主自身 `host.log` 分离，不记录调用参数。
> - 测试夹具：`native-m6b-native`（未声明/路径穿越/非法扩展名拒绝、测试 N-API addon 加载且 `ping()` 回调 `pong`、View 无投影且 raw 调用 `E_NATIVE_DENIED`）、`native-m6b-tasks`（run/register/list/wait、进度合并、退出取消+清理等待+日志顺序）、`native-m6b-task-timeout`（忽略 abort 的任务在 `quitTimeoutMs:350` 后 warn 继续退出）、`native-m6b-log`（级别/View 行/轮转与 `host.log` 隔离）、`native-m6b-deny`（未声明 tasks/log/native 能力在本地与 raw broker 路径均拒绝）。

### M7 其余平台服务（按真实应用需要）



* `host.clipboard`、`host.shell` 其余方法、`host.notification`、`host.system`（主题 / 外观 / 电源 / 网络事件按需要）逐一按 “有样例应用需要才加” 原则加入；每个方法都必须有 manifest 能力与拒绝测试。

* 明确不做：`host.http`（App Realm 可直接 `require('node:http'/'node:https')`，页面走 `fetch`）；也不为 `-webkit-app-region` / `videoWidth` / `streamMode` 增加 host 包装。

* 验收：新增每个能力均有对应 capability 与测试；无未使用者不进入 v1 服务清单。

> **进展（2026-12-28）**：M7 的 `host.fs` 目录变更接口已补齐并通过测试：目录句柄新增 `mkdir/rename/remove/copy/move`，均要求 manifest `fs` 能力显式声明（本地与 raw broker 双侧校验）；只接受 directory 句柄相对路径，拒绝授权根、`..`/绝对路径/盘符、目标已存在、移入/复制到自身后代，以及源树/目标路径中的 junction/重解析点（不跟随、不删除外部内容、复制失败不留半成品）；`mkdir`/`rename`/`move`/`copy` 返回目标 `stat`，`remove` 返回 `true`。新增夹具 `native-m7-fs-mutate` 与 `native-m7-fs-deny`。
>
> 按 Argus 真实缺口补齐平台服务（2026-12-28，全量 123 项，0 失败）：`host.clipboard.writeText`（`clipboard` 按方法声明，非字符串 `E_BAD_ARG`、写失败 `E_IO`）；`host.shell.reveal(path)`（仅本机盘符绝对路径，不存在返回 `false`，失败 `E_IO`）；`host.shell.getFileIcon(path,{size})`（逻辑像素 8..512 默认 32，PNG data URL，缺失/无图标 `null`，非法 `E_BAD_ARG`）；manifest `window.minSize/icon/backgroundColor` + 隐藏创建、导航完成且首帧就绪后显示、1.5s 超时兜底；宿主按 manifest `id` 设置 AppUserModelId。夹具 `native-m7-shell` / `native-m7-shell-deny` 覆盖本地与 raw broker 拒绝、参数错误、窗口显示与无效 manifest 拒绝。`host.notification`/`host.system` 等仍按“真实样例需要才加”。

### M8 新 API 样例验收与兼容层收敛



* file-manager：增加新 API 入口（`app.manifest.json`、无 preload、View 直接 `host.paths` / `host.dialog` / `host.fs`；需要原生 / 后台时才加 main），保留旧 Electron 入口作为兼容回归夹具。

* LanPreview：**两阶段推进，不直接把在发布的 v0.4.2 切走**。


  * 阶段 1（验收子集）：在 `hikLanPreview` 另起新 API 版目录 / 分支做验收样例（`app.manifest.json`；View 用 `host.window` / `host.secrets` / `host.services`，main 选装 `lanpreview.node` 与 `host.tasks`），覆盖：设备发现、登录记忆、实时预览主 / 子码流与分辨率、录像查询、回放起播 / 定位 / 自动续播。现有 v0.4.2 保持稳定，作为回滚基线。

  * 阶段 2（主路径切换）：阶段 1 全部通过且至少一次完整真机验收（主 / 子码流切换、分辨率、回放定位 / 续播、凭据保存、日志）后，再把 LanPreview 默认入口切到新 API（保留旧 Electron 入口作兼容回归），退出条件是 `runtime/electron.js`/`runtime/view_bridge.js` 对新样例零参与且旧样例行不回归。

  * 硬验收：M8 期间 `runtime/electron.js` 与 `runtime/view_bridge.js` **零修改**；两个样例都跑通，说明新 API 出生即完整。

> **进展（2026-12-28）**：M8 的 file-manager 新 API 入口已落地并通过测试（全量 113 项，0 失败）：
> - `examples/app_host/file-manager/app.manifest.json` + `native/index.html` + `native/native-host.js`：无 main、无 preload、无 Electron 依赖；View 启动通过 `host.dialog.openFolder` 取得目录句柄，所有读写/变更走 `host.fs` 句柄（`list/stat/readText/write/mkdir/remove/rename/move/copy`），窗口按钮走 `host.window.current`（`getState/minimize/maximize/restore/close`），私有数据目录通过 `host.paths.data` + `host.fs.root('data')` 只用于上次选择展示与诊断日志；复用既有 WBKit 页面与 `HostFileModel`/`host-selftest` 15 项自检。
> - 旧 `package.json` + `main.js` + `preload.js` Electron 入口保持原样；`tools/run_file_manager_example_test.ps1` 改为在临时副本上移除 `app.manifest.json` 后启动旧入口，旧回归继续通过。
> - 新增 `Invoke-FileManagerNativeTest`（`--selftest` 启动真实 `agave_app.exe`，验证 15/15 自检、磁盘最终状态、宿主日志显示 view-only 无 main、`host.paths` 数据目录写入）。
> - LanPreview 阶段 1 新 API 验收样例已落地（`hikLanPreview/next`，commit `603d3a1`，不改 `pc/` v0.4.2）：`app.manifest.json` + `main.js`（`host.native.load('native/lanpreview.node')`、`host.services.provide('lp',...)`、`host.tasks.run('sadp-discover',...)`、`host.paths`/`host.log`）+ 无 preload 的 View（`native-bridge.js` 用 `host.window.current` / `host.secrets` / `host.services.lp` 适配既有界面）；`next/tools/run_selftest.ps1` 全部通过：vendor pin、源码一致性、agave_shell 虚拟探针、真实 `agave_app.exe --virtual-selftest`（34 项：实时预览主/子码流与分辨率、回放起播/暂停/定位/自动续播/重播）、`--hostselftest`（21 项：设备发现、登录记忆、录像查询、streamInfo 主/子分辨率、pbUrl、host.window、host.secrets 加密落盘无明文、host.log 诊断）。
> - LanPreview 阶段 2 真机验收已通过（`next/tools/run_real_acceptance.ps1`，真实摄像机 DS-2SC3Q140IY-T/W @192.168.1.136）：13 项真实设备检查 + 3 项环境检查 PASS（`NEXT-REAL-ACCEPTANCE=PASS`）：SADP 发现、host.secrets 加载已记住登录、实时预览主码流 2560×1440、ISAPI streamInfo+UI 主/子分辨率、子码流 640×360 切换、切回主码流、录像查询 93 段、回放起播、时间轴定位 offsetMs=7000、段尾自动续播 idx=1、凭据保留，以及报告/host.log/diag/host.secrets 无明文、host.log 诊断、应用退出码 0。
> - 阶段 2 主路径切换完成（2026-12-28，LanPreview v0.5.0）：验收通过后将 `hikLanPreview/next/` 提升为默认 `pc/`（`app.manifest.json` + `main.js` + `lib/isapi.js` + `native/lanpreview.node` + 无 preload 的 View，删除 `package.json`/`preload.js`），旧 Electron 入口移入 `pc-legacy/` 仅作兼容回归基线（`pc-legacy/tools/run_selftest.ps1` `PC-SELFTEST=PASS`）；`runtime/electron.js`/`runtime/view_bridge.js` 对新样例零参与且 M8 期间零修改。新 `pc/tools/run_selftest.ps1` `PC-SELFTEST=PASS`（vendor 9 files、native 15、ISAPI 逻辑 31、虚拟探针 34、宿主虚拟媒体 34、宿主 21），`pc/tools/run_real_acceptance.ps1` `REAL-ACCEPTANCE=PASS`（13+3），`pc/tools/publish.ps1` 改为按新 manifest 组装 `resources\app` 并完成 `E:\hikLanPreview_INSTALLED` 发布（`PUBLISH-OK`，安装包 host 21 项 + 虚拟媒体 34 项冒烟通过）。

* 兼容层收敛：把旧 Electron 映射表登记进 `docs/arch-app-host-api.md`；能由原生服务实现的兼容 API（window/dialog/safeStorage 原语 /clipboard/getPath）逐步改为调用同一 broker，但旧应用外部可见行为与 `require('electron')` 形状不变；Argus 回归仍通过。
* 存量 Electron 应用的渐进迁移路线（盘点 → 补契约 → 新入口验收 → 切换默认入口 → 兼容层收敛）见 [plan-electron-to-host-api-migration.md](plan-electron-to-host-api-migration.md)；LanPreview 与 file-manager 已作为已完成样板登记在该文档。

### M9 dyTest 电脑版驱动的接口增补（已完成）

> 原则：按 D15 做通用能力抽象与分组；只增补 dyTest 电脑版的真实需求，不把 SQLite/FTS5、爬虫协议、播放 UI、Android 专用能力（方向、震动、返回键等）塞进 app_host。HLS/M3U8 播放属于 agave 媒体层（`<video>`/ffmpeg），不在 app_host 接口清单里。

| 编号 | 接口/分组 | dyTest 实际需求 | 契约要点 | 验收 |
|---|---|---|---|---|
| M9.1 | `host.paths.app()` + `host.fs.root('app')` | dyTest 随包携带 `tvboxo.db` 和页面资源；首次启动/重建库需要读取应用包只读目录，当前 `host.paths.resources()` 是 `%LOCALAPPDATA%\<id>\resources` 私有可写目录，不是包目录 | `host.paths.app() -> Promise<string>` 返回应用包根绝对路径（`app.manifest.json`、`web/`、`native/` 所在只读目录），capability `paths.app`；`host.fs.root('app')` 返回只读目录 handle，允许 `list/stat/readText/readBytes/watch`，写/追加/`mkdir/remove/rename/move/copy` 返回 `E_CAPABILITY`；继续拒绝 `..`、盘符、绝对相对路径和重解析点逃逸；`paths.resources()` 语义不变（应用私有可写资源目录） | 夹具 `native-m9-app-resource`：View 可读随包文本/列表；写、删、改名、复制到包根均被拒（本地与 raw broker 双侧）；main.js 可通过 `host.paths.app()` + Node `fs` 读取并复制随包数据库到 `host.paths.data()`；越界/链接逃逸拒绝 |
| M9.2 | `host.window` 多窗口句柄补齐：`open()` 返回 `WindowHandle`，新增 `get(id)` / `list()`（App Realm），handle 方法统一携带目标窗口 id | dyTest 若把播放器做成独立窗口，main.js 需要在 App Realm 编排子窗口（改标题、最小化/全屏、关闭、监听事件）；现状 `host.window.open()` 只返回 `{id, windowId}`，App Realm `host.window.current` 为 `null`，且 handle 方法没有给 broker 传 `windowId`，App Realm 无法控制子窗口 | `host.window.open(opts)` resolve 为 `WindowHandle`（保留 `id` 与 `windowId` 兼容字段）；handle 提供 `getState/minimize/maximize/restore/focus/setTitle/setFullscreen/close/on`，方法内部自动带自身窗口 id，关闭后返回 `E_HANDLE_CLOSED`；`host.window.get(id)` / `list()` 仅 App Realm 可用，View 仍只能操作自己的 `current`（和显式授权下打开的窗口）；子窗口 `capabilities` 仍是 manifest 子集，未声明/越权仍 `E_CAPABILITY` | 夹具 `native-m9-window`：main 打开子窗并拿到 handle，完成 `setTitle/state/minimize/maximize/restore/setFullscreen/close` 与事件归属；子窗关闭后 handle 调用 `E_HANDLE_CLOSED`；View 调 `get/list` 被拒；子窗能力越权拒绝；现有 `native-main-m2` 回归通过 |

实施顺序：先做 M9.1（dyTest 首启读包内数据库是阻塞项），再做 M9.2（可先在 dyTest 单窗口方案下并行推进，若播放器采用独立窗口则必须完成）。

> **进展（2026-12-28）**：M9.1 已落地并通过全量测试（137 项，0 失败）：`host.paths.app()` 返回 `app.manifest.json` 所在包根绝对路径（capability `paths.app`）；`host.fs.root('app')` 返回只读目录句柄，仅放行 `list/stat/readText/readBytes/watch`，`write/append/mkdir/remove/rename/move/copy` 在本地与 raw broker 双侧均返回 `E_CAPABILITY`；`..`/盘符/绝对路径/junction 重解析点逃逸仍被拒；`paths.resources()` 私有可写语义不变。夹具 `native-m9-app-resource` 与 `native-m9-app-resource-deny` 覆盖 View/App Realm 读取、随包二进制复制、变更拒绝与未声明能力拒绝。

> **进展（2026-12-29）**：M9.2 已落地并通过全量测试（145 项，0 失败）：`host.window.open(opts)` resolve 为 `WindowHandle`（`id`/`windowId` 为同值兼容字段，附初始 `title`/`state`）；handle 提供 `getState/minimize/maximize/restore/focus/setTitle/setFullscreen/close/on`，App Realm 调用由句柄自动携带自身窗口 id；窗口销毁后再调用句柄方法，本地守卫与 broker 双侧返回 `E_HANDLE_CLOSED`。`host.window.get(id)` / `list()` 仅 App Realm 可用，View 调用在本地与 broker 双侧返回 `E_CAPABILITY`；View 仍只能操作自己的 `current`（及显式授权打开的子窗）。子窗口 `capabilities` 仍是 manifest 子集，未声明/越权返回 `E_CAPABILITY`；handle 的 `on` 按 `payload.windowId` 过滤，只收本窗事件、不串窗。夹具 `native-m9-window` 覆盖子窗控制序列（标题/状态/最小化/还原/最大化/还原/全屏/focus）、事件归属、关闭后 `E_HANDLE_CLOSED`、View 禁 `get/list` 与越权拒绝；既有 `native-main-m2`/`native-m2` 等窗口用例回归通过。无遗留缺口：`focus`/`setFullscreen` 在现有 broker 已有实现，链路随夹具一并验证。

> **进展（2026-12-29，M10 应用虚拟源）**：计划与实施记录见 [plan-app-virtual-origin.md](plan-app-virtual-origin.md)。已落地 `manifest.web.root`、固定虚拟源 `https://appassets.agave.invalid` 静态托管、`host.web.route` 同源路由（capability `web.route`，仅 App Realm）、引擎 `agave_webview_register_origin/complete_origin` 资源级拦截及 `fetch` 响应头/请求头/二进制体支持；夹具 `native-m10-web-origin`、`native-m10-web-deny` 覆盖静态/路由/越界/能力/启动后端守卫。`run_app_host_api_tests.ps1` 全量 **168 passed / 0 failed**（原基线 145，新增 16 项虚拟源用例，另含 file-manager/Argus 回归）；dyTest 电脑版已从 `file:// + 127.0.0.1:17901 + pc-bridge.js` 迁到虚拟源并通过 `run_demo.ps1`（`DYTEST-PC-DEMO=PASS`），发布目录 `E:\dytest_INSTALLED` 已更新。

关联但非 app_host 接口的前置项：
- 在 App Realm 实测 `node:http`/`node:https` 的 HTTPS、重定向、超时和编码处理（Ant 内置 bundle 已包含模块；若运行期有缺口按运行时能力修复，不新增 `host.http`）。
- 大体积 `tvboxo.db` 的读取/复制走 App Realm + native addon/Node `fs`，不走 View 的 `fs.readBytes()` JSON/base64。
- HLS/M3U8 播放由 agave 媒体层专项补齐，不列入 app_host 平台 API；媒体层独立计划见 [plan-media-hls.md](plan-media-hls.md)。

> **实测记录（2026-12-29，dyTest 电脑版前置探针，`build-zig-native\agave_app.exe`）**：
> - App Realm 是 Node 兼容环境（`node` 26.8.1、napi 10、boringssl、uv 1.53，`require` 可用）；`node:http/https/fs/net/dns/url/crypto/os/path/zlib/stream/buffer` 均可 `require`；**`node:sqlite` 与 `sqlite3` 不存在**（Cannot resolve module）→ App Realm 侧数据库走 N-API addon（或 wasm），不新增 `host.sqlite`。
> - `node:http` 可在 App Realm 内 `listen(127.0.0.1:<port>)`；`file:///` 应用包内页面（`location.protocol=file:`）对该环回地址做 `fetch` 与 `XMLHttpRequest` 均 200（服务端需带 `Access-Control-Allow-Origin`）。
> - 顶层导航策略不变：View 内 `location.href='http://127.0.0.1:<port>/'` 被宿主拒绝（`[nav] rejected by host`）；`host.window.open()` 只接受包根内相对 entry 路径。页面须留在 `file:///` 包根内，由页面侧 shim 把接口请求改写到环回服务，或在 App Realm 侧经 `host.services` 暴露。
> - HTTPS 在 App Realm（`node:https` 与全局 `fetch`）报 `software caused connection abort`，但同机 Medium 完整性进程访问 `https://example.com` 正常、仅当 exe 带 Low Mandatory Level 标签时复现 → 归因于 **Low 完整性运行环境**（出网受限），不是运行时缺陷；正式发布（Medium）应无此问题，待 Medium 环境复验重定向/超时/编码/429 退避。
> - N-API 插件路线可行：msys64 gcc + `3rdparty\ant\lib\antjsb.dll.a`，SQLite 3.49.1 amalgamation（`-DSQLITE_ENABLE_FTS5 -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION=1`）约 14s 出 1.3MB `.node`；manifest `capabilities.native` 声明后 `host.native.load()` 成功，FTS5 查询正常（需打开可写目录内副本，只读包内库用 `SQLITE_OPEN_READWRITE` 打开会失败）。

## 5. 测试与验收矩阵



| 范围              | 用例                                                                                    | 通过标准                                                |
| --------------- | ------------------------------------------------------------------------------------- | --------------------------------------------------- |
| 引擎门控（M0.5）      | 双窗口不同注入、来源 view 归属、定向投递、iframe/Worker、导航前拦截、弹窗异步裁决                                    | 注入按 view 生效；来源归属正确；越界导航未发起即被拒；引擎线程不被弹窗裁决阻塞          |
| 模式识别            | 无 manifest / `app.manifest.json` / `package.json#appHost` / 旧 Electron `package.json` | 前三者按预期进入 native 或报错；旧路径不回归                          |
| 注入边界            | 顶层文档、iframe、Worker、导航出资源根、target=\_blank                                              | 仅顶层文档有 `host`；越界导航被拒；外链走 `shell.openExternal`       |
| 权限              | 未声明、声明、子窗口 capabilities 子集、超集、伪造窗口身份                                                  | 未授权 `E_CAPABILITY`；子集生效；超集打开失败；伪造无效                 |
| 取消              | dialog 取消、fs 长操作 abort、service 调用 abort、任务取消                                          | dialog 返回 `{canceled:true}`；其余 `E_CANCELLED` 且副作用停止 |
| secrets         | 明文落盘检查、DPAPI/AES 篡改、并发、跨用户                                                            | 无明文、篡改失败关闭、文件完整                                     |
| fs              | 目录读写、越界 `..`、符号链接 / 重解析点、关闭句柄                                                         | 越界拒绝；关闭后 `E_HANDLE_CLOSED`                          |
| window/closing  | 关闭拦截、异步延迟确认、阻止关闭、多窗口事件归属                                                              | `closing` 生效；多窗口事件不串窗                               |
| tasks/lifecycle | 退出等待、超时、阻止退出、second-instance、无 main 退出                                                | 按 §2.4 与 M6a 状态机；日志有记录                              |
| 包资源根（M9.1） | `host.paths.app()` / `host.fs.root('app')` 读随包文件、写删改名拒绝、重解析点拒绝 | 只读根可读可列；变更操作 `E_CAPABILITY`；无越界写入 |
| 窗口句柄（M9.2） | App Realm `open()` 拿 handle、`get/list`、子窗控制与关闭、事件归属、View 禁 `get/list`、子窗能力子集 | 已验证：handle 控制有效且串窗为 0；关闭后 `E_HANDLE_CLOSED`；越权 `E_CAPABILITY` |
| 兼容回归            | Argus 启动与基本交互、旧 file-manager                                                          | 行为不变；兼容层映射文档完整                                      |

## 6. 风险与缓解



* **范围膨胀**：不要把 Electron 全量 API 照抄成 host；每个服务必须由真实样例驱动，按 M0–M8 顺序增量落。

* **引擎门控不过关**：M0.5 是硬关卡；`host` 隔离、来源 view 身份、导航拦截依赖引擎改完并通过夹具，不能只在 host JS 里用 `=== window` 之类判断凑合，否则权限模型是虚的。

* **同步桥不适用于新 API**：`native.call` 是同步字符串调用；新 API 必须走 §2.6 异步信封，避免把长操作硬套同步桥阻塞 UI 线程。

* **退出状态机**：M6a 是第二个硬关卡；tasks 未接线前不发布 native API 给真实应用。单实例锁在 host 里目前不存在，需从零实现并核准 `plan-argus-app.md` 的描述。

* **多窗口现状是半成品**：消息归属、定向投递、按窗口能力都依赖 M0.5；M2 多窗口验收必须等 M0.5 过。

* **C++&#x20;**`main.cpp`**&#x20;膨胀**：manifest 解析 /broker 先独立成 `host/*.cpp`；不一次性搬动窗口与兼容代码，避免回归。

* **路径与逃逸**：Windows 重解析点 / 符号链接和大小写不敏感需专门测试；句柄绑定 realm/window，不序列化跨窗口传递。

* **兼容层分叉**：新原生服务与 legacy Electron 映射必须写同一条映射表；M8 硬性禁止修改 `runtime/electron.js` / `view_bridge.js` 来完成样例，反向验证 API 完整性。

## 7. 完成定义



* `docs/arch-app-host-api.md` 成为唯一接口参考（含决策、错误码、broker 信封、退出时序、Electron 映射表），`docs/README.md` 已登记。

* `tools/run_app_host_api_tests.ps1` 全绿（含 M0.5 引擎门控夹具与 M6a 退出夹具）；Argus 与旧 file-manager 兼容回归全绿。

* 新 API file-manager 样例与 LanPreview 验收子集跑通；两者不需要 preload、不需要改兼容层。

* 新应用 manifest 能同时声明能力并被子窗口子集化；未授权能力、伪造窗口身份、越界导航、跨目录访问和未声明 native 加载都被宿主拒绝且可测。