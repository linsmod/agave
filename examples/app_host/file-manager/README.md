# app_host 本地文件管理器示例

把 WBKit 的 `apps/file-manager` 改造成运行在 `agave_app` 上的本地文件管理器案例。

- **不是 Electron 应用**：页面只看到 `window.hostFs` 和 `window.hostWindow`，不暴露 Electron 品牌 API；主进程使用 `app_host` 的薄宿主能力（App Realm + 预加载桥 + 无边框窗口）。
- **异步直读，不做目录树缓存**：导航、刷新、展开树、写操作之后都通过宿主异步桥重新向 OS 读取；页面只保留当前目录视图快照和正在展开的树分支，折叠即丢弃，没有后台预扫、整树枚举或子树 rebase。
- **控件不分裂**：WBKit 依赖闭包固定在 `web/wb/` 下（`controls/`、`core/`、`composite/`、`theme/`、`editors/`、`studio.js` 及 `vendor.manifest.json`）。需要扩充控件时先改 wb 仓库，再重新固定闭包；不要在 agave 里另写一份控件。
- **多位置根目录沙箱**：每个位置（快速访问、盘符、最近位置、目录框选择）各自对应一个独立授权的根目录句柄，页面内操作传相对路径，越界路径（`..`、绝对路径、盘符、非法名称）在宿主侧拒绝，列表中跳过符号链接/重解析点。左侧“位置”栏提供快速访问、此电脑卷与容量、最近位置和“打开文件夹…”，导航历史/剪贴板按根记录，可跨根复制/移动（`host.fs` 句柄 `copyTo`/`moveTo`）。启动优先恢复 `last-root.txt`，失败时依次回退已知文件夹、首个就绪卷，最后才弹目录框。

## 目录

```
examples/app_host/file-manager/
├─ app.manifest.json     # 新式 app_host API 入口（native/）
├─ native/
│  ├─ index.html         # 新式 View：直接使用 host.dialog / host.fs / host.window / host.paths
│  └─ native-host.js     # 新式 View 内的适配层（无 preload / 无 main）
├─ package.json          # 旧 Electron 兼容入口（main: main.js；回归夹具保留）
├─ main.js               # App Realm：Window 生命周期 + IPC + 文件系统沙箱（旧入口）
├─ preload.js            # view_bridge 之后注入：暴露 hostFs / hostWindow（旧入口）
└─ web/
   ├─ wb/               # WBKit 固定闭包（原 controls/core/composite/theme/editors/studio.js 已迁入，含 wb/vendor.manifest.json）
   └─ apps/file-manager/
      ├─ index.html      # 旧入口页面 / 虚拟演示页
      ├─ app.js          # WBKit FileManagerApp 的案例适配版（host 模式走异步导航/刷新）
      ├─ host-model.js   # HostFileModel：异步直读适配器 + 当前视图快照
      ├─ host-selftest.js
      ├─ model.js / seed.js / selftest.js / file-manager.css
```

原版源码来自 wb 仓库 `apps/file-manager/`；`web/` 下除 `apps/file-manager/` 外都是 `scripts/dist-app.mjs` 产出的依赖闭包。

## 运行

### 新式 app_host API 入口（默认）

```powershell
build-zig-native\agave_app.exe examples\app_host\file-manager
```

启动时优先恢复上次根目录（`last-root.txt` + `host.fs.openRoot`），首次运行或记录失效才通过 `host.dialog.openFolder` 选择根目录；不需要 preload、没有 main.js，View 直接持有 `host.fs` 目录句柄完成读写与 `mkdir/trash/rename/copy/move`，双击文件走 `host.shell.openPath` 用系统默认程序打开，右键菜单支持“在资源管理器中显示”（`host.shell.reveal`），窗口按钮走 `host.window.current`。自检模式：

```powershell
$env:AGAVE_HOST_TEST_API = '1'
$env:AGAVE_HOST_TEST_DIALOG = 'D:\tmp\dlg'   # 对话框测试桩会选中 D:\tmp\dlg\picked
build-zig-native\agave_app.exe examples\app_host\file-manager --selftest
```

### 旧 Electron 兼容入口（回归夹具）

仓库目录现在有 `app.manifest.json`，默认会走新式入口。要运行旧入口，把目录复制到临时位置并移除 `app.manifest.json` 后启动副本：

```powershell
# 默认根目录：当前用户主目录（os.homedir()）
$env:AGAVE_FM_ROOT = 'D:\some\folder'
build-zig-native\agave_app.exe D:\tmp\file-manager-legacy-copy
```

无边框窗口由页面顶部的独立标题栏提供拖拽与窗口按钮：

- 标题栏 `.fm-titlebar`：整行 `-webkit-app-region: drag`（含应用图标和标题）；
- 窗口按钮组 `.fm-win-controls`：位于标题栏右侧，`-webkit-app-region: no-drag`，三个按钮满高 40px；
- 命令栏与地址栏不参与拖窗；
- 页面右侧按钮分别调用 `hostWindow` / `window.hostWindow` 的 `minimize / toggleMaximize / close`。

### Windows 权限注意

`agave_app.exe` 会继承所在目录的强制完整性标签。如果可执行文件被标成 `Low Mandatory Level`，进程以低完整性启动，能在任何地方读取，但创建/写入/删除（例如在用户目录新建文件夹、写报告）会得到 `EPERM` / `EACCES`。请把运行目录保持在 Medium 完整性（或从普通目录拷贝运行）。可先检查：

```powershell
icacls build-zig-native\agave_app.exe
```

## 宿主文件系统桥

`main.js` 在 App Realm 里用 Ant 的 Node builtin `fs` 实现，通过 `ipcMain.handle` 暴露。`fm:init` / `fm:list` 的路径解析（`realpath`/`lstat`）、目录枚举（`readdir`）和逐项 `lstat` 使用 `fs.promises.*` 异步 API，不阻塞 App Realm；`copy`/`move` 完成后也异步返回目标目录列表。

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

所有条目形状：`{ name, rel, kind: 'folder'|'file', size, mtime }`，`rel` 为相对根目录的 POSIX 路径（根目录是空串）。

`preload.js` 把上述通道包装成：

- `window.hostFs.init/list/mkdir/createFile/rename/remove/copy/move/report/diag`
- `window.hostWindow.minimize/toggleMaximize/close/state`

## 页面模型：异步直读

`host-model.js` 的 `HostFileModel` 不再缓存目录树。节点 id 直接编码相对路径：根为 `root`，其余为 `r:<rel>`，因此改名/移动后 id 自然变化，不需要 `_byId` 映射或子树 rebase。

视图状态只有两类：

- **当前目录快照**：最近一次 `openDir(id)` 从宿主读回的 entries、加载态、错误信息；页面渲染时的 `node()` / `list()` / `stats()` 只读这份快照。
- **树展开分支**：`_treeFolders` 只保存当前画面上展开的文件夹级列表。展开时调用 `model.loadTree(id)` 实时读 OS；折叠时 `dropTree(id)` 丢弃该分支及其后代，下次展开重新读盘。未展开的文件夹只放一个禁用的“正在加载…”占位子项以显示展开箭头。

操作流程：

- 导航：`app.navigate(id)` 先渲染加载态，再 `await model.openDir(id)` 直读当前目录，然后 `ensureTreePath(id)` 重读根和祖先分支，最后刷新列表/面包屑/树/状态栏。
- 刷新：`app._refreshNow()` 直接重读当前目录 + 根 + 已展开分支；外部在磁盘上新增/删除的文件会立刻出现或消失。
- 树展开/折叠：`_onTreeHost()` 直接调用 `loadTree` / `dropTree`，不再走“已加载就跳过”的缓存判断。
- 写操作（新建、改名、复制、移动、删除）：`HostFileModel` 直接调用宿主，成功后重新 `openDir(currentId)` 并 `reloadTree(已展开分支, currentId)`；当前目录被外部删除或属于被删目录时自动回退到根目录。之后通知 app 刷新。生产模式删除调用 `root.trash()` 移入系统回收站；`host.__test` 测试模式调用 `root.remove()`，避免自检把临时夹具塞进用户回收站。
- 复制/跨卷移动/永久删除走 SDK v0.3 后台任务：底栏进度条按 `opts.onProgress` 显示扫描/复制/删除进度，旁边出现“取消”按钮（`AbortSignal` 中止，复制取消会清理部分目标；删除/移动取消可能已部分删除）；复制/移动前通过宿主 `checkConflicts` 预检同名项，冲突弹窗可选“跳过 / 保留两者 / 覆盖 / 取消”。
- 条目字段除 `{name, rel, kind, size, mtime}` 外还带 `createdMs/readonly/hidden/system/reparse`，属性面板展示“创建时间”；错误码映射到 `NOT_FOUND/CONFLICT/PERMISSION/IN_USE/READ_ONLY/NO_SPACE/BAD_NAME` 等中文提示。
- 搜索只覆盖当前目录（`_recursive` 在 host 模式下禁用为“仅当前目录”）；文件夹不递归统计大小，列表/详情里文件夹大小显示 `—`，状态栏只统计当前目录的直接文件。
- 没有撤销/重做（`canUndo/canRedo === false`），删除确认框文案说明项目会移到系统回收站；host 模式下隐藏“重置演示数据/运行自检/展开全部”。

`index.html` 的启动顺序：

1. 检测 `window.hostFs`，有则先创建 `new HostFileModel(window.hostFs, { loading: true })` 空壳模型，**立即构造页面并画出窗口框架和“正在读取目录…”**；根目录内容在首帧之后（`requestAnimationFrame` + `setTimeout`）才调用 `model.init()` 异步直读，避免大根目录导致窗口长时间黑屏。`window.__WB_FM_READY` 可等待初始化完成。宿主侧 `view_bridge.js` 的无边框拖拽区扫描会先按样式表规则筛出声明 `-webkit-app-region` 的元素再读取计算样式，避免首帧对整页逐元素调用 `getComputedStyle`。
2. 没有 `hostFs`，或 URL 带 `?virtual=1`，回退到原版 `FileModel` 种子数据（演示/回归模式）；
3. `?selftest=1` 跑原版 28 项 UI 自检（虚拟模式）；
4. `?hostselftest=1` 等根目录初始化完成后跑 `host-selftest.js`，把报告交给 `hostFs.report` 后关闭窗口。

## 自检

端到端（真实 `agave_app.exe` + 临时夹具根目录，覆盖首屏 UI 先于根目录枚举、异步直读、无缓存重读、懒加载树、增删改复制移动、文件夹子树、冲突/禁止操作、当前祖先删除回退、外部磁盘变更刷新、前进后退、多位置切换/跨根复制移动、沙箱拒绝、窗口按钮等 16 组检查）：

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

- 左侧“位置”栏是应用层导航分组（快速访问 / 此电脑盘符 / 最近位置），不是可列目录的虚拟根；当前内容区仍显示单个活动位置，不合并虚拟根。
- 未实现网络共享/UNC、卷热插拔事件、外部拖放、搜索范围扩展和回收站还原。
- 符号链接/重解析点不显示、不复制、不跟随，避免逃出沙箱。
- 目录列表读路径已异步化，且 `readdir` 后最多 32 路并发 `lstat`，避免大目录一次压满线程池；首屏 UI 不再等待根目录枚举完成。
- `mkdir/createFile/rename` 仍是同步 `fs` 调用；`copy`/跨卷 `move`/`remove` 已后台化并带进度/取消，但同卷 `move` 仍同步原子改名；`trash()` 仍是系统 `SHFileOperationW` 同步操作，不支持取消/进度（大目录移入回收站期间窗口会等待）。
- 大目录仍是一次性读完目录项再刷新，等待期间显示“正在读取目录…”；列表/网格在超过 150 项时启用 WBKit 虚拟滚动窗口（只构建视口附近的行/格，用上下 spacer 撑开滚动高度），避免上千行同步建 DOM 卡住首屏。虚拟窗口目前不跨窗口扩展键盘方向键导航，窗口尺寸变化后也按初始测得的行高/列数继续使用，后续需要再补 resize 重算。
- 树视图只保留当前展开分支；改名/移动后节点 id 随相对路径变化，选中项按新列表存活情况裁剪。
- “移动到…”对话框的文件夹树只展示根目录和当前已读到的分支，不预扫整棵树；目标在未展开分支时，可先在主树展开或直接剪切后导航到目标再粘贴。
- 搜索不做整树递归；host 模式双击文件调用系统默认程序打开，右键“在资源管理器中显示”定位当前项；复制/剪切目前只在应用内部剪贴板，尚未接系统文件剪贴板（SDK 已提供 `host.clipboard.writeFiles/readFiles`）。
- 冲突策略仅支持单次选择（取消/跳过/保留两者/覆盖），未做“应用到全部”；覆盖为永久删除目标后复制/移动；失败策略为本次已复制项回滚。跨卷 `move` 取消若发生在删除源阶段，源可能已部分删除而目标保留完整副本。