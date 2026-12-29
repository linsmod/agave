# app_host 原生 API 参考（契约 v1）

> 状态：**M0–M8 已落地（2026-12-28）**；M9 待实现接口见
> [plan-app-host-api.md](plan-app-host-api.md) §4。
> 本文是 `agave_app` 新应用接口的唯一参考：全局 `host`、manifest 能力、异步 broker、句柄与服务。
> 旧 Electron 兼容层（`runtime/electron.js` / `runtime/view_bridge.js`）继续保留，形状与外部行为不变；
> 其映射关系登记在本文 §11，后续只允许逐步改为复用本文定义的服务。

## 1. 设计不变量（D1–D15）

| # | 决策 |
|---|---|
| D1 | `main`（App Realm）可选：只有后台任务、原生扩展、多窗口编排才需要 `main.js`；单窗口应用只需页面 + manifest。 |
| D2 | 页面与 App Realm 都直接调用同一个全局 `host`（不是 `window.host`）；新应用不 `require`/`import` app_host。 |
| D3 | 新应用不需要 preload；`host` 由宿主在顶层文档脚本执行前注入（document_start）。preload/contextBridge 只属于兼容层。 |
| D4 | 权限只留一层半：manifest 是应用级总授权；`host.window.open({ capabilities })` 只能对子窗口做子集化。未授权统一 `HostError(code="E_CAPABILITY")`。 |
| D5 | 平台能力直接走 `host.<service>`；应用私有模块走 `host.services.provide`（不用 `register`）。平台能力不绕进 services。 |
| D6 | 取消语义分开：dialog/选择类返回 `{ canceled: true }`；长操作/任务用 `AbortSignal` 取消并抛 `E_CANCELLED`。 |
| D7 | 文件资源句柄化：dialog 返回 handle；`handle.path` 只读展示；读写/列目录/监听走 handle 方法，不把裸路径当权限。 |
| D8 | secrets 两级密钥：per-app 随机 32B 密钥由 Windows DPAPI 保护；多值用 AES-256-GCM 存储，格式版本化；密钥不暴露给页面。 |
| D9 | 注入与导航范围由引擎保证：`host` 只注入顶层应用窗口文档；iframe/Worker 默认没有 `host`；顶层导航限制在资源根内。 |
| D10 | `host.lifecycle`、`host.tasks`、`host.log` 是一等能力；关闭/退出时后台任务的等待与取消在契约里写死。 |
| D11 | 引擎能力不包进 `host`：`-webkit-app-region`、`videoWidth/videoHeight`、`streamMode` 归引擎；第一版不做 `host.http`（页面 `fetch`，main 可用 `node:http`/`node:https`）。 |
| D12 | 路径按 app id 隔离：`host.paths` 的 `data/cache/logs/temp/resources` 全在应用私有目录，`temp` 不用系统 `GetTempPathW`。 |
| D13 | 兼容层建在同一套服务之上，可退役；兼容层不得反向决定新 API 形状。 |
| D14 | 受信边界在 App Realm 而非 View：`main.js` 是应用自带受信代码，可 `require` Node 内置模块与随包原生模块（`host.native.load` 是规范入口与生命周期协调，不是防 main 沙箱）；安全边界靠 View 注入隔离、句柄权限与宿主来源判定。 |
| D15 | **通用能力、agave 自有风格（总纲）**：接口按通用能力设计和抽象，命名与分组清晰稳定，由真实应用需求驱动增补；agave 是独立品牌，有自己的 API 风格形态，设计上不得有意拟合 Electron。Electron 兼容层只作为存量应用适配器，不得反向决定新 API 形状。 |

## 2. Manifest 与启动

### 2.1 发现顺序

1. 显式参数 / 默认应用目录中的 `app.manifest.json`；
2. 该目录 `package.json` 的 `appHost` 段（同一 schema）；
3. 旧 Electron 入口（`package.json` 有 `main`/`preload` 且无 `appHost`）→ 走兼容路径，行为不变。

`app.manifest.json` 存在但非法（JSON 错误、缺必填字段、`apiVersion` 高于支持版本）时明确报错并退出，不静默退回兼容路径。

### 2.2 Schema（v1）

```json
{
  "id": "com.example.lanpreview",
  "name": "LanPreview 电脑版",
  "version": "0.4.2",
  "apiVersion": 1,
  "main": "main.js",
  "web": { "root": "web" },
  "singleInstance": false,
  "quitTimeoutMs": 5000,
  "window": {
    "entry": "web/index.html",
    "title": "LanPreview",
    "size": [1120, 720],
    "minSize": [900, 600],
    "icon": "web/icon.png",
    "backgroundColor": "#f3f3f3",
    "frame": "system",
    "resizable": true,
    "minimizable": true,
    "maximizable": true,
    "closable": true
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
    "clipboard": ["writeText"],
    "web": ["route"]
  }
}
```

- `id`：必填，全局唯一应用标识；用于路径隔离、secrets AAD 与日志。
- `main`：可省略；省略时不创建 App Realm 业务脚本，按 `window` 打开页面。
- `window.entry`：必须是应用资源根内相对路径；配置 `web.root` 时还必须位于该目录内。
- `web`（M10，可选）：`{ "root": "<相对目录>" }`。声明后应用页面由固定虚拟源 **`https://appassets.agave.invalid`** 托管：`web.root` 内静态文件由宿主直接返回（GET/HEAD、禁止目录列举与 reparse 越界、单文件 <=64 MiB），未命中的请求交给 App Realm `host.web.route`；顶层导航仅允许该虚拟源与 `about:blank`，旧应用（无 `web`）保持 `file://` 不变。需声明 `capabilities.web: ["route"]` 才能注册动态路由；该模式仅支持 `local` 视图后端，配置为非 local 时启动明确报错。
- `window.minSize`：可选 `[width, height]`，整数且各 >=100；初始 `window.size` 小于最小值时抬到最小值。
- `window.icon`：可选，应用资源根内相对路径，`.png` 或 `.ico`；用于窗口/任务栏/Alt-Tab 图标，非 PNG/ICO 或越界路径启动报错。
- `window.backgroundColor`：可选 `#RRGGBB`，用于窗口背景与首帧前的空窗填充。
- `window.frame`（M11）：可选 `"custom"`（默认，无边框自绘路径：宿主 `WM_NCCALCSIZE` 去非客户区、自定义缩放/`-webkit-app-region` 拖拽，页面自绘标题栏）或 `"system"`（Windows 原生标题栏/边框/系统按钮与系统菜单）。custom 模式下 legacy `view_bridge.js` 与新式 `host/host.js` 都会把页面 CSS 的 drag/no-drag 矩形上报宿主：no-drag 控件优先于边框缩放热区，最大化后 drag 区仍返回 `HTCAPTION` 且按 `ScreenToClient` 换算客户区坐标。仅创建时确定，v1 无运行期 `setFrame()`；非法值启动报错。`window.resizable` / `minimizable` / `maximizable` / `closable` 均可选布尔（默认 `true`）：`system` 模式按约束裁剪 `WS_THICKFRAME`/`WS_MINIMIZEBOX`/`WS_MAXIMIZEBOX`/`WS_SYSMENU`，两种模式都拦截对应系统命令，并让 `host.window` 的 `minimize/maximize/close` 拒绝（`E_CAPABILITY`）；`restore`/`focus`/`setTitle`/`setFullscreen` 不受这四个约束影响；应用退出流程不受 `closable:false` 阻挡。
- 新式窗口由宿主隐藏创建，在导航完成且首帧就绪后显示（1.5s 超时写 warn 后兜底显示）；manifest 不提供 Electron 的 `show:false` / `ready-to-show` 布尔或事件。
- 新式应用启动时宿主按 manifest `id` 调用 `SetCurrentProcessExplicitAppUserModelID`（Windows 任务栏分组身份），不向应用暴露 API。
- `singleInstance`：可选布尔，`true` 时通过 named mutex + 消息窗 `WM_COPYDATA` 唤醒首实例，第二次启动转发 `{args, cwd}` 后退出 0。
- `quitTimeoutMs`：可选整数 1..60000，默认 5000；约束 `before-quit` 与任务等待的总超时，超时写 warn 后继续退出。
- `capabilities`：按服务 / 方法声明；`true` 表示该服务 v1 全部方法；数组为白名单，未声明即未授权。除 `services` 外，数组项是**方法名**：`paths: ["data","logs"]`、`fs: ["root","list","readText"]`、`window: ["state","open"]`、`lifecycle: ["before-quit"]` 等；不是路径、资源或事件名。`capabilities.services` 为 `true`、`["*"]`、`["service"]`、`["service.method"]` 或 `["service.event"]`。`capabilities.native` 必须为相对 `.node` 路径数组，`true` 不授予原生加载权限。
- 解析必须使用递归 JSON 解析器并带行列定位，禁止继续用扁平 key 扫描。

## 3. Realm 与全局对象

| Realm | 来源 | 全局 `host` | 说明 |
|---|---|---|---|
| View Realm | 应用顶层窗口文档（`document_start`） | 有 | 按窗口能力集投影 `host`；页面脚本前注入 |
| iframe（含同源） | 任意 frame | 无 | `typeof host === 'undefined'` |
| Worker | Worker 脚本 | 无 | `typeof host === 'undefined'` |
| 普通弹窗 | `window.open` / `target=_blank` | 默认无 | 不继承父能力；宿主异步裁决；显式授权走 `host.window.open` |
| App Realm | 可选 `main.js`（DOM-less Ant engine） | 有 | 受信代码；`host.native` / `host.services.provide` 仅这里可用 |

导航边界：

- 每一次顶层导航提交（初始 `loadURL`、`location.href`、链接、`history`、HTTP 重定向目标）都由引擎在发起网络请求前询问宿主策略；
- 资源根内放行，资源根外拒绝、不发请求并记 `[nav] rejected` 日志；外链统一由 `host.shell.openExternal` 打开；
- 弹窗 `on_new_window` 的宿主裁决异步投递到 UI 线程，不阻塞引擎线程；
- 宿主按**来源窗口**元数据确定窗口与能力集，不信任页面自报的窗口号/能力；窗口身份由宿主绑定。

## 4. 统一原语与错误

- **query / command**：返回 Promise；长操作支持 `{ signal }`，可取消。
- **resource handle**：带方法 + `close()`；关闭后任何调用返回 `E_HANDLE_CLOSED`。
- **subscription**：注册返回取消函数；窗口关闭或应用退出时自动清理。
- **序列化边界**：跨 View/App Realm 只传 JSON 可表示数据；句柄不跨 realm 传递。
- **错误**：`HostError { code, message, detail? }`，`instanceof Error` 且 `name === 'HostError'`。

固定错误码：

| code | 含义 |
|---|---|
| `E_CAPABILITY` | 未在 manifest 声明、超出能力集或越出授权根 |
| `E_BAD_ARG` | 参数类型/形状/取值非法 |
| `E_CANCELLED` | 调用被 `AbortSignal` 取消 |
| `E_HANDLE_CLOSED` | 句柄已关闭/窗口已销毁 |
| `E_TIMEOUT` | 带 `timeoutMs` 的调用在期限内未完成 |
| `E_SERVICE_NOT_FOUND` | 应用私有服务不存在或已 dispose |
| `E_SERVICE_EXISTS` | 应用私有服务重名 `provide` |
| `E_NATIVE_DENIED` | 原生模块未声明、不在应用目录或路径/扩展名校验被拒 |
| `E_NATIVE_LOAD` | 原生模块已放行但系统加载/初始化失败 |
| `E_SECRET_DECRYPT` | 密钥缺失/损坏或密文认证失败（失败关闭，保留现场） |
| `E_IO` | 文件/系统 IO 失败（未细分或未映射的兜底） |
| `E_NOT_FOUND` | 文件/目录/父目录/源不存在 |
| `E_CONFLICT` | 目标已存在 |
| `E_ACCESS_DENIED` | 权限不足 |
| `E_IN_USE` | 文件被占用（sharing/lock violation） |
| `E_READ_ONLY` | 写保护/只读介质 |
| `E_NO_SPACE` | 磁盘空间不足 |
| `E_INVALID_NAME` | Windows 非法名称 (`ERROR_INVALID_NAME`/`ERROR_BAD_PATHNAME`) |
| `E_PATH_TOO_LONG` | 路径超过 Win32 限制 (`ERROR_FILENAME_EXCED_RANGE`) |
| `E_BUSY` | 资源忙（如模态对话框重入） |
| `E_SERVICE` | main service handler 抛出未知错误 |
| `E_TASK` | `host.tasks` handler 以非 Error 失败或任务失败兜底 |

## 5. 服务清单（v1）

| 服务 | 方法 / 事件 | 说明 |
|---|---|---|
| `host.app` | `info()`、`quit()`、属性 `args` / `singleInstance`、`on('second-instance')` | 应用信息、退出请求、第二实例唤醒（`singleInstance`） |
| `host.window` | `current`（View 自有窗口句柄）；`open({entry,title,size,capabilities,frame?,resizable?,minimizable?,maximizable?,closable?})`、`get(id)`、`list()`（`get/list` 仅 App Realm）。`WindowHandle`：`id`/`windowId`/`title`/`frame`（只读 `"system"|"custom"`）/`state`，方法 `getState/close/minimize/maximize/restore/focus/setTitle/setFullscreen/on`；事件 `focus/blur/resize/minimize/restore/maximize/unmaximize/enter-fullscreen/leave-fullscreen/title/closed/closing` | 子窗口能力必须为 manifest 子集（省略时继承 manifest）；`frame` 与四个约束在 `open` 时省略则继承 manifest，非法值返回 `E_BAD_ARG`，覆盖只对子窗口生效（子窗口仍不继承 manifest 的 `minSize/icon/backgroundColor`）；值约束为 false 时 `minimize/maximize/close` 返回 `E_CAPABILITY`（系统按钮/菜单同步禁用），`closing` 握手与 `restore/setFullscreen` 不变；`closing` 可异步确认/阻止/延迟；App Realm 中 `host.window.current` 为 `null`，编排子窗口通过 `open/get/list`。句柄方法内部自动携带目标窗口 id；窗口销毁后再调用任何句柄方法返回 `E_HANDLE_CLOSED`；`handle.on` 按 `payload.windowId` 过滤，只收本窗事件、不串窗；View 调 `get/list` 返回 `E_CAPABILITY`，View 只能操作自己的 `current`（及显式授权打开的子窗） |
| `host.paths` | `data/cache/logs/temp/resources/app` | `data/cache/logs/temp/resources` 为按 app id 隔离的私有目录，启动时创建并验可写；**`resources` 是私有可写资源目录，不是应用包只读根**。`app()` 返回应用包根绝对路径（`app.manifest.json` 所在目录），capability `paths.app`，只读 |
| `host.secrets` | `get/set/delete/has/clear` | 字符串值；缺失 `get` 返回 `null`；解密失败 `E_SECRET_DECRYPT` |
| `host.dialog` | `openFile/openFolder/saveFile` | 取消 `{canceled:true}`；成功 `{canceled:false, handle}`；同一时刻仅一个模态对话框，重入 `E_BUSY` |
| `host.fs` | `root(name)`（`name` 取 `data/cache/logs/temp/resources/app`）；`openRoot(path)`、`volumes()`、`knownRoots()`；文件：`readText/readBytes/write/append/stat/close`；目录：`list/stat/watch/close`、`mkdir/remove/trash/rename/move/copy`（另可按相对路径 `readText/readBytes/write/append`） | 句柄根来源：dialog、`host.paths` 声明目录或 `openRoot(本机绝对目录)`；拒绝 `..`/重解析点逃逸；关闭/窗口销毁后 `E_HANDLE_CLOSED`；目录 `watch(cb)` 返回退订函数并收到 `fs.change`。`volumes()` 返回逻辑卷 `{id,path,name,kind,ready,totalBytes,freeBytes}`；`knownRoots()` 返回 `home/desktop/documents/downloads/pictures/music/videos` 的 `{id,name,path}`（仅存在目录）；`trash(rel)` 将条目移入系统回收站，拒绝根/越界/重解析点；`stat` 与 `list` 条目额外带 `createdMs/accessedMs/readonly/hidden/system/reparse`。`root('app')` 为只读应用包根句柄：仅放行 `list/stat/readText/readBytes/watch`，`write/append/mkdir/remove/trash/rename/move/copy` 返回 `E_CAPABILITY`（本地与 raw broker 双侧一致），仍走既有路径规范化与重解析点检查 |
| `host.services` | `provide(name, impl)`（仅 App Realm）、`<name>.<method>`、`.on(event, fn)`、`dispose` | 应用私有模块（§7） |
| `host.lifecycle` | `on('before-quit')`、`on('second-instance')` | 退出准备、等待、阻止；第二实例 argv/cwd |
| `host.tasks` | `run/register/list/cancel/wait/on('progress')`（仅 App Realm） | 后台长任务登记、可取消、可等待；进度按任务合并最新值；退出时统一取消/等待 |
| `host.log` | `info/warn/error` | 写 `<logs>/<appId>.log`，256KiB 轮转保留 3 份；不自动 dump 敏感参数 |
| `host.native` | `load(name)`（仅 App Realm） | 返回 Promise<addon exports>；manifest `native` 文件白名单且位于应用目录内，路径/扩展名校验 |
| `host.shell` | `openExternal(url)`、`openPath(path)`、`reveal(path)`、`getFileIcon(path, {size?})` | 仅 http/https 外链；`openPath` 只接受本机盘符绝对路径，调用系统默认程序打开，路径不存在返回 `false`，启动失败 `E_IO`；`reveal` 只接受本机盘符绝对路径，文件不存在返回 `false`，定位失败 `E_IO`；`getFileIcon` 的 `size` 为 8..512 逻辑像素（默认 32，返回 PNG data URL，路径不存在/无图标返回 `null`，非法参数 `E_BAD_ARG`）；四者均不读取文件内容 |
| `host.clipboard` | `writeText/readText`、`writeFiles/readFiles` | 文本为空或无文本时 `readText` 返回 `''`；`writeFiles(paths)` 写 `CF_HDROP`（仅本机绝对路径数组），`readFiles()` 返回本机绝对路径数组（无文件列表返回 `[]`）；非字符串/非法路径 `E_BAD_ARG`，写入失败 `E_IO`；按方法声明 capability，如 `"clipboard": ["writeText","readText","writeFiles","readFiles"]` |
| `host.web` | `origin`（只读，固定 `https://appassets.agave.invalid`，无 `web` 配置为 `null`）；`route(pattern, handler)`（仅 App Realm，capability `web.route`） | `pattern` 为 `/` 开头的精确路径或尾部 `/*` 前缀；精确优先、前缀取最长匹配；重复注册 `E_BUSY`，非法模式/处理器 `E_BAD_ARG`，View 或未声明能力 `E_CAPABILITY`；返回退订函数。`handler(req)` 收到 `{method,url,path,query,headers(小写键),body(Buffer)}`，可同步返回或返回 Promise，响应 `{status?,headers?,body?}`（`body` 支持 string/Buffer/Uint8Array）；请求体上限 1 MiB（413），响应体上限 8 MiB，默认超时 30s（504），未匹配 404，处理异常 500 |

说明：`host.http` 明确不做（D11）；`host.notification/system` 等按真实样例需要再加入，每个方法必须有 capability 与拒绝测试。

`WindowHandle` 生命周期（App Realm 多窗口编排）：
- `open(opts)`、`get(id)`、`list()` 返回的句柄包装宿主窗口；`open` 结果保留 `id` 与 `windowId` 兼容字段（二者同值）。
- `get(id)`：找不到窗口返回 `E_BAD_ARG`；窗口已销毁返回 `E_HANDLE_CLOSED`。`list()` 只枚举存活窗口，已销毁窗口不出现在列表中。
- 句柄不持有额外资源；窗口销毁后句柄对象仍可被引用，但任何方法调用先经本地关闭守卫，再由 broker 复核，返回 `E_HANDLE_CLOSED`。
- 句柄事件按 `payload.windowId` 归属：`handle.on` 只回调本窗事件；App Realm 的 `host.window.on` 收到全部窗口事件，自行按 `windowId` 过滤。

`host.fs` 目录变更契约（仅目录句柄，每个方法须在 manifest `fs` 能力中显式声明，如 `"fs": ["root","list","mkdir","rename"]` 或 `fs: true`）：
- `mkdir(rel)`：创建单个目录（父目录必须已存在且已授权），成功返回该目录 `stat`；已存在 `E_CONFLICT`，父目录缺失 `E_NOT_FOUND`。
- `rename(rel, newRel)` / `move(rel, newRel, opts?)`：在同根内重命名或移动文件/目录，`newRel` 父目录必须存在，目标不得已存在；成功返回目标 `stat`；同路径 `E_IO`/目标已存在 `E_CONFLICT`/源不存在 `E_NOT_FOUND`，移入自身后代 `E_CAPABILITY`；同卷走 `MoveFileExW` 同步改名，跨卷回退为后台复制后删除源（遵循下方异步任务契约）。
- `copy(srcRel, dstRel, opts?)`：递归复制文件/目录树，目标不得已存在；成功返回目标 `stat`；在宿主工作线程执行（分块读写，不阻塞 UI/pump），复制失败或取消清理已创建的部分目标；不能复制到自身后代；目标已存在 `E_CONFLICT`。
- `copyTo(dstHandle, srcRel, dstRel, opts?)` / `moveTo(dstHandle, srcRel, dstRel, opts?)`：跨根复制/移动。`srcHandle` 为源目录句柄，`dstHandle` 为目标目录句柄；两者均须属于当前 realm/window、未关闭、目录句柄（目标非只读），capability 分别复用 `copy`/`move`。`srcRel` 相对源根解析、`dstRel` 相对目标根解析，逃逸检查各按自身根执行；目标已存在 `E_CONFLICT`，目录自身或其子孙（含嵌套根）`E_CAPABILITY`。复制走 `copy` 异步树任务；移动同卷 `MoveFileExW`，跨卷回退为复制后删除源；均支持 `opts.signal`/`opts.onProgress`。
- `remove(rel, opts?)`：递归删除文件/目录树，成功返回 `true`；在宿主工作线程执行；目标不存在 `E_NOT_FOUND`；取消后已删除部分不恢复。
- 异步选项与进度（`copy`/跨卷 `move`/`remove`）：`opts.signal` 为 `AbortSignal`，取消后请求以 `E_CANCELLED` 结束并清理复制中的部分目标；`opts.onProgress(ev)` 收到 `{op,phase,done,total,bytesDone,bytesTotal,current}`（`phase` 为 `scan`/`copy`/`remove`；`total` 为条目总数、`bytesTotal` 为总字节数；宿主按约 50ms 节流并在结束前补最终值），底层以 `fs.progress` 事件按请求 id 过滤后投递。
- `trash(rel)`：把条目移入系统回收站（`SHFileOperationW` + `FOF_ALLOWUNDO`），成功返回 `true`；拒绝授权根本身、越界路径与重解析点；失败按 `fsWinErrorCode` 映射。仍为同步实现，不支持后台进度/取消（仅在进入前尊重已 abort 的 signal）。
- 以上均拒绝授权根本身（`E_CAPABILITY`）、绝对路径/盘符/`..`/越界；源、目标父链或待删/待复制树内出现重解析点（junction/symlink）时返回 `E_CAPABILITY` 且不跟随、不删除链接之外的内容；句柄关闭后 `E_HANDLE_CLOSED`。
- `root('app')` 句柄对应应用包根（`host.paths.app()` 返回的目录），为只读句柄：仅 `list/stat/readText/readBytes/watch/close/unwatch` 可用，其余变更方法一律 `E_CAPABILITY`；包根不随包修改，读取/复制随包资源由 App Realm 经 Node `fs` 完成。

## 6. Broker 传输原语

现有 `globalThis.__agaveAppNative.call(op, json)` 是同步字符串调用，只供 legacy 兼容层；新 API 全部建立在异步信封上。

### 6.1 信封

```json
{ "id": 12, "kind": "req", "module": "secrets", "method": "get", "args": ["token"] }
{ "id": 12, "kind": "cancel", "reason": "user-abort" }
{ "id": 12, "kind": "resp", "ok": true, "result": { "value": "..." } }
{ "id": 12, "kind": "resp", "ok": false, "error": { "code": "E_CAPABILITY", "message": "...", "detail": null } }
{ "kind": "event", "name": "window.focus", "payload": { "windowId": 2 } }
```

- `id` 由发起侧单调递增（页面与 App Realm 各自命名空间）；宿主维护 pending 表；
- 每个请求恰好一个应答；取消后宿主转发 `AbortSignal`，页面收到 `E_CANCELLED`；
- 事件单向、不可取消，可按 `(name, key)` 合并最新值或节流。

### 6.2 传输通道

- **View → Host**：页面 `agavePostMessage(envelope)`；引擎把来源 view 身份一并交给宿主（不靠最后激活猜测）。
- **Host → View**：`agave_webview_eval(view, script)` 定向到来源/目标窗口，不发给第一个窗口。
- **App Realm → Host**：异步 native 调用（请求入队，宿主处理完把应答送回 App Realm 的 pending Promise），禁止同步阻塞等待长操作；旧 `native.call` 只留给 legacy op。
- **Host 路由**：按来源 view 对应的窗口能力集做校验与投影；页面自报身份一律忽略。

## 7. `host.services` 契约

```js
// main.js（可选）
async function start() {
  const addon = await host.native.load('lanpreview.node');
  const records = host.services.provide('records', {
    query: async ({ date }, { signal }) => addon.queryRecords(date, signal),
    events: ['progress'],
  });
  records.emit('progress', { done: 3, total: 10 });
  records.dispose();
}
start();

// view
const rows = await host.services.records.query({ date: '2026-12-28' });
const off = host.services.records.on('progress', (p) => { /* ... */ });
```

- `host.native.load(name)`：仅 App Realm 可用，且只对 App Realm 投影（View 上 `host.native` 为 `undefined`）；`name` 必须是 manifest `capabilities.native` 数组中的相对 `.node` 文件（允许子目录），不得是绝对路径、盘符或含 `..`；宿主做白名单、规范路径真实落在应用目录内及扩展名校验，通过后返回 `{path}` 由 App Realm 加载并返回 addon exports。未声明/越界/非法扩展名返回 `E_NATIVE_DENIED`，系统加载或初始化失败返回 `E_NATIVE_LOAD`。

- main 入口先于初始窗口加载执行；启动时已 `provide` 的服务可直接调用；动态 `provide` 之前调用返回 `E_SERVICE_NOT_FOUND`。
- `provide(name, impl)` 仅 App Realm 可调用；服务名须标识符形式，方法名须为函数，空服务/非法方法返回 `E_BAD_ARG`；重名 `provide` 返回 `E_SERVICE_EXISTS`；`emit(event, payload)` 只允许声明在 `events` 数组中的事件，否则 `E_BAD_ARG`。
- `dispose()` 撤销后挂起/后续调用返回 `E_SERVICE_NOT_FOUND`，进行中的 handler 收到 abort。
- View 调用 `host.services.<name>.<method>(arg, opts?)`：`opts.signal` 透传到 main handler，取消后 View 收 `E_CANCELLED`，handler 收 abort；`opts.timeoutMs`（1..300000，非法 `E_BAD_ARG`）超时后 View 收 `E_TIMEOUT` 并取消 handler。
- 能力声明：`capabilities.services` 为 `true`（全部）、或数组，每项可为 `"*"`、`"service"`（该服务全部方法/事件）、`"service.method"`、`"service.event"`；View 本地和宿主两侧都校验，越权返回 `E_CAPABILITY`。
- handler 同步返回或返回 Promise；未知异常归一化为 `E_SERVICE`，`HostError.code` 原样透传；不存在的 service/method 返回 `E_SERVICE_NOT_FOUND`。
- 事件默认广播到本应用所有窗口；窗口关闭自动退订、不再投递；进度类事件（`progress` 或 `*.progress`）按 `(service, event)` 合并最新值，其余事件按序排队。
- services 是业务模块通道，平台能力不得借 services 替代。

## 8. 生命周期、任务与退出

`host.lifecycle.on('before-quit', async (ctx) => { ... })`：处理器接收 `ctx`：
- `ctx.reason`：退出入口（`host.app.quit` / `last-window-closed` / `wm-queryendsession` 等）；
- `ctx.preventDefault()`：阻止本次退出，状态回 `running`，窗口与应用保持可交互；
- `ctx.wait(promise)`：登记需等待的异步准备；处理器返回的 Promise 也会被等待；
- 超时（manifest `quitTimeoutMs`，默认 5000ms）写 warn 日志后继续退出。

`host.lifecycle.on('second-instance', (payload) => ...)` / `host.app.on('second-instance', ...)`：需 manifest `capabilities.lifecycle` 声明；payload `{ args, cwd }` 来自第二次启动；`singleInstance: false` 不建锁。注册 `lifecycle` 事件未声明能力时抛 `E_CAPABILITY`。

`host.tasks`（仅 App Realm 投影，`capabilities.tasks` 为 `true` 或非空数组）：
- `run(name, fn, opts?)`：同步返回任务句柄 `{ id, name, status, signal, progress(v), wait(), cancel(reason?) }`；在微任务中调用 `fn({ signal, progress, task })`。`signal` 为 `AbortSignal`；返回的 Promise 完成时任务结束（被取消后即使 handler 正常返回也记为 `cancelled`）。`wait()` resolve 结果或 reject（取消 `E_CANCELLED`，失败为 handler 错误）。
- `register(name, opts?)`：返回手动任务句柄，额外有 `complete(value)` / `fail(err)`；`cancel()` 立即以 `E_CANCELLED` 结束。
- `list()`：同步返回 `{ id, name, status, progress }` 快照数组；`wait(target?)`：`target` 可为句柄/任务 id/任务名，省略时等待当前所有运行中任务；不存在返回 `E_BAD_ARG`；`cancel(target, reason?)` 返回 boolean。
- `on('progress', fn)` 返回取消订阅函数；同一任务的进度在同一微任务内合并为最新值，事件 payload `{ id, name, progress }`；只支持唯一事件名 `progress`。
- 退出协调：进入 `waiting-tasks` 时宿主向 App Realm 发送 `lifecycle.tasks-cancel` 事件，取消所有运行中任务（`AbortSignal` abort）；宿主等待任务通过 broker `tasks.end` 标记结束，全部结束后才进入 `destroying`；超过 `quitTimeoutMs` 仍 active 时写 `[lifecycle] warn task wait timeout after <N>ms active=<n>; continuing quit` 后继续退出。

`host.log`：`info/warn/error(msg)` 返回 Promise；写入 `<logs>/<appId>.log`（`host.paths.logs()` 同一目录），行格式为 `YYYY-MM-DD HH:MM:SS.mmm [LEVEL] app <msg>` 或 `[LEVEL] view #<id> <msg>`；单行消息截到 12000 字节并替换换行；超过 256KiB 轮转为 `.log.1`..`.log.3`；与宿主自身 `host.log` 分离，不自动记录调用参数。

宿主显式状态机：

```
running → quitting(before-quit) → waiting-tasks(取消 + 超时倒计时) → destroying → exited
```

- 所有新式退出入口（最后窗口关闭 / `host.app.quit()` / 系统关机 `WM_QUERYENDSESSION` / `WM_ENDSESSION`）收敛到同一条路径；每步写 `[lifecycle] state <from>-><to>` 日志，超时写 `[lifecycle] warn ...`；before-quit 被阻止写 `quitting->running ... prevented`。
- 窗口关闭先走 `closing` 请求，最后一个窗口销毁后进入退出状态机；Legacy（Electron 兼容）模式保留原有 1.5s 兜底退出逻辑，不受影响。
- `before-quit` 只投递给 App Realm 与已完成 host 注入且具备 `lifecycle.before-quit` 能力的 View；`WM_QUERYENDSESSION` 同步返回 TRUE，并异步走同一状态机。
- `singleInstance: true` 时第二次启动通过 named mutex + 消息窗 `WM_COPYDATA` 把 argv/cwd 交给首实例并退出 0，不创建重复窗口；无 main 模式可正常开窗并在最后窗口关闭后走状态机退出。

## 9. 注入与导航实现约束（引擎层）

- 按 view 的注入配置：每个 view 可有自己的注入源与「仅顶层文档」标志；未设置时回退 legacy 全局 preload 行为。
- 带「仅顶层」标志的注入：iframe/Worker 永不执行；同源 iframe 也不执行。
- 顶层导航前裁决：初始导航、`location.href`/链接/`history`、HTTP 重定向目标；拒绝时不发起网络请求并记日志。
- 弹窗 `on_new_window`：异步投递到 UI 线程，不阻塞引擎线程；弹窗默认不注入 `host`、不继承父能力。
- 无 main 模式：`appEngine == NULL` 时宿主可正常开窗、跑消息循环并按窗口生命周期退出（修复 `pumpApp` 空引擎分支）。
- 应用虚拟源（M10）：引擎增加按 origin 匹配的虚拟源注册表（`agave_webview_register_origin/unregister_origin/complete_origin`），在 native 网络后端的 `ResourceHandleManager::add()` 与 `loadResourceSynchronously()` 中于出网前拦截（主文档/子资源/fetch/XHR/同步 XHR），命中后不发网络请求；同步静态响应或异步路由均经同一 `ResourceHandle` 交付，取消/退出清理挂起项。仅接受规范化后为 `https://<host>.invalid` 的源；未注册源仍走原网络路径。`fetch` shim 同步补齐响应头读取、自定义请求头与 Uint8Array/ArrayBuffer 请求体。

已知基线问题（2026-12-28 M0.5 实测发现，独立于按 view 注入）：同一进程内第二个 view 启动 `Worker` 时存在偶发崩溃（`antjsb!antb_retain_at`）或 Worker 消息丢失；当前门控夹具由 A 视图覆盖 Worker 无注入、B 视图覆盖顶层注入与同源 iframe 隔离，该问题留待引擎专项修复，不阻塞 M0.5 其余门控。

## 10. secrets 与路径

- `<data>/secrets/key.dat`：DPAPI 保护的 per-app 随机 32B 密钥；
- `<data>/secrets/secrets.v1.json`：AES-256-GCM 密文条目（随机 nonce、AAD 绑定 `appId + entryKey`、版本号）；
- 原子写入 + 单进程串行化；篡改/解密失败返回 `E_SECRET_DECRYPT` 并保留损坏文件供诊断，不静默清空；
- 旧 Electron `safeStorage` 保持原 DPAPI 路径，不强制迁移。

`host.paths` 各目录均在按 app id 隔离的应用私有根下（`SHGetKnownFolderPath` + appId；测试可覆盖根目录）；不出现 `%TEMP%\agave_app.log`。`resources` 是私有可写资源目录；应用包只读根目录（manifest/web/native 所在目录）经 `host.paths.app()` 返回路径、`host.fs.root('app')` 返回只读句柄（M9.1）。

## 11. Electron 兼容层映射表（现状）

兼容层保持 `require('electron')` 形状与旧应用外部行为不变；下表只记录当前实现与目标新服务，逐步收敛。
存量 Electron 应用按应用渐进迁移到新 API 的路线、批次和验收清单见
[plan-electron-to-host-api-migration.md](plan-electron-to-host-api-migration.md)。

| Electron 兼容 API（`runtime/electron.js` / `view_bridge.js`） | 当前实现 | 目标原生服务 |
|---|---|---|
| `app.getPath(name)` | 宿主 `appGetPath` / 临时目录 | `host.paths.*`（按 app id 隔离） |
| `app.whenReady/on('ready')` | App Realm bootstrap | `host.app` 生命周期（不改变旧事件） |
| `BrowserWindow` | 宿主窗口创建/显示/关闭 | `host.window` + 关闭 `closing` 握手 |
| `window.webContents.send/invoke`、`ipcRenderer` | `view_bridge.js` + `agavePostMessage`/eval | broker 信封（来源 view 身份） |
| `ipcMain.handle/on` | main realm `native` 桥 | `host.services` / broker（按 op 迁移） |
| `safeStorage.isEncryptionAvailable/encryptString/decryptString` | DPAPI 原路径 | `host.secrets` 底层 DPAPI/AES-GCM 原语（旧路径保留） |
| `dialog.showOpenDialog/showSaveDialog` | Win32 公共对话框 | `host.dialog`（取消 `{canceled:true}`） |
| `clipboard` | Win32 剪贴板回调 | `host.clipboard.writeText/readText/writeFiles/readFiles`（M7 + v0.2） |
| `shell.openExternal/openPath/showItemInFolder/app.getFileIcon` | ShellExecute / SHOpenFolderAndSelectItems / SHGetFileInfo | `host.shell.openExternal/openPath/reveal/getFileIcon`（M7 + v0.2） |
| `BrowserWindow` 的 minWidth/minHeight/backgroundColor/icon/show:false | 宿主窗口创建/显示/关闭 | `host.window.current` + manifest `window.minSize/icon/backgroundColor` + 宿主首帧显示/超时兜底 |
| `app.setAppUserModelId` | legacy op 日志 | 宿主按 manifest `id` 自动设置，应用不调用 |
| `preload` + `contextBridge.exposeInMainWorld` | 进程级全局 preload 注入 | 仅旧应用保留；新应用全局 `host` |
| `native.call(op,json)` | 同步字符串桥 | 仅旧兼容 op；新 API 走异步 broker |

## 12. 验收入口

- 引擎门控与契约测试：`tools/run_app_host_api_tests.ps1`（含 M0.5 夹具、M6a 退出夹具、M12 fs/shell/clipboard v0.2 夹具）
- 旧兼容回归：legacy 夹具、`tools/run_file_manager_example_test.ps1`、Argus 启动链（可用时）
- 从零新建应用与最小模板：[dev-app-host-new-app.md](dev-app-host-new-app.md) / `examples/app_host/hello-native/`
- 设计依据与阶段划分：[plan-app-host-api.md](plan-app-host-api.md)