# file-manager：自定义窗框拖拽与标题栏重排计划

> 状态：已完成（2026-12-29）
> 目标应用：`examples/app_host/file-manager`（源码在 `web/apps/file-manager/`，宿主在 `examples/app_host/main.cpp`）
> 关联：`docs/plan-file-manager-windows-ui.md`

## 1. 问题

- 当前顶部只有两层：命令栏（含窗口按钮）+ 地址栏。两层虽然声明了
  `-webkit-app-region: drag`，但 `.fm-cmdbar > *` / `.fm-addrbar > *`
  把所有直接子元素都标成 `no-drag`，包括本应留白的 `.fm-cmd-spacer`；
  真正可拖拽的热区只剩 padding 和控件间 2px 缝隙，表现为“按不住”。
- app_host 的 `appWindowHitTest()` 把页面 dragRects 判定整体放在
  `if (!IsZoomed(hwnd))` 中，窗口最大化后完全没有拖拽区，不能按住标题栏
  下拉还原，也不能双击还原。
- 最大化时客户区是 `rcWork`，窗口矩形与客户区原点不同；现有
  `screen - window.left/top` 的 CSS 坐标换算会漂移。
- 窗口按钮只有 32px 高，44px 命令栏上下各留 6px 无法点击的空白，
  视觉热区与真实热区不一致。

## 2. 目标

顶部改为三层，语义与 Windows 11 资源管理器一致：

```
┌ 标题栏(40)   [图标] 文件管理器 ──────────────── [－][□][×] ┐  drag 区；按钮组 no-drag
├ 命令栏(40)   [新建▾] | 剪切 复制 粘贴 重命名 删除 | 排序 查看 | 搜索... ┤  全部不参与拖窗
├ 地址栏(40)   ← → ↑ ⟳  [路径]  [列表|网格] [▤]            ┤  全部不参与拖窗
```

- 标题栏 `.fm-titlebar` 单独声明 `-webkit-app-region: drag`，图标与标题保留在
  drag 区域内；只有 `.fm-win-controls` 声明 `no-drag`。
- 窗口按钮移到标题栏右侧，46px 宽、满高 40px，关闭 hover 整块红底。
- 命令栏和地址栏移除 `drag` 与 `> * { no-drag }`，只作为业务操作区。
- 宿主 `appWindowHitTest()`：
  - 非最大化时保留四边缩放热区；
  - 拖拽区域判定在最大化时仍生效，允许 `HTCAPTION` 拖拽还原；
  - 页面矩形坐标改用 `ScreenToClient(hwnd)` 换算，兼容最大化客户区偏移。

## 3. 验收

- virtual 自测：标题栏存在、位于命令栏之前、标题文本正确、命令栏/地址栏不再
  依赖拖动；窗口按钮（host 模式）在标题栏内，共 3 个。
- native host 自测：窗口控制按钮位于 `[data-fm="titlebar"]` 内，尺寸满高。
- `tools/check_app_host_window.ps1`：常规 drag/no-drag/body 命中通过；
  新增最大化后 drag 区域命中 `HTCAPTION` 检查；真实拖动仍能移动窗口。
- 重新发布到 `E:\file-manager_INSTALLED` 并启动确认。

## 4. 完成结果（2026-12-29）

- 补查发现新式 app_host（native 新应用）注入的是 `runtime/host/host.js`，没有
  legacy `view_bridge.js` 里的拖拽区扫描，因此之前实际一直走宿主的硬编码顶部
  40px 回退条；现已在 `host.js` 中补上同一套 CSS `-webkit-app-region` 扫描与
  `__agb_drag_rects:` 上报（DOMContentLoaded/350ms/load/resize）。
- 宿主 `WM_NCHITTEST`：no-drag 控件优先于顶部/右侧边框缩放区（右上角关闭按钮
  贴边部分可点）；最大化后 drag 区域仍返回 `HTCAPTION`；CSS 坐标统一按
  `ScreenToClient` 换算。
- 文件管理器顶部为独立标题栏（drag，40px）+ 命令栏（40px，不拖窗）+
  地址栏（40px，不拖窗）；窗口按钮移到标题栏右侧、46px 宽满高。
- 验证：
  - `tools/run_file_manager_example_test.ps1`：native 21/21 PASS。
  - `tools/run_app_host_sdk_tests.ps1`：SDK=PASS (8/8)。
  - `tools/check_app_host_window.ps1`：drag / no-drag / 右上角贴边控件 /
    内容区 / 最大化拖拽命中 / 真实拖动全部 PASS（回归夹具增加右上角
    no-drag 控件；脚本支持绝对 `-BuildDir`）。
  - 安装版 `host.log` 确认：`[drag] D0=0,0,1120,40`、`N0=984,0,1121,40`，
    且 `FileManager.exe` 正常运行。