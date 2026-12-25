# 内存基线：agave_app / Argus 分桶与归因

> 最后核对：2026-12-25。环境：Windows 本机 `build-zig-native` 构建，Argus 使用外部只读源
> `H:\迅雷下载\山寨版Argus-win32-x64 (1)\resources\app`。
> 本文记录 **当前实测基线、分桶方法和仍未解决的项**；不是优化完成报告。四套回归尚未重跑，
> 所有数字都必须用同一环境、同口径复测。

## 1. 口径与实测入口

| 口径 | 含义 | 注意 |
|---|---|---|
| `PrivateUsage`（PRIV） | 进程 private commit（`GetProcessMemoryInfo`） | 包含 `MEM_PRIVATE` 与 `MEM_MAPPED` RW 页 |
| WS | 工作集 | 含已提交且驻留页面，受系统调度影响，不作为归因主口径 |
| `memmap` | 按 `VirtualQuery` 类型汇总 private / mapped / image | `privateSum` 不含 `MEM_MAPPED` RW，因此比 PRIV 小约 8–12MB |
| `memheap` | 遍历所有 Windows heap 的 `PROCESS_HEAP_ENTRY_BUSY` | `busy` 不含 heap metadata 与 free 区 |
| `mtrace` | hook 进程内 CRT `malloc/calloc/realloc/free` 及部分模块的 `HeapAlloc/HeapReAlloc/HeapFree` | 只用于归因，表本身占 16MB，会扭曲 heap/PRIV |

### 快速实测（推荐）

`agave_app.exe` 在 `build-zig-native`，启动必须重定向输出避免前台卡住。可复用的测量脚本是
`tools/measure_app_memory.ps1`：它只给子进程设置诊断环境变量（结束后恢复），按场景采样 PRIV/WS，
并只摘取本次运行追加的日志到 `debug\mem_<timestamp>\`（`summary.txt` + 每个场景的
`.out.txt` / `.err.txt` / `.log`）。

```powershell
# 干净口径：默认只开 AGB_MEM_MAP=1（不要同时开 -EnableStats）
pwsh -File tools/measure_app_memory.ps1               # 四套场景：memapp_none/navsmall/navmemapp/argus
pwsh -File tools/measure_app_memory.ps1 -Scenario argus -Seconds 20
pwsh -File tools/measure_app_memory.ps1 -Scenario argus -OutDir debug\argus_clean

# heap 总览 + 未跟踪块（会同时开 mtrace，仅用于归因）
pwsh -File tools/measure_app_memory.ps1 -Scenario argus -Heaps -MallocTrace -Untracked

# Ant 侧 code unit / JIT / arena 诊断
pwsh -File tools/measure_app_memory.ps1 -Scenario memapp_none -CodeUnits -JitTrace -ArenaTrace

# 短时 runtime 内部快照（会污染 code unit，勿用于 cage/PRIV 对比）
pwsh -File tools/measure_app_memory.ps1 -Scenario argus -EnableStats -StatsIntervalMs 3000
```

直接手工启动时，环境变量必须在 `Start-Process` 之前设置（可用上面的脚本作为参考）：

```powershell
$env:AGB_MEM_MAP = '1'
$env:AGB_MEM_MAP_INTERVAL_MS = '5000'
$env:AGB_MEM_HEAPS = '1'
$env:AGB_MEM_HEAPS_INTERVAL_MS = '5000'
$env:AGB_MALLOC_TRACE = '1'
$env:AGB_MALLOC_TRACE_NOSYM = '1'
$env:AGB_MALLOC_TRACE_INTERVAL_MS = '6000'
$env:AGB_MEM_HEAPS_UNTRACKED = '1'   # 需与 AGB_MALLOC_TRACE + AGB_MEM_HEAPS 同开
```

日志位置：`agave_app` 优先写 `%TEMP%\agave_app.log`，打开失败才回退到 exe 所在目录
（`build-zig-native\agave_app.log`）；本机实测走的是 exe 目录回退，脚本会同时检查两处。
`memmap`/`memheap`/`memstats`/`ASTATS`/`VSTATS`/`trim` 写到该日志；`mtrace`、`ANT_*`、`JIT`/`code unit`
trace 写 stderr。

## 2. 当前基线（同环境实测）

| 场景 | PRIV | WS | heap busy | privateInCage | privateOutside | mapped rw |
|---|---:|---:|---:|---:|---:|---:|
| Argus 仪表盘 | ≈63.8MB | ≈87–90MB | ≈23.5–24.9MB | ≈12–16MB | ≈37MB | ≈8.2MB |
| `memapp_none` | ≈28.1MB | ≈36MB | ≈5.0MB | ≈4.3MB | ≈14.0MB | ≈8.0MB |

`memmap` 同时显示 `image=122.8MB`（文件映射的 DLL/EXE，不占 private commit），不能把它算进
PRIV。`privateOutside` 中 heap ≈23.5MB、stack ≈0.4MB、other ≈13MB。

Argus 页面本身并不大：`[VSTATS]` 实测 `DOMNODES=621 DIVS=262`。因此之前看到的“40 万对象/字符串”
不能按 DOM 节点理解，主要来自 VM 内部对象、字符串池、code unit 和引擎追踪元数据，需继续按下面的
分桶项处理。

## 3. Argus ≈63.8MB 逐桶归因

### 3.1 Windows 窗口系统映射 ≈8.1MB（不可归因给 Agave）

`mapped[7]` 是固定约 8.1MB 的 `MEM_MAPPED RW` 区域（1920×1080×4+4KB，`K32GetMappedFileName`
返回 err=1006，容量与窗口大小无关）。用最小 WinForms 窗口进程对照，任意 GUI 窗口进程都会出现
约 8.3MB 的 `MEM_MAPPED RW`（`size=8298496 prot=4`）。`AGB_NO_DWM=1` 不影响它。
结论：这是 Windows/窗口系统级映射，不是 DIB、不是 Agave 分配、不是 DWM 开关能去掉的项。

### 3.2 AgaveWebView DIB ≈6.8MB（内容显示必需）

`CreateDIBSection` 的 bits 实测为 `MEM_PRIVATE`；Argus 视图 1875×950×4 = 6.80MB，`memapp_none`
1500×875×4 = 5.01MB，对应 `AGB_MEM_HEAPS` 中的单个大块（`AgaveWebView.c` 去掉 mirror DIB 之前是双份）。
结论：单视图 DIB 像素缓冲是当前渲染路径的必需内存；除非改成共享段/外部合成，否则不应作为泄漏处理。

### 3.3 Native heap：busy ≈23.5MB（max 24.9MB）

- `memheap` 首次 3s 样例：`busy=18.69MB / 59105 blocks`，free/metadata 约 5–6MB；块大小头部：
  112B×4554≈0.49MB、48B×8623≈0.39MB、1024B×340≈0.33MB、56B×6194≈0.33MB、
  128B×2271≈0.28MB、32B×8216≈0.25MB、256B×936≈0.23MB 等。
- `mtrace`（不自动 patch 时）live ≈11.1MB @2s → 12.2MB @5s → 12.5MB @11s，约 51k blocks；
  顶部 live 站点（符号名以当前二进制为准，偏移会随重建变化）：
  - `gfx::font_adapter_impl::load_kerning_pairs` ≈1.0MB / 8 blocks
  - `picasso::pod_allocator<gfx::cell>` ≈0.83MB / 13 blocks
  - `picasso::pod_allocator<unsigned char>` ≈0.77MB / 50–55 blocks
  - `gfx::font_adapter_impl::font_adapter_impl` ≈0.58MB / 18 blocks
  - `antjsb esm_create_module` ≈0.53MB / 3 blocks
  - `WebCore::StringImpl::adopt` ≈0.44MB / 230 blocks
  - Ant `shape_add_key` ≈0.41MB + 0.32MB、`shape_add_tr` ≈0.29MB / 2691 blocks
  - `js_obj_ensure_prop_capacity` ≈0.28MB / 4492 blocks、`newUCharVector` ≈0.27MB / 2285 blocks
  - `DeprecatedValueList<CSSProperty>::append` ≈0.23MB / 4219 blocks、`RenderArena::allocate` ≈0.34MB / 1702
  - `GlyphPageTreeNode::initializePage` ≈0.31MB / 78 blocks、`ps_canvas_create` ≈0.28MB / 6 blocks
  - 尾部约 1000 个 <20KB 站点合计约 2MB。
- **Argus 专属未跟踪 heap ≈6.5MB**：`memapp_none` / `navsmall` / `navmemapp` 的未跟踪 busy 都只有
  约 0.5MB，只有 Argus 出现 6.5MB。顶部块：
  - 1.72MB 与 1.31MB 两个全零开头的块（指针成对出现，指向 0x1cc87... 附近地址）；
  - 434KB（头 `7f000000 80210000`）、2×104.6KB、97.5KB、91.3KB、65.5KB、56.8KB 等。
  - 已排除：不是 CRT `malloc/calloc/realloc`；`argus.node` 的 `HeapAlloc` 已被轮询 patch
    （`AGB_MALLOC_TRACE` + `tracePatchNewAppModules`），但这两个大块依然未被跟踪。下一轮用
    `utop q1 module` 输出确认它们属于哪个模块/静态数据；若确认是 `argus.node` 运行时数据，
    应记录为应用自身成本，而不是 Agave 泄漏。
- 备注：`AGB_HEAP_TRIM=1` 与 `HeapCompact` 实测没有明显释放效果。

### 3.4 JS cage ≈12–16MB

`AGB_MEM_STATS` 的 host `[ASTATS]` 与 view `[VSTATS]` 可看 runtime 内部分布。7s 左右一次样例：

- view `pools.string`：`used≈1.60MB / capacity≈3.30MB`（pooled used 1.17MB / cap 2.87MB，
  largeLive 0.43MB，largeReusable/Quarantine=0）。
- view `arena.committed≈2.59MB`：objects 1.585MB / live 5890、closures 0.807MB / live 3039、
  upvalues 0.131MB / live 1084、promise 0.065MB。
- view `alloc.total≈1.88MB`：objects 0.79、shapes 0.81、arrays 0.065、exotic 0.052、overflow 0.072、
  extraSlots 0.094；`external≈0.131MB`、`intern≈0.113MB`。
- `codeUnits` 基线（`ANT_CODE_UNITS_TRACE=1`）：view 持有 6 个单元，`held≈2.49MB`：
  最大 `1,654,784B / 88 blocks / 521 funcs`（pins=1）、`622,592B / 30 blocks / 285 funcs`（immortal=1）、
  `212,992B / 11 blocks / 106 funcs`，另有 49KB、32KB 小单元；额外小单元来自 eval 且会被 GC 清掉。
- host runtime 约 2.5–3MB（strings cap≈1MB、alloc 0.64MB、arena 0.33MB、external 0.52MB、
  codeUnits 仅 17KB）。

注意事项：

- `AGB_MEM_STATS=1` 每次轮询都会执行 view 端 eval 统计脚本，**每次新增约 2–4 个 code unit**；
  开 `AGB_MEM_STATS_INTERVAL_MS=1000` 测 cage/PRIV 会污染数据。干净内存测量不要开它。
- 不开 `AGB_MEM_STATS` 时，Argus 的 `privateInCage` 仍从 3s 约 11.4–12MB 持续增长到 21s 约
  15.8MB（约 0.25–0.65MB/s），heap 同期 23.5→24.9MB；没有稳态平台，说明 view 侧字符串/对象/GC
  水位还在上涨，是当前最确定的持续增长来源。
- `gc_strings_sweep` 的 `keep_budget=gc_pool_major_threshold(js)` 会把释放的 string pool blocks
  保留在池里（capacity 3.3MB vs used 1.6MB），`large_string_reusable_budget` 最小 4MB 尚未改。
  这是 cage 侧优先验证的优化点：降低 keep budget / 释放空 block 后要看 cage 是否真正 decommit、
  以及重分配/CPU 影响。

### 3.5 MIR JIT heap ≈4MB（两个 runtime）

`privateOutside` 中 `<64K` 区域约 223–239 个、合计 3.6–3.8MB，基本是 16KB 的 MIR
`JIT_HEAP_CHUNK_SIZE` 块。`ANT_JIT_TRACE=1` 样例末态：

- `jit_heap_release`：`empty=76 (1216KB)`、`avail=35 (live=1896, 560KB)`、`full=37 (live=3033, 592KB)`、
  `maps=24 (reserved 2820KB, committed 940KB)`；`keep_module` 仅 10 次且 data 很小。
- 稳态约每个 runtime 1.15MB chunks（4929 个 live block）+ 0.94MB large maps committed，两个 runtime
  合计约 4MB。原因推测：MIR context 保留大量 live metadata；`ctx/ctx_hot` 只释放当前 ctx gen；
  `jit_release_gen_scratch` 在 `MIR_remove_module` 之前调用；16KB chunk 内少量 live 数据会 pin 住整个 chunk。
- 修复记录（2026-12-25）：`5dde9e752` 编译后删除 MIR module 时，simplify 生成的 `.lc*` 字符串/浮点常量
  仍被生成代码直接引用 `u.data->u.els`，该内存随 `MIR_remove_module` 释放导致 Argus 约 10s 后 JIT 死循环。
  已改为 codegen 在 `item->addr != NULL` 时优先使用保留的 section 地址（`vendor/mir/mir-gen*.c`）；
  Argus 默认开启 JIT 连续 60s 稳定（`ws≈91MB`、`cpu≈10s`、0 次 `unresponsive`）。诊断开关：
  `ANT_JIT_OFF`、`ANT_JIT_KEEP_MOD`、`ANT_JIT_NO_HEAP_RELEASE`、`AGB_JIT_DEBUG`。

### 3.6 stack 与 other

- VM stack/frames 早期每 runtime 预提交约 1.6MB（984KB stack + 大 frame 数组）；Ant 侧已改为
  按需提交（初始 8192 slots / 128 frames，`stack_limit`/`frames_limit` 保留原上限），Agave 侧同步
  antjsb 后实测 ASTATS `vm.stackSize=8192 maxFrames=128`，Argus private 由约 69.4MB 降到约 63.8MB
  （约省 3.2MB）。
- `privateOutside other ≈13MB` 中，除 DIB 6.8MB、JIT ≈4MB 外，其余为栈/映射/运行时零散区域；
  `mapped` 总计约 38.5MB（rw 8.2MB），不要与 private commit 混算。

## 4. 诊断开关与坑

开关、脚本参数、输出位置和通用坑统一登记在
[dev-debugging.md](dev-debugging.md) §3「app_host 内存诊断」；测量脚本为
[tools/measure_app_memory.ps1](../tools/measure_app_memory.ps1)。复测基线时记住：

- **干净 PRIV/WS**：只开 `AGB_MEM_MAP=1`（脚本默认），不要同时开 `AGB_MEM_STATS`；后者轮询会执行
  view eval，每次新增约 2–4 个 code unit，污染 cage。
- **mtrace 只用于归因**：`AGB_MALLOC_TRACE` 的指针表自身 16MB，且需配 `AGB_MALLOC_TRACE_NOSYM=1`
  避免 dbghelp PDB 符号把 PRIV 虚高到 160MB+（曾误报 168.88MB）；站点偏移随二进制重建变化。
- `AGB_DROP_VIEW_EVAL=1` 旧对照：private 70.0→56.7MB（view eval/DOM/JS 动态部分约 13MB）。
- `argus.node` 的动态 IAT patch 已覆盖 `malloc/free/HeapAlloc/...`，但 6.5MB 未跟踪块仍存在，
  不能仅凭“已 patch”直接归因。
- **view/host 两个 runtime**：每个 view 有独立 Ant runtime，host 也有一个；不要把它们合并统计成
  一个实例。

## 5. 后续处理顺序（按收益/确定性）

1. **定位 Argus 专属 6.5MB 未跟踪 heap**：用 `utop q1 module` / 全模块 IAT 或 `RtlAllocateHeap`
   采集确认归属；如果是 Agave/引擎缓存则去重或释放，如果是 `argus.node` 内部表则记录为应用成本。
2. **cage 字符串池 / arena / codeUnits（目标省 3–5MB）**：
   - 降低 `gc_strings_sweep` keep budget，释放空 block，验证 cage 是否真 decommit；
   - 检查 622KB immortal code unit 能否去掉/共享，`SV_CODE_SPARE_MAX` 从 64 已降到 8；
   - 观察 Argus 每秒更新时 string pool/arena 为何持续上涨（GC epoch/触发阈值）。
3. **MIR JIT（目标省 1–2MB）**：释放 `ctx` 与 `ctx_hot` 两个 generation、调整
   `jit_release_gen_scratch` 与 `MIR_remove_module` 顺序、回收 empty chunk / 未用 large map。
4. **native heap（目标省 2–4MB）**：压缩字体 kerning/font_adapter 常驻、picasso allocator 复用池、
   Ant shape/prop 容量策略；先确认真实收益再改，不能只看单个 top 站点。
5. 完成以上后预计 Argus private 从 63.8MB 降到约 **50MB 左右**；要显著低于 50MB，需要进一步处理
   runtime 结构（共享/减少引擎实例或字体/渲染缓存基础内存），单纯零散分配优化不够。

## 6. 未完成/待复查

- 已提交：single DIB、Silver VM 栈/帧按需提交、池/JIT 缩小、内存诊断插桩和测量脚本；
  **cage/JIT/native heap 的下一步行为优化尚未落地**。四套回归（`memapp_none`/`navsmall`/`navmemapp`/Argus）
  需重跑，`navmemapp` 早前 +1.1MB 回退未复查。`tools/measure_app_memory.ps1` 已自测
  `memapp_none`/`argus` 启动、日志摘取和 mtrace/heap/untracked 输出。
- Silver VM 按需提交需回归确认异常/深递归路径行为不回归。
- 6.5MB 未跟踪块尚未确认分配模块；`argus.node` 的两个大表是优先怀疑对象。
- `AGB_MEM_STATS` 高频轮询的 code unit 污染已确认，后续 cage 增长测量必须用低频率或独立快照。

相关文档：[plan-argus-app.md](plan-argus-app.md)、[dev-debugging.md](dev-debugging.md)、
[arch-status.md](arch-status.md)、[design-render-backend.md](design-render-backend.md)；
测量脚本 [tools/measure_app_memory.ps1](../tools/measure_app_memory.ps1)。