# app_host SDK v0.2：文件管理器产品化能力

> 状态：已完成（2026-12-29）。本轮 SDK 增量范围与验收的唯一计划；
> 当前契约基线见 [arch-app-host-api.md](arch-app-host-api.md)。

## 1. 目标

把文件管理器从“单根目录演示”推进到可用的桌面文件管理示例，同时把新增能力做成
`app_host` 的通用服务，不写 file-manager 专用接口。

本轮聚焦客户安装后最先遇到的能力缺口：

1. 不再每次启动都强制弹目录选择；能打开卷/常用目录/任意授权目录。
2. 双击文件用系统默认程序打开。
3. 删除进入系统回收站，而不是永久删除。
4. 文件属性/列表返回更完整的信息；错误码能区分常见失败原因。
5. 系统文件剪贴板与文本剪贴板读写（为文件管理器后续复制/粘贴打通底座）。

## 2. 不在本轮（下一版）

- `fs.copy/move/remove` 的异步 job 句柄、进度事件、取消与冲突策略；
- 外部文件拖入窗口 / 从窗口拖出到资源管理器（OLE DoDragDrop / CF_HDROP drop 事件）；
- 缩略图、通知、任务栏进度、系统主题事件；
- 文件关联注册、安装器、签名 —— 属于发布工程，不进 host cap。

## 3. API 增量

### 3.1 `host.fs`

manifest `capabilities.fs` 新增方法名：`openRoot`、`volumes`、`knownRoots`、`trash`。
（这些仍是 `fs` 的方法级白名单，不是新服务。）

| 方法 | 语义 |
|---|---|
| `fs.volumes()` | 列出本机逻辑卷：`{ id, path, name, kind, ready, totalBytes, freeBytes }`。`kind` 取 `fixed/removable/network/cdrom/ramdisk/unknown`。capability `fs.volumes` |
| `fs.knownRoots()` | 列出常用位置：`home/desktop/documents/downloads/pictures/music/videos`，返回 `{ id, name, path }`（仅存在的目录）。capability `fs.knownRoots` |
| `fs.openRoot(path)` | 由本机绝对目录路径创建目录 handle；必须存在且是目录，规范化后作为授权根。capability `fs.openRoot`（等价于 manifest 级整盘授权，应用按需声明） |
| `fs.trash(rel, opts?)` | 把目录 handle 下的相对条目移入系统回收站；拒绝授权根本身、越界路径和重解析点；`opts.signal` 支持取消（当前同步实现仅在进入前检查）。成功返回 `true`。capability `fs.trash` |

### 3.2 `host.fs` stat/list 字段增强

保留现有字段，新增：

- `createdMs`、`accessedMs`
- `readonly`、`hidden`、`system`、`reparse`（布尔，来自 Win32 文件属性）

`fs.list()` 每个 entry 同步带这些字段（与 `stat` 同名字段）。

### 3.3 结构化错误码

新增并按下述条件映射（其余仍 `E_IO`）：

| code | 触发 |
|---|---|
| `E_NOT_FOUND` | 路径/父目录/源不存在 |
| `E_CONFLICT` | 目标已存在 |
| `E_ACCESS_DENIED` | 权限拒绝 |
| `E_IN_USE` | 文件被占用（sharing/lock violation） |
| `E_READ_ONLY` | 写保护/只读介质 |
| `E_NO_SPACE` | 磁盘空间不足 |
| `E_INVALID_NAME` | 非法文件名（Windows `ERROR_INVALID_NAME`） |

宿主错误仍是 `HostError { code, message, detail? }`；应用的 `mapError` 应优先读取 code。

### 3.4 `host.shell.openPath(path)`

- 仅接受本机盘符绝对路径（与 `reveal` / `getFileIcon` 同一校验规则）；
- 路径不存在返回 `false`（不抛错）；成功启动系统默认程序返回 `true`；
- 启动失败或非法参数（相对路径/UNC/URL/非字符串）按既有 `E_BAD_ARG` / `E_IO` 语义；
- capability `shell.openPath`。

### 3.5 `host.clipboard`

- `readText() -> Promise<string>`：空剪贴板/无 Unicode 文本返回 `''`；
- `writeFiles(paths) -> Promise<true>`：写入 `CF_HDROP`，仅接受非空本机绝对路径数组；
  资源管理器可粘贴；
- `readFiles() -> Promise<string[]>`：读取 `CF_HDROP`，空剪贴板返回 `[]`；只返回本机绝对路径；
- 均按方法名声明 capability（`clipboard.readText` / `clipboard.writeFiles` / `clipboard.readFiles`）。

## 4. file-manager 对接

- `native/native-host.js`：
  - 启动优先读取 `host.paths.data()` 下 `last-root.txt`，用 `host.fs.openRoot()` 直接恢复上次目录；
    记录缺失/不可用才 `host.dialog.openFolder`；
  - 新增 `openPath(rel)` / `reveal(rel)`（拼成 root.path + 相对路径，调 `host.shell` 新方法）；
  - `remove()` 生产路径调 `root.trash(rel)`；在 `host.__test` 测试环境走 `root.remove()`，避免自检把
    临时夹具大量塞进用户回收站；
  - `mapError` 识别新错误码（`E_NOT_FOUND` / `E_CONFLICT` / `E_ACCESS_DENIED` / `E_IN_USE` /
    `E_READ_ONLY` / `E_NO_SPACE` / `E_INVALID_NAME`）。
- `app.js`：
  - host 模式双击文件调用 `model.open(id)`，成功提示“已用默认程序打开”；
  - 右键菜单 host 模式增加“在资源管理器中显示”；
  - 删除确认文案改为“移到回收站”，状态/日志文案保持“删除”；
  - 属性面板增加“创建时间”（取自 entry.createdMs）。
- `app.manifest.json`：`fs` 增加 `openRoot`、`volumes`、`knownRoots`、`trash`；`shell` 增加 `openPath`。
- 版本更新：SDK 包 `0.2.0`；file-manager manifest `0.3.0`。
- 文档：`docs/arch-app-host-api.md`、`sdk/agave-app-host/README.md`、`examples/app_host/file-manager/README.md`。

## 5. 验收结果（2026-12-29）

1. `pwsh -File tools/build_project.ps1`（build-zig-native）成功；`npm run build` 刷新 `build-zig-release` 与 `sdk/agave-app-host/dist/win32-x64`。
2. `pwsh -File tools/run_app_host_api_tests.ps1 -SkipLegacy -SkipEngineGate -SkipFileManager -SkipArgus`：**180 passed, 0 failed**（含新增 native-m12-fs-product / native-m12-deny，新错误码断言已同步）。
3. `pwsh -File tools/run_file_manager_example_test.ps1`：**15/15 PASS**。
4. `pwsh -File tools/run_app_host_sdk_tests.ps1`：**SDK=PASS (8/8)**（dev selftest 15/15 + packed smoke）。
5. `agave-app pack` 重新部署 `E:\file-manager_INSTALLED`（file-manager 0.3.0，`FileManager.exe` 与 `build-zig-release\agave_app.exe` 哈希一致）；部署侧 `dist-app --check` 保持 53 文件 / 348.5KB 一致。

实现补充：除本文第 3 节列出的能力外，额外实现了 `E_PATH_TOO_LONG` 映射；`fs.trash` 实际回收站动作由 Windows `SHFileOperationW(FOF_ALLOWUNDO)` 完成（自动回归只验证守卫，不把测试文件塞进用户回收站）；file-manager 在 `host.__test` 测试环境走永久删除避免污染回收站。
