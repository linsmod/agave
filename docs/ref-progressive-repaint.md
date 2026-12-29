# 渐进式重绘（progressive repaint，tile16）参考：Canvas2D 与 CSS 背景

最后核对：2026-12-29。

命名约定：

| 概念 | 名称 | 说明 |
|---|---|---|
| 机制 | **渐进式重绘 / Progressive Repaint** | 把一次完整绘制分摊到多帧完成；未选中的像素保留上一帧 |
| 单帧选择 | **重绘掩码 / Repaint Mask** | 选择函数 `f(x,y,t) > threshold` 决定本帧重画哪些目标像素 |
| 具体图案 | **调度 / Schedule（`tile16`）** | 当前唯一的预设图案；后续可扩展其他 schedule |
| 环境变量 | `AGB_PROGRESSIVE_<TARGET>` | 按被渐进重绘的绘制目标区分，如 `AGB_PROGRESSIVE_CANVAS`、`AGB_PROGRESSIVE_BACKGROUND`、后续 `AGB_PROGRESSIVE_IMAGE` |

把 canvas-cpp 验证过的 `tile16` 调度接进 agave 的 Picasso 路径，目前用于两处：

- **Canvas2D**：可选，默认关闭（`AGB_PROGRESSIVE_CANVAS=tile16`）。
- **CSS 背景**：默认开启，针对面积大于 `320 * 480` 的页面级（根元素 / `body`）背景，
  支持纯色、渐变与背景图（在 `WebView::paintView` 对整个页面绘制帧统一下发重绘掩码，详见下文“CSS 背景”）。

## Canvas2D

### 开关

| 环境变量 | 值 | 说明 |
|---|---|---|
| `AGB_PROGRESSIVE_CANVAS` | `tile16` | 打开 Canvas2D 的 tile16 渐进式重绘 |

示例（无头探针）：

```powershell
$env:AGB_PROGRESSIVE_CANVAS = 'tile16'
build-zig-native\agave_shell.exe --probe tools/pages/progressive_canvas/progressive_canvas_probe.html#1 --shot build-zig-native\f1.png
```

### 行为

- 作用对象：Canvas2D `fillRect`（纯色与渐变），且单次填充矩形按 backing store 缩放后的面积
  大于 `600 * 400` 像素。
- 每浏览器帧只处理**第一个**大 `fillRect`；同一帧后续绘制（前景方块、文字等）不遮罩，保持清晰。
- 画布首次出现该大填充时完整绘制一次，建立完整底层；之后每帧只画重绘掩码选中的像素，
  未选中的像素保留上一帧内容。
- 掩码表预计算为 32×32 周期（`x & 31`, `y & 31`），像素回调只查表，不做除余。
- 帧边界由 `pumpViewWork()` 每帧调用 `WebCore::progressiveRepaintAdvanceFrame()` 提供；
  `CanvasRenderingContext2D` 用 `HTMLCanvasElement::backingSize()` 选择步长。
- 为保留上一帧底层，tile16 模式下覆盖整个画布的逻辑 `clearRect` 被跳过；局部 `clearRect` 正常执行。
  画布尺寸/reset 后重新从完整首帧开始。

## CSS 背景

### 开关与阈值

- **默认开启**，无需环境变量；`AGB_PROGRESSIVE_BACKGROUND=0/off/false` 可关闭，用于 A/B 和回归对照。
- 仅当**视口**总像素数 **严格大于 `320 * 480`**（153600），且有效页面背景存在显式纯色 /
  渐变 / 背景图时启用；`320x480` 不启用，`321x480` 启用。有效页面背景按 canvas 规则取自
  根元素样式，根元素无背景时回退 `body` 样式（与 `RenderBox::paintRootBoxDecorations` 一致）。
- 调试日志：`AGB_PROGRESSIVE_LOG=1` 时每次被遮罩的页面绘制向 stderr 打一行
  `[progressive] full|mask view=WxH scroll=SX,SY frame=F tile=T`（`full` 为整帧无 mask，
  `mask` 为 tile16 重绘掩码帧）。

### 行为

- 接入点在 `WebView::paintView`：对整个页面绘制帧（背景 + 内容 + 边框 + 阴影）统一套
  `progressiveRepaintBeginTile16Mask` / `progressiveRepaintEndTile16Mask`，所有 clip 共用同一
  重绘掩码与 tile。遮罩覆盖整帧而不是只遮罩背景：被跳过的 tile 保留上一帧的完整合成结果，
  因此内容移动不会留下旧内容，半透明 `box-shadow` 也不会在补帧里反复叠加变黑。
- **首次出现、key 变化时整帧绘制**：状态挂在 `WebViewPrivate`（`m_bgProgressive*`），用文档、
  有效背景 style 指针、背景色、所有 `BackgroundLayer`（图加载/可绘制状态与尺寸、渐变 stops
  等）、视口尺寸、滚动偏移组成 key；key 变化即重置周期并整帧绘制。因此 resize 到新尺寸的
  第一帧是完整目标尺寸画面，不会用旧 tile 拼新尺寸；滚动、背景属性变化同样重置。
- **未变化的后续帧走 tile16**：首次整帧之后，每次绘制推进一个 tile 分组（每帧 4 个 rank，
  4 帧一轮；视口最大边 > 3072 时每帧 2 个 rank，8 帧一轮），画完当帧后通过
  `updateRect(painted)` 调度同一脏区的补帧，直到一轮 tile 完成。
- **周期内新脏区的收尾**：若外部失效（如图片异步解码完成、内容变化）发生在 tile0 之后，
  或发生在任一遮罩帧的绘制过程中，周期结束会再补一轮完整 tile 周期；直到某一轮没有新的
  外部脏区才停止，保证异步解码/重绘最终落到所有 tile，不会停留在半旧状态。
- 首次完整绘制后，后续遮罩帧只重画掩码选中的 tile，未选中的像素保留上一帧的完整画面。
- **性能路径**：周期掩码可在 `ps_repaint_mask` 里附上 2 的幂周期的 `tile` 查表
  （`tile_width`×`tile_height`，非零表示重画；tile16 传 32×32 表）。Picasso 在
  `gfx_scanline_renderer.h` 里把每个光栅 span 拆成可见 run，暂停 mask 后用未遮罩路径
  生成/混合可见 run，跳过的像素不进入逐像素回调；其余逐像素路径在
  `gfx_repaint_mask.h` 中也优先用该表而不再调用选择函数。

### 代码锚点

| 位置 | 作用 |
|---|---|
| `3rdparty/picasso/include/picasso.h`、`src/gfx/gfx_device.cpp`、`src/gfx/gfx_repaint_mask.h` | `ps_set_repaint_mask` 渐进式重绘掩码（空间恒定的选择函数/非法值 warn 并禁用；可选 2 的幂周期 `tile` 快表；`RepaintMaskSuspend` 供离屏阴影层与 span run 绘制临时挂起 mask） |
| `3rdparty/picasso/src/gfx/gfx_scanline_renderer.h` | 周期 `tile` 快路径：AA solid 与 span generator 的 scanline 按可见 run 拆分，挂起 mask 后只对可见像素做混合/渐变/图像生成 |
| `3rdparty/picasso/src/gfx/gfx_renderer.h` | `copy_absolute_from` / `blend_from` 支持重绘掩码：`ps_canvas_bitblt`、阴影最终合成、路径 clip 均按目标坐标跳过被遮罩像素 |
| `3rdparty/picasso/src/gfx/gfx_painter.h` | `apply_shadow` 在 `RepaintMaskSuspend` 内光栅化阴影形状/模糊到离屏层，再以目标 mask 合成回页面 |
| `src/webcore/html/ProgressiveRepaint.h/.cpp` | 开关解析（`AGB_PROGRESSIVE_CANVAS`、`AGB_PROGRESSIVE_BACKGROUND`）、tile16 32×32 查表、`progressiveRepaintBeginTile16Mask` / `progressiveRepaintEndTile16Mask` |
| `src/webview/WebView.cpp` | `effectivePageBackground` / `pageBackgroundProgressiveKey` 计算有效页面背景与 key；`paintView` 整帧遮罩、tile 推进、日志、周期补帧与外部脏区跟踪（`m_bgProgressiveExternalDirty` / `m_bgProgressiveCycleDirty`）；`resizeView` 重置渐进重绘状态 |
| `src/webview/WebEngine.cpp` | `pumpViewWork` 里的渐进重绘帧推进 |

### 限制

- 目前只识别**根元素 / `body`** 的页面级背景；页面内普通大元素（如大 `div`）的背景不触发
  tile16（需要时再扩展候选上报）。
- 背景内容/几何改变走整帧绘制；tile16 只省“同一页面背景反复重绘”的光栅开销。
- 背景图通过 pattern `ps_fill` 受 mask 控制，不透明图单图优化走 `ps_canvas_bitblt` 也受
  mask 控制；渐变走 `gfx_gradient_adapter.h` 的 `repaint_mask_skip`；阴影离屏光栅化不受
  mask 影响、最终合成受 mask 控制。
- 像素比对类回归测试通过 `tools/TestParallel.psm1` 默认注入 `AGB_PROGRESSIVE_BACKGROUND=0`，
  避免分帧 tile 更新与“最终完整帧”像素断言互相干扰；`run_progressive_background_tests.ps1`
  显式传 `AGB_PROGRESSIVE_BACKGROUND=1` 覆盖该默认值。
- 选择函数预设（调度图案）目前只有 `tile16`；底层 `ps_set_repaint_mask` 是通用的
  `f(x,y,t) > threshold` 接口，后续可扩展其他 schedule 与 `AGB_PROGRESSIVE_<TARGET>`。

## 回归

- `pwsh -File tools/run_progressive_canvas_tests.ps1`（9 个并行无头探针，约 3 s）验证 Canvas 的逐帧
  tile 更新、奇数瓷砖旋转、clip/非零原点/同帧叠加/alpha 和默认关闭行为。
- `pwsh -File tools/run_progressive_background_tests.ps1`（8 个并行无头探针，约 3 s）验证：
  纯色/渐变/背景图在 `[progressive]` 日志里首帧 `full`、后续 `mask` 且像素正确；
  视口 320x480 不触发、321x480 触发；`AGB_PROGRESSIVE_BACKGROUND=0` 无日志且像素不变；
  `--resize 700x500` 后整帧新尺寸重绘、无旧 tile/品牌底色残留；`progressive_background_perf.html`
  全视口 overlay 每帧变化时，比较渐变背景遮罩开/关的 `[dirty] paint=` 中位数，要求开启后
  < 关闭的 0.80（Debug 实测约 0.55–0.60），并确认遮罩帧确实在运行。