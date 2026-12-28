# 各 exe 命令行参考（当前实现）

> 状态：**当前态，最后核对 2026-12-26**。以 `examples/*/main.c` 的参数解析为准；产物在
> `build-zig-native\`。参数解析错误的详细语义、日志与环境变量全表仍以
> [dev-debugging.md](dev-debugging.md) 为准，本文只做按 exe 归口的速查表。
>
> 通用约定：位置参数 URL 走地址栏同一套 `normalizeUrl`（本地路径自动变 `file://`）；
> 开关名大小写敏感；路径相对当前工作目录（除非写明「exe 旁」）。

## 1. agave_shell.exe —— 浏览器壳 + 无头探针

### 1.1 GUI / 单实例

| 参数 | 说明 |
|---|---|
| `[url]` | 启动地址；省略则恢复上次会话或开新标签页 |
| `--backend local\|process`（也接受 `--backend=process`） | 引擎位置：`local`（默认，本进程）或 `process`（每 view 一个同目录 `agave_render_host.exe`）。`--probe` 同样适用 |
| `--userdata <dir>` | 本次运行的 profile 根（cookie/localStorage/缓存/会话）；等价于设置 `AGB_USERDATA` |
| `--new-tab [url]` | 已有壳在跑时：在最近活跃窗口加 tab（裸 URL 默认就是这个行为），然后本进程退出 |
| `--new-window [url]` | 已有壳在跑时：在**同一进程**里开新窗口 |
| `--help` / `-h` | 打印 `probeUsage()` 用法文本到 stderr |

单实例模型：一个 profile 根只允许一个壳；重复启动会把 URL 交给已有壳。想并行两个实例，给不同的 `--userdata`。
`--probe` 不参与这把锁。

### 1.2 无头探针 `--probe <url>`

基础与脚本：

| 参数 | 说明 |
|---|---|
| `--probe <url>` | 进入无头模式（不建浏览器窗口/工具栏/会话） |
| `--eval <js>` | 加载完成后执行；脚本可调 `probeExit(result)` 立刻退出。缺省打印 `outerHTML`。与 `--eval-file` 同时出现时后者被覆盖（最后一个生效） |
| `--eval-file <path>` | 从文件读脚本（含引号/反斜杠的 JS 建议走这条，整文件读入无 4KB/8KB 截断） |
| `--eval-retry` | eval 因 `document replaced by a navigation` 被丢弃时，等新文档提交后重试（最多 8 次，间隔 600 ms） |
| `--eval-before-nav <js>` | 首次导航前 eval（此时无页面，应报 dropped） |
| `--eval-early <js>` | `navigate()` 刚返回立即 eval（文档切换在途） |
| `--pre-eval <js>` | 在 `--keys` 之前跑一次短脚本（如聚焦输入框） |
| `--inject <name\|path>` | 在 `--eval` 前注入脚本：`inspector` / `vconsole` 解析到 exe 旁，其余按文件路径（先 exe 旁再 cwd） |

时序与生命周期：

| 参数 | 说明 |
|---|---|
| `--wait <ms>` | `load` 完成后到 eval 的等待，默认 3000 |
| `--wait-dcl` | 改为在 `DOMContentLoaded` 后等 `--wait`（未显式给 `--wait` 时按 0） |
| `--settle <ms>` | eval 脚本返回后的等待，默认 1000（慢脚本仍允许跑完；从脚本返回起计时） |
| `--timeout <ms>` | 从启动起的硬上限，默认 60000 |
| `--reload <n>` | eval → reload → 等新文档就绪 → 再 eval，共 n+1 轮 |
| `--reload-every <ms>` | 每 N ms 重复触发 Reload（即使上次加载未完）；未给 `--reload-count` 时默认 10 次 |
| `--reload-count <n>` | 配合 `--reload-every` 的刷新次数 |
| `--nav-after <ms>` + `--nav-url <url>` | 启动 N ms 后（页面仍忙时）导航到指定 URL |
| `--interrupt-after <ms>` | 启动 N ms 后中断页面脚本（走与 Reload 相同的中断路径） |
| `--hide-after <ms>` / `--show-after <ms>` | 不切 GUI tab 模拟 Page Visibility 变化（`document.hidden` + `visibilitychange`） |
| `--offline` | 模块 fetch 只读缓存（先在线暖缓存）；等价于 `AGB_OFFLINE=1` |
| `--userdata <dir>` | 探针 profile 根，默认 `%LOCALAPPDATA%\Agave\probe` |

视口与缩放：

| 参数 | 说明 |
|---|---|
| `--resize <WxH>` | 页面 settle 后改控件尺寸，等 400 ms 再 eval |
| `--zoom <10..500>` | 页面缩放百分比，默认 100 |
| `--device-scale <100..500>` | 显示 DPI 百分比（100 = 96 DPI）；与 `--zoom` 相乘 |

输入模拟（均在 `--eval` 之前生效）：

| 参数 | 说明 |
|---|---|
| `--click <x,y>` | 真实左键点击（CSS 像素）；可重复 |
| `--right-click <x,y>` | 真实右键点击；stderr/stdout 打 `[ctx] menu …`；可重复 |
| `--shift-click <x,y>` | 按住 Shift 点击（扩展选区）；可重复 |
| `--move <x,y>` | 真实鼠标移动 + `WM_SETCURSOR`，在 `--click`/`--eval` 之前；可重复 |
| `--drag <x1,y1,x2,y2>` | 按下→移动→抬起（拖选/拖拽）；可重复 |
| `--keys <text>` | 走真实键盘链路输入；`{backspace} {enter} {tab} {left} {right} {up} {down} {home} {end} {delete} {esc}` 表示功能键 |
| `--ime <text>` | 按输入法路径发 `WM_IME_CHAR`（含代理对），不产生 keydown |
| `--mod ctrl\|shift\|alt` | 给后续 `--click`/`--drag`/`--keys` 持有修饰键；可组合（`ctrl+shift`） |
| `--editor <name>` | 通过控件 API 执行 Editor 命令（`Copy`、`SelectAll`、`Cut`、`Paste` 等） |

截图：

| 参数 | 说明 |
|---|---|
| `--shot <path.png\|.bmp>` | 无头抓控件 mirror 缓冲；扩展名决定格式，其它扩展名报错。与 `--eval` 同用时等脚本和 `--settle` 后抓帧。**写到构建目录**（`%TEMP%`/`debug/` 可能静默失败） |
| `--shot-rect <x,y,w,h>` | 按 CSS 像素矩形裁剪（原点视口左上角）；文件按 `zoom × deviceScale` 放大 |

### 1.3 离屏 chrome 校验 `--ui-shot <path>`

不建窗口、不启引擎、不读 profile；全部断言通过才返回 0（`UI_SHOT PASS`）。

| 参数 | 说明 |
|---|---|
| `--ui-shot <path.png\|.bmp>` | 离屏渲染浏览器 chrome 并跑布局/命中/像素断言 |
| `--ui-theme light\|dark\|auto` | chrome 主题 |
| `--ui-dpi <72..288>` | DPI |
| `--ui-size <WxH>` | 设备像素尺寸，要求 W≥480、H≥360 |
| `--ui-menu` | 画并断言自绘应用菜单（含 Bookmarks 子菜单） |
| `--ui-focus` | 地址胶囊聚焦态（焦点环/填充断言） |

### 1.4 探针退出码

| 码 | 含义 |
|---|---|
| 0 | OK（`probeExit` 跑到） |
| 1 | usage（参数错，含 `--probe` 缺 URL） |
| 2 | 超时：页面从未加载完成 |
| 3 | 超时：加载完成但没调 `probeExit` |
| 4 | 没调 `probeExit`（eval 抛错或重页面） |
| 5 | 加载错误 |
| 6 | 空文档（`body` 无子节点） |

### 1.5 常用环境变量（全表见 dev-debugging.md §3）

`AGB_VIEW_BACKEND=local|process`（命令行优先）、`AGB_USERDATA`、`AGB_PROBE_SHOW=1`（显示隐藏窗口）、
`AGB_SHELL_THEME=light|dark|auto`、`AGB_SHELL_HIDDEN=1`、`AGB_SHELL_FIND=1`、`AGB_SHELL_OPS=mock`、
`AGB_INSPECTOR=<path>`、`AGB_RENDER_LOG=1`、`AGB_RENDER_CRASH_MS=<ms>`、`AGB_RENDER_CRASH_AV=<ms>`、
`AGB_RENDER_TAG=<token>`、`AGB_PROBE_CRASH_PAGE=<path>`、`AGB_PROBE_CRASH_EVAL=1`、`AGB_PROBE_RESPAWN=1`、
`AGB_IPC_STATS=1`、`AGB_IPC_STALE_EPOCH=1`、`AGB_DIAG_DIR`、`AGB_CLIPBOARD_FILE`。

## 2. agave_app.exe —— 通用应用宿主（默认 GUI 窗口；发布时使用应用名）

```text
agave_app.exe [appDir] [--console]
```

| 参数 / 行为 | 说明 |
|---|---|
| `[appDir]` | 应用目录。优先读 `app.manifest.json`（原生 `host.*` API，见 [dev-app-host-new-app.md](dev-app-host-new-app.md)）；没有 manifest 时按 `package.json` 走旧 Electron 兼容路径。以 `-` 开头的参数被忽略；第一个非 `-` 参数生效 |
| `--console` | 调试专用：默认是 Windows GUI 子系统，不弹控制台；加此开关才附加父控制台（无父控制台则新开控制台窗口），把宿主日志镜像到 stderr（UTF-8）。不进入 `host.app.args` |
| 无参数 | 先在 exe 旁找 `resources\app`、`resource\app`、`app`（含 `app.manifest.json` 或 `package.json`），再在 cwd 下按同样顺序找；都没有则报错退出 1 |
| 运行资源 | 从 `<exeDir>\agave\`（organized dist，存在即权威）或 exe 旁取；必须存在 `prelude.js`、`polyfills.js`、`app_runtime\` 运行时脚本，缺失报错退出 1 |
| 新式日志 / 数据 | 默认根 `%LOCALAPPDATA%\<appId>\`（`data/cache/logs/temp/resources`），宿主日志 `<logs>\host.log`；`AGAVE_HOST_PATHS_ROOT` 可覆盖根（开发/测试）；不自动迁移旧 `AgaveApps` 目录 |
| 旧式日志 | `%TEMP%\agave_app.log`（打不开则 exe 旁 `agave_app.log`） |
| 测试环境变量 | `AGAVE_HOST_TEST_API=1` 注入 `host.__test`；`AGAVE_APP_NO_DIALOG=1` 禁止错误弹窗；`AGAVE_HOST_TEST_REPORT` 指定夹具报告路径 |

除第一个非 `-` 参数和宿主级 `--console` 外，其余参数保存在 `host.app.args`（新式）或旧 `process.argv`；应用不要依赖 exe 内置开关。发布时把 `agave_app.exe` 复制/重命名为应用自己选择的 exe 名（不要求固定命名）；通用宿主名不应作为终端用户入口。

## 3. agave_view_host.exe —— 无窗口内存渲染宿主

```text
agave_view_host.exe <url> [out.bmp] [--eval script] [--click x y] [--click2 x y]
                    [--type text] [--keys keys] [--enter] [--repaint]
                    [--wheel n] [--wheelup n]
```

- 视口固定 800×600 内存 BGRA；结果经 `document.title` 回传到 stdout 的 `title :` 行；默认输出 `agave_view.bmp`。
- 选项从第 3 个参数起解析（前两个位置参数是 `<url>`、`[out.bmp]`）。

| 参数 | 说明 |
|---|---|
| `--eval script` | 注入脚本 |
| `--click x y` / `--click2 x y` | 左键点击（两组坐标，可各点一次） |
| `--type text` | `macross_view_input_text` 输入文本 |
| `--keys keys` | 走真实键盘事件链路逐字符发送 |
| `--enter` | 页面 settle 后发送回车 |
| `--repaint` | 强制整幅重绘一次 |
| `--wheel n` / `--wheelup n` | 文档向下/向上滚轮 n 次 |

环境变量（`examples/view_host/main.cpp` 文件头 + dev-debugging.md §3）：

| 变量 | 默认 | 用途 |
|---|---|---|
| `AGB_MAX_FRAMES` | 800 | settle 循环帧预算 |
| `AGB_IDLE_FRAMES` | 60 | 加载 100% 后连续无重绘帧数判定 settled；0 关闭 idle 提前退出 |
| `AGB_WAIT_MS` | — | 最多继续泵多少 ms（远端页面用） |
| `AGB_FRAME_LOG` | — | 打印超过 100 ms 的帧 |
| `AGB_USERDATA` | `%LOCALAPPDATA%\Agave\view-host` | profile 根 |

## 4. agave_render_host.exe —— process 后端渲染器

```text
agave_render_host.exe --ipc <共享段名> [--view-id <n>] [--crash-after <ms>] [--crash-av <ms>]
```

通常由 `agave_shell --backend process` 自动拉起，不需要手动调用。

| 参数 | 说明 |
|---|---|
| `--ipc <name>` | 必填；控件创建的命名共享段名。缺失退出 2，打不开/魔数或版本不符退出 3 |
| `--view-id <n>` | 宿主 view id（诊断/事件归属） |
| `--crash-after <ms>` | 启动后 N ms 正常退出（测试渲染器死亡检测） |
| `--crash-av <ms>` | 启动后 N ms 伪造访问违例（测试崩溃报告） |
| `--owner <pid>` / `--tag <token>` | 控件追加，仅用于诊断/测试识别；renderer 不解析 |

环境变量：`AGB_RENDER_LOG=1`（命令/事件跟踪写到 exe 旁 `agave_render_host.log`）、
`AGB_IPC_STALE_EPOCH=1`（测试钩子：把收到的每条命令当过期）、`AGB_RENDER_CRASH_AV`（控件侧转成 `--crash-av`）。

## 5. agave_multiview_probe.exe —— 多 view 并行验收探针

```text
agave_multiview_probe.exe --backend local|process [--interrupt-test] [--destroy-test]
                           [--url-a <a>] [--url-b <b>] [--no-block]
                           [--allow-blocked] [--pong-wait <ms>]
```

输出 `pong_ms=<n>`（B 的命令延迟）、`alive_ms=<n>`（`--interrupt-test` 下 A 被中断后恢复延迟）、
`destroy_ms=<n>`（`--destroy-test` 下销毁 A 的耗时）。

| 参数 | 默认 | 说明 |
|---|---|---|
| `--backend local\|process` | `local` | 用 CRT `putenv` 设 `AGB_VIEW_BACKEND` |
| `--url-a <a>` | `tools/pages/blank.html` | view A（随后被注入死循环） |
| `--url-b <b>` | `tools/pages/cap_typing.html` | view B（测响应） |
| `--interrupt-test` | 关 | `agave_webview_interrupt(A)` 后量 A 恢复延迟 |
| `--no-block` | 关 | 不向 A 注入 `while(true)` |
| `--allow-blocked` | 关 | B 无响应时允许输出 `blocked=1` 并返回 0（local 基线用） |
| `--pong-wait <ms>` | 6000 | 等 B 回答的上限 |
| `--destroy-test` | 关 | 量 `agave_webview_destroy(A)` 的耗时 |

## 6. agave.exe —— 任务栏启动器（CMake 目标 `agave_launcher`）

- 不解析自己的参数：把命令行其余部分原样转发给同目录的 `agave_shell.exe`，并在前面加上
  `--backend process`；同目录没有 `agave_render_host.exe` 时退回 `--backend local`。
- 找不到 `agave_shell.exe` 时弹窗报错退出 1；正常启动后启动器自身退出。
- 环境变量 `AGAVE_LAUNCHER_WAIT=1`：等待壳退出并返回其退出码（`run_shell_launcher_tests.ps1` 用）。

## 7. 辅助诊断工具

| 程序 | 命令行 | 用途 |
|---|---|---|
| `agave_eval_probe.exe` | `<url> [script] [shell]` | 验证 `eval()` 能否穿过控件 API 到达页面；`[script]` 缺省发 `PING` 并设标题；第三参含 `shell` 时模拟壳的初始化调用 |
| `net_probe_winhttp.exe` / `net_probe_curl.exe` | `[url]`（默认 `https://example.com/`） | 同一 GET 分别走 WinHTTP / 内置 curl，对比网络差异 |
| `agave_embed.exe` | `[leftUrl] [rightUrl]` | 双控件嵌入示例；默认左 `http://127.0.0.1:8899/css3.html`、右 `https://www.163.com` |
| `ant_pin_repro.exe` / `ant_realm_probe.exe` | 无命令行参数（源码 `tools/ant_pin_repro.c`、`tools/ant_realm_probe.c`） | ant 桥回归探针，由 `run_jit_loop_tests` / `run_realm_tests` 等套件驱动 |

## 8. 相关文档

- 探针语义、日志、环境变量全表：[dev-debugging.md](dev-debugging.md)
- 构建产物、运行拓扑、`agave.bat` / `tools/agave.ps1`：[dev-build-and-run.md](dev-build-and-run.md)
- `--ui-shot` 断言清单：[design-shell-ui.md](design-shell-ui.md) §7
- 单实例接力协议：[design-shell-singleton.md](design-shell-singleton.md)
- `agave_app` 运行时：[plan-argus-app.md](plan-argus-app.md)