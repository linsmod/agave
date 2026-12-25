# app_host 本地文件管理器示例

把 WBKit 的 `apps/file-manager` 改造成运行在 `agave_app` 上的本地文件管理器案例。

- **不是 Electron 应用**：页面只看到 `window.hostFs` 和 `window.hostWindow`，不暴露 Electron 品牌 API；主进程使用 `app_host` 的薄宿主能力（App Realm + 预加载桥 + 无边框窗口）。
- **控件不分裂**：WBKit 依赖闭包固定在 `web/` 下（`controls/`、`core/`、`composite/`、`theme/`、`editors/`、`studio.js`，清单见 `web/vendor.manifest.json`）。需要扩充控件时先改 wb 仓库，再重新固定闭包；不要在 agave 里另写一份控件。
- **单根目录沙箱**：宿主只允许访问一个根目录；页面只传相对路径，越界路径（`..`、绝对路径、盘符、非法名称）在宿主侧拒绝，列表中跳过符号链接/重解析点。

## 目录

```
examples/app_host/file-manager/
├─ package.json          # main: main.js
├─ main.js               # App Realm：Window 生命周期 + IPC + 文件系统沙箱
├─ preload.js            # view_bridge 之后注入：暴露 hostFs / hostWindow
└─ web/
   ├─ vendor.manifest.json
   ├─ controls|core|composite|theme|editors/studio.js   # WBKit 固定闭包
   └─ apps/file-manager/
      ├─ index.html      # 异步 boot：host 模式 / 虚拟演示模式
      ├─ app.js          # WBKit FileManagerApp 的案例适配版
      ├─ host-model.js   # HostFileModel：FileModel 接口的本地文件系统实现
      ├─ host-selftest.js
      ├─ model.js / seed.js / selftest.js / file-manager.css
```

原版源码来自 wb 仓库 `apps/file-manager/`；`web/` 下除 `apps/file-manager/` 外都是 `scripts/dist-app.mjs` 产出的依赖闭包。

## 运行

```powershell
# 默认根目录：当前用户主目录（os.homedir()）
build-zig-native\agave_app.exe examples\app_host\file-manager

# 指定根目录
$env:AGAVE_FM_ROOT = 'D:\some\folder'
build-zig-native\agave_app.exe examples\app_host\file-manager
```

无边框窗口由页面顶栏拖动区提供拖动与窗口按钮：

- `-webkit-app-region: drag`：顶栏背景、标题区域；
- `-webkit-app-region: no-drag`：菜单/导航/搜索/视图切换/窗口按钮；
- 页面右侧按钮分别调用 `hostWindow.minimize / toggleMaximize / close`。

### Windows 权限注意

`agave_app.exe` 会继承所在目录的强制完整性标签。如果可执行文件被标成 `Low Mandatory Level`，进程以低完整性启动，能在任何地方读取，但创建/写入/删除（例如在用户目录新建文件夹、写报告）会得到 `EPERM` / `EACCES`。请把运行目录保持在 Medium 完整性（或从普通目录拷贝运行）。可先检查：

```powershell
icacls build-zig-native\agave_app.exe
```

## 宿主文件系统桥

`main.js` 在 App Realm 里用 Ant 的 Node builtin `fs` 实现同步磁盘操作，通过 `ipcMain.handle` 暴露：

| 通道 | 参数 | 返回 |
| --- | --- | --- |
| `fm:init` | — | `{ ok, rootName, entries }` |
| `fm:list` | `relDir` | `{ ok, entries }` |
| `fm:mkdir` | `relDir, name` | `{ ok, entry }` |
| `fm:createFile` | `relDir, name` | `{ ok, entry }` |
| `fm:rename` | `rel, newName` | `{ ok, entry }` |
| `fm:remove` | `rels[]` | `{ ok, removed[] }` |
| `fm:copy` | `rels[], targetRel` | `{ ok, entries }` |
| `fm:move` | `rels[], targetRel` | `{ ok, entries }` |
| `fm:window` | `minimize / toggleMaximize / maximize / unmaximize / close / state` | `{ ok, maximized }` |
| `fm:report` | `data` | 写入 `AGAVE_FM_REPORT` 指定的 JSON（自检用） |
| `fm:diag` | `text` | 追加到 `AGAVE_FM_DIAG` 指定的日志（诊断用） |

所有条目形状：`{ name, rel, kind: 'folder'|'file', size?, mtime }`，`rel` 为相对根目录的 POSIX 路径（根目录是空串）。

`preload.js` 把上述通道包装成：

- `window.hostFs.init/list/mkdir/createFile/rename/remove/copy/move/report/diag`
- `window.hostWindow.minimize/toggleMaximize/close/state`

## 页面模型与懒加载

`host-model.js` 的 `HostFileModel` 保持与原 `FileModel` 相同的读接口（同步、走内存缓存），写接口返回 Promise：

- 节点 id 只在会话内稳定；改名/移动后保持 id 并重定位整棵已缓存子树的 `_rel`；
- `loadFolder(id, { force, silent })` 懒加载；`isLoaded(id)` 判断目录是否加载过；加载失败也会标记为已加载并记住 `_loadError`，避免刷新循环；
- 启动后对根目录子文件夹做 BFS 预扫（最多 2 层、60 个目录，约 250ms 合并一次刷新），让顶部层级能显示展开箭头；
- 树的 `expand` 事件触发 `model.loadFolder(id)`，进入未加载目录或点刷新时也会按需加载；
- 搜索只覆盖当前已加载的缓存树；目录大小只统计已加载子树；
- 没有撤销/重做（`canUndo/canRedo === false`），删除会直接写入磁盘，确认框文案已改为不可撤销；
- host 模式下隐藏“重置演示数据/运行自检”；“刷新”重新读当前目录。

`index.html` 的启动顺序：

1. 检测 `window.hostFs`，有则 `HostFileModel.create(window.hostFs)`，初始页为 `root`；
2. 没有 `hostFs`，或 URL 带 `?virtual=1`，回退到原版 `FileModel` 种子数据（演示/回归模式）；
3. `?selftest=1` 跑原版 28 项 UI 自检（虚拟模式）；
4. `?hostselftest=1` 跑 `host-selftest.js`，把报告交给 `hostFs.report` 后关闭窗口。

## 自检

端到端（真实 `agave_app.exe` + 临时夹具根目录，会覆盖创建/改名/复制/移动/删除/刷新/沙箱拒绝/窗口按钮等 12 组检查）：

```powershell
pwsh -File tools\run_file_manager_example_test.ps1
```

脚本把夹具、报告和用户数据放在 `%TEMP%\agave-file-manager-test-<pid>`，结束后清理；如果检测到 `agave_app.exe` 是 Low 完整性，只给这个临时目录打 Low 标签再跑，不改动仓库目录。`-Keep` 可保留现场。

原版虚拟模式 UI 自检（不启动 app_host）：

```powershell
build-zig-native\agave_shell.exe --probe "file:///E:/mybrowsers/agave/examples/app_host/file-manager/web/apps/file-manager/index.html?virtual=1&selftest=1&fast=1" `
  --wait 15000 --settle 500 --timeout 60000 --eval-file <eval-script>
```

## 已知边界

- 仅一个根目录，不支持多盘符切换；默认是用户主目录，可用 `AGAVE_FM_ROOT` 覆盖。
- 符号链接/重解析点不显示、不复制、不跟随，避免逃出沙箱。
- 写操作是同步 `fs` 调用（跨 IPC 异步回复），超大文件/目录会短暂阻塞 App Realm。
- 文件打开（双击）仍只显示提示，尚未调用系统默认程序。
- `copy` 失败会回滚本次已复制的目标项；`move` 跨卷时回退为复制后删除。