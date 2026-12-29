# plan-performance: 渲染管线性能分支

最后核对：2026-12-30（分支 `performance`，基线 `a0036735`）

## 目标

在不引入 `master` 上 `a0036735` 之后 5 个提交（rAF 原生化 / 页面背景 tile16）的前提下，
从 **dirty 分类**、**滚动合成** 与 **绘制裁剪** 出发，把常见页面的每帧重绘成本从
"整视口/整文档"降到与脏区成正比。

验收口径：同一台机器、Release 构建、`agave_shell --probe` 无头、1000x700 视口；
用 `AGB_DIRTY_LOG=1` 统计每帧 `paint=`、`clipsum=` 与 `kinds=`，并做禁用快路径的
逐像素对拍。

## 基线（commit a0036735，未改动时）

| 场景 | 每帧 paint 中位数 | 脏区/裁剪 | rAF 帧率 |
|---|---|---|---|
| `perf_scroll.html` 每帧滚动 13px | 4.2–4.3 ms | clips=1 clipsum=700000（整视口） | 47–51 |
| `perf_gradient_overlay.html` 小方块移动（长渐变背景） | 15.1 ms | 整视口 | 31.6 |
| `perf_text_move.html` 小段落局部变色 | 0.2 ms | 窄条 | 51.8 |
| `perf_text_move.html` 整页文字重绘（body 颜色变化） | 9.1 ms（layout 另 3.0ms） | clips=1 clipsum=689500 | 31.8 |

## 已落地改动

### 1. dirty 分类与裁剪合并改进（WebView）

- `WebView` 增加 `DirtyKind`：`content / layout / scroll / host / overlay / full`，
  `updateRectWithKind()` 在 `AGB_DIRTY_LOG` 的 `[dirty]` 行输出 `kinds=` 位图，
  并在 `AGB_RECTS_LOG` 的 `[dr]` 行标出 `kind=`。滚动视口、host 显式脏区、
  普通重绘分别归类。
- `buildPaintClips` 的 x 合并增加**面积膨胀限制**：两个只在边界相邻的矩形
  （滚动露出的 985x13 条 + 15x700 滚动条）不再被合成 1000x700 的包围盒。
  透明内容也不会因矩形重叠被二次绘制（重叠矩形仍强制合并）。

### 2. 滚动合成快路径（WebView::scrollRect）

原来 `scrollRect` 只是把整个视口标脏。现在：

- 在 host 表面内按 `(sx, sy)` 用行级 `memmove` 搬运已绘制像素（按方向选行序避免自覆盖）；
- 只把新露出的上/下/左/右条带标为 `DirtyScroll`；
- 有 fixed/sticky 内容（`ScrollView::isStaticBackground()`）、打开中的弹层、非 32 位表面或
  `AGB_SCROLL_BLIT=0` 时自动回退到整帧重绘，保证语义不变。

### 3. 渐变背景按可见带栅格化（RenderBox）

picasso 的渐变画刷忽略 context clip，原来一个长文档的渐变背景每帧都会按整个
box（含文档高度）重新栅格化。现在无 border-radius 的矩形渐变只填充与
`paintInfo` 可见带相交后的 `drawShape`（渐变坐标本身是绝对的，像素结果不变）；
`AGB_GRADIENT_BAND=0` 可关闭做对拍。

### 4. 抗锯齿字形覆盖缓存（picasso）

整页文字重绘时，outline 字形每帧都要重新做路径曲线展开 + AA 扫描线栅格化。
现在为每个 `font_adapter` 增加有界的字形覆盖缓存（256 桶哈希，上限 4096 个字形）：
首次遇到某个字形时用 `gfx_rasterizer_scanline_aa` 在字形原点栅格化一次并序列化
AA 扫描线；之后每帧只把缓存视图平移到整数设备坐标（`apply_gray_text_fill`），
免去曲线展开与栅格化。仅在无文字矩阵、无 world 平移/缩放（轴对齐纯平移）、
开启抗锯齿且 gamma=1 时启用；字形位置非整数、非 outline 字形或缓存满时对该字形
回退到原 outline/mono 路径，不影响原有渲染语义。`AGB_GLYPH_CACHE=0` 可整体关闭对拍。

### 5. 全视图重绘时的后代失效合并（RenderObject / RenderView）

继承属性变化（如 `body { color }`）会让整棵子树重新计算样式；`<body>` 的样式变化已经
调用 `view()->repaint()` 把整个视口标脏，但每个后代 renderer 的 `setStyle()` 仍会各自
走 `absoluteClippedOverflowRect()` + `repaintViewRectangle()`，在 245 个节点/244 次
`styleForElement`（238 次样式共享命中）的场景里，样式匹配+diff 只占 0.15ms，
`setRenderStyle` 的逐节点失效却占约 7–12ms。

现在 `RenderView` 记录 `fullRepaintPending`：当视图本身被标脏时置位，
`RenderObject::repaint()` / `repaintRectangle()` 在同一个失效批次里跳过后续后代失效
（整个视口已经会重画，任何后代矩形都是子集）；`WebView::paintView()` 消费完脏区后清零。
`AGB_REPAINT_COALESCE=0` 可关闭做对拍。局部样式变化（后代先于视图失效）不受影响。

### 6. 盒阴影模糊结果缓存（picasso）

`box-shadow` 每次重绘都会把阴影形状光栅化后做两趟 `stack_blur` 模糊；卡片动画、
hover 变色或固定层重绘时，阴影的几何、颜色与形状逐帧完全相同，模糊结果也被重复
计算。现在 `gfx_painter::apply_shadow` 在光栅化形状、执行模糊前先按
（阴影层宽高、模糊半径、颜色、形状缓冲的 64 位哈希）查最近一次缓存；命中时直接
复用缓存的模糊后像素，跳过两趟 `stack_blur`，未命中时把模糊结果存入缓存（上限 4MB）。
缓存字节与重新模糊逐字节相同，不改变任何像素语义；`AGB_SHADOW_CACHE=0` 可关闭对拍。
新增场景页 `tools/pages/perf/perf_shadow_card.html`（卡片背景与子块逐帧变色，持续触发
带阴影区域重绘）。

### 7. 路径裁剪按扫描线区间复用（picasso）

`border-radius` 背景、圆角 `overflow` 等会建立路径裁剪；picasso 的
`gfx_renderer::blend_hline / blend_solid_hspan / blend_color_hspan / clear` 原先对
裁剪内的**每个像素**调用 `pixel_in_path()`，而 `pixel_in_path()` 内部的
`hit_test(x, y)` 每次都要从行首重新扫描该行 cells，整行填充的复杂度是
O(width²)，一张圆角卡片每帧纯背景重绘就要约 3.5ms。

现在 `gfx_renderer` 在路径裁剪时按行缓存内部区间：每行第一次取像素时调用
`navigate_scanline(y)` + `sweep_scanline()` 一次，用 `gfx_scanline_bin` 记录该行
非零覆盖的 x 区间（与逐像素 `hit_test` 的判定一致），随后
`blend_hline/blend_solid_hspan/blend_color_hspan/clear` 依次遍历区间并调用
pixmap 提供的区间绘制接口（`covers`/`colors` 偏移同步平移），仍受
`m_clip_rect` 裁剪。路径或裁剪重置时清空行缓存；`AGB_CLIP_SPANS=0` 可回退到
原来的逐像素 `hit_test` 路径做对拍。

## 结果（同机、同页、1000x700、Release）

| 场景 | 改前 | 改后 | 倍数 |
|---|---|---|---|
| 滚动每帧 paint | 4.2–4.3 ms | **0.5 ms** | ~8.4x |
| 滚动每帧裁剪面积 | 700000（整视口） | **23305**（985x13 + 15x700） | ~30x |
| 滚动 200 轮引擎 update 累计耗时 | 706 ms | **158 ms** | ~4.5x |
| 渐变+小方块移动 paint | 15.1 ms | **0.3 ms** | ~50x |
| 渐变+小方块移动 rAF fps | 31.6 | **52.2** | +65% |
| `perf_text_move.html#full` 整页文字重绘 paint | 7.8–7.9 ms | **1.3–1.4 ms** | ~5.8x |
| `perf_text_move.html#full` 整页文字重绘 recalc/layout 阶段 | 7–13 ms（n=60，sum=3554762） | **0.3–0.6 ms**（n=1，sum=689500） | ~20x |
| `perf_inherit_color.html` 继承颜色变化 recalc/layout 阶段 | 8.6 ms（n=68，sum=4407324） | **0.5 ms**（n=1，sum=868000） | ~17x |
| `perf_shadow_card.html` 卡片逐帧变色（带 box-shadow 区域重绘）paint 中位数 | 9.8–12.4 ms | **2.7 ms**（叠加第 6/7 轮；第 7 轮单独 5.7→2.7 ms） | ~3.6–4.6x（第 7 轮单独 ~2.1x） |
| `perf_shadow_card.html`（`AGB_SHADOW_CACHE=0`）路径裁剪 A/B | 10.1 ms | **6.9 ms**（`AGB_CLIP_SPANS=1`） | ~1.5x |
| 圆角卡片纯背景重绘（无阴影，诊断页 `nosh_rad`） | 3.5 ms | **0.3 ms** | ~11.7x |

像素一致性：
- `perf_scroll.html?steps=40` 在 `AGB_SCROLL_BLIT=1` / `=0` 下截图逐字节一致；
- `perf_gradient_overlay.html?scroll=777` 在 `AGB_GRADIENT_BAND=1` / `=0` 下截图逐字节一致；
- `perf_text_move.html#full` 在 `AGB_GLYPH_CACHE=1` / `=0` 下截图仅抗锯齿覆盖有 ±1 舍入
  差异（8159/700000 像素，99.9% 为 ±1，极少数字形重叠处 ≤21），由
  `run_perf_regression_tests.ps1` 的 `glyph_cache` 项按容差断言；
- `perf_inherit_color.html` 在 `AGB_REPAINT_COALESCE=1` / `=0` 下截图逐字节一致，
  且 `repaint_coalesce` 项断言合并路径的 `[dirty] n` 从 60+ 降到 1；
- `perf_shadow_card.html?steps=40` 在 `AGB_SHADOW_CACHE=1` / `=0` 下截图逐字节一致，
  `shadow_cache` 项同时断言观察到多帧 556x336 带阴影区域重绘；
- `perf_shadow_card.html?steps=40` 在 `AGB_CLIP_SPANS=1` / `=0`（关闭阴影缓存隔离变量）
  下截图逐字节一致，`clip_spans` 项断言两者像素完全相同。

说明：滚动场景 headless 探针里的 rAF fps 受基线 `setTimeout(16)` 垫片的定时相位影响，
数值会随循环耗时变化而抖动；因此滚动场景以每帧 paint 时间、裁剪面积和引擎 update
累计耗时为判据，像素一致性由 `run_perf_regression_tests.ps1` 单独断言。

## 入口与回归

- 复现基线/测量：`tools/pages/perf/perf_drive.js` + 三个 perf 页面，
  `AGB_DIRTY_LOG=1` 解析 `[dirty]` 行的 `paint=` / `clipsum=` / `kinds=`。
- 像素/dirty 回归：`pwsh -File tools/run_perf_regression_tests.ps1 -BuildDir build-perf`
  （约 5 s，无时间敏感断言）。
- 手工像素对拍：`AGB_SCROLL_BLIT=0|1`、`AGB_GRADIENT_BAND=0|1`、`AGB_GLYPH_CACHE=0|1`、
  `AGB_REPAINT_COALESCE=0|1`、`AGB_SHADOW_CACHE=0|1`、`AGB_CLIP_SPANS=0|1` 配合 `--shot`；滚动条/固定层/弹层路径回退整帧重绘。
- 场景页：`tools/pages/perf/`（scroll / gradient_overlay / text_move / inherit_color / shadow_card）。

## 下一轮候选

1. dirty kind 继续下沉到 `RenderObject/RenderLayer`（区分 layout/overlay/decode），
   并给滚动暴露条以外的局部更新加 tile 级脏集。
2. 静态层离屏缓存（页面背景/固定头/滚动容器），滚动与变换动画只改合成参数。
3. ~~文字整页重绘的 glyph 位图缓存~~、~~整页继承色变化的逐节点失效开销~~（已落地：
   paint 7.8→1.3ms，recalc 7–13→0.3–0.6ms；剩余为逐字形 `render_glyph_gray` 调用开销，
   可考虑字形合并 span 或命中后直接 blit 的整行缓存）。
4. 盒阴影缓存目前只保留最近一条，且命中时仍会重新光栅化形状；可扩展为多条 LRU
   并按形状几何直接复用，进一步消除多阴影页面的重绘成本。当前阴影卡片的剩余
   成本主要来自阴影形状栅格化/合成（纯圆角卡片背景已降到 0.3ms）。
5. ~~路径裁剪逐像素 hit_test 开销~~（已落地：圆角卡片纯背景 3.5→0.3ms，
   带阴影卡片整体 5.7→2.7ms）。
6. fixed/sticky 页面的滚动 blit 曾试配（整视口 memmove + 重绘固定头矩形），但当前
   单层软件表面 memmove 约 1.2ms/帧，与直接重绘简单页面的成本接近，且固定头阴影
   每次重绘仍主导耗时，未单独合入；后续应与静态层离屏缓存一起做。
