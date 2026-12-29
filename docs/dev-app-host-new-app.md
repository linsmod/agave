# 新建 app_host 应用指南

> 适用：从零新建桌面应用。开发期由 `agave_app.exe` 承载，发布时使用应用自己选择的 exe 名。最后核对：2026-12-28。
>
> 新应用**不要**使用 Electron API、`preload.js`、`contextBridge`、`ipcMain/ipcRenderer`。
> 存量 Electron 应用升级请看 [plan-electron-to-host-api-migration.md](plan-electron-to-host-api-migration.md)；
> 完整接口定义请看 [arch-app-host-api.md](arch-app-host-api.md)。

## 1. 最小可运行应用：`hello-native`

仓库自带一个可直接复制的最小模板：

```text
examples/app_host/hello-native/
├─ app.manifest.json      # 应用入口与能力声明
├─ icon.png               # 窗口/任务栏图标（PNG 或 ICO）
└─ web/
   └─ index.html          # 页面直接使用全局 host，无 preload/main.js
```

运行（先在仓库根目录完成过一次构建；产物在 `build-zig-native`）：

```powershell
build-zig-native\agave_app.exe examples\app_host\hello-native
```

默认按窗口应用启动，不会额外弹出控制台窗口。调试时需要看宿主日志/标准错误，显式加 `--console`：

```powershell
build-zig-native\agave_app.exe examples\app_host\hello-native --console
```

`--console` 会附加到父控制台（没有父控制台时新开一个控制台窗口），并把宿主日志同时写到 stderr；
它属于宿主调试开关，不会进入 `host.app.args`。

开发时如果不希望写入当前用户的 AppData，可以临时改数据根：

```powershell
$env:AGAVE_HOST_PATHS_ROOT = "$env:TEMP\hello-native-dev"
build-zig-native\agave_app.exe examples\app_host\hello-native
# 日志在：$env:TEMP\hello-native-dev\com.example.hello-native\logs\host.log
```

> `agave_app.exe` 会继承所在目录的强制完整性级别。若 exe 被标为 Low，测试/开发用的数据目录也要可写
> （或把 exe 保持在普通 Medium 完整性目录）；否则启动时会报 `cannot create host.paths directory`。

最小 `app.manifest.json`：

```json
{
  "id": "com.example.hello-native",
  "name": "Hello Native",
  "version": "1.0.0",
  "apiVersion": 1,
  "window": {
    "entry": "web/index.html",
    "title": "Hello Native",
    "size": [760, 520],
    "minSize": [560, 400],
    "icon": "icon.png",
    "backgroundColor": "#f3f3f3"
  },
  "capabilities": {
    "app": true,
    "window": ["state", "minimize", "maximize", "restore", "close"],
    "paths": ["data", "logs"],
    "clipboard": ["writeText"]
  }
}
```

## 2. Manifest 与能力声明

| 字段 | 要求 |
|---|---|
| `id` / `name` / `version` / `apiVersion` | 必填；`apiVersion` 目前为 `1`。`id` 也用于私有路径隔离和 Windows AppUserModelId，并直接作为数据目录名；应用自行选择，但不能包含路径分隔符 |
| `main` | 可选；省略 = 只有页面（View-only），有 `main.js` = 同时启动 App Realm |
| `singleInstance` / `quitTimeoutMs` | 可选；单实例唤醒、退出等待总超时（默认 5000ms） |
| `window.entry` | 必填；必须是应用资源根内的相对路径；配置 `web.root` 时还必须位于该目录内 |
| `web.root` | 可选；声明后启用应用虚拟源，页面从固定 `https://appassets.agave.invalid` 加载该目录内静态文件（如 `"web": {"root": "web"}`、入口 `web/index.html`），动态接口用 App Realm 的 `host.web.route('/api/*', fn)` 并声明 `"web": ["route"]`；无 `web` 字段的旧应用仍走 `file://` |
| `window.title` / `size` | 标题与初始大小；`size` 要求整数且各 >= 100 |
| `window.minSize` | 可选 `[w, h]`，整数 >= 100；初始尺寸不足时抬到最小值 |
| `window.icon` | 可选，资源根内相对路径的 `.png`/`.ico` |
| `window.backgroundColor` | 可选 `#RRGGBB`，用于窗口背景和首帧前填充 |
| `capabilities` | 按服务/方法授权；`true` 表示该服务 v1 全部方法，数组是方法白名单；未声明一律 `E_CAPABILITY`。数组项写方法名（如 `paths: ["data","logs"]`、`fs: ["root","list"]`、`window: ["state","open"]`）；`services` 支持 `"*"`/`"service"`/`"service.method"`/`"service.event"`；`native` 必须是相对 `.node` 路径数组，`true` 不授予原生加载权限 |

注意：

- 新式窗口由宿主**隐藏创建**，在导航完成且首帧就绪后显示；1.5 秒超时兜底并写 warn。
  不要寻找 Electron 的 `show:false` / `ready-to-show` 配置，它们不是 manifest 字段。
- 应用身份只在 manifest `id` 声明一次；Windows 上宿主会自动设置 AppUserModelId，不需要应用调用。
- 生产应用建议像模板一样按方法列能力白名单；只有在开发阶段才考虑 `true`。

常用能力示例：

```json
"capabilities": {
  "app": true,
  "window": ["state", "minimize", "maximize", "restore", "close"],
  "paths": ["data", "logs"],
  "clipboard": ["writeText"],
  "shell": ["openExternal", "reveal", "getFileIcon"],
  "dialog": ["openFile", "openFolder", "saveFile"],
  "fs": ["root", "list", "readText", "write"],
  "secrets": true,
  "log": true,
  "services": ["demo"],
  "native": ["native/demo.node"],
  "tasks": true,
  "lifecycle": ["before-quit"],
  "web": ["route"]
}
```

## 3. 两种应用形态

### 3.1 View-only：只有页面（推荐先从这里开始）

没有 `main.js`，页面顶层文档直接拿到全局 `host`：

```js
const info = await host.app.info();
const dataDir = await host.paths.data();
await host.clipboard.writeText(dataDir);

const win = host.window.current;
await win.minimize();
await win.close();
```

- 只注入顶层文档：iframe、Worker、`window.open` 弹窗默认没有 `host`。
- 页面导航被限制在资源根内；外链必须用 `host.shell.openExternal(url)`。
- 完整示例：`examples/app_host/hello-native/`（最小）和 `examples/app_host/file-manager/native/`（真实业务）。

### 3.2 App Realm + 原生模块 + 私有服务

需要原生 addon、后台任务或主进程侧编排时，在 manifest 写 `"main": "main.js"`。
App Realm 是无 DOM 的受信 JS 环境，`host.native` / `host.services.provide` / `host.tasks` 只在这里可用。

```js
// main.js
async function start() {
  const addon = await host.native.load('native/demo.node');

  const demo = host.services.provide('demo', {
    ping: async () => addon.ping(),
    events: ['progress']
  });

  demo.emit('progress', { done: 1, total: 1 });

  host.lifecycle.on('before-quit', async (ctx) => {
    addon.stop();
  });
}

start().catch((err) => host.log.error(String(err && err.message || err)));
```

页面侧只调用服务，不接触原生模块：

```js
const reply = await host.services.demo.ping();
const off = host.services.demo.on('progress', (p) => { /* ... */ });
```

对应 manifest 至少需要：

```json
"main": "main.js",
"capabilities": {
  "services": ["demo"],
  "native": ["native/demo.node"],
  "log": true,
  "lifecycle": ["before-quit"]
}
```

参考实现：`E:\gitee-repos\hikLanPreview\pc\main.js` + `pc\app.manifest.json`（真实原生 addon、任务、凭据和设备协议）。

## 4. 窗口与页面约定

- **无边框窗口**：宿主创建的是无边框窗口，页面自己画标题栏。标题栏设 `-webkit-app-region: drag`，
  按钮/输入等交互元素设 `-webkit-app-region: no-drag`，按钮调用 `host.window.current.minimize/maximize/restore/close`。
- **最大化状态**：可监听 `host.window.current.on('maximize'/'unmaximize')`，或在操作后调用
  `getState()` 读取真实状态；`restore()` 用于还原，不是 `unmaximize()`。
- **首帧时序**：脚本开始执行时窗口可能还未显示，不要依赖“一开始就 visible”；初始化逻辑保持异步，
  窗口会在加载完成且首帧就绪后出现（最长 1.5 秒兜底）。
- **关闭拦截**：`host.window.current.on('closing', ev => ...)` 可同步/异步阻止或延迟关闭；
  最后一个窗口关闭后宿主进入退出流程。
- **多窗口编排（仅 App Realm）**：`main.js` 里 `host.window.open(opts)` 返回 `WindowHandle`，`host.window.get(id)` / `host.window.list()` 也只在 App Realm 可用；句柄方法 `getState/minimize/maximize/restore/focus/setTitle/setFullscreen/close/on` 内部自动携带目标窗口 id，窗口销毁后再调用返回 `E_HANDLE_CLOSED`，`handle.on` 只收本窗事件。View 不能调 `get/list`，只能操作自己的 `current`；子窗口 `capabilities` 必须是 manifest 子集。
- **资源路径**：`window.entry`、`window.icon`、`host.window.open` 的 `entry` 都是应用资源根内相对路径；
  绝对路径、盘符、`..`、URL 会被拒绝。
- **同源页面 API（M10 虚拟源）**：推荐在 manifest 写 `"web": {"root": "web"}`、入口 `web/index.html`，页面从 `https://appassets.agave.invalid/` 加载，直接 `fetch('/api/...')`，不需要 `file://`、环回端口或页面垫片；`main.js` 在 App Realm 用 `host.web.route('/api/*', async (req) => ({status, headers, body}))` 注册同源接口（需在 manifest 声明 `"web": ["route"]`）。请求体上限 1 MiB、响应体上限 8 MiB、路由默认 30s 超时；静态文件单文件上限 64 MiB，禁止目录列举和越界/重解析点。该模式仅支持 local 视图后端（`AGB_VIEW_BACKEND=process` 会启动报错）。
- **文件访问**：不能在页面里 `require('fs')`；用 `host.dialog` 选文件后拿句柄，或通过 `host.fs.root(name)`（`name` 取 `data/cache/logs/temp/resources/app`）操作，并在 manifest 的 `fs` 方法白名单声明所用方法（`root/list/readText/readBytes/write/append/stat/watch/mkdir/remove/rename/move/copy`）；需要任意路径 metadata 时才用 `host.shell.reveal/getFileIcon`（不读文件内容）。`host.paths.resources()` 是应用私有可写目录，不是随包目录；随包只读根用 `host.paths.app()` 拿包根路径、`host.fs.root('app')` 拿只读句柄，需在 manifest 声明 `"paths": ["app"]` 与 `"fs": ["root", "list", "readText", "readBytes", "stat"]`；包根句柄仅放行只读方法，写/追加/`mkdir/remove/rename/move/copy` 返回 `E_CAPABILITY`。

## 5. 数据、日志与凭据

- `host.paths.data()/cache()/logs()/temp()/resources()` 返回按 app `id` 隔离的私有目录，
  默认根为 `%LOCALAPPDATA%\<id>\`（不插入框架名）；`AGAVE_HOST_PATHS_ROOT` 可覆盖根目录（测试/开发用）。
  `resources` 是私有可写资源目录，不是随包只读目录；随包只读根为 `host.paths.app()`，对应句柄 `host.fs.root('app')` 只读。
  现有旧路径下的数据不做自动迁移。
- 宿主自身日志为 `<logs>\host.log`；应用日志用 `host.log.info/warn/error` 写到
  `<logs>\<id>.log`，两者分离。
- 凭据/令牌放 `host.secrets`，走 `host.secrets.get/set/delete/has/clear`；不要把密码明文写配置或日志。
- 后台长任务用 `host.tasks.run/register`，退出时宿主会取消并等待；不要脱离任务系统开裸后台线程。

## 6. 调试与自检

- 直接启动模板，确认窗口出现、按钮可用、`host.log` 出现
  `host window created ...` 与 `[window] show ... source=frame`。
- 需要把宿主日志同时输出到控制台时显式加 `--console`；默认窗口应用不会弹出控制台。
- 页面直接用浏览器打开文件时不会有 `host`；应始终通过 `agave_app.exe <appDir>` 验证。
- 测试宿主 API 的夹具入口：

```powershell
$env:AGAVE_HOST_TEST_API = '1'
$env:AGAVE_HOST_TEST_REPORT = "$env:TEMP\app-report.jsonl"
build-zig-native\agave_app.exe examples\app_host\hello-native
```

  `host.__test` 只在 `AGAVE_HOST_TEST_API` 存在时注入，生产代码不要依赖它。

- 修改 app_host 宿主本身或新增平台能力时，跑：

```powershell
pwsh -File tools\run_app_host_api_tests.ps1
```

  新平台方法必须同时补：manifest capability、本地投影拒绝测试、raw broker 拒绝测试、参数边界测试；
  可参考 `examples/app_host/tests/native-m7-shell/` 与 `native-m7-shell-deny/`。

## 7. 发布前检查

- 应用目录只打包运行所需文件：`app.manifest.json`、`main.js`（如有）、`web/`、`native/*.node`（如有）、图标；
  不要带 `preload.js`、`contextBridge`、Electron `package.json`。
- `main`/`native` 路径均为应用目录内相对路径；manifest 能力按实际使用收紧。
- 发布时把开发宿主 `agave_app.exe` 复制/重命名为应用自己选择的 exe 名（例如 `HelloNative.exe`）；
  终端用户入口应是应用名，不要求固定命名，也不要把 `agave_app.exe` 当作产品入口。
- 保持完整运行时资源：应用 exe、`libagave.dll`、`antjsb.dll`、
  `prelude.js`、`polyfills.js`、`app_runtime/`（含 `host/host.js`），应用资源放在 `resources\app\`；
  参考 `tools/build_dist.ps1` 的 dist 布局。
- 默认构建为 Windows GUI 子系统，不弹控制台；发布版不要依赖 `--console`，它是调试显式开关。
- 从发布目录启动验证：窗口正常显示、数据写入 `host.paths`、日志可诊断、关闭窗口能干净退出、未授权调用返回 `E_CAPABILITY`。

## 8. 参考

- API 契约：[arch-app-host-api.md](arch-app-host-api.md)
- 最小模板：`examples/app_host/hello-native/`
- 真实文件管理器示例：`examples/app_host/file-manager/README.md`
- 真实原生应用（App Realm + native + tasks）：`E:\gitee-repos\hikLanPreview\pc\`
- 命令行与构建：[dev-exe-cli.md](dev-exe-cli.md)、[dev-build-and-run.md](dev-build-and-run.md)
- 测试体系：[dev-tests.md](dev-tests.md)