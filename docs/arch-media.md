# 媒体元素：`<video>` / `<audio>` / `<track>`

> 现状与实现边界。历史缺陷进 [hist-lessons.md](hist-lessons.md)，待办进 [plan-roadmap.md](plan-roadmap.md)。
> 目标不是做完整媒体播放栈，而是让**真实站点里用到的媒体 API 表面**存在、语义对、
> 尺寸对、事件（时间线样式）对，并且**真的播**：音频经 waveOut 出声，视频按解码帧逐帧绘制。

## 1. 目标（本次范围）

1. `document.createElement('video' | 'audio' | 'source' | 'track')` 得到**正确的元素类**
   （`HTMLVideoElement` / `HTMLAudioElement` / `HTMLSourceElement` / `HTMLTrackElement`），
   `constructor.name`、`instanceof` 一致。
2. 常用 API 存在且状态自洽：`play()`/`pause()`/`load()`/`canPlayType()`/`currentTime`/
   `duration`/`paused`/`ended`/`volume`/`muted`/`playbackRate`/`readyState`/`networkState`/
   `buffered`/`played`/`seekable`/`videoWidth`/`videoHeight`/`poster`/`controls`/`autoplay`/`loop`/
   `preload`/`src`/`currentSrc`/`error`/`textTracks`/`addTextTrack()`。
3. 挂载后**渲染尺寸正确**：走 WebCore 的 replaced-element 布局（`RenderReplaced` 派生），
   默认尺寸与 Chrome 对齐（见 §3），`width`/`height` 属性与 CSS 都生效，`getBoundingClientRect()`
   返回真实几何。
4. **真实播放**：音频经 waveOut 送到声卡，视频由 ffmpeg 解码成 BGRA 帧逐帧绘制；
   `currentTime` 由**播放时钟**（waveOut 设备位置 / 墙钟）驱动，`pause()` 冻结、
   seek 重开解码器、到 `duration` 发 `ended`（见 §4 与 §7）。装了 ffmpeg 才有真实播放，
   没有时退化成内部定时器模拟（§4.1），页面不会看到"死"元素。
5. 元数据（`duration`/`videoWidth`/`videoHeight`）来自**内置解析器**（MP4/WebM/MKV/Ogg 头），
   解析不了再交给 `ffprobe`（可选外部进程，见 §6）。
6. 画面：`<video>` 有解码帧画解码帧，没有帧时画 `poster`，两者都没有画黑底（Chrome 同样）。
7. **顶层导航到媒体 URL**（直接打开 `.mp4` / `.mp3` / `Content-Type: video|audio`）不下载，
   而是渲染内置播放器文档（§7.2）：黑底、单个 `<video controls autoplay>` / `<audio controls autoplay>`，
   标题是文件名 —— 与 Chrome 打开裸媒体链接的行为一致。
8. `<track>` + WebVTT：`textTracks`、`addTextTrack`、cue 解析与 `cuechange`；字幕**不**绘制
   （没有字幕渲染器，页面自己用 `cue` 画）。

明确不做：MSE（`MediaSource`）、EME、WebAudio、`requestVideoFrameCallback`、captureStream、
picture-in-picture、全屏控件皮肤、字幕渲染、渐进式（边下边播）网络流。

## 2. 分层

```
DOM 层   HTMLMediaElement / HTMLVideoElement / HTMLAudioElement / HTMLSourceElement / HTMLTrackElement
         src 解析、networkState / readyState / paused 状态机、事件派发（走 dispatchHTMLEvent → AntRuntime）
播放层   MediaPipeline（每个播放中的元素一个）：ffmpeg 进程 + waveOut + 时钟 + 最新帧
渲染层   RenderMedia（RenderReplaced 派生）：intrinsic size、poster / 解码帧绘制、object-fit（未实现）
解码层   MediaMetadata（内置 header 解析） + MediaDecoderBackend（ffprobe / ffmpeg，可替换、异步）
JS 层    AntRuntime 的 nodeGetter/nodeSetter 分支 + Node 类方法（play/pause/load/canPlayType/addTextTrack）
```

解码层是**唯一**允许起外部进程或长时间阻塞的地方，接口固定为：

```cpp
class MediaDecoderBackend {
public:
    // 同步读头，只解析文件/内存里的容器头，不解码。
    virtual bool probe(const String& url, MediaInfo& out) = 0;
    // 抽一帧 JPEG/PNG 到 out（异步由调用方决定是否用进程）。
    virtual bool grabFrame(const String& url, double time, SharedBuffer** out) = 0;
};
```

内置头解析器是 `probe()` 的默认实现（`MediaMetadata.cpp`），`ffprobe` 是兜底实现；
`grabFrame()` 只有 ffmpeg 一种实现（实时播放走 `MediaPipeline`，那个一次性的静帧路径
只在 `AGB_MEDIA_FRAMES=1` 时用）。

## 3. UA 版式（Chrome 实测，2026-11-07，`tools/ua_style_dump.py`）

Chrome 的 UA 规则（`CSS.getMatchedStylesForNode` 的 `origin=user-agent`）：

```css
audio:not([controls]) { display: none !important }
audio { width: 300px; height: 54px }
video { object-fit: contain }
video, canvas, img { overflow-x: clip; overflow-y: clip; overflow-clip-margin: content-box }
```

`video` 的 300x150 不来自 UA 规则，而是 **replaced 元素的缺省固有尺寸 300x150**
（`RenderReplaced` 的 `m_intrinsicSize` 初值就是 `300x150`，与 Chrome 一致）：

| 场景 | Chrome computed | rect |
|---|---|---|
| `<video>` 无属性 | `300x150` | `300x150` |
| `<audio>` 无 `controls` | `display:none` | `0x0` |
| `<audio controls>`（空） | `300x54` | `300x54` |
| `<video width=200 height=100>` | 属性映射成 CSS 宽高 | `200x100` |

落到 agave 的 `html4.css`（手写，不用生成器；**但改完必须重新生成字节数组**：
`python tools/gen-ua-stylesheets.py`，否则规则不会进二进制，见 hist-lessons R101）：

```css
audio:not([controls]) { display: none !important }
audio { width: 300px; height: 54px }
video { object-fit: contain }
video:-webkit-full-page-media, audio:-webkit-full-page-media {
    position: absolute; top: 0; right: 0; bottom: 0; left: 0;
    max-height: 100%; max-width: 100%; margin: auto
}
body:-webkit-full-page-media { background-color: rgb(0, 0, 0) }
video, canvas, img { overflow-x: hidden; overflow-y: hidden }
```

- 最后两条是 Chrome 的媒体文档样式（§7.2），逐字抄过来的：auto margin + 绝对定位把播放器
  居中（本引擎的 `calcAbsoluteHorizontal/Vertical` 支持 auto margin 居中），body 规则给黑底。
- `overflow: clip` 不在 2008 语法里，用 `hidden` 近似（裁剪语义一致，只是可滚动性不同；
  replaced 元素本来没有可滚动内容）。
- `object-fit` 目前不参与布局，只记录 computed 值（见 §8 缺口）。
- 300x150 由 `HTMLVideoElement::createRenderer()` 传 `RenderReplaced(this, IntSize(300, 150))`
  实现，**不要**写进 UA 表（写进 UA 表会连 `width:auto` 的百分比场景一起锁死）。

## 4. 状态机

```
networkState: EMPTY(0) --src--> LOADING(2) --metadata--> IDLE(1) / NO_SOURCE(3)
readyState:   HAVE_NOTHING(0) -> HAVE_METADATA(1) -> HAVE_CURRENT_DATA(2) -> HAVE_FUTURE_DATA(3) -> HAVE_ENOUGH_DATA(4)
paused:       true --play()--> false --pause()--> true
```

- `src` 设定（含 `<source>` 回退、`<source>` 插入时）触发 `load()`：`paused` 按规范复位为 `true`，
  `networkState=LOADING`，派发 `loadstart`；元数据到手后 `duration`/`videoWidth`/`videoHeight` 有效，
  `readyState=HAVE_METADATA`，派发 `loadedmetadata` → `loadeddata` → `canplay`。
  播放中重设 `src` 再 `play()` 会重新进入 `paused=false` 并派发 `play` → `playing`（若 `load()` 不复位
  `paused`，`play()` 会提前返回，页面“正在连接/缓冲中”状态会卡住）。
- `play()` 返回 Promise（立刻 resolve），`paused=false`；元数据还没到就先记下，
  `metadataReady()` 再启动 `MediaPipeline`（管线种类取决于有没有视频轨）。
  `currentTime` 由**播放时钟**通过 50ms 的 `Timer` 报告；派发 `play` → `playing` → 周期性 `timeupdate`。
- 缓冲（§7.3）：解码器没字节可读时 `waiting`，`readyState` 降到 `HAVE_CURRENT_DATA`，
  恢复后 `playing`、`readyState` 回 `HAVE_FUTURE_DATA`；下载前沿每前进 250ms 发一次 `progress`。
- `buffered` 是**已下载到的秒数**（`MediaPipeline::bufferedSeconds()`：文件整体码率 × 下载比例），
  不是"播放到哪"；`played` 才是时钟位置，`seekable` 是整个资源。
  `TimeRanges` 由 prelude 的 `__agbTimeRangesFactory` 提供 `start()/end()`（只有一段 `[0, end]`）。
- `pause()`：`paused=true`，冻结时钟（`waveOutPause`），派发 `pause`。管线**保留**
  （热恢复：不重开进程、不重开设备），`play()` 只是 `setPaused(false)`。
- `currentTime` 赋值：夹到 `[0, duration]`，重开解码器到新位置（`-ss`），派发 `seeking` + `seeked`。
- 到 `duration`：`ended=true`、`paused=true`，停掉管线，派发 `timeupdate` → `ended`；`loop` 时归零继续。
- `autoplay`：元数据到手后自动 `play()`。
- 没有源 / 解析失败：`error`（`MediaError` 对象，`code=4` `MEDIA_ERR_SRC_NOT_SUPPORTED`），
  `networkState=NO_SOURCE`，派发 `error`。**不要**静默：站点靠这个事件换源。
  失败的元素 `play()` **不**启动解码器（与 Chrome 一致：宁可不播也不要"有声无时长"）。
- 事件都走 `EventTargetNode::dispatchHTMLEvent(type, false, false)`（不冒泡，与 Chrome 一致），
  这样 `addEventListener` 与 `el.onxxx = fn` 两条路都会到（R27 的机制）。

### 4.1 真实播放（`MediaPipeline`）

`src/webcore/platform/media/MediaPipeline.cpp`，一个播放中的元素一个实例：

```
音频： ffmpeg -ss <seek> -i <file> -vn -f s16le -acodec pcm_s16le -ar 44100 -ac 2 -
        → 音频线程按 6×100ms 的 waveOut 环形缓冲喂设备（设备自己限速）
视频： ffmpeg -ss <seek> -i <file> -an -vf fps=25,scale=<WxH> -f rawvideo -pix_fmt bgra -
        → 视频线程按**帧时间戳**等时钟到点后才发布最新帧（只保留最新一帧）
```

- **时钟**：有音频时以 **waveOut 设备位置 × rate + seekBase** 为准（设备位置是"用户听到的位置"，
  但它是输出 PCM 的长度，变速时要乘回去）；没有音频（或设备还没开始出声）时用
  `墙钟 × rate + seekBase`。视频线程按同一个时钟节流，于是音画大致同步，且**不会**出现
  "ffmpeg 全速解码到 EOF、元素从第一秒就显示最后一帧"。
- `-ss` 必须传给 ffmpeg（在 `-i` 之前）：seek 就是重开两个解码器，`seekBase` 只用来对齐时间戳。
- `pause` 用 `waveOutPause`/`waveOutRestart`，并在墙钟里累计暂停时长；视频线程的等待
  看到时钟不动就不发布新帧，所以暂停立即生效。
- `playbackRate`（0.25–4）：音频走 ffmpeg 的 `-af atempo=<rate>`，视频靠同一时钟自动加快/放慢；
  改速率会按当前位置重开解码器（atempo 是进程级参数），并发 `ratechange`。
- `volume`/`muted` 走 `waveOutSetVolume`（0..1 → 16bit 双声道）。
- 线程契约：WebCore 对象只在引擎线程；解码线程只碰 `Impl`；最新帧用临界区保护。
  `RenderMedia` 每次 paint 拷一份当前帧（复用成员缓冲，避免 30Hz 反复分配）。
- `_agbRealPlayback`（JS 诊断属性，非标准）：1 = 解码器在驱动这个元素，0 = 定时器模拟。
  `tools/run_media_real_tests.ps1` 用它区分两条路径。
- 没有 ffmpeg / 起不来：`start()` 返回 false，元素退回 §4 的定时器模拟（页面可用，不出声）。

### 4.1.1 直播 / RTSP 源（`isLiveURL`）

`rtsp://` / `rtsps://` 被当作通用“无限长、不可 seek 的实时流”处理（不涉及任何厂商业务）：

- **探测**：`MediaDecoder::isLiveURL()` 识别后跳过本地头解析与 `MediaDownloader`，直接 ffprobe；
  ffprobe/ffmpeg 对 RTSP 统一加 `-rtsp_transport tcp`；`runProbe` 15s 超时（超时杀进程按失败处理）；
  对 live URL 遇到快速失败（≤4s 返回失败，常见于设备刚释放旧 RTSP 会话时的 5xx/无效数据）自动重试：
  最多 3 次，间隔 350ms / 600ms；总耗时超过 4s 或任务被取消/替换则不再重试（日志 `ffprobe retry ...`）。
  `MediaInfo` 增加 `bool live`，`duration = 0`。
- **管线**：`MediaPipeline::create(..., bool live, ...)`；live 时 `m_localPath` 为空、不走文件时钟：
  ffmpeg 直接打开 RTSP，不带 `-ss`，视频滤镜只 `scale=WxH`（不锁 25fps）；视频线程读到有帧就发布
  （首帧前按 64KB 分块读满一帧），`frameStamp = currentTime()`；`seek()` / `setRate()` 为 no-op，
  `ended()` 恒 false，`waitForMoreData()` 让位于解码器退出。
- **断流**：解码线程读到 EOF 且非 stop 时置 `decoderExited()`；`HTMLMediaElement` tick 检测到后停管线、
  置 `error.code = 2 (MEDIA_ERR_NETWORK)`、`readyState = HAVE_NOTHING`、`networkState = NETWORK_IDLE`，
  派发 `timeupdate` / `error`，**保留 `src`**；页面再次 `load()+play()` 即重新探测重连（重连策略归应用）。
- **调试**：`AGB_FFMPEG_LOG=<path>` 把 ffmpeg stderr 重定向到文件（默认 NUL）；`AGB_MEDIA_DEBUG=1`
  输出 `spawn:` / `live first frame WxH` / `live decoder exited` / live 读写失败等日志。
- **有限时长 RTSP（录像回放）**：页面设置 `video.streamMode = "finite"`（默认 `"auto"`，另有 `"live"`）。
  仅对 RTSP 源生效：视频滤镜恢复 `fps=rate,scale=WxH`，视频线程按 `seekBase + frameIndex/rate` 节流，
  `frameStamp` 同位置，`pause()`/`play()` 冻结与恢复时钟；解码器自然 EOF 置 `streamEnded()`，元素 tick 转为
  `paused=1 ended=1` 并派发 `ended`（保留 `src`、不置 `error`，调试日志 `finite stream ended`）。
  **单连接约束**：live 且 finite 的 `AudioVideo` 管线强制降为 `VideoOnly`（不创建音频进程/线程，调试日志
  `finite stream: audio disabled (single RTSP connection)`），避免同时开视频+音频两个 ffmpeg 形成两条 RTSP
  连接——不少设备（如海康回放）只允许单会话，第二条连接会把第一条踢断。无音频时时钟仍按墙钟/帧率推进，
  `hasAudio()` 为 false。部分设备到片段 `endtime` 后不关闭 RTSP 流，ffmpeg 不会自然 EOF，页面应结合已知片段
  时长自行收尾/续播，不能只依赖 `ended`。
  仍不支持 `currentTime` seek；定位由应用改写 URL 后重设 `src` 完成。
- **回归**：`tools/rtsp_test_server.py` 作为本地 RTSP over TCP 夹具（可 `--close-after` 断链），
  `tools/run_media_live_tests.ps1` 覆盖元数据、实时出帧、暂停、seek 忽略、断链 error、重连恢复，
  以及 `streamMode="finite"` 的节流时钟/暂停恢复/自然 `ended`（23 项）。

### 4.1.2 ffmpeg / ffprobe 查找顺序（随包优先）

`MediaDecoder.cpp` 的 `findTool(envName, exeName, out)` 按以下顺序选工具，命中的二进制只依赖 exe 所在目录，
安装后的应用不依赖全局 ffmpeg / PATH：

1. 环境变量覆盖：`AGB_FFMPEG` / `AGB_FFPROBE`（测试或用户强制指定）；
2. **exe 同目录随包工具**（Windows，`GetModuleFileNameW` 取目录）：
   `<exeDir>\ffmpeg\bin\` → `<exeDir>\ffmpeg\` → `<exeDir>\agave\ffmpeg\bin\` → `<exeDir>\agave\ffmpeg\`；
3. 本机固定安装目录：`C:\ProgramData\chocolatey\bin\`、`C:\Program Files\ffmpeg\bin\`、`C:\ffmpeg\bin\`；
4. `PATH` 中的裸名（仍要求文件真实存在，才判定可用）。

`AGB_MEDIA_DEBUG=1` 时 `ffprobeAvailable()` / `ffmpegAvailable()` 打印
`[media] ffprobe found path=...` / `[media] ffmpeg found path=...`，可直接确认最终选中的路径。
发布约定：应用安装目录放 `ffmpeg\bin\{ffmpeg.exe,ffprobe.exe}` 即可自带解码工具。

## 5. `canPlayType()`

按扩展名/`Content-Type` 给答案，与 Chrome 对 `<video src="x.mp4">` 的观感一致：

| 输入 | 返回 |
|---|---|
| `video/mp4`、`video/webm`、`audio/mp4`、`audio/mpeg`、`audio/ogg`、`audio/wav` | `"probably"` |
| `video/ogg`、`video/x-matroska`、`audio/flac` | `"maybe"` |
| `application/x-mpegURL`（HLS）、`video/mp2t` | `"maybe"`（真的播放不了，但别让站点走 `''` 分支禁用播放器；计划见 [plan-media-hls.md](plan-media-hls.md)） |
| 空串 / 未知 | `""` |

`canPlayType('')` 返回 `""`（Chrome 亦然）。这是**能力声明**，与 §7 的真实解码能力解耦：
播放器逻辑要的是"能不能选这个源"，不是"字节能不能解"。

## 6. 元数据解析

`src/webcore/platform/media/MediaMetadata.cpp`（新目录 `src/webcore/platform/media/`，
`src.cmake` 的 `platform/*.cpp` **不含**子目录，需要在 CMake 里补一行 glob）。

- **MP4/MOV**（`ftyp`）：遍历 box，取 `mvhd`（duration/timescale）、`tkhd`
  （width/height，16.16 定点先取整数部分，再乘矩阵缩放）。
- **WebM/MKV**（EBML）：`Segment → Info`（`TimecodeScale`、`Duration`）、
  `TrackEntry → Video`（`PixelWidth`/`PixelHeight`）；EBML vint 解析。
- **Ogg**：`OggS` 页头 + `vorbis`/`opus`/`theora` 的 id header 取采样率/时长（时长靠末页 granule，
  拿不到就退化到 `Infinity`）。
- 其余容器返回失败，交给 ffprobe。

`MediaInfo { bool ok; double duration; int width, height; bool hasVideo, hasAudio; String mimeType; bool live; }`。
`live` 由 `isLiveURL` 判定（`rtsp://` / `rtsps://`），探测时跳过本地容器解析。

## 7. 画面

实时播放时 `RenderMedia::paint` 直接从管线取**当前帧**（BGRA，尺寸就是管线的
`videoWidth × videoHeight`），按内容盒缩放后绘制：

- 缩放在本函数里自己做盒式滤波，然后 `ps_set_source_image` + `ps_fill` 画 1:1。
  这是 ImagePS 对 `<img>` 的同一条路：picasso 的采样器画缩放源会"鬼影"，
  而 `ps_canvas_create_with_data` 包装外部缓冲再 `ps_canvas_bitblt` 在本引擎里
  **画不出来**（试过，见 hist-lessons R99），别再用那条路。
- 每帧 921KB（640×360）在 30Hz 下反复分配太浪费，`RenderMedia` 复用一个成员缓冲。
- 没有公网/本地可达的解码源时：画 `poster`，没有 poster 画黑底。

一次性静帧路径（`AGB_MEDIA_FRAMES=1`，默认关）仍在，供"没有实时管线也要看一帧"的调试：
`<video>` 元数据到手后按 `src` + `currentTime` 调 ffmpeg 出一张 PNG
（`ffmpeg -v error -ss <t> -i <path> -frames:v 1 -f image2pipe -vcodec png -`），
在独立线程跑、引擎线程 `pollFrame()` 取回，转 `BitmapImage` → `CachedImage` 交给渲染器。

## 7.1 网络媒体：引擎自己下载，边下边播

ffmpeg/ffprobe 是本引擎 fork 出来的子进程。**在本进程树里它们完成不了 TLS 握手**
（报 `Peer certificate failed verification`，而同一个 ffprobe 从普通命令行跑没问题），
所以 http(s) 媒体不交给工具去联网，由引擎的后台下载器（§7.3）落到本地文件，工具只读文件。

目录选择：`AGB_MEDIA_CACHE`（显式指定）→ `%LOCALAPPDATA%\Agave\cache\media` →
`%TEMP%\agave-media-cache` → `%LOCALAPPDATA%\Agave\probe\media-cache` → exe 旁的
`media-cache`（第一个**实测可写**的目录，每个候选都用真实写文件验证过）；文件名是 URL 的
FNV-1a 哈希 + 原扩展名，完成后旁边多一个 `<名>.complete` 标记。

## 7.2 顶层导航到媒体 URL：媒体文档（`MediaDocument`）

**和 Chrome 一样，这就是"一个页面模板 + 把 URL 填进 `<video src>`"**，没有别的魔法：
导航到媒体类型时不下载，而是合成一个只有播放器的文档，资源由元素自己加载。

`src/webcore/loader/MediaDocument.cpp`（与 `ImageDocument` / `PluginDocument` 同一套路）：

- 判定在 `FrameLoaderClientMC::canShowMIMEType()`：`MIMETypeRegistry::isSupportedMediaMIMEType()`
  对 `audio/*`、`video/*`（加 `application/ogg`、HLS 的 `application/vnd.apple.mpegurl`）返回真，
  于是策略是 `PolicyUse` 而不是 `PolicyDownload`（`Content-Disposition: attachment` 仍然优先）。
- **MIME 类型会撒谎**：CDN/文件服务器常把 `.mp4` 标成 `application/octet-stream`（或干脆不发）。
  这时**按扩展名**判定（`MIMETypeRegistry::isMediaPathExtension()`：
  mp4/m4v/m4a/mov/webm/mkv/ogv/ogg/oga/mp3/aac/wav/flac/opus/mpd），策略仍是 `PolicyUse`，
  `DOMImplementation::createDocument()` 也据此建 `MediaDocument`，`<audio>`/`<video>`
  由扩展名决定 —— 与 Chrome 一致（它也是扩展名兜底）。
  复测用 `tools/media_mime_server.py`：`/octet/` 发 `application/octet-stream`，
  `/none/` 不发 Content-Type，`/ok/` 是正常对照。
- `DOMImplementation::createDocument()` 遇到媒体类型返回 `MediaDocument`；它的 tokenizer
  `wantsRawData()`，把字节全部丢弃（不解析二进制），第一个字节到达时建结构：
  ```
  <html><head><title>文件名</title></head>
        <body><video|audio controls autoplay src="文档 URL"></body></html>
  ```
  样式不用页面自己写：Chrome 的 UA 表里就有（§3）——
  `video:-webkit-full-page-media { position:absolute; inset 0; max-*:100%; margin:auto }`
  负责居中，`body:-webkit-full-page-media { background-color: rgb(0,0,0) }` 负责黑底。
  伪类在本引擎里由 `CSSStyleSelector` 的 `PseudoFullPageMedia` 匹配（文档是 `MediaDocument`
  时，body 与「body 里唯一的 video/audio」命中）。
- `autoplay` 让元素在元数据到手后自己 `play()`，解码走 §4.1 的管线。
- ⚠ 代价：导航本身已经把资源拉了一遍（字节被丢弃），元素又用自己的下载器拉一遍，所以
  远程直开是**两次取**。Chrome 不走这条亏路——它的元素加载能复用导航那次响应的
  资源缓存；我们的媒体通道走 WinHTTP（§7.3），绕过了引擎的缓存。见 §8。

## 7.3 流式播放（`MediaDownloader`）

`src/webcore/platform/media/MediaDownloader.{h,cpp}`：WinHTTP 在自己的线程上 GET，
每收到一块就追加写进缓存文件并 flush，**元数据探测直接从还在长大的文件里解析**：

1. `MediaDecoder::probe()` 对 http(s) 启动下载器，然后每 50ms（元素的 probe timer）
   读一次文件头：拿到 `duration`/`width` 之一才算完整（容器解析器"认得 magic"就返回 true，
   但截断的头只给出 0，所以判据是**字段非空**，不是 `parsed`）；
2. 元数据一到就 `metadataReady` → `play()` 起解码器，ffmpeg 读的也是这份**部分**文件；
3. ffmpeg 在文件末尾会 EOF 退出（它不会等新数据）。视频/音频解码线程发现"字节断流"后：
   冻结时钟（`stalled`，`currentTime()` 返回冻结值）、等下载前沿再前进 512 KB（或下载完成），
   然后 `needsRestart`；元素在 50ms 的 `tick()` 里看到就 `seek(currentTime)` 重开解码器。
   暂停/播放/求解都不会漏掉这条路径；
4. 下载完成时写 `<名>.complete` 标记：`MediaDecoder::localCopyComplete()` 据此判断
   "EOF 是真的结尾"，不再重开。数据文件本身不改名（ffmpeg 还开着它），
   所以"标记存在"才是完成判据。

这就是"缓冲"：网络比码率慢时，媒体时钟会停住而不是跑飞，恢复后从原位置继续。

## 8. 已知缺口（记录，不在本次修）

- **生命周期**：页面被拆掉时（reload / 导航 / 关标签页）`Document::detach()` 会调
  `Document::stopMediaElements()`，把该文档里所有还在播的元素停掉（`stopPipeline()` 杀解码进程、
  关 waveOut）。**不这样做**旧的解码器会一直活着 —— 节点在 detach 之后往往还被 JS wrapper
  或未完成的加载引用着，元素析构可能拖到进程退出（实测：播放中 reload，ffmpeg 进程数 2 → 4）。
  回归：`run_media_real_tests.ps1` 的 "lifecycle: reload stops the decoders" 三条。

- **流式没有 Range**：seek 到还没下载的位置时会"等下载追上"（时钟冻结），而不是发
  `Range: bytes=` 只取那一段；媒体文档更是整段由文档加载一次、元素再拉一次。
- **流式重启要等 512 KB**：网络慢时每轮等于一次缓冲（时钟停住），这是"缓冲"而非"跳帧"；
  想要真正的实时感需要在 ffmpeg 前加喂数据的管道（让它阻塞而不是 EOF 退出）。
- **`seek` 到未下载区域没有 `seeking` 之外的反馈**：会 `waiting`，但没有 `canplaythrough`，
  也没法区分"seek 中"和"缓冲中"。
- **媒体文档会把资源下载两遍**（文档主资源 + 元素自己的加载）。正确做法是把主资源的
  字节交给元素（`setLoadManually` 式的通道），或者让文档加载本身喂给元素。
- **缓存有上限但没有会话清理策略**：`AGB_MEDIA_CACHE_MAX`（默认 512 MB）超了会从最旧的
  `.complete` 开始淘汰，但**没有按站点/时间**的策略，也不会在退出时清理。
- **没有音画严格同步**：视频按共享时钟节流，长时间抖动会累积（设备时钟领先时以它为准，
  但视频帧不按 PTS 精确对齐）。
- **解码全在 CPU**：每路播放一个 ffmpeg 进程 + 每帧一次缩放拷贝，4K 会很吃力；
  没有硬解、没有零拷贝。
- `playbackRate` 0.25–4 生效（音频 atempo + 时钟缩放），但变速会重开解码器，
  换速瞬间有一次很短的停顿；`defaultPlaybackRate` 只存值不参与播放。
- `object-fit` / `object-position` 不在 CSS 属性表里（连属性名都没有），画面按内容盒拉伸。
- 没有原生控件皮肤：`controls` 只影响 `audio` 的 UA 尺寸与 `audio:not([controls])` 的可见性。
  `<video controls>` 不画播放条（页面自绘的播放器不受影响）。
- Chrome 的 `<audio controls>` 计算值是 `display: inline` 但仍有 300x54 的盒子；
  本引擎没有媒体控制盒，UA 表里用 `inline-block` 复现几何（computed 因此是 `inline-block`）。
- `overflow: clip` 用 `hidden` 近似（2008 没有 clip 关键字）；replaced 元素没有可滚动内容，
  实践中等价。
- `MediaSource` / `WebMediaPlayer` / EME / WebAudio 未实现；用它们的站点（hls.js、dash.js、
  直播）走"不支持"分支。原生 HLS（不经 MSE）的实现计划见 [plan-media-hls.md](plan-media-hls.md)。
- 字幕不绘制，只有 API 与 cue 事件（`cues`/`activeCues` 是快照数组）。
- `requestVideoFrameCallback` 不存在。
- `currentTime` 的精度受 50ms 定时器限制；`seeked` 同步派发（Chrome 是异步任务）。
- `buffered`/`played`/`seekable` 只有**一段** `[0, end]`（没有多段/空洞，也没有 `add()`），
  但 `start()`/`end()`/`length` 齐全，播放器按 `buffered.length` 判断即可。
- `ended` 之后管线被销毁（`real` 变 0），`currentTime` 停在 `duration`；再次 `play()` 从头开始。

## 9. 复测

```powershell
# DOM/API 表面 + 尺寸 + <source> 回退 + new Audio()
build-zig-native\agave_shell.exe --probe tools\pages\cap_media.html --wait 800 --eval "probeExit(window.reportMedia())"
# 传输状态机（play → 前进 → seek → ended）
build-zig-native\agave_shell.exe --probe tools\pages\cap_media_state.html --wait 900 --eval-file tools\pages\cap_media_state.js --settle 2500
# 整组回归（上面两页 + source 回退）
pwsh -File tools\run_media_tests.ps1
# 直播/RTSP（自带本地 RTSP 夹具，自动选随机端口并清理 ffmpeg）
pwsh -File tools\run_media_live_tests.ps1
# 真实播放：本地视频 / 远程视频 / 本地 MP3，含画面与 ffmpeg 参考帧对拍
pwsh -File tools\run_media_real_tests.ps1
```

真实播放的单项探针（`real=1` 表示解码器在驱动）：

```powershell
$page='tools\pages\cap_media_real.html'
# MIME 撒谎也要能播（扩展名兜底）；另起一个终端跑服务器
python tools\media_mime_server.py --root tools/pages/fixtures/media --port 8731
build-zig-native\agave_shell.exe --probe "http://127.0.0.1:8731/octet/clip640x360.mp4" `
  --wait 2500 --eval "var v=document.querySelector('video'); probeExit(v.tagName+' '+v.currentTime.toFixed(2))" --settle 4000
# 本地视频：play/pause/seek/resume
build-zig-native\agave_shell.exe --probe "$page`?src=fixtures/media/clip640x360.mp4" `
  --eval-file tools\pages\cap_media_real_state.js --wait 1200 --settle 6000
# 远程视频
build-zig-native\agave_shell.exe --probe "$page`?src=https%3A%2F%2Fartplayer.org%2Fassets%2Fsample%2Fvideo.mp4" `
  --eval-file tools\pages\cap_media_real.js --wait 3000 --settle 6000
# 本地音频（绝对 file: URL 也支持）
build-zig-native\agave_shell.exe --probe "$page`?kind=audio&src=file%3A%2F%2F%2FH%3A%2Fmusic.mp3" `
  --eval-file tools\pages\cap_media_real_state.js --wait 1500 --settle 7000
# 画面：?t=<秒>&hold=1 让页面自己停在那个位置，--shot 再抓图
build-zig-native\agave_shell.exe --probe "$page`?src=fixtures/media/clip640x360.mp4&t=0&hold=1" --eval 0 --wait 3000 --shot build-zig-native\frame.bmp
# 直接打开媒体链接/文件：应该是内置播放器而不是下载
build-zig-native\agave_shell.exe --probe "https://artplayer.org/assets/sample/video.mp4" --wait 4000 `
  --eval "var v=document.querySelector('video'); probeExit(document.title+' '+v.tagName+' ct='+v.currentTime.toFixed(2)+' real='+v._agbRealPlayback)"
# 流式：用一个新的缓存目录，日志里应能看到元数据在下载完成前就解析出来了
$env:AGB_MEDIA_DEBUG='1'; $env:AGB_MEDIA_CACHE="$PWD\build-zig-native\stream-cache"
Remove-Item $env:AGB_MEDIA_CACHE -Recurse -Force -ErrorAction SilentlyContinue
build-zig-native\agave_shell.exe --probe "$page`?src=https%3A%2F%2Fartplayer.org%2Fassets%2Fsample%2Fvideo.mp4" `
  --eval "document.querySelector('video').play(); setTimeout(function(){ probeExit('ct='+document.querySelector('video').currentTime.toFixed(2)); }, 6000)" --wait 800 --settle 8000
# 期望：[media] probe copy: ... done=0 ... complete=1（下载还没完就拿到元数据）
```

诊断开关：`AGB_MEDIA_DEBUG=1`（管线启动、时钟/设备位置、首帧、ffprobe 输出、下载进度）、
`AGB_MEDIA_PROBE=ffprobe`（强制外部探测）、`AGB_MEDIA_FRAMES=1`（一次性静帧）、
`AGB_MEDIA_CACHE=<dir>`（下载副本目录）、`AGB_MEDIA_CACHE_MAX=<MB>`（缓存上限，默认 512）、
`AGB_FFMPEG_LOG=<path>`（把 ffmpeg stderr 写到文件，默认丢弃）。
对拍 Chrome 的 UA/尺寸用 `tools/ua_style_dump.py`（需要先起一个
`--remote-debugging-port=9333` 的 headless Chrome，见脚本头注释）。

测试套件用的媒体素材放在 `tools/pages/fixtures/media/`（随仓库跟踪）：
`clip640x360.mp4`（H.264 5s）、`clip320x240.webm`（VP9 3s）、
`artplayer_video.mp4`（远程样片的本地副本，90s），以及像素对拍参考图
`ref_clip_07.png`、`ref_remote_307.png`。其他临时生成的素材放 `debug/media/`（已 git-ignore），
如 `clip176x144.mkv`（2s）。
