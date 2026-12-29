# app_host SDK v0.4：多位置根句柄与跨根文件操作

> 状态：已完成。上一版见 [plan-app-host-sdk-v03.md](plan-app-host-sdk-v03.md)；
> 契约基线见 [arch-app-host-api.md](arch-app-host-api.md)。

验收结果：`native-m14-cross-root` 与 native API 回归 192/192 通过；
`run_file_manager_example_test.ps1` 16/16 通过；`run_app_host_sdk_tests.ps1` 8/8 通过
（dev selftest 16/16）；SDK 版本 0.4.0，file-manager 0.5.0。

## 1. 目标

让基于 app_host 的文件管理器可以像系统文件管理器一样管理整台电脑的多个位置：
左侧直接进入“快速访问 / 此电脑盘符 / 最近位置”，切换位置不需要重启或重新弹目录框；
跨盘/跨位置复制、移动可用。

多位置仍是应用层导航概念：每个位置对应一个独立授权的根句柄，不把多个盘伪装成一个根。

## 2. 范围

### 2.1 SDK：目录句柄跨根操作（不新增 capability 名）

- `srcHandle.copyTo(dstHandle, srcRel, dstRel, opts?)`
- `srcHandle.moveTo(dstHandle, srcRel, dstRel, opts?)`

约束：

- 两个句柄都必须属于当前 realm/window、未关闭、目录句柄且非只读；目标句柄还需具备
  `copy`/`move` 能力（`copyTo`/`moveTo` 复用已有 capability 名）。
- `srcRel` 相对源句柄根解析，`dstRel` 相对目标句柄根解析；逃逸检查分别按各自根执行。
- 目标已存在返回 `E_CONFLICT`；目录复制/移动到自身子孙（含跨句柄嵌套根）返回 `E_CAPABILITY`。
- 复制走异步树任务，支持 `signal`/`onProgress`；跨卷移动复用“复制 + 删除源”异步流程，
  同卷可原子移动。

### 2.2 file-manager：多位置导航与操作

- `native-host.js`：根句柄表（按路径缓存）、当前活动根、`getLocations()`（快速访问 +
  卷 + 最近）、`openLocation(path)`、`openFolderDialog()`；启动从 `last-root.txt` 恢复，
  失败时回退到已知文件夹/首个就绪卷，最后才弹目录框。
- `HostFileModel`：`rootPath`、切换根（重置视图与树状态）、`locations()`，
  跨根 `copy`/`move`/`conflicts` 接受 `sourceRoot`。
- UI 左栏：新增“位置”面板（快速访问、此电脑盘符与容量、最近位置、打开文件夹…），
  下方保留当前根文件夹树；当前活动位置高亮。当前内容区仍是单活动位置，不合并虚拟根。
- 导航历史记录 `{root, id}`，支持跨盘前进/后退；剪贴板记录来源根，支持跨盘粘贴。

## 3. 验收

- `native-m14-cross-root` 夹具：双根句柄间复制文件/目录、移动文件、冲突、越界/自身子孙拒绝、
  取消复制清理目标。
- `HostFileModel` / file-manager selftest 增加多位置检查：位置列表存在、切换到另一根、
  跨根复制/移动、根隔离与历史。
- `run_app_host_api_tests.ps1`（native 子集）、`run_file_manager_example_test.ps1`、
  `run_app_host_sdk_tests.ps1` 全通过；`npm run build` 刷新 SDK dist；部署
  `E:\file-manager_INSTALLED`。

## 4. 边界

- 不实现网络共享/UNC、卷热插拔事件、系统文件剪贴板、外部拖放、搜索范围扩展和回收站还原。
- “此电脑”是左侧位置分组，不是可列目录的虚拟文件系统根。