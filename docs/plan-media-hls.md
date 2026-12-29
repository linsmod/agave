# 计划：HLS / M3U8 媒体支持（`<video>` 原生 HLS）

> 最后核对：2026-12-28。状态：**计划中，未实现**。
> 相关现状：[arch-media.md](arch-media.md)；相邻能力：[plan-media-live.md](plan-media-live.md)。
> 范围：agave 媒体层的通用 HLS 播放能力，不写入任何应用/站点/厂商业务词；应用侧选源、测速、播放器 UI 归应用。

## 1. 目标与非目标

**目标**：`<video>` / `<audio>` 能直接把 HLS 地址当作普通媒体源播放：

- `<video src="https://host/path/index.m3u8">`（以及本地 `.m3u8`）可用，页面不需要 MSE / hls.js。
- 支持 master playlist（`#EXT-X-STREAM-INF`）选择媒体 playlist。
- 支持 VOD（`#EXT-X-ENDLIST`）播放、时长/进度、seek、自然 `ended`。
- 支持 live/EVENT 滑动窗口 playlist 的持续拉取、追新段、stall/error 语义。
- 支持常见 TS 分片与 fMP4（`#EXT-X-MAP`）；AES-128 加密（`#EXT-X-KEY`）在首期范围内（key 由引擎取，ffmpeg 只读本地文件）。
- 支持主 playlist 的默认码率选择（VOD 取带宽最高且可解析的一路；不提供应用侧清晰度切换 API）。
- 继续遵守 `<video>` 的标准状态机/事件：`loadedmetadata`、`duration`、`currentTime`、`paused`、`ended`、`error`、`waiting`/`stalled`、`seeked`、`timeupdate` 等。

**非目标（留给应用或后续工作）**：

- 不实现 MSE（`MediaSource`）、WebMediaPlayer、EME/DRM、DASH、WebRTC。
- 不做 ABR/码率自适应切换、低延迟 LL-HLS（`EXT-X-PART`/预取提示）、独立音轨/字幕组切换（`#EXT-X-MEDIA` 的分离音频/字幕首期不做；遇到直接报不支持或回退默认源）。
- 不做 `EXT-X-BYTERANGE` 之外的特殊分段方式；`SAMPLE-AES`/FairPlay/Widevine 不解析，遇到给 `MEDIA_ERR_SRC_NOT_SUPPORTED`。
- 不把站点规则、鉴权 header 生成、选源/测速/播放器控制条写进引擎；请求头上下文只提供通用策略（见 §4）。
- 不为了兼容 hls.js 而补齐 MSE；应用应优先使用原生 HLS 路径。

## 2. 现状基线（2026-12-28）

- 媒体层：`src/webcore/platform/media/MediaDecoder.*`、`MediaDownloader.*`、`MediaPipeline.*`、`MediaMetadata.*`，DOM 侧 `HTMLMediaElement.*`。
- 本地文件与 HTTP(S) 渐进播放：引擎后台下载器（WinHTTP）把资源落到本地文件（`.part` 边下边播，完成后 `.complete`），ffmpeg/ffprobe 只读本地文件；原因是本进程树里 ffmpeg/ffprobe 子进程无法完成 TLS 握手（见 `arch-media.md` §7.1）。
- RTSP/RTSPS live（含有限时长回放 `streamMode="finite"`）已实现并回归（`plan-media-live.md`，23 项）。
- HLS 现状：`MediaMetadata` 只按扩展名识别 `m3u8 -> application/x-mpegURL`、`ts -> video/mp2t`；`HTMLMediaElement::canPlayType()` 对 HLS 返回 `"maybe"` 但实际播放不了（`arch-media.md` §5/§8）；`MediaDecoder::probe()` 会把 HTTP(S) url 当普通资源整段下载并尝试容器头解析，m3u8 文本无法解析出 duration/尺寸；`MediaPipeline` 对 live 只有 RTSP 直连 ffmpeg，对 HTTP 使用本地缓存文件。
- `canPlayType` 与真实能力的解耦约定保留：实现 HLS 后把 HLS 能力从“仅声明”改为真实探测/播放。

## 3. 分层与归属

```text
HTMLMediaElement
    │  src / play / pause / seek / currentTime / duration / ended / error
MediaDecoder / MediaPipeline
    │  识别 HLS，委托 HlsSession；非 HLS 走原文件/RTSP 路径
HlsSession（新增，platform/media/HlsSession.*）
    ├─ Playlist 解析（master/media、相对 URL 解析、EXTINF/MAP/KEY/ENDLIST）
    ├─ 网络抓取（引擎 HTTP，WinHTTP，非子进程 ffmpeg）
    ├─ 分片缓存与合成供 ffmpeg 读取的本地 playlist
    └─ 时间轴（VOD 时长/seek 映射、live 窗口推进）
ffmpeg 子进程（既有 MediaPipeline 读取本地合成 playlist / 本地分段）
```

归属边界：

| 能力 | 归属 |
|---|---|
| m3u8 识别、解析、变体选择、分片下载、AES-128 key 获取、时间轴、ffmpeg 本地播放、`<video>` 状态映射、错误/重试语义 | **agave 媒体层（HlsSession + MediaPipeline/HTMLMediaElement）** |
| 选源、测速、失败换源、播放列表 UI、清晰度选择 UI、业务鉴权/站点规则、首次打开行为 | **应用**（如 dyTest 电脑版） |
| MSE/hls.js 兼容、DRM、ABR | 不在本计划（见 §1 非目标） |

## 4. 设计要点

### 4.1 识别与探测

1. `MediaDecoder::probe()` 对 HTTP(S) 且 URL path 以 `.m3u8` 结尾，或响应 `Content-Type` 为 `application/vnd.apple.mpegurl`/`application/x-mpegURL` 的源，转入 HLS 探测路径（不再按普通文件整段下载解析容器头）。
2. 探测通过引擎 HTTP 获取 playlist 文本（限制大小，例如 1–2 MiB；UTF-8，去 BOM），确认首行/首个非空行为 `#EXTM3U`；失败返回 `ProbeFailed` / `MEDIA_ERR_SRC_NOT_SUPPORTED`。
3. `MediaInfo` 增加 HLS 语义：`hls=true`、`live`（无 `ENDLIST` 或 `PLAYLIST-TYPE:EVENT` 且未结束按 live 处理；有 `ENDLIST` 为 VOD）、`duration`（VOD 为各段 `EXTINF` 之和；live 与现有 RTSP live 一致按无限长/不可 seek 处理）、宽高优先取 master `RESOLUTION`，否则等首帧解码更新。
4. 本地 `.m3u8`（`file:`）允许播放，分片按相对路径解析且只允许在 playlist 所在目录内（拒绝 `..`/盘符/越界路径和重解析点逃逸）；远程 playlist 里的分片/key 只允许 `http(s)://`，拒绝 `file:`/本机路径。

### 4.2 Playlist 与时间轴

- 解析 master：`EXT-X-STREAM-INF` 的 `BANDWIDTH`/`AVERAGE-BANDWIDTH`/`RESOLUTION`/`CODECS` 与紧跟的 URI；默认选可解析的最高带宽变体（无带宽取第一个）；忽略 `EXT-X-MEDIA` 分离组，若变体无音频且存在独立音频组，首期报 `MEDIA_ERR_SRC_NOT_SUPPORTED`（后续再评）。
- 解析 media：`EXT-X-VERSION`、`TARGETDURATION`、`MEDIA-SEQUENCE`、`PLAYLIST-TYPE`、`EXTINF`（时长、title）、`DISCONTINUITY`、`EXT-X-ENDLIST`、`EXT-X-MAP`、`EXT-X-KEY`（`METHOD=NONE`/`AES-128`，IV、URI）、`EXT-X-BYTERANGE`（可选，先透传校验）。
- 所有相对 URI 统一相对 **最终 playlist URL**（master→media 后刷新 base）解析；支持重定向后的最终 URL；保留原始 URI 到本地缓存路径映射。
- VOD 时间轴：按段累计 `EXTINF` 建立 `segmentIndex ↔ startTime/endTime` 表；时长取总和；seek 先找目标段，再在段内用偏移交给 ffmpeg。
- live 时间轴：维护 `MEDIA-SEQUENCE` 窗口，`EXT-X-DISCONTINUITY` 导致的时间断点首期按顺序拼接处理（不承诺精确连续时间）；窗口滑出后释放旧分段缓存。

### 4.3 网络抓取与本地合成（避免 ffmpeg 联网）

沿用 `arch-media.md` §7.1 的架构约束：**网络请求统一由引擎侧 HTTP（WinHTTP）完成，ffmpeg/ffprobe 子进程只接触本地文件**，不把 HTTPS playlist/分片交给 ffmpeg 子进程（现有进程树内 TLS 不可用）。

1. `HlsSession` 维护每个源/元素的播放会话与独立缓存目录（位于现有 `AGB_MEDIA_CACHE`/默认媒体缓存根下，按 playlist URL 哈希隔离；缓存有上限与清理，不写进应用数据目录）。
2. 获取分片到本地文件（先 `.part` 后原子改名；支持按需下载 + 向前预取窗口，建议并发 2–3 个分段上限，避免打满连接）。
3. 生成一份**本地合成 playlist**（`.m3u8`）供 ffmpeg 读取：
   - 段 URI 改成同目录本地相对文件名；
   - `EXT-X-KEY` 的 URI 改成下载后的本地 key 文件（AES-128 解密仍由 ffmpeg 本地完成；`METHOD=SAMPLE-AES` 等不支持）；
   - `EXT-X-MAP` 的 init segment 同样本地化；
   - 只写入已经下载就绪的分段；VOD 下载前沿推进与 live 新段到来时原子重写合成 playlist（临时文件 + rename）。
4. 播放/缓冲衔接：
   - VOD：首段 + init/key 就绪即可起播；后续分段按预取窗口补齐；若 ffmpeg 读到合成 playlist 当前末尾而后续段未就绪，复用现有渐进播放的 `needsRestart`/冻结时钟机制，等待下一段就绪后重启解码（避免 ffmpeg 在未完成 VOD 上误发 `ended`）。
   - live：按 `TARGETDURATION` 周期（加抖动/退避）重新拉取 media playlist，发现新 `MEDIA-SEQUENCE` 段后下载并更新合成 playlist；若 ffmpeg 对本地更新后的 live playlist 不自动续读，则按分段边界重启 ffmpeg 并保持元素时钟连续（以 H1 夹具实测二选一，契约层不暴露实现差异）。
   - 分片/playlist 网络失败：有限次退避重试（例如 2–3 次，指数退避），仍失败则派发 `error`（网络类 `MEDIA_ERR_NETWORK`；格式/加密不支持为 `MEDIA_ERR_SRC_NOT_SUPPORTED`）；live 允许页面重新 `load()`/重设 `src` 重新开始，重连策略归页面（与 RTSP 约定一致）。
5. 请求头策略（通用、可配置基线）：
   - 默认使用引擎统一 User-Agent；若媒体元素所在文档页面 URL 可用，`Referer` 取文档 URL；不写死任何站点值。
   - 首期不做完整 cookie jar/自定义 header API；若真实样例确认必须要求页面/应用提供额外 header，再在通用媒体请求上下文里设计（不把站点规则写进 agave，也不新增 app_host 专用接口）。
   - 支持 playlist/分片 302/307/308 重定向（每跳重新解析相对 URI，限制跳数）。

### 4.4 HTMLMediaElement 状态与 API 映射

- `duration`：VOD 为 playlist 总时长（探测完成后 `loadedmetadata` 可用）；live 不可 seek，`ended` 不触发。
- `currentTime` / `seek`：VOD 支持可定位到已下载或按需下载的目标段（`seeking`→下载/定位→`seeked`）；live 的 `currentTime` 赋值忽略（与 RTSP live 一致）；`streamMode="finite"` 对 HLS VOD 不额外改变语义（HLS 由 playlist 自身决定有限/直播）。
- `ended`：VOD 最后一段解码到末尾且 `EXT-X-ENDLIST` 存在时正常进入 `ended=1 paused=1`，保留 `src` 不置 `error`；live 不触发 `ended`。
- `error`：playlist 解析失败/无可播变体/不支持加密 → `MEDIA_ERR_SRC_NOT_SUPPORTED`；playlist/分片/key 获取失败或 live 断流 → `MEDIA_ERR_NETWORK`，保留 `src` 供重试。
- 宽高/首帧：master `RESOLUTION` 仅作探测初值；真实 `videoWidth/videoHeight` 以 ffmpeg 帧/探测结果为准，继续走既有 `RenderMedia` 绘制与缩放路径。
- `canPlayType`：实现完成后 HLS MIME（`application/vnd.apple.mpegurl` / `application/x-mpegURL`）返回 `"probably"` 或保持 `"maybe"` 但必须真实可播；文档同步更新 `arch-media.md` §5。
- `buffered`/`seekable`：VOD 可按已下载/可定位区间给出（首期可保持 `[0, downloadedEnd]` 单区间语义）；live 不给可 seek 区间。
- `playbackRate`：VOD 继续走现有 ffmpeg 重开+时钟缩放；live HLS 遵循 live 不改变速率（若首期不保证可变速率，先按 live 语义忽略并记录）。

### 4.5 缓存与资源生命周期

- 每个 `<video>`/源有独立会话；`Document::detach()`、元素 `stopPipeline()`、`src` 变更时必须停掉轮询/下载线程、关闭 ffmpeg、释放分段句柄（避免 reload 后残留 ffmpeg/线程，沿用 `arch-media.md` §8 生命周期回归要求）。
- 缓存与现有 `MediaDownloader` 缓存共享根目录空间上限（`AGB_MEDIA_CACHE`/`AGB_MEDIA_CACHE_MAX` 语义保持）；live 滑出窗口的旧分段可回收，VOD 缓存按现有淘汰策略。
- 不在 `%TEMP%` 或应用数据目录写 HLS 临时文件；保留调试开关 `AGB_MEDIA_DEBUG=1` 输出 `hls:` 前缀日志（playlist 变体、段下载/失败、合成 playlist 路径、live seq），`AGB_FFMPEG_LOG` 继续用于 ffmpeg stderr。

## 5. 验收与回归

### 5.1 新增夹具

- `tools/hls_test_server.py`（纯 Python + ffmpeg 生成测试 TS/fMP4）：
  - `/vod/index.m3u8`：固定 3–5 段 VOD（`EXT-X-ENDLIST`），可配置每段时长；
  - `/master/index.m3u8`：两路不同带宽/分辨率的 master；
  - `/live/index.m3u8`：滚动窗口，每次重载追加新段并滑出旧段；
  - `/aes/index.m3u8`：`METHOD=AES-128` + key URI；
  - `/fmp4/index.m3u8`：`EXT-X-MAP` init segment；
  - 故障模式：playlist 404、分片 404/超时、重定向、非法/截断 m3u8、无 ENDLIST 直播停更。
- 页面探针：
  - `tools/pages/cap_media_hls_vod.js`：VOD 元数据/起播/时间前进/seek/ended/error=null；
  - `tools/pages/cap_media_hls_master.js`：master 变体选择与尺寸；
  - `tools/pages/cap_media_hls_live.js`：滑动窗口追新段、不断流不误报 ended、断流 error、重载可恢复；
  - `tools/pages/cap_media_hls_errors.js`：404/非法加密/坏 playlist 的错误码、重试边界、`src` 保留；
  - `tools/pages/cap_media_hls_local.js`：本地 m3u8 相对路径播放与越界拒绝。
- 套件：`tools/run_media_hls_tests.ps1`；回归 `tools/run_media_tests.ps1`、`tools/run_media_live_tests.ps1`、`tools/run_media_real_tests.ps1` 不回归（既有 6 项 `real=true` 断言过期问题按现有记录单独处理，不混入本套件）。

### 5.2 阶段与进度

| 阶段 | 内容 | 状态 |
|---|---|---|
| H0 | 本文档 + `hls_test_server.py` 夹具（VOD/master/live/aes/fmp4/错误模式）与测试骨架 | 未开始 |
| H1 | HLS 识别/探测 + media playlist 解析 + 引擎 HTTP 抓取 + 本地合成 playlist + ffmpeg 起播（VOD、本地 m3u8） | 未开始 |
| H2 | VOD 时长/进度/seek/ended/error + master 变体选择 + `canPlayType`/文档同步 | 未开始 |
| H3 | live 滑动窗口追新段 + 重试/断流语义 + AES-128/fMP4/重定向/越界安全 | 未开始 |
| H4 | 真实 HLS 源与 dyTest 电脑版播放器接入验收（应用侧改走原生 `<video src>` 路径，不再依赖 hls.js/MSE） | 未开始 |

## 6. 风险与边界提醒

- **ffmpeg 子进程 TLS 限制**：不要把“直接让 ffmpeg 读 https m3u8”作为主方案；若未来引擎网络栈能把 TLS/证书能力安全共享给子进程，可再评估简化 HLS 合成路径，但当前按 §4.3 引擎抓取设计。
- **live 更新 playlist 的行为依赖 ffmpeg**：H1 先做最小实验确认本地更新 playlist 能否被 ffmpeg 持续读取；若不稳定，采用分段边界重启策略，必须在 H3 验收中覆盖连续播放不卡死、不重复计时。
- **HLS 变体/加密/独立音轨差异大**：首期按本文范围交付，遇到不支持的特性要明确报 `MEDIA_ERR_SRC_NOT_SUPPORTED`，不要静默卡住或伪装成功。
- **应用边界**：播放器 UI、换源、测速、站点的 m3u8 解析/鉴权仍归 dyTest 等应用；agave 只提供通用 `<video>` HLS 能力与标准事件。