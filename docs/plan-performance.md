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
带阴影区域重绘）。第 8 节已把这里的单条“光栅化后按形状哈希查表”升级为有界 LRU
几何键缓存，并在命中时连同形状光栅化与阴影层分配一并跳过。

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

### 8. 盒阴影按几何键缓存并在命中时直接合成（picasso）

第 6 轮的缓存命中后仍要每帧分配并清零整个阴影层、把路径重新光栅化成形状缓冲、
对整块形状做 64 位哈希，再把缓存字节拷回阴影层，最后才 `blend_from` 到目标；
在 `perf_shadow_card.html` 上命中帧仍约需 2.7ms。

现在在 `picasso::painter::render_shadow` 进入阴影上下文之前，根据
路径顶点/命令、阴影光栅变换矩阵（含阴影层原点平移）、填充/描边参数、阴影色、
blur、阴影层矩形以及当前裁剪（`clip_none / clip_content / clip_device` 的规则与
几何）计算 64 位几何键。`gfx_painter::try_apply_shadow_cache` 先按
（几何键、层宽高）在共享的 8 条 LRU 缓存中查找（单条上限 4MB、总量上限 8MB）；
命中时直接用缓存缓冲临时挂载 `gfx_rendering_buffer + pixfmt_rgba32`，通过
`m_fmt` 直接 `blend_from` 到目标（目标 alpha/合成模式仍由调用方当前状态决定），
完全跳过阴影层 `mem_calloc`、形状光栅化、哈希与缓冲拷贝。未命中时按原路径
光栅化/模糊一次，并把模糊结果按几何键存入 LRU。缓存只保存模糊后的像素层，
因此字节与重新计算逐字节一致，不改变像素语义；`AGB_SHADOW_CACHE=0` 仍可整体关闭
对拍。`interfaces.h` 的 shadow 虚接口随之增加几何键与缓存查询入口。

### 9. 阴影合成走内联 src-over 快路径（picasso）

第 8 轮命中缓存后把缓存阴影层逐行 `blend_from` 到目标，但 `pixfmt_blender_rgba::blend_from`
对每一个像素都要经函数指针表分派到通用 blend op，即便实际只是最常见的
`comp_op_src_over`、cover=255。缓存阴影层命中帧的主成本就在这 20 万像素级的逐像素
间接调用。

现在 `blend_from` 在 `comp_op_src_over` + cover=255 时直接内联执行与表项完全相同的
整数预乘与 source-over 公式，并跳过 alpha 为 0 的透明像素（src-over 下为恒等操作），
其余合成模式仍走原分派；`AGB_BLEND_FAST=0` 可回退旧循环做逐字节对拍。该路径同样
覆盖普通带 alpha 的图像/图案绘制。

### 10. 盒阴影层按形状相对几何复用（picasso）

第 8 轮的缓存键包含阴影层绝对位置与当前绘制裁剪，并且阴影层在模糊前就被裁剪；
这样元素只做了平移（transform 动画、滚动途中局部重绘）时，每帧的裁剪或位置变化都会
产生新的缓存键，只能反复光栅化并模糊。现在改用“平移无关”的缓存层：

- 阴影层始终不按当前 paint clip 预裁剪，缓存键只保留形状相对变换（`mtx` 已相对层原点
  归一化）、阴影层宽高、路径/颜色/模糊等参数，不带绝对坐标与裁剪几何；
- 命中或未命中合成时，通过带当前 clip 的 `m_rb` 把整层 `blend_from` 到目标，裁剪在
  合成阶段重新生效（因此不同脏区/不同落点可以复用同一张模糊位图）；
- `AGB_SHADOW_CACHE=0` 关闭缓存；`AGB_SHADOW_REUSE=0` 回到旧的“按裁剪、按位置”缓存
  与预裁剪行为做 A/B 对拍。新增场景页 `tools/pages/perf/perf_shadow_move.html`
  （带阴影卡片每帧 `translateX(5px)` 平移 40 步）。

### 11. 变换元素的脏矩形按变换后位置计算，阴影可见区同步修正（webcore）

`RenderBox::computeAbsoluteRepaintRect()` 在计算变换元素的脏矩形时，原先把布局盒与
变换后的盒求并集；于是 `translate` 动画每帧都会把从布局原位到当前位置的整段区域都
标脏，脏面积随位移不断增长。另外 `RenderBox::paintBoxDecorations()` 判断阴影是否
完整落在本次绘制区时，用的是未变换的布局阴影矩形和视口 `(0,0,w,h)`；对平移中的元素
会周期性把原位阴影区域强行标脏，滚动后也会错判可见视口。

- 变换元素的脏矩形现在直接使用变换后的盒；setStyle / layer update 会分别用旧样式与
  新样式各标一次脏，旧、新位置都已覆盖，不再与布局原位求并集。`AGB_TRANSFORM_RECT=0`
  恢复旧并集逻辑做 A/B；
- 阴影可见矩形在元素有 transform 时按 `absoluteTransformMatrix` 变换到文档坐标，
  再与 `contentsX/contentsY/visibleWidth/visibleHeight` 求交并和 `paintInfo.rect` 比较；
  完整可见才走缓存合成，部分可见时按变换后的可见阴影区请求重绘。

实测 `perf_shadow_move.html?steps=40`：`AGB_TRANSFORM_RECT=1` 时 40 帧脏面积恒为
31524 px，`=0` 时从 31524 px 增长到 60384 px（平均 45954 px），平均帧 paint
0.37 ms 对 0.41 ms；两侧最终截图完全一致（`5F1C0689…`）。

### 12. 盒阴影合成跳过被自身不透明背景覆盖的区域（webcore + picasso）

带 `box-shadow` 的元素先画阴影、紧接着画自己的背景；当背景是纯色、不透明
（`alpha=255`）、按 border-box 裁剪、没有背景图/渐变且没有透明/缩放变换时，
圆角边框盒内部绝大多数像素马上会被背景整块覆盖，此前每帧仍把整块模糊阴影层
`blend_from` 到这些像素上。现在：

- `RenderObject::paintBoxShadow()` 在该条件下计算一个安全内缩矩形（各方向内缩
  `max(圆角半径) + 2`，保证完全落在圆角形状内部且不碰抗锯齿边缘），通过
  `GraphicsContext::setShadowOcclusion()` 作为**设备像素遮挡矩形**提示传给
  picasso（仅纯平移矩阵生效，`opacity < 1`、图片/渐变背景、`isBody()`、正
  spread 等场景不启用）；
- `ps_set_shadow_occlusion()` 把矩形存进 `shadow_state`；`painter::render_shadow()`
  在查缓存/合成前设置到 `gfx_painter`；`gfx_renderer::blend_from_skip_rect()`
  逐行只合成遮挡矩形左右两侧的片段（仍受当前 clip 限制，路径裁剪时回退完整
  `blend_from`）；
- 遮挡区域内的像素由随后绘制的不透明背景逐字节覆盖，最终像素与完整合成完全一致；
  `AGB_SHADOW_OCCLUDE=0` 可关闭遮挡提示做 A/B 对拍。

实测 `perf_shadow_card.html?steps=40` 缓存命中帧 40 帧中位数：
`AGB_SHADOW_OCCLUDE=0` 1.1–1.2 ms，`=1` 0.6–0.7 ms（约 1.8x）；开/关截图
SHA256 均 `94B2F086…` 逐字节一致。`perf_shadow_move.html?steps=40` 0.4 → 0.3 ms，
截图仍为 `5F1C0689…`。

### 13. 裁剪外的字形提前跳过（picasso）

第 4 轮的 AA 字形覆盖缓存让整页文字重绘大幅下降，但局部重绘（窄竖条、光标/滚动条区域、
小脏矩形）仍会把**整行**文字逐个字形送进 `render_glyph_gray`：每个字形都设置
alpha/composite/颜色并遍历序列化扫描线，再由 `gfx_renderer` 在像素层按 clip 裁剪掉，
裁剪外的字形白做了一遍准备与扫描线开销。

现在 `gfx_renderer::clip_intersects_rect(x1,y1,x2,y2)` 提供按包围盒的快速相交判断：
无路径裁剪时直接与 `m_clip_rect` 比较；有路径裁剪时只检查字形覆盖的行（复用第 7 轮的
行级非零覆盖 span 缓存 `prepare_clip_row`）判断是否存在重叠 span。
`gfx_painter::apply_gray_text_fill()` 在遍历扫描线前先 `rewind_scanlines()` 取得字形
包围盒，完全落在当前 clip 外就直接返回，不再设置绘制状态、不再走扫描线。
整页重绘所有字形都在 clip 内，行为不变。`AGB_GLYPH_CLIP=0` 可关闭该判断做 A/B 对拍。

新增场景页 `tools/pages/perf/perf_text_clip.html`（120 段密集文字 + 一条 8x700 的竖条
逐帧切换颜色，每帧脏区只有 8x700=5600 px 的窄条）。同机 1000x700 Release 实测
40 帧中位数（两次重复）：`AGB_GLYPH_CLIP=0` 0.6 ms，`=1` **0.4 ms**
（约 1.3–1.5x）；开/关截图 SHA256 均 `B7F42ABB…` 逐字节一致。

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
| `perf_shadow_card.html` 带阴影卡片（第 8 轮几何键 LRU + 命中直合成） | 第 7 轮缓存命中 2.7 ms；`AGB_SHADOW_CACHE=0` 6.8–8.9 ms | **1.4–1.6 ms**（两次 40 帧中位数 1.6 / 1.4 ms） | 较第 7 轮 ~1.8x；较全量重算 ~4.3–6.4x |
| `perf_shadow_card.html`（`AGB_SHADOW_CACHE=0`）路径裁剪 A/B | 10.1 ms | **6.9 ms**（`AGB_CLIP_SPANS=1`） | ~1.5x |
| `perf_shadow_card.html?steps=40` 阴影缓存命中帧（第 9 轮内联 src-over 合成） | `AGB_BLEND_FAST=0` 1.4–1.5 ms | **1.2 ms**（两次 40 帧中位数均 1.2 ms） | ~1.2x；截图 SHA256 仍为 `94B2F0…` |
| `perf_shadow_move.html?steps=40` 阴影卡片逐帧平移（第 10 轮形状相对缓存复用） | `AGB_SHADOW_REUSE=0` 1.4 ms（`AGB_SHADOW_CACHE=0` 1.3 ms） | **0.4 ms**（两次 40 帧中位数均 0.4 ms） | ~3.5x；截图 SHA256 均 `5F1C0689…` |
| `perf_shadow_move.html?steps=40` 变换脏矩形（第 11 轮） | `AGB_TRANSFORM_RECT=0` 脏面积 31524→60384 px（均 45954），均帧 paint 0.41 ms | **恒定 31524 px，均帧 paint 0.37 ms** | 脏面积不随位移增长；截图一致 `5F1C0689…` |
| `perf_shadow_card.html?steps=40` 阴影合成避开自身不透明背景区（第 12 轮） | `AGB_SHADOW_OCCLUDE=0` 1.1–1.2 ms | **0.6–0.7 ms**（两次均 0.6/0.7 ms） | 约 1.8x；截图 SHA256 仍为 `94B2F0…` |
| `perf_text_clip.html?steps=40` 窄竖条裁剪下密集文字重绘（第 13 轮） | `AGB_GLYPH_CLIP=0` 0.5–0.6 ms | **0.4 ms**（两次 40 帧中位数均 0.4 ms） | 约 1.3–1.5x；截图 SHA256 均 `B7F42A…` |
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
- `perf_shadow_card.html?steps=40` 在 `AGB_BLEND_FAST=1` / `=0`（缓存命中合成）下截图
  逐字节一致，`blend_fast` 项断言内联与通用分派像素完全相同；
- `perf_shadow_move.html?steps=40` 在 `AGB_SHADOW_REUSE=1` / `=0` 下截图逐字节一致，
  `shadow_reuse` 项断言平移复用缓存与旧逐裁剪路径像素完全相同；`AGB_TRANSFORM_RECT=1`
  / `=0` 同样截图一致，且 `transform_rect` 项断言变换动画的脏面积保持有界。
- `perf_shadow_card.html?steps=40` 在 `AGB_SHADOW_OCCLUDE=1` / `=0` 下截图逐字节
  一致，`shadow_occlude` 项断言跳过遮挡区合成与完整合成像素完全相同。

- `perf_text_clip.html?steps=40` 在 `AGB_GLYPH_CLIP=1` / `=0` 下截图逐字节一致，
  `glyph_clip` 项同时断言窄竖条（`clipsum=5600`）局部重绘连续出现；
说明：滚动场景 headless 探针里的 rAF fps 受基线 `setTimeout(16)` 垫片的定时相位影响，
数值会随循环耗时变化而抖动；因此滚动场景以每帧 paint 时间、裁剪面积和引擎 update
累计耗时为判据，像素一致性由 `run_perf_regression_tests.ps1` 单独断言。

## 入口与回归

- 复现基线/测量：`tools/pages/perf/perf_drive.js` + 三个 perf 页面，
  `AGB_DIRTY_LOG=1` 解析 `[dirty]` 行的 `paint=` / `clipsum=` / `kinds=`。
- 像素/dirty 回归：`pwsh -File tools/run_perf_regression_tests.ps1 -BuildDir build-perf`
  （约 67 s，无时间敏感断言）。
- 手工像素对拍：`AGB_SCROLL_BLIT=0|1`、`AGB_GRADIENT_BAND=0|1`、`AGB_GLYPH_CACHE=0|1`、
  `AGB_REPAINT_COALESCE=0|1`、`AGB_SHADOW_CACHE=0|1`、`AGB_SHADOW_REUSE=0|1`、
  `AGB_CLIP_SPANS=0|1`、`AGB_BLEND_FAST=0|1`、`AGB_TRANSFORM_RECT=0|1`、
  `AGB_SHADOW_OCCLUDE=0|1`、`AGB_GLYPH_CLIP=0|1` 配合 `--shot`；滚动条/固定层/弹层路径回退整帧重绘。
- 场景页：`tools/pages/perf/`（scroll / gradient_overlay / text_move / inherit_color / shadow_card / shadow_move / text_clip）。

## 下一轮候选

1. dirty kind 继续下沉到 `RenderObject/RenderLayer`（区分 layout/overlay/decode），
   并给滚动暴露条以外的局部更新加 tile 级脏集。
2. 静态层离屏缓存（页面背景/固定头/滚动容器），滚动与变换动画只改合成参数。
3. ~~文字整页重绘的 glyph 位图缓存~~、~~整页继承色变化的逐节点失效开销~~（已落地：
   paint 7.8→1.3ms，recalc 7–13→0.3–0.6ms；第 13 节已提前跳过裁剪外字形，
   窄竖条局部重绘 0.6→0.4ms）。剩余为逐字形 `render_glyph_gray` 调用开销，可考虑
   字形合并 span 或命中后直接 blit 的整行缓存。
4. ~~盒阴影缓存目前只保留最近一条，且命中时仍会重新光栅化形状；可扩展为多条 LRU
   并按形状几何直接复用~~（已落地第 8 节：8 条 LRU、几何键命中直接合成，
   阴影卡片 2.7→1.4–1.6ms，截图哈希 `94B2F0…` 与第 7 轮一致）。第 9 轮内联
   `blend_from` src-over 快路径（1.4–1.5→1.2ms）；第 10 节改为形状相对几何 + 合成期裁剪，
   平移中的阴影卡片 1.4→0.4ms。第 12 节进一步跳过盒内被自身不透明背景覆盖区域
   的阴影合成（卡片命中帧 1.2→0.6–0.7ms）。仍可继续考虑 tile 级脏集、静态层离屏缓存。
5. ~~路径裁剪逐像素 hit_test 开销~~（已落地：圆角卡片纯背景 3.5→0.3ms，
   带阴影卡片整体 5.7→2.7ms）。
6. fixed/sticky 页面的滚动 blit 曾试配（整视口 memmove + 重绘固定头矩形），但当前
   单层软件表面 memmove 约 1.2ms/帧，与直接重绘简单页面的成本接近，且固定头阴影
   每次重绘仍主导耗时，未单独合入；后续应与静态层离屏缓存一起做。
