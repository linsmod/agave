# 计划：直播 / RTSP 媒体支持（HTMLMediaElement live source）

> 最后核对：2026-12-28。状态：**live/RTSP（含有限时长 RTSP 回放）媒体语义已落地，直播回归套件 23 项通过**。
> 相关现状：[arch-media.md](arch-media.md)。本文只写直播流补进 agave 媒体栈的通用部分，
> 不涉及任何摄像机/厂商业务词。

## 1. 目标与非目标

**目标**：`<video>` 能把 `rtsp://` / `rtsps://` 当作**直播源**播放，语义是通用的“无限长、不可 seek 的实时媒体流”：

- `probe` 走 ffprobe（RTSP over TCP），元数据只有宽高/编码，`duration = 0`（未知）。
- `MediaPipeline` 有 live 模式：
  - 直接让 ffmpeg 打开流地址，不落本地缓存、不走 `MediaDownloader`；
  - 视频帧到达即发布（不按 25fps 文件帧号节流），画面在 30Hz 帧循环里取最新帧；
  - 不响应 `seek`（`currentTime = x` 对 live 无效），不因 `duration` 触发 `ended`；
  - 解码进程意外退出（对端断开/网络错误）时，元素进入错误态并派发 `error`（`MEDIA_ERR_NETWORK`），
    保留 `src`，页面重新 `load()` / 重设 `src` 即重新探测、重新拉流（重连策略归页面）。
- 非 RTSP 的文件 / HTTP(S) 渐进播放行为保持不变。

**非目标**（留在应用或后续工作）：

- 自动重连、退避、码流切换、录像段拼接/时间轴（应用策略）；
- HLS/MSE/WebRTC、硬解、零拷贝；多路并发性能调优；
- 摄像机私有协议/URL 生成/鉴权参数（SADP、ISAPI 等）。

## 2. 归属边界（与应用的约定）

| 能力 | 归属 |
|---|---|
| `rtsp://` 探测、ffprobe 进程超时、live 管线、`error`/`stalled` 等中性事件 | **agave 媒体层**（`MediaDecoder` / `MediaPipeline` / `HTMLMediaElement`） |
| ffmpeg/ffprobe 查找、应用目录随包分发 | **agave / app_host 通用**（后续：应用目录搜索顺序） |
| SADP、ISAPI XML、RTSP URL 拼接与验证码、录像段时间、切段、重连、界面 | **应用**（LanPreview PC 端） |

## 3. 现状基线（2026-12-28，改动前）

- `ffprobe` 已能探测 `rtsp://`（落到外部 worker），`info.ok` 为真（宽高/有视频），`duration` 为 0；
- `MediaPipeline::start()` 能起 ffmpeg 直接读 URL，但：
  - 视频参数固定 `fps=25,scale=WxH`，帧发布按 `seekBase + frameIndex/25` 等时钟，直播会被当成文件；
  - `seek()` 会给 ffmpeg 传 `-ss`，对 RTSP 无意义且会重启解码；
  - 解码进程退出被当成静默 EOF：线程退出后元素仍按墙钟走、定格最后一帧，不派发 `error`；
  - `runProbe`/`runTool` 没有进程超时，地址不可达时一直挂起探测；
  - 未显式对 RTSP 固定 TCP 传输（UDP 在防火墙/NAT 下易失败）。

## 4. 设计要点

1. `MediaDecoder::isLiveURL(url)`：识别 `rtsp://`、`rtsps://`；`MediaInfo` 增加 `live` 字段。
2. `MediaDecoder::probe`：live URL 跳过本地头解析与下载器，直接 ffprobe；
   `runProbe` 对 live URL 加 `-rtsp_transport tcp`；`runTool` 加通用超时（15s，超时杀进程并按失败处理）。
3. `MediaPipeline`：
   - `create(..., bool live, ...)`；live 时 `m_localPath` 为空、`m_streaming = false`、`m_duration = 0`；
   - 启动解码参数：`-rtsp_transport tcp` 在 `-i` 前；live 不带 `-ss`；视频滤镜 live 只 `scale=WxH`（不带 `fps=25`）；
   - `Impl` 增加 `decoderExited`：live 下解码线程读到 EOF 且未 stop 时置位；元素 tick 检测到后停管线、
     置 `error.code = 2 (MEDIA_ERR_NETWORK)`、`readyState = HAVE_NOTHING`、派发 `error`；
   - live 视频线程发布帧不做时钟等待，`frameStamp = currentTime()`；`seek()` / `setRate()` 对 live 为 no-op；`ended()` 恒 false。
4. `HTMLMediaElement`：`startPipeline` 传 `live`；live 时忽略 `currentTime` 赋值与启动时的补 seek；tick 处理 live 解码退出。
5. `canPlayType` 不新增非标准类型；页面直接给 `<video src="rtsp://...">` 即可。
6. **有限时长 RTSP 流（录像回放）**：页面可设置通用提示属性 `video.streamMode = "auto" | "live" | "finite"`（默认 `auto`）。
   - 仅当源为 RTSP（`live=true`）且 `streamMode="finite"` 时启用；
   - ffmpeg 走 RTSP over TCP，视频滤镜恢复 `fps=rate,scale=WxH`，视频线程按 `seekBase + frameIndex/rate` 节流，
     `frameStamp` 同位置；时钟随帧推进，`pause()` / `play()` 正常冻结与恢复；
   - 解码进程读到 EOF（录像段播放完毕或对端关流）置 `streamEnded()`，`HTMLMediaElement` tick 把它转为正常结束：
     `paused=1`、`ended=1`、保留 `src` 与 `readyState`、派发 `timeupdate` + `ended`，不置 `error`；
   - 仍不可 `currentTime` seek（回放定位由应用重写 URL 的 `starttime` 后重设 `src` 完成）；`streamMode` 不把任何厂商 URL 规则写进 agave。

## 5. 验收与回归

- 新夹具：`tools/rtsp_test_server.py`（纯 Python + ffmpeg 抽 H264 Annex-B，RTSP over TCP interleaved，
  支持多客户端、可定时断链），不依赖真实摄像机。
- 新套件：`tools/run_media_live_tests.ps1`（无 ffmpeg 或缺 python 时 skip）：
  1. 元数据：`real=1`、`dur=0`、`dim=640x360`、`err=null`；
  2. 实时出帧与时钟：`currentTime` 按墙钟前进，调试日志出现 `frameValid=1`；
  3. 暂停冻结、恢复继续；
  4. `currentTime = x` 被忽略，不触发重连/跳变；
  5. 对端断链：`error` 派发且 `error.code=2`，`ended=0`；
  6. 重新 `load()+play()` 后恢复播放并重新出帧；
  7. `streamMode="finite"`：时钟按帧率推进、暂停冻结/恢复继续、数据未断时不 `ended`/不 `error`；
     对端关流（解码器 EOF）派发 `ended`（`ended=1 paused=1 err=null src` 保留）而非 `error`，调试日志 `finite stream ended`。
     新增脚本 `tools/pages/cap_media_finite_state.js` / `cap_media_finite_end.js`，合计 23 项。
- 回归：`run_media_tests.ps1` 通过。`run_media_real_tests.ps1 -SkipRemote -SkipPixels` 有 6 项**既有**断言过期
  （`real=true` vs 期望 `real=1`，来自历史 WebIDL 布尔改动，与本次 live 改动无关，未改这些测试）。

## 6. 进度

| 步骤 | 状态 | 备注 |
|---|---|---|
| 文档与边界落项目（agave + hikLanPreview） | 完成 | 本文 + `hikLanPreview/docs/plan-pc-app-host.md` |
| RTSP 测试服务器夹具 | 完成 | `tools/rtsp_test_server.py`（`--close-after` 模拟断链、`--verbose` 日志、关键帧补 SPS/PPS） |
| 媒体层 live 语义实现 | 完成 | `MediaDecoder` / `MediaPipeline` / `HTMLMediaElement`；另加 `AGB_FFMPEG_LOG` 调试重定向、live 读帧 64KB 分块 |
| 直播回归套件 | 完成 | `tools/run_media_live_tests.ps1`：状态/断链/重连 16 项 PASS（`MEDIA-LIVE=PASS`） |
| 文档现状同步（arch-media / dev-tests） | 完成 | 已补 live 语义、`rtsp_test_server.py`、`run_media_live_tests.ps1` 说明 |
| 有限时长 RTSP（`streamMode="finite"`） | 完成 | `MediaPipeline` 增 `m_finite`/`streamEnded()`、按帧率节流与 `fps=` 滤镜；`HTMLMediaElement` 增 `streamMode` 属性与自然 `ended`；`AntRuntime` 暴露 `streamMode`；回归 23 项 PASS |