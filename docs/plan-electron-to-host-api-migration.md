# Electron 应用到 app_host 新 API 渐进迁移计划

状态：计划（2026-12-28 起草）。
目标：把仍使用 Electron 兼容入口（`package.json` + `main.js` + `preload.js` +
`require('electron')`）的存量应用，按应用、按功能逐步迁移到 app_host 原生 API
（`app.manifest.json` + 全局 `host`）。旧兼容层在迁移期间继续承载未迁移应用，不追求一次性全量切换。

相关文档：

- 新 API 完整契约：[arch-app-host-api.md](arch-app-host-api.md)
- 新 API 里程碑与决策：[plan-app-host-api.md](plan-app-host-api.md)
- Argus 兼容计划：[plan-argus-app.md](plan-argus-app.md)

## 1. 当前基线

已经完成新 API 落地的应用：

| 应用 | 新 API 入口 | 旧 Electron 入口 | 状态 |
|---|---|---|---|
| LanPreview PC | `hikLanPreview/pc/`（v0.5.0，`app.manifest.json` + `main.js` + 无 preload 的 View） | `hikLanPreview/pc-legacy/`（v0.4.2） | 已切换默认入口并发布到 `E:\hikLanPreview_INSTALLED`；新旧自检与真机验收通过 |
| file-manager 样例 | `agave/examples/app_host/file-manager/`（`app.manifest.json` + `native/index.html` + `native/native-host.js`） | 同目录旧 `package.json` + `main.js` + `preload.js` | 新入口自检 15/15；旧入口回归通过 |

新 API v1 已具备的平台服务：

- `host.app` / `host.lifecycle`：应用信息、退出准备、第二实例
- `host.window`：当前窗口、创建子窗口（能力子集化）、窗口事件与 `closing` 异步确认
- `host.paths`：按 app id 隔离的 `data/cache/logs/temp/resources`
- `host.secrets`：per-app DPAPI 密钥 + AES-GCM 加密字符串存储
- `host.dialog` + `host.fs`：原生对话框返回句柄；文件/目录句柄读写、列目录、监听、
  `mkdir/remove/rename/move/copy`
- `host.services`：App Realm 提供服务，View 调用/订阅事件
- `host.tasks`：可取消后台任务、进度合并、退出等待
- `host.native`：manifest 白名单内加载应用 `.node` 插件
- `host.log`：应用私有日志，按大小轮转
- `host.shell.openExternal`：白名单外链出口

## 2. 迁移原则

1. **新应用直接走新 API**：不再新增 Electron 入口、`preload.js` 或 `contextBridge` 注入。
2. **存量应用逐应用迁移，不双轨长期并行**：迁移期允许新旧入口并存用于对比和回归；
   新入口通过验收后切换默认入口，旧入口移入 legacy 目录或仅保留为回归夹具。
3. **按真实需求补平台服务**：不照抄 Electron 全量 API。某个能力只有出现真实样例需求、
   且无法在应用侧用现有 API 合理完成时，才进入 v1 服务清单；新增服务必须同时有
   manifest capability、允许/拒绝测试和文档映射。
4. **行为与数据安全不降级**：句柄边界、取消语义（dialog 返回 `{canceled:true}`，长操作抛
   `E_CANCELLED`）、退出等待、凭据不明文落盘等约束与现有新 API 契约一致。
5. **旧兼容层只维护不扩张**：`runtime/electron.js` / `view_bridge.js` 只做旧应用缺陷修复；
   不用修改兼容层的方式来“帮助”新入口通过验收。兼容层映射表登记在
   `arch-app-host-api.md` §11。
6. **可回滚**：每个应用切换默认入口前保留旧版本 commit/目录作为回滚基线，切换后跑通新入口
   自检、真机或端到端冒烟以及旧入口兼容回归。

## 3. 分阶段路线

### 阶段 0：应用盘点与能力差距清单（每个应用独立做）

先不改代码，产出一份应用迁移清单，至少包含：

- 应用使用的全部 Electron API / preload 暴露面 / IPC channel 列表；
- 窗口数量、创建/关闭/最小化/最大化/全屏/关闭拦截行为；
- 应用数据、缓存、日志、凭据的现有位置与格式；
- 原生 `.node` 插件与平台相关能力；
- 后台任务、取消、退出等待、第二实例行为；
- 外链、弹窗、下载、自定义协议、菜单/托盘/通知/剪贴板等外围能力；
- 每项能力对应到现有 `host.*`，或登记为“能力缺口”。

缺口登记模板：

| 应用 | Electron API / 行为 | 实际用途 | 优先级 | 决定 | 验收 |
|---|---|---|---|---|---|
| 待填 | 如 `clipboard.readText` | 待填 | P0/P1/P2 | 补 `host.clipboard` / 应用侧替代 / 放弃该功能 | 待填 |

### 阶段 1：按样板应用补契约

- 选规模最小、边界最清楚的存量应用作为第一个迁移样板；规模大或依赖复杂窗口/系统能力的
  应用（如 Argus）先完成阶段 0，不直接改代码。
- 将阶段 0 的真实缺口逐项落到 `arch-app-host-api.md` / 实现：
  - 先确认能否用现有 `host.services`、`host.tasks`、`host.window`、`host.fs` 等在应用侧解决；
  - 确实需要平台服务时，再补 `host.*`（例如 `host.clipboard`、`host.notification`、
    `host.system`、`host.menu`/`tray` 等只在真实样例需要时新增）；
  - 每个新方法：manifest capability 声明、本地与 raw broker 拒绝测试、文档映射表更新。
- 不修改 `runtime/electron.js` / `view_bridge.js` 来迁就新入口。

### 阶段 2：新入口落地（新旧并存）

对目标应用：

1. 增加 `app.manifest.json`（`id`、`version`、`window.entry`、`capabilities`，
   需要原生/后台任务才写 `main`）。
2. View 去掉 `preload` / `contextBridge` / `require('electron')` / `window.host*` 旧桥；
   页面内桥接代码只调用全局 `host.*`，或直接改写业务代码。
3. 需要服务端能力时，在 `main.js`（App Realm）用 `host.services.provide()` 暴露业务服务，
   原生模块用 `host.native.load()`，长任务用 `host.tasks.run()`。
4. 数据/凭据处理：统一迁到 `host.paths` 与 `host.secrets`；如果旧用户数据需要保留，
   明确一次性迁移策略或首次重新输入策略，不把明文写入日志或新存储。
5. 保留旧入口作为当前回归夹具，记录新旧入口目录与启动命令。

### 阶段 3：验收与切换默认入口

新入口必须全部满足后才能切换：

- 静态检查：新入口目录中无 `require('electron')`、无 `preload.js`、无 `contextBridge`、
  无 `package.json` 主入口（允许旧入口目录独立存在）；
- 新入口自检：功能自检 + capability 拒绝测试 + 凭据密文/日志检查 + 退出码 0；
- 端到端/真机冒烟：按应用类型执行（桌面应用跑真实设备或真实文件系统链路，再跑发布安装包冒烟）；
- 旧入口回归：旧 Electron 入口自检仍通过，证明兼容层未被破坏；
- 运行期确认：新入口日志/进程不引用 `runtime/electron.js` 或 `view_bridge.js`。

切换动作：

- 新入口提升为应用默认目录/默认启动入口；
- 旧入口移动到明确的 legacy 目录或保留在回归测试夹具中，从发布脚本与文档主路径移除；
- 更新发布脚本只组装 `app.manifest.json` / `main.js` / `lib/` / `native/` / `web/`；
- 文档、计划、release 元数据记录迁移完成状态。

### 阶段 4：兼容层收敛与清理

- 旧应用尚未迁移时，兼容层保持 `require('electron')` 形状和旧行为不变；
- 能走同一 broker 的兼容 API（window/dialog/safeStorage 原语/clipboard/getPath 等）逐步收敛，
  每次改动都有旧应用回归；
- 所有目标应用迁完后，再根据实际残留使用情况评估删除无用的 Electron 兼容映射；
  不在迁移中途提前拆除，也不继续为新应用增加兼容 API。

## 4. 推荐的迁移批次

1. **已完成样板**：LanPreview（完整真机验收 + 默认入口切换 + 发布），file-manager（新入口自检）。
2. **下一批候选**：先对剩余 Electron 应用做阶段 0 盘点，优先选择功能闭环小、可自动验收的应用。
3. **复杂应用（Argus）**：先产出能力差距清单和分批计划，再按“能迁的功能先迁、缺口先补契约”推进；
   在 Argus 完整验收前保留旧 Electron 入口。

## 5. Electron API → app_host 新 API 映射

| Electron / preload 用法 | 新 API 替代 | 说明 |
|---|---|---|
| `package.json` + `main.js` 入口 | `app.manifest.json`（`main` 可选） | 单窗口应用可无 main |
| `preload.js` + `contextBridge.exposeInMainWorld` | 页面内 `native-bridge.js` 或直接调用全局 `host.*` | 新应用不生成 preload |
| `ipcRenderer.invoke/send` | `host.services.<name>.<method>()` / `host.window.current` / `host.tasks` | App Realm 用 `host.services.provide()` 暴露服务 |
| `ipcMain.handle/on` | `host.services.provide()` + broker 信封 | 不再用 Electron IPC 通道 |
| `BrowserWindow` | `host.window.current` / `host.window.open({ entry, title, size, capabilities })` | 子窗口能力必须是 manifest 子集 |
| `app.getPath('userData'/'logs'/'temp')` | `host.paths.data/logs/temp/cache/resources` | 按 app id 隔离，不再使用安装根/裸路径 |
| `safeStorage.encryptString/decryptString` | `host.secrets.get/set/delete/has/clear` | 密文落盘，不记录敏感参数 |
| `dialog.showOpenDialog/showSaveDialog` + `fs` 裸路径 | `host.dialog.openFile/openFolder/saveFile` 返回句柄 + `host.fs` 句柄方法 | 句柄绑定窗口/Realm，关闭后 `E_HANDLE_CLOSED` |
| `fs` 读写/列目录/递归操作 | `host.fs.root()` / 文件句柄 / 目录句柄（含 `mkdir/remove/rename/move/copy/watch`） | 拒绝 `..`、绝对路径、重解析点逃逸 |
| `app.on('before-quit')` / 关闭拦截 | `host.lifecycle.on('before-quit')` / `host.window.current.on('closing')` | 支持异步确认/阻止/延迟 |
| 后台长任务/取消 | `host.tasks.run/register/cancel/wait` + `AbortSignal` | 退出时统一取消并等待，超时记录 warn |
| 原生 `.node` 插件 | `main.js` 中 `host.native.load('native/xxx.node')` | 必须在 manifest `capabilities.native` 白名单且位于 appDir 内 |
| 日志输出 | `host.log.info/warn/error` | 写应用私有 logs，按大小轮转 |
| 打开外部链接 | `host.shell.openExternal(url)` | 白名单 scheme；页面导航出 app 根会被拦截 |
| 单实例 | manifest `singleInstance` + `host.app`/`host.lifecycle` 的 `second-instance` | 按应用需要开启 |
| 普通 HTTP 请求 | View 用 `fetch`；App Realm 用 `node:http/https` | 明确不提供 `host.http` |

当前尚未列入 v1、遇到时按阶段 0/1 登记决定是否新增的服务（示例，不是必做清单）：
`clipboard.readText` 等剪贴板其他数据格式、`notification`、`system`（主题/外观/网络/电源）、`menu`/`tray`、自定义协议登记/拦截、
更复杂的多窗口编排与 Electron `webContents`/`session` 等价语义。

## 6. 单应用迁移验收清单

- [ ] 已完成阶段 0 清单，所有使用的 Electron API 有“现有 host 对应”或“缺口决定”；
- [ ] `app.manifest.json` 已声明最小能力集，未使用能力不声明；
- [ ] View 无 `require('electron')`、无 `preload.js`、无 `contextBridge`；
- [ ] 所有文件访问经 `host.fs` 句柄或 `host.paths` 根句柄，无裸路径授权；
- [ ] 凭据经 `host.secrets`，日志/报告无明文验证码或密码；
- [ ] 窗口关闭/退出/后台任务取消行为符合 `host.window.closing`、`host.lifecycle`、`host.tasks` 契约；
- [ ] 未声明能力的本地调用与 raw broker 调用均被拒（`E_CAPABILITY` 等）；
- [ ] 新入口自检通过、真实链路或发布安装包冒烟通过；
- [ ] 旧 Electron 入口回归通过；
- [ ] 默认入口切换后，发布脚本不再打包旧 `package.json` / `preload.js`，文档与 release 元数据更新；
- [ ] 旧入口保留为 legacy 回归夹具或按计划清理，不在生产默认路径。

## 7. 待推进事项

- [x] 对下一批存量 Electron 应用（优先 Argus）执行阶段 0 盘点并填入缺口表（见 §8）；
- [x] 根据盘点结果补齐第一批真实需要的平台服务（G1–G5：clipboard/shell 文件定位与图标、窗口 manifest 选项/首帧显示、AppUserModelId）；
- [ ] 选取一个存量应用（Argus 下一个）完成阶段 2–3 全流程作为第二个完整迁移样板；
- [x] 迁移完成后同步更新 `plan-app-host-api.md` 的进展与 `arch-app-host-api.md` 的映射表（Argus 新入口迁移完成后再次同步）。

## 8. 阶段 0 首份盘点：Argus

盘点对象（只读源）：
`H:\迅雷下载\山寨版Argus-win32-x64 (1)\resources\app`（`package.json` + `main.js` + `preload.js` +
`src/renderer.js` + `native/argus.node`，Argus 0.8.0 Electron 版）。

### 8.1 现有 `host.*` 可覆盖、只需改写调用

| Argus 当前 Electron 用法 | 迁移到新 API |
|---|---|
| `app.whenReady` / `BrowserWindow` / `loadFile` / `show` | `app.manifest.json` 的 `window.entry/title/size`，宿主自动创建并加载窗口 |
| `win.on('maximize'/'unmaximize')` + `win.webContents.send('window:state')` | `host.window.current.on('maximize'/'unmaximize')`，渲染侧直接更新最大化按钮状态 |
| `win.minimize/maximize/unmaximize/close/isMaximized` | `host.window.current.minimize/maximize/restore/close` + `state.maximized`；点击最大化按钮按当前状态切换 |
| `ipcMain.on('win:control')` | `host.window.current` 方法 |
| `ipcRenderer.invoke` 的 `proc:action` / `svc:action` / `startup:action` / `startup:list` / `conn:close` | `main.js` 中 `host.services.provide('argus', { ... })` + View 调用 `host.services.argus.*` |
| `argus.node` 7 个导出（SADP 无关，进程/服务/启动项/连接） | `host.native.load('native/argus.node')`，manifest `capabilities.native` 白名单声明 |
| 采样回调线程 `win.webContents.send('hello'/'sample'/'startup')` | `host.services` 声明并推送 `hello/sample/startup` 事件，View 订阅 `host.services.argus.on(...)` |
| `app.getVersion()` | `host.app.info().version` |
| `shell.openExternal(url)` | `host.shell.openExternal(url)`（已有） |
| `app.on('before-quit')` 停采样 | `host.lifecycle.on('before-quit', ...)` 调用 `addon.stop()`；必要时用 `ctx.wait(Promise)` |
| `preload.js` + `contextBridge.exposeInMainWorld('argus', ...)` | 页面内 `native-bridge.js` 使用全局 `host.services.argus` / `host.window.current`，无 preload |
| `win.webContents.setWindowOpenHandler(() => deny)` + 越界导航 | 由宿主导航策略默认拦截，无需应用实现 |
| `app.on('window-all-closed', () => app.quit())` | 宿主默认关闭最后一个窗口即退出流程；确认行为后无需应用显式处理 |
| `app.whenReady().then(...)` | 宿主按 manifest 启动后自动进入窗口加载 |
| `path` / `fs`（Node 内建） | App Realm 可直接 `require('node:path'/'node:fs')`；`getFileIcon` 若由宿主提供则 `fs.existsSync` 也可移除 |

### 8.2 需要补的 host 缺口（用真实 Argus 需求驱动）

| 编号 | Electron API / 行为 | Argus 用途 | 建议落点 | 优先级 |
|---|---|---|---|---|
| G1 | `clipboard.writeText(text)` | 进程 PID/路径、服务名称、连接地址、诊断信息、QQ/Telegram 链接等复制按钮 | `host.clipboard.writeText(text) -> Promise<true>`；capability `"clipboard": ["writeText"]`；非字符串 `E_BAD_ARG`，写失败 `E_IO`；**已实现** | P0 |
| G2 | `shell.showItemInFolder(filePath)` | 进程右键“打开文件位置”、服务右键“打开文件位置” | `host.shell.reveal(path) -> Promise<boolean>`：只接受本机盘符绝对路径（拒绝相对路径/URL/UNC），仅文件不存在返回 `false`，定位失败 `E_IO`；不读取文件内容；**已实现** | P0 |
| G3 | `app.getFileIcon(filePath, {size:'normal'})` -> `nativeImage.toDataURL()` | 进程列表图标（按 exe 路径缓存 400 条） | `host.shell.getFileIcon(path, {size}) -> Promise<string|null>`：`size` 为整数逻辑像素 8..512（默认 32，不接受 Electron 枚举），返回 PNG data URL；路径不存在或无图标返回 `null`；非法参数 `E_BAD_ARG`；**已实现** | P0 |
| G4 | `BrowserWindow` 选项：`minWidth:1000`、`minHeight:540`、`backgroundColor:'#f3f3f3'`、`icon:assets/icon.png`、`show:false` + `ready-to-show` | 最小窗口尺寸、首帧背景色、窗口/任务栏图标、首屏显示时机 | manifest `window` 增加 `minSize:[w,h]`（整数 >=100，初始尺寸不足时抬到最小值）、`icon`（资源根内相对路径，PNG/ICO）、`backgroundColor`（`#RRGGBB`）；`show:false`/`ready-to-show` 不暴露，宿主统一隐藏创建并在导航完成且首帧就绪后显示，1.5s 超时兜底；**已实现** | P1 |
| G5 | `app.setAppUserModelId('dev.argus.electron')` | Windows 任务栏分组/通知身份 | 不在应用侧暴露 API：宿主按 manifest `id` 调用 `SetCurrentProcessExplicitAppUserModelID` 并记录日志；**已实现** | P1（决策项） |

说明：

- G1/G2/G3 已作为 `host.clipboard.writeText` 与 `host.shell.reveal/getFileIcon` 落地的平台服务，
  均在本地投影与 raw broker 两侧按 capability 校验，并有允许/拒绝测试；G2/G3 对进程/服务给出的
  任意 exe/路径只读取存在性与图标元数据或打开资源管理器定位，不读取文件内容；需在
  `arch-app-host-api.md` 的 §5 与 Electron 映射表中登记。
- G4 已落地 manifest 窗口选项与隐藏创建/首帧显示/超时兜底；`icon` 为 `.png`/`.ico`，
  相对资源根解析；应用不再控制初始显示时机。
- G5 已由宿主自动完成，不增加 `host.app` 方法，避免把 Windows 特有 API 带入应用层。
- Argus 当前 `preload.js` 的 15 个方法全部可映射到现有 `host.services` / `host.window` /
  `host.shell` / `host.clipboard`，不需要 Electron `webContents`/`session`/`menu`/`tray` 等价物。

### 8.3 Argus 迁移顺序建议

1. ~~补 G1 `host.clipboard.writeText`~~（已完成）。
2. ~~补 G2/G3 `host.shell.reveal` / `host.shell.getFileIcon`~~（已完成，含能力声明与拒绝测试）。
3. ~~补 G4 manifest 窗口选项 + 隐藏创建/首帧显示/超时兜底 + G5 宿主设置 AppUserModelId~~（已完成）。
4. 新建 Argus 新 API 入口（`app.manifest.json` + `main.js` 的 `host.services.provide('argus', ...)`
   + 页面 `host` 桥），保留旧 Electron 入口做回归，直到新入口全部验收通过后再切默认入口。