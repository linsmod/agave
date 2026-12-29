# app_host SDK v0.3：长文件操作的后台执行、进度与取消

> 状态：已完成（2026-12-29）。上一版见 [plan-app-host-sdk-v02.md](plan-app-host-sdk-v02.md)；
> 契约基线见 [arch-app-host-api.md](arch-app-host-api.md)。

## 1. 目标

把 `host.fs` 的树级写操作从宿主 UI/pump 线程移到后台工作线程，避免大目录/大文件复制、删除时
窗口卡死；给应用可见的进度和可用的取消。

## 2. 范围

### 2.1 `host.fs` 目录句柄方法（不新增 capability 名）

- `handle.copy(srcRel, dstRel, opts?)`
- `handle.move(srcRel, dstRel, opts?)`（同卷原子改名仍同步；跨卷回退复制后删除走后台任务）
- `handle.remove(rel, opts?)`

`opts`：

- `signal`：`AbortSignal`；取消后请求以 `E_CANCELLED` 结束。
- `onProgress(payload)`：可选回调，收到：
  `{ op: "copy"|"move"|"remove", phase: "scan"|"copy"|"remove", done, total, bytesDone, bytesTotal, current }`
  - `scan` 阶段先统计树内条目数与字节数，`total/bytesTotal` 在统计完成后给出；
  - `copy`/`remove` 阶段按实际进度递增，`current` 为相对源的路径（根为空串）；
  - 高频操作节流为约 50ms 一次，任务结束前补最后一次。

### 2.2 后台与消息通道

- 树操作在 detached worker 线程执行；worker 只写全局互斥队列，主 pump 在 `pumpFsOps()` 中
   drain，再调用 `deliverHostBroker` 发送 `fs.progress` 事件与最终响应（broker 仍只在主线程触碰）。
- 文件复制改为分块读写（1 MiB buffer），块间检查取消并上报字节进度；目录递归检查取消。
- 取消 `copy` 清理本次已创建的部分目标；取消 `remove` 停止后续删除（已删部分不可恢复，符合 remove 语义）。
- 取消由既有 broker `cancel` 信封触发：命中活动任务时置取消标志、立即响应 `E_CANCELLED`，
  worker 后续消息因任务已不在活动表而丢弃。
- 窗口销毁时取消该窗口的活动树任务。

### 2.3 请求参数

- `handleFsRequest` 增加第 4 个 JSON 参数位置（当前由 host.js 传 `{}` 或省略）。
- `invoke()` 在 `opts.onProgress` 存在时注册 `fs.progress` 监听，按请求 id 过滤回调，请求 settle 后注销。

## 3. file-manager 对接

- `native-host.js` 的 `remove/copy/move` 接收 `{signal,onProgress}` 并透传给宿主句柄。
- `HostFileModel` 的 `remove/copy/move` 增加 `opts` 透传。
- 应用操作队列：
  - `_op()` 为每次操作创建 `AbortController`，进度回调更新底栏进度条（扫描态可显示文案；
    有 total 后变为确定进度）；
  - 底栏增加“取消”按钮，忙时中止当前文件操作并显示“已取消”。
- 冲突处理（应用侧）：
  - 复制/移动前预检目标同名项；有冲突时弹出选择“覆盖 / 跳过 / 保留两者 / 应用到全部”；
  - 覆盖：先删除目标再执行；跳过：跳过该冲突项；保留两者：目标自动改名 `name (2).ext`；
  - 先做单次冲突弹窗（每次提问），应用全部选项下一版再补（若时间允许本轮加入）。
- 自检保持通过；测试模式下删除仍使用永久删除避免污染回收站。

## 4. 验收

验收结果（2026-12-29）：

- `tools/build_project.ps1` 通过；`npm run build` 重建 release 并刷新 SDK dist。
- `native-m13-fs-job` 夹具通过（`run_app_host_api_tests.ps1 -SkipLegacy -SkipEngineGate -SkipFileManager -SkipArgus`：186 pass / 0 fail）：
  - 2 MiB 文件复制收到 scan/copy 进度，最终 `bytesDone == bytesTotal == size`；
  - 嵌套目录复制递归结果正确且最终 `done == total == 4`；
  - 1000 个小文件目录复制中 AbortSignal 取消返回 `E_CANCELLED`，部分目标被清理至 `E_NOT_FOUND`；
  - 嵌套目录删除进度 `done == total == 5` 且目标消失；
  - 目标已存在仍返回 `E_CONFLICT`。
- `run_file_manager_example_test.ps1` 15/15；`run_app_host_sdk_tests.ps1` 8/8（含 native file-manager 15/15，冲突策略 rename/skip/overwrite 已在 native selftest 内覆盖）。

实际实现与计划的差异/边界：

- `handle.remove` 与跨卷 `move` 走异步任务；同卷 `move` 仍先同步 `MoveFileExW`（原子改名）。
- `trash` 仍为同步 `SHFileOperationW`，未纳入后台任务/进度/取消。
- 冲突策略放在 file-manager 应用侧（`checkConflicts` 预检 + 弹窗选择 覆盖/跳过/保留两者；SDK 仍默认 `E_CONFLICT`），
  “应用到全部”未实现；覆盖为永久删除目标后复制/移动。
- 取消 `remove` / 跨卷 move 的删除阶段可能已部分删除，不保证回滚。