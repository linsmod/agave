# Canvas 2D field mask（tile16）参考

最后核对：2026-12-25。

画布层提供一个可选的场函数渐进填充模式，把 canvas-cpp 验证过的 `tile16` 场函数接进
agave 的 Canvas2D/Picasso 路径。默认关闭，只有设置环境变量才生效。

## 开关

| 环境变量 | 值 | 说明 |
|---|---|---|
| `AGB_CANVAS_FIELD` | `tile16` | 打开 tile16 场函数渐进填充 |
| `CANVAS_CPU_FIELD` | `tile16` | 兼容别名（`AGB_CANVAS_FIELD` 未设置时才读） |

示例（无头探针）：

```powershell
$env:AGB_CANVAS_FIELD = 'tile16'
build-zig-native\agave_shell.exe --probe tools/pages/canvas_field/canvas_field_probe.html#1 --shot build-zig-native\f1.png
```

## 行为

- 作用对象：Canvas2D `fillRect`（纯色与渐变），且单次填充矩形按 backing store 缩放后的面积
  大于 `600 * 400` 像素。
- 每浏览器帧只处理**第一个**大 `fillRect`；同一帧后续绘制（前景方块、文字等）不遮罩，保持清晰。
- 画布首次出现该大填充时完整绘制一次，建立完整底层；之后每帧只画场函数选中的像素，
  未选中的像素保留上一帧内容。
- `tile16` 布局与 canvas-cpp 一致：16×16 瓷砖分 4×4 块（块号 0..F，行优先），
  `(tx + ty)` 为奇数的瓷砖旋转 90°（`rx = 15 - ly, ry = lx`）；块顺序
  `0 5 9 C F A 6 3 7 B E D 8 4 1 2`；正常每帧 4 个 rank（4 帧一轮），
  画布最大边 > 3072 时每帧 2 个 rank（8 帧一轮）。
- 掩码表预计算为 32×32 周期（`x & 31`, `y & 31`），像素回调只查表，不做除余。
- 帧边界由 `pumpViewWork()` 每帧调用 `WebCore::canvasFieldAdvanceFrame()` 提供；
  `CanvasRenderingContext2D` 用 `HTMLCanvasElement::backingSize()` 选择步长。
- 为保留上一帧底层，tile16 模式下覆盖整个画布的逻辑 `clearRect` 被跳过；局部 `clearRect` 正常执行。
  画布尺寸/reset 后重新从完整首帧开始。

## 代码锚点

| 位置 | 作用 |
|---|---|
| `3rdparty/picasso/include/picasso.h`、`src/gfx/gfx_device.cpp`、`src/gfx/gfx_field_mask.h` | `ps_set_field_mask` 场掩码（平面场/非法场 warn 并禁用；跳过被遮罩像素的光栅/blend） |
| `src/webcore/html/CanvasField.h/.cpp` | `AGB_CANVAS_FIELD` 解析、tile16 32×32 查表、`canvasFieldBeginTile16Mask` |
| `src/webcore/html/CanvasRenderingContext2D.cpp` | `fillRect` 首个大填充遮罩、`clearRect` 保护、每画布 tile 帧计数 |
| `src/webcore/html/HTMLCanvasElement.cpp` | `backingSize()` |
| `src/webview/WebEngine.cpp` | `pumpViewWork` 里的场帧推进 |

## 限制

- 只接 `fillRect`，未接路径 `fill()` / `drawImage` / `fillText`。
- `getImageData()` 仍缺（见 `arch-capability-gaps.md`），测试用截图 + `tools/pixel_check.py` 验像素。
- 场函数预设目前只有 `tile16`；底层 `ps_set_field_mask` 是通用的 `f(x,y,t) > threshold` 接口。

## 回归

`pwsh -File tools/run_canvas_field_tests.ps1`（4 个并行无头探针，约 3 s）验证：
帧 1 只亮 rank 0..3、帧 2 再亮 4..7、帧 4 整轮完成、未设环境变量时立即全蓝。