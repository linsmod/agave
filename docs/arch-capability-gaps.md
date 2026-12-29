# 能力缺口：JS/DOM 与 CSS 支持清单（实测）

> 这篇只回答一件事：**哪些 Web 平台能力在 agave 里没有、或只实现了一半**，以及怎么用一条命令复测。
> 已修的历史缺陷在 [hist-lessons.md](hist-lessons.md)；当前待办与优先级在 [plan-roadmap.md](plan-roadmap.md)；
> 探针/日志用法在 [dev-debugging.md](dev-debugging.md)。本页不重复这些内容。
>
> 基线：2026-11-04，`build-zig-native`（native 网络后端）。下表「当前值」都是探针实测；
> 修掉一项后**同时更新本页和对应 `cap_*` 页面**。

## 0. 怎么复测

探测页都在 `tools/pages/`（被跟踪），页面把结果写进 `document.title`，所以命令统一是
`--eval "probeExit(document.title)"`。在仓库根执行：

```powershell
build-zig-native\agave_shell.exe --probe tools\pages\cap_dom.html     --wait 500 --eval "probeExit(document.title)"
build-zig-native\agave_shell.exe --probe tools\pages\cap_css.html     --wait 500 --eval "probeExit(document.title)"
build-zig-native\agave_shell.exe --probe tools\pages\cap_history.html --wait 500 --eval "probeExit(document.title)"
build-zig-native\agave_shell.exe --probe tools\pages\cap_storage_a.html --wait 900 --eval "probeExit(document.title)"
build-zig-native\agave_shell.exe --probe tools\pages\cap_script.html     --wait 1200 --eval "probeExit(document.title)"
build-zig-native\agave_shell.exe --probe tools\pages\cap_selectors.html  --wait 500 --eval "probeExit(document.title)"
build-zig-native\agave_shell.exe --probe tools\pages\cap_postmessage.html --wait 800 --eval "probeExit(document.title)"
# import map / baseURI / 包装 shim / frame realm 的 web 全局（R176）
build-zig-native\agave_shell.exe --probe tools\pages\cap_baseuri.html --wait 1500 --eval "probeExit(String(window.__baseuri))"
build-zig-native\agave_shell.exe --probe tools\pages\importmap\index.html --wait 2500 --eval "probeExit(String(window.__imap) + String(window.__imapDynamic))"
build-zig-native\agave_shell.exe --probe tools\pages\cap_polyfills.html --wait 2500 --eval "probeExit(String(window.__poly))"
# frame 的 window 身份：结果打在 [child] 控制台行上（页面不写 title）
build-zig-native\agave_shell.exe --probe tools\pages\cap_window_identity.html --wait 900 --eval "probeExit(0)"
# [gap-jsdom] 自检：六个缺口各打一行，值不变（innerText=undefined submit=undefined complete=undefined
# forms=0 attr=0 state=undefined）
build-zig-native\agave_shell.exe --probe tools\pages\cap_gap_log.html --wait 500 --eval "probeExit(document.title)"
# 窗口 resize：改控件尺寸再量（布局/百分比跟随；vw/vh、@media 断点、resize 事件不跟随）
build-zig-native\agave_shell.exe --probe tools\pages\resize\resize_probe.html --resize 500x400 --eval-file tools\pages\resize\check_resize.js
```

退出码 0 且 `[exit]` 行就是当前值。要加一项探测：在 `cap_dom.html` / `cap_css.html`
的 `document.title = [...]` 里加一行，再在本页加一行表格。

运行时也有信号：`[gap-jsdom]` 通道默认开启，页面第一次访问某个已知缺口时打一行
（`name=div#app.innerText area=dom effect="undefined; textContent works"`）。名单是
`src/javascript/ant_backend/AgbGapJsdom.h`，与本页 §1 一一对应；`AGB_GAP_LOG=0` 关掉。

**这些是存量缺口，不是回归**：页面行为不对时先查本页，别先怀疑页面或最近的提交。

## 1. JS / DOM

`cap_dom.html` 当前输出（2026-11-04 补齐一批 DOM 缺口后，见 R34）：

```
forms=1 links=1 images=2 anchors=1 scripts=1 all=13
formSubmit=function formAction=string imgComplete=0 imgNatural=0 imgWidth=1
insertAdjacentHTML=function innerText=string classListAdd=function classListReplace=function
matches=function closest=function textContent=string
parentElement=object firstElementChild=object nextElementSibling=undefined
isConnected=number getRootNode=function getAttributeNames=function toggleAttribute=function
replaceChildren=function scrollIntoView=function offsetParent=undefined nodeValue=string
tabIndex=number hidden=number formElements=2 imgDecode=function iframeCw=yes
activeElement=object hasFocus=function visibilityState=string fonts=object
importNode=function elementFromPoint=function
```

`cap_selectors.html`（R35 修复后）：
`attr=bar ds=bar qsAttr=1 qsClass=1 qsClassAttr=1 qsTagAttr=1 qsExact=1 qsExactCase=1 qsBegin=1 qsEnd=1 qsList=1
qsChild=3 qsDesc=3 qsAdj=1 qsSib=2 qsNth=1 qsOdd=2 qsNot=2 qsFirst=1 qsList2=4 qsNone=0`
`cap_script.html`（R27 修复后）：`hits=11 child=loaded`
`cap_postmessage.html`（R31 后）：`postMessage=function sent=yes got=1`

| 能力 | 当前值 | 影响 | 判定 / 建议 |
|---|---|---|---|
| DOM 接口绑定语义（`instanceof` / `Object.getPrototypeOf` / `constructor` / `Object.prototype.toString` / 方法归属） | **已支持（R177 / B1 + B2）**：每个接口一个桥 class，原型链 `HTMLDivElement.prototype → HTMLElement → Element → Node → EventTarget → Object.prototype`；构造器对象存在（`new HTMLElement()` 抛 `TypeError: Illegal constructor`）、`@@toStringTag`、静态常量（`Node.ELEMENT_NODE` 及其继承）、方法按 IDL/Chrome 归属（`Node.prototype.querySelector` 不存在，`Element.prototype.querySelector` 存在）；`document` 是 `HTMLDocument` 实例；CSSOM/Selection/Range/Canvas/TextTrack 既有 wrapper 也能 `instanceof`。**事件对象是真正的接口实例**：引擎派发的事件是 `Event`/`UIEvent`/`MouseEvent`/`KeyboardEvent`/`InputEvent`/`FocusEvent`/`WheelEvent`/`MessageEvent`/`PopStateEvent`/`PageTransitionEvent` 等（`new MouseEvent('click', {clientX})`、`document.createEvent(...)`、`Object.prototype.toString`、`target`/`currentTarget`/`eventPhase` 在 handler 内正确、派发后复位；`dispatchEvent()` 返回“是否未被取消”）。`window` 是 `Window` 实例（`instanceof Window/EventTarget`、`constructor === Window`、`[object Window]`）。**集合是接口实例**：`querySelectorAll` 返回静态 `NodeList`，`children`/`childNodes`/`getElementsByTagName`/`getElementsByClassName`/`document.forms|images|…`/`form.elements` 返回 live 集合（`el.children === el.children`、增删节点后 `length` 跟随）；`length`/数字索引/`item()`/`namedItem()`/`forEach`/`keys`/`values`/`entries`/迭代器齐全（`instanceof NodeList|HTMLCollection`、`[object NodeList]`）。**属性是原型上的 WebIDL accessor（R180 / B2-3）**：约 160 条常见属性（`id`/`className`/`style`/`value`/`checked`/`href`/`src`/`title`/`document.title`/`readyState`/…）加 45 个 `on*` handler 定义在对应接口原型上，enumerable+configurable，读写仍走门面（`nodeGetter`/`nodeSetter`），所以 `in`、`Object.getOwnPropertyDescriptor(Element.prototype, "id")`、`for-in` 都像浏览器；`el.style` 是**真的 `CSSStyleDeclaration` 实例**（2026-11-10）：`instanceof`、`[object CSSStyleDeclaration]`、identity、`length`/下标/`item()`、`cssText`、`getPropertyValue`/`setProperty`/`removeProperty` 都可用；残留：`cssText` 末尾多一个空格（WebCore 2008 序列化）、`setProperty` 的 `priority` 被忽略、索引不是 own property。**限制**：未登记的长尾属性仍走 catch-all（`in`/descriptor 看不到）；属性表**全部来自 IDL 生成表**（A2，2026-11-10）：43 个接口（Node/Element/HTMLElement/Document/HTMLCollection/NodeList + 12 个 HTML 元素接口）的 204 个属性由 `buildANT/Ant<Interface>.cpp` 安装，手写声明只剩 49 个 2008 IDL 没有的现代名字；**归属按 Chrome**，且生成器把与 Chrome 不一致的成员挪到 Chrome 的原型上——`id`/`className`/`innerHTML`/`outerHTML`/`children` 在 `Element.prototype`，`style`/`offset*` 在 `HTMLElement.prototype`，`attributes`/`namespaceURI`/`prefix`/`localName` 在 `Element.prototype`（不在 `Node`）；2008 IDL 没有的现代名字（`classList`/`dataset`/`*ElementChild`/`document.hidden`/`node.isConnected`…）保留为手写 extra 表。**布尔语义按 WebIDL**（A3）：`boolean` 的属性/方法返回真布尔而不是 `1/0`（`document.hidden`、`img.complete`、`option.selected`、`video.paused/ended/muted/autoplay/controls/seeking/loop`、`el.hasAttribute()/hasChildNodes()/contains()`），`=== true` 成立；依赖 `=== 1` 的代码需要改。**反射属性**：IDL 声明但门面没有专有分支的属性按 Chrome 反射回答（字符串属性、布尔属性按存在性、`maxLength/size/cols/rows` 解析、`prefix`/`localName`/`isContentEditable`/`canvas.width|height` 走 DOM），探针里"读了是 undefined"的属性从 49 降到 **0**（18 接口 / 173 属性全量）：DOM 状态类属性也已实现——`element.form`（含脚本创建元素的祖先链解析）、`input.checked`/`indeterminate`（可写）、`form.length`、`textarea.selectionStart|End`、`a.text`、`button.value`。方法同样由生成表决定归属（A2 第 3 步）：`focus`/`blur`/`click` 在 `HTMLElement.prototype`、`contains` 在 `Node`、`hasAttributes` 在 `Element`（2008 IDL 与 Chrome 不一致处按 Chrome）；实现按名字查 `kDomMethodImpls`，**IDL 有而引擎没实现的方法（42 个，如 `normalize`/`isEqualNode`/`createAttribute`/`getElementsByName`）不注册，`AGB_BINDING_CHECK=1` 会打印清单**。注意这份 IDL 快照**没有 `HTMLMediaElement.idl`**，媒体元素（`video`/`audio`）的属性与方法全部属于手写 extras 层。接口原型/构造器是**每个 realm 一套（B2-4）**：`child.HTMLElement !== parent.HTMLElement`、`child.HTMLElement.prototype !== parent.HTMLElement.prototype`，wrapper 的原型属于创建它的 realm；CSSOM/Selection/Range/TextTrack/Canvas 这些非 DOM 接口类仍是 engine 级共享（`AGB_PER_REALM_IFACES=0` 可回退旧的共享类表（回退现在真的可用：接口 class 镜像按 engine 存，两个同时活着的 engine 不会互相覆盖，见 R182））；`el.click()` 的 `isTrusted` 仍是 true（Chrome 对脚本点击报 false，本引擎还区分不了用户点击）；集合的索引**是 own property**（2026-11-10，ant 桥 `antb_object_set_indexed_keys` + ant 引擎的 exotic own-keys 钩子）：`Object.keys(nl)` 为 `0,1,…`、`hasOwnProperty('0')` 为 true、`for-in` 列出下标（活集合随长度变化），`getElementsByClassName` 的节点表按 `Document::domTreeVersion()` 缓存（2026-11-10），重复 `length`/`[i]` 不再 O(n) 扫子树，`namedItem` 走 id/name 全量扫描 | 框架的 feature-detect（React 的 `node.constructor.prototype`、库的 `instanceof` / `e instanceof MouseEvent` / `Array.from(el.children)`）从“靠 shim 猜”变成真的对 | 已支持（`run_binding_semantics_tests`；剩余缺口见 `issues/wip/ant-dom-bindings.md` §11.3） |
| `document.forms` / `links` / `images` / `anchors` / `scripts` / `embeds` / `plugins` / `applets` | **已支持（R179）**：live `HTMLCollection`（R34 起有集合内容，B2-2 起是接口实例且 live）：`document.forms === document.forms`、增删元素后 `length` 跟随、`item()`/`namedItem()`/`instanceof HTMLCollection` 可用 | —— | 已支持 |
| `HTMLFormElement.submit()` / `.action` / `.elements` / `.reset()` | **已支持（R34）**：`formSubmit=function formAction=string formElements=2`；`checkValidity()` 恒返回 true（没有约束校验） | —— | 已支持（`checkValidity` 是桩） |
| `history.pushState` / `replaceState` / `state` / `length` / `popstate` | **已支持（R36）**：state 对象真的存下来了（`pushState` 后 `history.state` 是同一个值），`length` 随 entry 增长，`back/forward/go` 恢复 URL 并派发带 `state` 的 `popstate`，`pushState` 会截断 forward。跨文档的前进后退交给 FrameLoader（`[nav] request main type=back-forward`） | —— | 已支持（`cap_history.html`；限制：`length` 只数当前文档的 entry） |
| `localStorage` 跨文档 | A 页写入 → 导航到 B → `null`；同一跑的 cookie 正常（`cookie=true`） | 用 localStorage 存 token/购物车的多页流程会丢状态；测试也不能拿它当跨页标记（用 cookie） | 缺口，P1 |
| `window.postMessage` / `message` 事件 | **已支持**：同窗口/跨 frame 都能投递（`{data, origin, source}`，`origin` 取发送方文档的 scheme://host[:port]）；`cap_postmessage.html` → `postMessage=function sent=yes got=1` | —— | 已支持 |
| iframe 的 `contentWindow` / `contentDocument` | **已支持（R34）**：`iframeCw=yes`，`contentWindow.document === contentDocument` 成立；子文档还没建好时是 `null` | —— | 已支持 |
| 每个 frame 的 `window` 身份（`parent`/`top`/`self`/`frames`/`length`/`name`/`frameElement`） | **已支持**：每个 frame 文档有自己的 **realm**（默认开启，`AGB_PER_FRAME_REALM=0` 回退旧模型），`window`/`self` 就是该 realm 的全局对象，`parent !== self`、`parent.document` 是父 realm 的 document 对象、`top.Array !== Array`、`frames.length`/`name`/`frameElement` 按 frame tree 回答；**窗口命名/索引访问**也走同一套（`frames[0]`、`frames['kid']`、`window[0]`、`window['kid']`，按 frame 名或 frame 属主的 id/name）。旧模型（回退时）是 `Window` 代理 + 共享全局（R31） | 已修（R132）：`location`/`history` 按自身 document/Frame 回答，`parent.location` 读父文档；剩余 S4 的 WindowProxy 转发语义（目前 `parent` 是父 realm 的 global） | 已支持（`design-realm-document-binding.md`、R148） |
| 子 frame 的顶层 `var` 污染父页 | **已隔离**：每个 frame 一个 realm，子 frame 的 `var x = 1` 父页读不到；跨帧调用 `parent.fn()`、读 `parent.someVar` 仍可用（同 VM 跨 realm 引用，不序列化） | ES module map 按 realm（P1-f）：两个 frame import 同一 URL 各求值一次 | 已支持（`run_realm_tests.ps1` → `childVarLeak=undefined`） |
| `HTMLImageElement.complete` / `naturalWidth` / `naturalHeight` / `width` / `height` / `decode()` | **已支持（R34）**：`imgComplete=0 imgNatural=0 imgWidth=1 imgDecode=function`（`decode()` 立即 resolve） | —— | 已支持 |
| `document.querySelector(All)` 的选择器引擎 | **已支持（R35）**：选择器列表、组合器（后代/`>`/`+`/`~`）、属性选择器六个操作符、常用伪类（`nth-child`/`not`/`first-child`/`checked`/…）。实现是 `src/javascript/ant_backend/AgbSelector.h`（WebCore 2008 没有 `Node::querySelectorAll`）；`querySelectorAll` 返回静态 `NodeList`（R179） | —— | 已支持（`cap_selectors.html`） |
| `Element.insertAdjacentHTML` / `insertAdjacentElement` / `insertAdjacentText` / `replaceChildren` | **已支持（R34）**：四个插入位置都走 `insertBefore/appendChild`，HTML 走 `createFragmentFromMarkup` | —— | 已支持 |
| `HTMLElement.innerText` / `outerText` | **已支持（R34）**：走 `Element::innerText()`（会触发布局） | —— | 已支持 |
| 元素树遍历 `parentElement` / `firstElementChild` / `lastElementChild` / `nextElementSibling` / `previousElementSibling` / `isConnected` / `getRootNode()` | **已支持（R34）** | —— | 已支持 |
| 反射属性 `hidden` / `dir` / `lang` / `tabIndex` / `contentEditable` / `draggable` / `translate` / `slot` / `part` / `spellcheck` / `autofocus` | **已支持（R34 / R211）**：读写都落到属性（`el.hidden = true` → `hasAttribute('hidden')`）；布尔属性读回真布尔（`el.hidden === false` 成立） | —— | 已支持 |
| CSSOM 集合的可迭代性 | `[...document.styleSheets]`、`[...sheet.cssRules]`、`[...el.attributes]` 可用 | **已支持（2026-11-11）**：`StyleSheetList`/`CSSRuleList`/`MediaList`/`NamedNodeMap`/`FileList`/`DOMTokenList`/`RadioNodeList` 在 prelude 里装了 `values/keys/entries/@@iterator`（`length` + 索引本来由 C 侧回答）。GitHub 的 core bundle 有 `() => [...document.documentElement.attributes]`，之前抛 `TypeError: not iterable` |
| `element.attributes` / `Attr` | **已支持（G1-2，2026-11-11；R189 补命名属性）**：真 `NamedNodeMap`（`instanceof`/`[object NamedNodeMap]`/identity/`length`/`item()`/`getNamedItem()`/`setNamedItem`/`removeNamedItem`/`*NS`/索引 own key/live），元素是**真 `Attr`**（`nodeType 2`、`name`/`value`/`ownerElement`/`specified`，写 `value` 落元素）；`attributes[name]` 也返回该 `Attr`（Chrome 语义；此前 undefined，jQuery 1.x 的 `attributes[eventName].expando` 探测直接抛错）。⚠ `Attr.style` 仍是 undefined |
| `getAttributeNode()` / `getAttributeNS()` / `setAttributeNS()` / `getClientRects()` | 分别返回 Attr 节点 / 命名空间属性 / 设置 / 矩形列表 | **已支持（2026-11-11）**：`getAttributeNode` 返回真 `Attr`（无则 `null`）；`*NS` 走 WebCore 的 `get/setAttributeNS`（HTML 上 `getAttributeNS` 用 **localName**，如 `href`）；`getClientRects()` 返回只含一个 `getBoundingClientRect()` 结果的数组 |
| `document.getElementsByName(name)` | 返回 name 属性匹配的元素列表 | **已支持（2026-11-11）**：静态 `NodeList`（`length`/`[i]`/`item`/迭代器）；Chrome 的是活集合，调用方通常只用 `[0]`/`length` |
| `removeChild()` / `replaceChild()` 返回值 | 分别返回被移除 / 被替换的节点 | **已支持（2026-11-11）**：此前返回 undefined，链式调用（GitHub 的 `pb-*`）会炸 |
| `getAttributeNames()` / `toggleAttribute()` / `nodeValue` / `offsetParent` / `scrollIntoView()` / `classList.replace()` | **已支持（R34）**；⚠ `scrollIntoView()` 只是存在（R82 实测滚动前后 `getBoundingClientRect().top` 不变，**不滚动**） | —— | 部分 |
| 文档滚动：`documentElement.scrollTop` / `body.scrollTop` / `window.scrollTo/scrollBy` / `pageYOffset` / `scrollX/Y` | **已支持（R82）**：`scrollTop/Left` 在 html/body 上路由到 `FrameView::setContentsPos`，`getBoundingClientRect()` 返回视口坐标（滚动后为负值），`pageYOffset/scrollY` 是实时 getter | 修前这四条全是 no-op（`scrollTop` 读回 0，滚动后 rect 不变） | 已支持 |
| `Element.scrollTo()` / `Element.scrollBy()`（任意滚动容器） | 与 `scrollTop/Left` 一致：`d.scrollTo(0,40)` 后 `scrollTop=40`，`scrollBy` 相对偏移；也接受 `{left,top}` | **已修（R190）**：2008 Element IDL 没有这两个方法，百度埋点对临时元素调用 `t_in.scrollTo(0,0)` 直接 `TypeError`。prelude 在 `Element.prototype` 上按 scrollTop/Left 实现（`behavior:'smooth'` 忽略） | 已支持 |
| `window[id]` / `window[name]` 命名属性（`<input id="q">` → `window.q`） | **缺失**：`typeof window.q === 'undefined'`（Chrome 返回元素）；`document.getElementById` 正常 | 缺口，P1：老站点/内联脚本常直接写 `q.value`、`form.name`，在 agave 里抛 `ReferenceError`（R190 写测试页时踩到）。修法方向：Window 对象的命名属性钩子（类似 `namedMapGetter`），按文档里 id/name 查元素，注意与全局变量/内建属性优先级 | 未支持 |
| `document.currentScript` | **已支持（R95）**：脚本执行期间是那个 `<script>` 元素（内联/外链/`defer`/`async`/动态插入/嵌套插入/`eval`/`new Function` 都算），模块与脚本返回之后是 `null` | 靠它取自己 `src` / `data-*` 的 JSONP、上报 SDK、懒加载器；微任务里读到的值与 Chrome 不同（Chrome 仍看得见元素，见 R95） | 已支持 |
| `document.baseURI` / `Node.baseURI` | **已支持（R176）**：文档的 **base URL**（`<base href>` 生效），元素与文本节点都回答同一个值；`documentURI` 仍报文档 URL | monaco playground 的 bundle 顶部就求值 `document.baseURI.toString()`，缺了整页模块停摆 | 已支持（`tools/pages/cap_baseuri.html`，接在 `run_script_mode_tests`） |
| HTML import map（`<script type="importmap">`） | **已支持（R176）**：`imports` 的精确匹配 + 尾斜杠前缀（最长前缀优先），目标按文档 base URL 解析，`file://` 文档译成 engine 空间；只认每个文档**第一张** map | GitHub 用 map 把 `react`/`react-dom/client` 映到 assets；没有它裸名被当路径（`Cannot open module: react`），React 入口全灭 | 部分（无 `scopes`；map 必须内联且早于第一个模块） |
| `URLSearchParams`（agave 的包装类） | **已支持（R176）**：`polyfills.js` 的包装类（为 `class X extends URLSearchParams` 而存在）补齐 `Symbol.iterator` / `size` / `Symbol.toStringTag` | 解构 / `for...of` / spread 之前抛 `not iterable`（monaco playground） | 已支持 |
| iframe/frame realm 的 web 全局 | **已支持（R176）**：子 realm 首次绑定从**父 realm** 复制 30 个 web 全局（URL、URLSearchParams、TextEncoder/Decoder、atob/btoa、Blob/File/FileReader、FormData、Headers、Request/Response、WebSocket、EventSource、MessageChannel/Port、BroadcastChannel、structuredClone、crypto、EventTarget、AbortController/Signal、DOMException、各种 Stream），只补缺失项 | frame 里裸 `URLSearchParams`/`TextEncoder` 等 ReferenceError（monaco 的 isolated-playground iframe 就是这么死的） | 已支持（`tools/pages/cap_polyfills.html`）；`URLPattern`/`FileReader` 引擎本身没有，见 §1.1 |
| `XMLHttpRequest` 的 `responseText` / `response` | **已支持（R96）**：异步路径按 `responseType` 分派 —— `''`/`text`/`json` 时 `responseText` 是解码后的 UTF-8 文本（`json` 再 `JSON.parse`）；`arraybuffer`/`blob` 给二进制。`responseType` 为 `json`/`blob`/`arraybuffer` 时读 `responseText` 抛 `InvalidStateError`（`DOMException`） | 读接口返回、`xhr.responseType='json'` 的库 | 已支持 |
| `XHR.getResponseHeader` / `getAllResponseHeaders` / `overrideMimeType` / `statusText` / `readyState` | **已支持（R97）**，逐项与 Chrome 对拍：`getResponseHeader` 大小写不敏感、缺失返回 `null`、`readyState < 2` 时返回 `null`；`getAllResponseHeaders` 是 **小写名 + 按名排序 + `name: value\r\n` + 结尾 CRLF**，空时 `""`；`Set-Cookie` 两个访问器都过滤掉（Chrome 同样）；`statusText` 来自网络层（`ResourceHandleNet` 按状态码补标准 reason phrase）；`open()` 重置 status/头/`responseText`；`readyState` 走 `1,2,3,4`；`overrideMimeType` 的 charset 优先于 `Content-Type` 解码（但 `getResponseHeader('Content-Type')` 仍报原头） | 依赖响应头分页/判类型的库（多数 SDK） | 已支持 |
| `Set-Cookie`（同一响应多条 + 任意子资源） | 百度首次访问后 `document.cookie` 有 `BAIDUID=…:FG=1`（同时有 BIDUPSID/PSTM/ZFY/H_PS_PSSID）；本地 `/cookie` 一次返回 `A=1`/`B=2` 两条都可见 | **已修（R190）**：①`ResourceResponse` 用 `HTTPHeaderMap`（一个名字一个值），`fillResponse()` 直接 `setHTTPHeaderField` 把多条 `Set-Cookie` 覆盖成最后一条；现在按 `\n` 拼接保留全部，ant cookie jar 逐行解析。②ant 的 cookie jar 原来只从 XHR 和 `document.cookie` 写入，**script/img 等子资源响应里的 Set-Cookie 全丢**（百度的 BAIDUID 由 `hector.baidu.com/a.js` 响应设置）；`ResourceHandleNet::fillResponse()` 现在对每个响应调用 `AntRuntime::addCookiesFromResponse(url, …)`，默认 domain 取响应 host 而不是文档 host | 百度首页的 `Cookie.get("BAIDUID").match(...)`、依赖登录/追踪 cookie 的站点；**这也是百度 `data-normal-placeholder` 一直为空的真正原因** | 已支持（`tools/multi_cookie_server.py` + `run_xhr_tests.ps1` 的 `cap_multi_cookie.html`） |
| `TextDecoder` 的编码标签 | **部分（R98）**：`utf-8`/`latin1`/`iso-8859-1`/`windows-1252`/`utf-16le` 由 ant 自带；`gbk`/`gb2312`/`gb18030`/`big5`/`euc-kr`/`euc-jp` 走宿主 provider（ant 只留挂载点，码表用 WebCore 现成的，进程里只有一份）。`shift_jis` 能构造但**解码错字**（`97 5C` 应是 `予` 却解成 `椿`）—— WebCore `shiftjis_conv_to_uchar` 的行列换算有误，是既有缺陷 | GBK 接口现在正常；**日文 Shift_JIS 页面仍乱码** | 部分支持；shift_jis 缺口，P1 |
| 文档编码：BOM / HTTP `Content-Type` charset / `<meta charset>` / `@charset` 的优先级 | **已支持（R164）**：native 后端把响应头的 charset 填进 `ResourceResponse`（以前只有 curl 后端做），`TextResourceDecoder` 把 transport 层（BOM / 响应头 / 用户选择）当权威，`<meta>`/`@charset` 只在没有任何 transport 信息时补位。`document.characterSet` / `charset` / `inputEncoding` 返回真实规范名（以前前者是 `""`、`inputEncoding` 是 `undefined`） | renjian.163.com 的 UTF-8 响应 + 过期 `meta charset=gbk`、以及 head 里根本没有 meta 的 163 文章页，都从整页乱码恢复 | 已支持（`tools/run_encoding_tests.ps1`，5 组对拍/断言）。剩余：Shift_JIS 码表换算仍是 R98 的缺口 |
| `document.readyState` / `document.body` / `document.head` | **已支持（R93）**：`readyState` 是真实状态 `loading` → `interactive` → `complete`（WebKit 2008 的中间态原名 `loaded`，对外按标准报 `interactive`）；`<body>` 尚未解析时 `document.body` 是 **`null`**（不是 `undefined`），`document.head` 同理 | —— | 已支持 |
| `XMLHttpRequest` 的 `timeout` / `abort()`、`fetch()` 的 `AbortSignal` | **已支持（R107）**：`xhr.timeout` 是 JS 侧计时器（到点 `readystatechange` → `timeout` → `loadend`，`status=0`），并通过 `__agbHttpAbort(id)` **真的关掉底层请求**（所以不受 WinHTTP ~4 s 的超时精度影响）；`xhr.abort()` 同样先断底层再发 `abort`/`loadend`；`fetch(url,{signal})` 接通 `AbortController`，abort 后以 `AbortError` 拒绝。**R214**：`fetch(input)` 现在接受 URL 对象（读 `.href`，此前只读 `.url` → `new URL(...)` 被解析成空地址导致 Session Explorer 所有请求 network error）与 `{url}` Request-like 对象。未做：`AbortSignal.timeout()` 若 ant 不提供需要 polyfill | 轮询/上传/带超时的 SDK 不再挂死 | 已支持 |
| 页面生命周期事件（`pageshow` / `pagehide` / `visibilitychange` / `beforeunload` / `unload`） | **已支持（R106）**，顺序按 Chrome 132 实测对齐（`tools/chrome_lifecycle.py`）：导航/刷新时 `beforeunload` → `pagehide{persisted:false}` → `visibilitychange(hidden)` → `unload`，新文档 `load` → `pageshow{persisted:false}`；每个 frame 都有自己的 `pagehide`/`unload`（iframe 导航时旧 realm 先收尾再丢弃）；切 tab 只有 `visibilitychange`（`agave_webview_set_visible`）。**`navigator.sendBeacon` 没有**：在 `pagehide` 里发最后一份日志的页面会抛 `undefined is not a function`（`fetch(keepalive)` 也会被 realm 拆除取消） | 统计/埋点类库在卸载时静默丢数据 | 部分支持；sendBeacon 是缺口，见 [plan-roadmap.md](plan-roadmap.md) |
| `document.activeElement` / `hasFocus()` / `visibilityState` / `importNode` / `adoptNode` / `elementFromPoint` | **已支持（R34/R106）**：`visibilityState`/`hidden` 是真实状态——控件 `agave_webview_set_visible()` 切 tab 时更新并派发 `visibilitychange`（`macross_view_set_visible` → `AntRuntime::setViewVisible`），导航收尾时也会先转 `hidden` 再发 `unload`；`activeElement` 无焦点时回落到 `body` | 后台 tab 的页面现在能真正看到 `hidden` | 已支持 |
| `document.fonts` | **桩（R34）**：`{status:'loaded', ready:已 resolve, add/delete/check/forEach}`。没有 web font 加载，`ready` 立即兑现 | 用 `await document.fonts.ready` 的页面不再挂住；但 `fonts.load()` 不会真的加载字体 | 桩 |
| `navigator.clipboard.writeText` / `document.execCommand` | **writeText 已支持**（2026-11-07）：prelude polyfill → 宿主全局 `__agbClipboardSetText`（`AntRuntime.cpp`）→ 控件 `cb_clipboard_set_data`（`CF_UNICODETEXT`，与 Ctrl+C 同一条路，跑在引擎线程）。**execCommand 已支持（R175）**：`selectAll/copy/cut/paste/delete` 和 `Move*` 系列走 `Editor::execCommand`，命令名大小写不敏感（Chrome 的 `'copy'` 也能命中）；`queryCommandSupported/Enabled` 从同一张命令表回答（不再谎报），`queryCommandState` 恒 `false`（没有富文本样式状态）。`write()` 恒 reject（没有 DataTransfer/Blob 路径）；`readText()` / `read()` 仍没有 | 站点「复制」「全选」按钮现在能用；页面**主动读**剪贴板（「粘贴」按钮）仍不可用（键盘 / `execCommand('paste')` 可以） | 部分支持 |
| `window.getSelection` / `document.getSelection` / `Selection` | **已支持（R175）**：`AntRuntime.cpp` 把 WebCore 的 `DOMSelection` 包成 live wrapper（与 `CSSStyleSheet` 同类），每次读都是当前选区；`toString/type/rangeCount/isCollapsed/anchorNode/anchorOffset/focusNode/focusOffset`、`getRangeAt/addRange/removeAllRanges/empty/collapse/collapseToStart/collapseToEnd/extend/setBaseAndExtent/setPosition/selectAllChildren/containsNode/deleteFromDocument/modify` 全有，`window.getSelection() === document.getSelection()` | **限制**：只有单 range（2008 的选择模型不支持不连续选区，`addRange` 只合并/替换）；中文双击按 UAX#29 每字一段（Chrome 有 ICU 词典，通常选 2 个字词）；`modify()` 的粒度与 Chrome 有细微差异 | 已支持 |
| `document.createRange` / `Range` | **已支持（R175）**：真正的 `WebCore::Range`。`startContainer/startOffset/endContainer/endOffset/collapsed/commonAncestorContainer`、`setStart/setEnd/setStartBefore/setStartAfter/setEndBefore/setEndAfter`、`selectNode/selectNodeContents/collapse/cloneRange/detach/toString/compareBoundaryPoints/createContextualFragment/insertNode/surroundContents`、`getBoundingClientRect/getClientRects`（视口坐标，取行盒高度，与 Chrome 的 Range 矩形一致；宽高随字体度量） | **限制**：Range 的生命周期由文档托管（ant GC 没有 finalizer，文档卸载时统一 deref）；没有全局 `Range` 构造器，`document.createRange() instanceof Range` 为 false（polyfills 的桩还在） | 已支持 |
| `document.createTreeWalker` / `TreeWalker` / `NodeFilter` | **已支持（R188）**：直接用 WebCore 2008 的遍历引擎（`Document::createTreeWalker` + `TreeWalker`/`NodeFilter`）；ant 侧只补接口类与绑定，filter 支持函数或 `{acceptNode}`（`AntNodeFilterCondition` 回调 JS），`root/whatToShow/filter/currentNode/expandEntityReferences`、`parentNode/firstChild/lastChild/previousSibling/nextSibling/previousNode/nextNode` 齐全；`NodeFilter` 常量对象由 prelude 提供（`typeof NodeFilter === 'function'`、`FILTER_*`/`SHOW_*`）。顺带修了 WebCore `parentNode()` 不返回 root 的问题（Chrome 返回） | 已知：`currentNode = null` 不抛 TypeError（setter 返回值被桥忽略） | 已支持（`run_shadow_tests`） |
| `Element.requestFullscreen` / `document.exitFullscreen` | **已支持（R188，DOM 语义）**：`document.fullscreenElement`/`fullscreenEnabled` 真状态，成功时设置/清空并派发 `fullscreenchange`；Promise 由 prelude 包装，状态变更放在 task 里（与 Chrome 一样，调用后同步读仍是 null）；`webkitRequestFullscreen`/`webkitExitFullscreen` 别名 | **限制**：壳没有无边框窗口回调，窗口本身不进入全屏（宿主可监听 `fullscreenchange` 自行处理）；权限策略永远 `fullscreenEnabled=true` | 已支持（`run_shadow_tests`） |
| `user-select`（无前缀）/ `-webkit-user-select` | **已支持（R175）**：无前缀写法进 `CSSGrammar` 别名表；`Node::canStartSelection()` 按渲染样式拒绝 `none`，而 `user-select:none` 容器里 `user-select:text` 的子元素仍可选；`none` 的文字既不能起选也进不了 `Ctrl+C` | 拖拽**跨过** `user-select:none` 段落时选区仍把那一段文字包括进来（Chrome 会跳过）——已知差异 | 部分支持 |
| `window.open` / `<a target>` / `window.close` | **已支持（R158，local 与 process 两个后端）**：`<a target="…">` 由 `HTMLAnchorElement` 决定同 tab 还是新窗口（中键/ctrl/cmd 等同 `_blank`），`_document.baseTarget` 兜底；具名 target（`target="foo"`、`window.open(url,"foo")`、`<form target>`）在**控件的窗口注册表**里查，命中就往那个 tab 导航并回调 `on_activate_view` 让宿主切过去，没命中才建新窗口；`window.open` 返回一个 stub 窗口对象（`closed`/`focus`/`close`/`postMessage`），`window.close()` → `on_close_window` | 没有 `window.opener`（S4 WindowProxy），也没有 `rel=noopener/noreferrer` 语义；`window.open` 的 features/尺寸不生效（宿主自己决定 tab 还是窗口）；具名窗口不跨进程重启保留 | 部分支持（opener 是缺口，见 [plan-roadmap.md](plan-roadmap.md)） |
| `el.onload = fn` 等事件处理属性 | **已修（R27）**：`hits=11`（属性 + addEventListener 都触发）；此前只有 `addEventListener` 生效，`onload` 是静默 expando | —— | 已支持 |
| HTML 属性事件 handler（`<body onresize="…">`、`<textarea onkeydown="…">`、`onclick="…"`） | **已修（R190）**：`Document::createHTMLEventListener()` 在 ant 后端原来直接返回 0（只走遗留 KJSProxy），内容属性被解析却从不注册；现在编译成 `(function(event){…})` 放进 `setNodeEventHandler` 同一张表，`this`=元素、`event`=事件对象，属性删除/置空会清掉 handler。`onkeydown` 里的 `event.preventDefault()` 与 `addEventListener` 同等生效 | 百度搜索框的 `onkeydown` 防 Enter 换行、老站点用属性 handler 与页面 JS 交换状态 | 已支持（复测：`cap_inline_events.html` + `run_typing_tests.ps1`） |

### 1.1 连 shim 都没有（feature detect 会走 fallback）

`ResizeObserver`、`IntersectionObserver`、`PerformanceObserver`、`caches`、`Notification`、
`geolocation`、`FileReader`、`OffscreenCanvas`、
`AudioContext`/`speechSynthesis`、`print`、`Temporal`、`WebGL`。

`navigator.mediaCapabilities`（`decodingInfo`/`encodingInfo` 都返回
`{supported:false,smooth:false,powerEfficient:false}`）与 `navigator.bluetooth`
（`getAvailability()` 返回 `Promise<false>`，`requestDevice()` reject）是 **R190 的
行为桩**：Chrome 桌面版有这两个对象，feature detect 读 `.encodingInfo`/
`.getAvailability` 时不该 `TypeError`。真正的能力（编码探测/蓝牙）没有。
`window.devicePixelRatio` 从 R194 起是**真值**（用户缩放 × 显示 DPI/96，
走 `__agbDevicePixelRatio`），不再是 prelude 的常量 1。

**Web Components（P0，issues #18）现状**：`customElements`（**已支持**，阶段 A：`define/get/getName/whenDefined/upgrade` + **构造器执行**（`new X()`/`super()` 走"分配/接管元素"，类字段如 `this.delegate` 因此存在）+
`connectedCallback`/`disconnectedCallback`/`attributeChangedCallback`/`adoptedCallback` 的宿主侧分发 + `createElement` 升级）、
`HTMLTemplateElement`（**已支持**，阶段 B）、`attachShadow`/`ShadowRoot`（**已支持**，阶段 C，务实版，见下）；
阶段 D（**已支持 2026-11-11**）：构造式 `CSSStyleSheet`（`new CSSStyleSheet()`、`replaceSync`/`replace`）与
`document.adoptedStyleSheets`/`shadowRoot.adoptedStyleSheets`（设值后按目标注入一个 `<style>`，`replaceSync` 会重新应用；
非构造式 sheet 抛 `TypeError`）。⚠ 没有样式作用域引擎：adopted 样式对目标文档/宿主全局生效，`cssRules` 在**构造式** sheet 上不可读。GitHub 首页原先的
`ReferenceError: 'customElements' is not defined` 已消失。

**`attachShadow` / `ShadowRoot` 已支持（2026-11-11，issues #18 phase C + #27）**：`attachShadow({mode})` 返回
真 `ShadowRoot`（`instanceof ShadowRoot`/`DocumentFragment`、`[object ShadowRoot]`），`host`/`mode`/`innerHTML`/
`querySelector(All)`/`appendChild`/`replaceChildren`/`childNodes` 可用；`host.shadowRoot` 只在 open 模式暴露；
重复 attach → `NotSupportedError`、非法 mode → `TypeError`、`<a>/<img>/<input>…` 泊位 → `NotSupportedError`。
**样式作用域 / 分发（#27）**：`<style>` sheet 记住所在 shadow 树的 scope（`CSSStyleSheet::shadowScope`），
规则只匹配同一棵树；页面规则进不了组件树、组件规则出不去，UA 规则（scope -1）两边都生效。
`:host`/`:host(...)`、`::slotted(...)`、`::part(...)` 在选择器文本里改写后参与匹配（`:host` 走 PseudoHost，
`::slotted` 给已分发节点加 `data-agb-slotted`，`::part` 改写成 `[part~="name"]`）。**级联上下文（R214）**：
`:host` 的普通声明与页面（外层树）规则冲突时外层赢；`!important` 时 shadow（内层）赢——`CSSStyleSelector`
按声明的 shadow scope 与元素自身 `shadowScope()` 分层（同层内仍按 specificity/源顺序），不再让后加入的
`:host { position:relative }` 盖掉页面 `.sx-wide { position:absolute; inset:0 }` 导致整页高度塌成 0。
**slot 分发**：`assignedNodes()`/
`assignedElements()`/`assignedSlot` 返回真实分配，未分配的 light 节点移入隐藏 fragment，`slotchange` 在微任务里
每 slot 一次；`host.innerHTML` 只换 light DOM，`shadowRoot.innerHTML` 只换组件树。**flat tree 布局（R216）**：
已分配 light 节点物理放进 `<slot>` 子节点（使 `slot.cs-slot{display:flex}` 等布局生效），`elementDidInsert` 对带
`data-agb-slotted` 的 light 节点跳过 shadow scope 标记，文档规则继续命中；`display:contents`（`slot`）在
`modernKeywordID`/`CSSStyleSelector` 里近似为 `BLOCK`（不再落成未知值 `NONE`）。⚠ **仍与 Chrome 不同的地方**：
①shadow 内容在物理上仍是宿主的子节点（渲染路径不新建 shadow tree），所以 `host.childNodes` 能看到组件节点、
`document.querySelectorAll` 也能命中它们；②light 节点物理嵌套进 `<slot>` 后 `host.removeChild` 等 API 语义与
Chrome 不完全一致，且 `display:contents` 仅近似为 `BLOCK`（无真正无盒语义）；③`::part` 依赖
`[part~=]` 后代改写，跨组件同名 part 会串扰；④`:host-context()` 未实现；⑤窗口级全屏没有接（见
`requestFullscreen`）。另修 `name` 属性反射（R216，WB CollapsibleSplit 命名 slot）。回归：`run_shadow_tests`（40 条断言）。

**`HTMLTemplateElement` 已支持（2026-11-11，issues #18 phase B）**：真接口类（IDL 表 + `tag→class` 映射），
`content` 是懒创建的 `DocumentFragment`（解析器塞进元素的子节点在首次访问时搬进 content，和 Chrome 的模板内容一致），
`innerHTML` 读写走 content，`cloneNode(true)` 深拷 content。⚠ 这是 facade 层实现：WebCore 没有 `templateTag`/模板内容模式，
`template.appendChild()` 之后仍在元素上（Chrome 同）。

**`indexedDB` 是桩**（见 §1 `indexedDB.open` 行）：请求对象没有 `addEventListener`，deepseek 的
`n=indexedDB.deleteDatabase(t); n.addEventListener("blocked",…)` 会抛 `undefined is not a function`（issues #20）。

**`JSON.stringify(DOM 节点)` 与 Chrome 一致返回 `{}`**（R188 发现并修复）：ant 的 `JSON.stringify`/reviver 曾按
for-in 枚举（含原型链），节点的原型 accessor（`style` → `style.__agbElement` → 节点）会被当成循环；现在按
`EnumerableOwnPropertyNames` 只枚举 **own enumerable** 键（ant 仓 `967e7f48`，测试
`tests/test_json_own_keys.cjs`）。节点、`NodeList`（`{"0":{}}`）与数组（`[{}]`）的序列化都与 Chrome 逐字一致。

**媒体元素（`<video>`/`<audio>`/`<source>`/`<track>`）已有实现**：元素类、常用 API、
容器头元数据（MP4/WebM/MKV）、`textTracks` + WebVTT cue，尺寸与 Chrome 对齐；
**真实播放**用 ffmpeg + waveOut（音频出声、视频逐帧绘制、时钟/暂停/seek/ended 都由媒体时钟驱动，
没装 ffmpeg 时退回内部定时器模拟）。
**仍未实现**：渐进式/流式播放（远程媒体先整段下载）、`object-fit` 裁剪、音画严格同步、
`MediaSource`(MSE)、EME、WebAudio、原生控件皮肤、字幕绘制、`requestVideoFrameCallback`。
详见 [arch-media.md](arch-media.md)，复测 `pwsh -File tools/run_media_tests.ps1`（API/几何）
与 `pwsh -File tools/run_media_real_tests.ps1`（真实播放）。

**`<canvas>` 部分可用**：`fillRect`/路径/颜色能画（`debug/canvas_fill.html` 像素验证），
但 **`drawImage(<img>)` 画不出东西**、`getImageData()` 也不存在（`undefined`）——
`CanvasRenderingContext2D::drawImage` 走到 `GraphicsContext::drawImage` 之后没有任何像素落地，
与 R138 的异步解码无关（关掉 `AGB_IMG_ASYNC` 同样不画；canvas 本来就走内联同步路径）。
`fillText`/`measureText` 仍缺（见 [plan-roadmap.md](plan-roadmap.md) 的 canvas 项）。
另有一个**默认关闭**的渐进式重绘（progressive repaint）模式：`AGB_PROGRESSIVE_CANVAS=tile16` 时每帧首个大 `fillRect`
按 16×16 tile16 调度逐帧更新，未选中像素保留上一帧；底层是 Picasso `ps_set_repaint_mask`。
渐进式重绘也接进了 **CSS 背景**：面积 >320×480 的页面级（根/`body`）背景默认走 tile16
（纯色/渐变/背景图，`WebView::paintView` 整帧遮罩，首帧及背景/几何/滚动变化整帧绘制，
周期内新脏区会补完 tile），`AGB_PROGRESSIVE_BACKGROUND=0` 可关闭。Picasso 的 `ps_canvas_bitblt`/
阴影最终合成都已支持重绘掩码。详见 [ref-progressive-repaint.md](ref-progressive-repaint.md)，回归
`tools/run_progressive_canvas_tests.ps1`、`tools/run_progressive_background_tests.ps1`。
复测页：`debug/canvas_drawimage.html`（`big_image.jpg` 画进 canvas）。

`Audio` 全局构造器在 `prelude.js` 里：`new Audio(src)` 返回真正的 `<audio>` 元素
（此前是 `undefined`，Howler/video.js 这类库会在碰 DOM 前就抛错）。

`WebSocket`/`EventSource`/`BroadcastChannel` 存在（ant 原生，走 libuv），但浏览器里没有对应的 socket
事件泵；构造不抛错、连接行为未验证，属于"探测通过但连不上"的静默失败。

定位锚点（已修项只给锚点，不再列"差什么"）：

- 集合 / 表单 / 图片 / 文本 / 反射属性 / 元素树 / `activeElement`：R34，`AntRuntime.cpp` 的
  `titleGetter` / `nodeGetter` / `g_nodeClass` / `documentObjectFor`。
- 动态建脚本/link 的 IDL 反射（R108）：`s.type/.rel/.media/.charset/.as` 字符串落属性、
  `s.async/.defer` 真布尔（falsy 移除属性、`=== true` 可判）；`AntRuntime.cpp` 的
  `nodeGetter` / `nodeSetter`，桥侧布尔判定/构造 `antb_is_boolean` / `antb_make_boolean`。
- History state：R36，`AntRuntime.cpp` 的 `sessionHistory` / `historyPushState` / `historyBack/Forward`。
- 选择器：R35，`src/javascript/ant_backend/AgbSelector.h`。
- frame window / `contentWindow`：R31/R34，`windowObjectFor` / `documentObjectFor` /
  `HTMLFrameOwnerElement::contentDocument()`。
- storage：写入在文档 teardown 落盘、读取只在 engine 重建时发生（跨进程能读到旧值，同进程导航读不到）。
- `window.postMessage`：`prelude.js` 的 `g.postMessage` → `__agbFramePostMessage`；
  宿主桥 `agavePostMessage` 是页面→壳，两个方向不要混。
- 缩放图片：R29，`src/webcore/platform/picasso/ImagePS.cpp` 的 `draw_scaled_image()`。
- 事件处理属性：R27，`AntRuntime.cpp` 的 `nodeSetter` / `nodeGetter` `on*` 分支。

### 输入事件（`tools/pages/cap_input_events.html`）

一条命令复测（真实按键，不是合成事件）：

```powershell
agave_shell.exe --probe ../tools/pages/cap_input_events.html --keys "abc"     --eval "probeExit(window.reportInputEvents())" --wait 300
agave_shell.exe --probe ../tools/pages/cap_input_events.html     --pre-eval "document.getElementById('c').focus()" --keys "y"     --eval "probeExit(window.reportInputEvents())" --wait 300
```

| 能力 | 现状 | 备注 |
|---|---|---|
| `addEventListener` / `on*` 属性 / capture / bubble / `stopPropagation` / `removeEventListener` | **支持** | 16 种类型全通（`#a`–`#j` 用例） |
| `{once:true}` | **支持**（R45） | 引擎派发与 JS `dispatchEvent` 两条路径都会摘除 |
| `event.key` / `event.code` | **支持**（R45） | 由 `keyIdentifier()`+`charCode()`+shift 推出（`a`/`Enter`/`ArrowLeft`/`KeyA`/`Digit1`） |
| Enter 的 `keypress` 与默认动作（`input`/`textarea`） | `keydown(13) → keypress(13:13) → 默认插入`；textarea 一次 Enter 只加一个 `\n`，光标在新行；`keypress.preventDefault()` 可取消插入 | **已修（R190）**：以前 Enter 在 keydown 里被映射成 `InsertNewline` 命令（`ScanCodeMap`），WM_CHAR 的 CR 又被 `WebView::textInput` 当控制字符丢掉 → **没有 keypress**（百度按 keypress 搜索的处理器从不执行），而且一次 Enter 会插两个 `\n`（`InsertLineBreakCommand` 的 text 分支把 `\n` 节点克隆了一次）。现在 Enter 从 keydown 命令表移除，WM_CHAR 以 CR 进入 `handleCharacterEvent`（keypress charCode/keyCode=13），默认插入时归一成 LF；textarea 的 `\n` 只插一次，末尾补一个 `<br>` 让新行有光标位置 | 依赖 Enter keypress 的搜索框/聊天框；`run_typing_tests.ps1` 的 `textarea`/`inline handler` 用例 | 已支持 |
| `event.isTrusted` | **支持**（R45 + 2026-11-10） | 用户真实操作（引擎派发）为 `true`；脚本调用 `el.click()`/`focus()`/`blur()` 与 JS `dispatchEvent` 为 `false` |
| `dispatchEvent()` 冒泡 | **支持（2026-11-10）** | 按 `event.bubbles` 逐级向上（`eventPhase=3`、`currentTarget`=当前祖先、`stopPropagation()` 阻断），非冒泡事件停在 target 的 phase 2；返回后 `currentTarget`/`eventPhase` 复位 |
| 鼠标事件的接口 | **支持（2026-11-10）** | 引擎派发的 mouse 事件是 `PointerEvent` 实例（`instanceof MouseEvent` 仍成立），`pointerType` 真实鼠标 `"mouse"`、脚本 `el.click()` 为 `""`，`pointerId=1`/`isPrimary=true` |
| `beforeinput` + `data`/`inputType` + `preventDefault` 取消插入 | **支持**（R45） | 由 `textInput` 映射；`#c` 用例 `c[val="",prevented=1]` |
| `input` 事件的 `inputType`/`data` | **支持**（R45） | `inputType="insertText"`，`data` 取自同一次 `textInput` |
| `keydown` 的 `preventDefault` 拦字符 | **支持** | `#b` 用例 `b[val="",prevented=1]` |
| `select` / `selectionchange` | **`selectionchange` 已支持（R175）**：document 上的监听器在选区变化时收到事件（`Frame::respondToChangedSelection` → `AntRuntime::dispatchDocumentEvent`；拖拽每个 move 一次，处理函数里再改选区不会递归）。`select`（`<input>`/`<textarea>` 自己的选区事件）仍不派发 | 用 `selectionchange` 启用/禁用「复制」按钮的站点现在正确 | 部分支持 |
| `<select>`（menu list）：点开下拉、`value`/`selectedIndex`/`options`/`length`/`type`、`option.value`/`text`/`index`/`selected`、`change` | **已支持（R133）** | 菜单由引擎画在 view 自己的 surface 上（无宿主窗口），点击/方向键/回车/ESC 都可用，`--probe --click` 可回归（`tools/pages/form_select.html`）。**仍缺**：type-ahead（键入字母跳转）、滚轮滚菜单列表、贴近视口底部时向上翻转、`size>1`/`multiple` 的 list box 未回归 |
| `change` | 支持（失焦时） | 未在测试页覆盖（需要 blur 用例） |
| `paste`/`cut`/`copy` | 合成事件可派发；**写**：`navigator.clipboard.writeText`（见 §1）、`Ctrl+C`/`Ctrl+X`、`document.execCommand('copy'|'cut')` → `Editor::copy/cut` → Pasteboard → `cb_clipboard_set_data`；**读**：`Ctrl+V`/`Shift+Insert`、`document.execCommand('paste')` → Pasteboard → `cb_clipboard_get_data`（R175 修了控件把 `WideCharToMultiByte` 的 NUL 算进去导致**读回永远为空**） | `ClipboardEvent` 对象没有（事件里拿不到 `clipboardData`），`navigator.clipboard.readText()` 仍缺 | 部分 |
| 事件顺序 | **`keydown > keyup > keypress > beforeinput > input`** | Chrome 是 `keydown > keypress > beforeinput > input > keyup`；宿主按键投递顺序所致 |
| `document.createEvent` / `new MouseEvent()` | **已支持（R172，prelude shim）** | `document.createEvent('CustomEvent')` + `initCustomEvent`（含 `detail`）是 Svelte `createEventDispatcher` / vConsole 开关的路径；`Event`/`MouseEvent`/`KeyboardEvent` 构造函数可用，`dispatchEvent` 本身可用（R45）。残留：legacy 的 `initMouseEvent` / `initUIEvent` 没实现（老库的 MouseEvents 路径），需要时再补 |

## 2. CSS

`cap_css.html` 当前输出：

```
grid=block transform=[] boxShadow=rgb(255, 0, 0) 0px 0px 4px sticky=sticky aspectHeight=90px
gap=8px isColor=rgb(1, 2, 3) whereColor=rgb(4, 5, 6) varColor=rgb(7, 8, 9)
varCascade=rgb(9, 8, 7) varInherit=rgb(1, 2, 3) boxSizing=border-box boxWidth=100 flexItemW=20
safeAlign=center safeItemY=427 absChildX=88 calcMinH=22px calcVarMinH=22px calcMixed=calc(100% - 24px)
bareMedia=2px schemeBg=rgb(0, 0, 200) mediaDark=1 mediaMin=1
```

（`schemeBg`/`mediaDark` 默认是**浅色**：`rgb(200, 0, 0)` / `0`。要跟系统走设 `AGB_COLOR_SCHEME=auto`，
要钉死设 `dark` / `light` —— 见 R86。）

| 特性 | 当前 computed | 判定 / 建议 |
|---|---|---|
| `display: grid` + `grid-column`/`grid-row` | `grid`（布局按 grid；`CSS.supports('display','grid')` 为 true）；computed `grid-template-*`/`grid-column` 仍为空 | **已支持（基础布局，R214/R218/R221）**：`RenderGrid` 支持列/行模板、`fr`/`repeat()`/`minmax()`/`auto-fill`、gap（auto-fill 轨道按 effectiveZoom 缩放、auto-height 收缩见 R213）；R218 新增 `grid-column`/`grid-row` 属性（259/260）与 `RenderStyle::m_gridColumn/m_gridRow`，`layoutGrid` 重写为行优先稀疏放置 + GridPlacement/span 聚合 + 列 `fr` 最小底限冻结分配 + 行高聚合；R221 新增 `grid-template-areas`/`grid-area`（261/262，命名区域矩阵 + 4 线号形式）与 `grid-template-rows`（px/fr/auto/minmax 轨道参与行高分配，含 WBKit 六区壳）；grid item `width:auto`（含 button 的 `Intrinsic`）按 cell 拉伸（`.sx-proj-card` 等宽）。仍有限：自动放置/子网格/line names/auto-fit 等完整 Grid 2 语义未覆盖、`grid-template-*`/`grid-column/row/area` computed 序列化仍为空；以 `tools/pages/layout/grid_*.html` 对拍为准 |
| `transform: translateX(10px)` | 绘制生效（computed 仍返回空） | **部分支持（R52/R55/R80）**：别名表补无前缀 `transform`，修掉 parseTransform 的三个上游 bug；translate/scale/rotate 在 `RenderBlock::paint()` 里按 transform-origin 合成矩阵绘制，**文字（字形）也走同一矩阵（R80：`Font::drawGlyphs()` 把线性部分塞进 picasso 的 text matrix）**。**限制**：hit-test 未映射、未建 stacking context、`getComputedStyle(el).transform` 仍为空；文字是**灰度抗锯齿**（R167；`AGB_FONT_AA=0` 回退旧的 1-bit mono），不是 ClearType |
| 图片格式（WebP） | `img`/CSS 背景里的 `.webp` 能解码并得到正确 `naturalWidth/Height` | **已支持（2026-11-11，issues #19）**：vendored **libwebp 1.4.0（BSD-3，`dist/src/webp`）** + `WebPImageDecoder`（VP8/VP8L/VP8X 首帧，`WebPGetInfo`/`WebPDecodeRGBA`），`createDecoder()` 嗅探 `RIFF....WEBP`；`tools/run_webp_tests.ps1` 三张 fixture 全绿。⚠ 动画 WebP 只解首帧；**AVIF 仍不支持** |
| `box-shadow: 0 0 4px red` / `0 10px 20px -5px`（spread） | `rgb(255, 0, 0) 0px 0px 4px` / `rgba(0, 0, 0, 0.3) 0px 10px 20px -5px` | **已支持（R11 + R189 + R191）**：R11 把 `box-shadow` 别名到 `-webkit-box-shadow`；R189 补第 4 个长度（spread）的解析、`ShadowData::spread`、绘制时外扩阴影形状与圆角半径、computed 序列化；R191 修“部分重绘时阴影 alpha 叠加变黑”（只在本次脏矩形包含完整阴影时画，否则把整块阴影排进下一帧）。⚠ 未做 `inset` 关键字；spread 对 overflow/脏矩形边界只覆盖了主路径（`RenderLayer`/`RenderReplaced`） |
| `color-mix(in srgb, var(--wb-bg-0) 62%, transparent)` | `rgba(37, 42, 50, 0.62)`（#252a32 @62%） | **已支持（R214）**：`CSSParser::rewriteColorMix()` 求值 `in srgb`/`in srgb-linear`，支持 hex（3/4/6/8）、`rgb()/rgba()`、常用 named 色与 `transparent`、百分比权重与 premultiplied alpha；含 `var()` 时登记为 `Document::addViewportCalc()` 模板变量，在元素级 `expandVariables()` 展开后求值（运行时改变量会重算）。WB 控件/ContextMenu/Modal/Tooltip 的 `box-shadow` 与 `border-color` 恢复计算值。⚠ 只支持 srgb/srgb-linear 与上述颜色语法（不支持 `in oklab/lch`、`currentColor` 等）；不支持时声明仍按原样丢弃 |
| `:focus-visible`（含 `:hover, :focus-visible` 组合与 `:host(:focus-visible)`） | 聚焦时命中；`CSS.supports('selector(:focus-visible)')` = true | **部分支持（R214）**：`CSSSelector` 新增 `PseudoFocusVisible`（匹配口径暂同 `:focus`），此前整条含该伪类的规则被丢弃（连 `:hover` 分支一起丢）。⚠ 不做键盘/鼠标输入模态判断：鼠标点击聚焦也会命中 focus-visible（现代浏览器主要给键盘焦点显示）；后续可加输入模态启发式 |
| `calc(100% - var(--x))` / `calc()` 运行时覆盖自定义属性 | 静态 800px；父级或元素自身改 `--x` 后立即重算（700px / 750px） | **已支持（R214/R215）**：含 `var()` 的 `calc()/min()/max()/clamp()` 不再被 `substituteCalcVariables` 冻结或被 2008 grammar 丢弃，而是登记到 `Document::addViewportCalc()` 模板变量，`expandVariables()` 时按元素当前自定义属性递归展开并折叠（`addViewportCalc` 去重避免内联样式膨胀）；`RenderStyle::inheritedNotEqual()` 纳入 `m_customProperties`，祖先自定义属性改变会让后代整棵子树重算（R215；修复前子元素 width/color-mix 保持旧值）。纯常量 tab 级替换仍用于静态自定义属性 |
| `100dvh` / `50svh` / `calc(100dvh - 100px)` | 1100x800 视口下 800px / 400px / 700px | **已支持（R214）**：`rewriteViewportUnits()` 与 `Document::substituteViewportUnitsInText()` 把 `d/s/l` 前缀视口单位（dv/s/l + w/h/min/max）归一到 `vw/vh/vmin/vmax`；桌面视口固定，与 Chrome 动态视口等价 |
| `env(safe-area-inset-*, fallback)` | fallback 值（缺省 0px） | **已支持（R217）**：`CSSParser::rewriteEnvFunctions()` 解析前把 `env(name[, fallback])` 替换成 fallback（支持嵌套括号），接入样式表/内联/var 模板/media；桌面不模拟真实 notch，按固定 fallback 处理 |
| `width/height: 100vw/100vh` | `100vw=1100px`、`50vh=400px`（resize 到 500x400 后是 `500x200`） | **已支持（R53/R69）**：vw/vh 是文档级 CSS 变量（`rewriteViewportUnits()` 写 `var(--vwunit-…)`，`Document::viewportCustomProperties()` 按当前 FrameView 尺寸给值），窗口 resize 时随样式重算；`vmin/vmax` 同。`calc(100vw - 100px)` 这类含 vw/vh 的 calc 由 `Document::addViewportCalc()` 存模板按视口代入（2008 语法没有 `+`/`-` 产出式，var-in-calc 进不了语法）。zoom 变化按 `effectiveZoom` 折算成 CSS px（R70）。`dvh/svh/lvh/dvw/svw/lvw` 也按同 kind 处理（桌面无动态工具栏，R214）。 |
| 嵌套自定义属性的 `calc()`（`--card: calc((var(--w) - var(--count) * var(--gap)) / var(--n))`） | `265.333px` | **已支持（R53/R214）**：`substituteCalcVariables`+`foldCalcConstants` 迭代 3 轮处理纯常量/静态 token；**含 var() 的 calc 不再在解析期冻结**，而是走 `Document::addViewportCalc()` 模板变量在元素级展开并按当前自定义属性折叠（运行时覆盖 --x 会重算，R214）；纯数字 `calc()` 也可折叠（`calc(3 - 1)`→2）；**含 `%` 的混合单位已支持（R54）**：`calc(100% - 24px)`、`calc(20px + 10%)`、`calc((100% - 20px)/2)`、`calc(100%/3)` 在布局期按包含块求值（`Length::Calculated`） |
| `flex-wrap: wrap`（含 flex 子项） | 按 contentWidth 断行、行内按 grow 分配 | **已支持（R54/R81）**：单行与换行共用一套三趟布局（basis/floor/ceiling → 断行 → 每行按 grow 或 `shrink×base` 分配并用 override size 重排），再按 `justify-content`/`align-items`/`align-content` 摆放；`align-items:stretch` 在行算法里把 auto 高子项撑到行高 |
| `flex: 1 1 0` / `flex: 0 0 200px` / `flex-basis` | grow/shrink/basis 生效 | **已支持（R54，R81 补齐单行）**：`flex` 简写展开成 `-webkit-box-flex` + `flex-shrink` + `flex-basis`（`flex:1`→1 1 0%，`auto`→1 1 auto，`none`→0 0 auto）；新增属性走 `CSSPropertyNames` 末尾追加 + `extraProps` 旁路。R81 之前**只有 `flex-wrap:wrap` 那条路读 basis**，单行仍按“普通块宽度 + box-flex”分配（`flex:2` 会输给内容更多的 `flex:1`）；现在单行与换行共用 `layoutFlexLines()`：basis 起算、`flex-shrink × base` 收缩、`min|max-width` 冻结重分、`min-width:auto` 取 min-content（`min-width:0` 不 clamp） | **R219 纵向 flex**：`layoutVerticalBox` 对默认 `flex-shrink:1` 的 shrink-only 子项按 `verticalFlexWeight()` 参与收缩（overflow 可见的自动最小尺寸保护），definite `flex-basis`（fixed/percent/calculated）临时 override 重排；`calcPercentageHeight` 识别正在 flexing 的纵向父 overrideSize；`.cs`/`.cs-a`/`.sx-left` 恢复与 Chrome 对齐。
| `align-self` | 被忽略 | **不支持**：`RenderStyle` 没有 align-self，子项一律按 `align-items`；`align-self:flex-end` 的元素会被 stretch 成整列高（css3test `aside` 因此比 Chrome 高）。`getComputedStyle(el).alignSelf` 有访问器，但返回 `""`（Chrome 是 `auto`） |
| flex 的 computed 值 | `getComputedStyle(el).flex` / `.flexGrow` / `.flexShrink` / `.flexBasis` 都有值；`display` 仍是 `-webkit-box` | **部分**：R115 补齐了四个 flex 计算值（见下面那行），但 `display:flex` 的 computed 仍回 `-webkit-box`（`modernKeywordID()` 是单向映射）。影响：用 `getComputedStyle(el).display === 'flex'` 做能力检测的库会误判。修法方向：computed 序列化里把 `BOX`/`INLINE_BOX` 吐成 `flex`/`inline-flex` |
| `align-content: space-between/center/flex-end` | 行间分布生效 | **已支持（R54）**：默认 `stretch` 把单行撑满容器（`align-items:center` 因此在整个盒子里居中，与 Chrome 一致）；`space-around` 近似成 `space-between` |
| `scrollbar-width: none` / `-ms-overflow-style: none` | 滚动条不占宽 | **已支持（R54）**：`RenderStyle::scrollbarNone()`；文档滚动条在 `FrameView::applyOverflowToViewport()`、元素滚动条在 `RenderLayer::updateScrollInfoAfterLayout()` 里不占空间 |
| `::-webkit-scrollbar{display:none}` / `{width:0}` | 不占滚动条宽度 | **已支持（R56）**：解析期把这类规则改写成 `scrollbar-width:none`（`rewriteWebkitScrollbarRules()`，@media 内也处理）；`-thumb/-track/-button/-corner/-resizer` 规则整条丢弃（原生滚动条本来就画不了这些样式），不影响滚动本身 |
| `position: sticky` | `sticky`（computed 也返回 `sticky`） | **已支持（R82）**：`top`/`right`/`bottom`/`left`（含 `%`）单轴或双轴；最近滚动容器可以是 overflow 盒或文档视图；绘制/命中/几何三处都随滚动平移，滚动时整视口重绘（不 blit）。复测：`tools/run_sticky_tests.ps1`（11 条几何 + 4 像素）。**限制**：`scrollIntoView()` 仍是 no-op；sticky 建 layer 参与 stacking 但没有 z-index 细化 |
| `aspect-ratio: 16/9` + `width:160px` | `height=90px` | **已支持**（R41）：宽或高为 auto 时按比例推另一轴（按 content box），`16 / 9` 与 `16/9` 都认 |
| flex `gap: 8px` | `8px` | **已支持**（R41）：`gap`/`row-gap`/`column-gap`，简写 1 值=两轴、2 值=row col；flex 仍是 2008 的 `-webkit-box` 体系，但间距按现代语义插在 in-flow 子项之间。简写的 `inherit`/`initial` 也生效（R114；此前会穿透到 SVG 断言） |
| flex 计算值：`getComputedStyle(el).flex` / `.flexGrow` / `.flexShrink` / `.flexBasis` | 与 Chrome 一致：`flex:2 3 40px` → `"2 3 40px"` / `2` / `3` / `"40px"`；`flex:1` → `"1 1 0%"`；`flex:auto` → `"1 1 auto"`；`flex:none` → `"0 0 auto"`；`flex-basis:0` → `"0px"`；`calc(50% - 4px)` → `"calc(50% - 4px)"` | **已支持（R115）**：`flex`/`flex-shrink`/`flex-basis` 进 computed switch（`flex` 按 grow shrink basis 序列化），`flex-grow` 走 `-webkit-box-flex` 别名；prelude 的 `__computedCamel` 补了四个 camelCase 属性；`flex-basis: 0`（无单位零）以前被当作非长度丢掉，现在按 `0px`；`flex-basis: calc(百分比 ± px)` 进 `propertyAcceptsCalcLength()` 白名单。⚠ 限制：百分比按 `Length` 的定点存（R118 起 1/10000，`33.333%` 读回 `33.333%`；R115 时是 1/128 → `33.3281%`）；`flex: 1 1 calc(...)` 简写也支持（R116，`parseFlexShorthand()` 解码编码 token）；`getComputedStyle()` 对象没有 `cssText`（与本条无关的既有缺口） |
| `:is(p)` / `:where(p)` / `:not(:is(...))` / `:-webkit-any(...)` | 与 Chrome 同 | **已支持**（R41 + R121）：解析期把 `:is()`/`:where()` 文本展开成选择器列表（`p:is(.a,.b) span` → `p.a span, p.b span`）；R121 起还会把 `:not(:is(a, b))` / `:not(:where(a, b))` / `:not(:-webkit-any(a, b))` 按德摩根展开成 `:not(a):not(b)`，并把 `:-webkit-any(` 归一成 `:is(`（生成式 CSS 用 `:not(:is(:lang(ae), …))` 表达逻辑属性，以前整条规则被 2008 语法拒绝、声明静默丢失）。**限制**：参数仍必须是简单选择器（带组合器不展开）；只处理 `:not()` 里**恰好只有一个** functional pseudo 的形式 |
| 表单控件外观（`-webkit-appearance: menulist` / `textfield` / `button` / `checkbox` / `slider`） | 浅青填充 `#E6FFFF` + 青绿描边 `#40BFBF`、5px 圆角 | **与 Chrome 不同**：`src/webcore/platform/picasso/RenderThemePS.cpp` 的 `paintMenuList` / `paintMenuListButton` / `paintTextField` / `paintButton` / checkbox / slider 全部沿用 MaCross 示例配色（`ps_color s = {0.25, 0.75, 0.75}`、`f = {0.90, 1.00, 1.00}`，第 325/350/385/497/517/540 行），而 Chrome 是浅灰 `#f8f8f8` 填充 + `#767676` 边框 + 深色箭头、2px 圆角。没有被页面 CSS 覆盖的 `<select>` / `<input>` / 按钮因此发青（css3test 的 Filter 下拉就是）。修法方向：只改这几处配色/圆角，不动布局 |
| `getComputedStyle()` 的**简写**：`margin` / `padding` / `border` / `border-width|style|color` / `border-top…` / `border-radius` / `background` / `font` / `list-style` / `overflow` / `outline` | 与 Chrome 逐字一致（空值/四值折叠/椭圆半径都对）：`margin:"1px 2px 3px 4px"`、`border:"2px solid rgb(10, 20, 30)"`（四边不同时给 `""`）、`border-radius:"4px 6px 8px 10px / 1px 2px 3px 4px"`、`background:"rgb(255, 0, 0) none no-repeat scroll 1px 2px / auto padding-box border-box"`、`font:"italic 700 13px / 19.5px Arial"` | **已支持（R124）**：`CSSComputedStyleDeclaration::shorthandValue()` 从 longhand 重算并按 CSSOM 折叠；此前这些 id 要么没有 case（返回 `""`），要么被错误地和 `content` 分到一组（`getComputedStyle(el).border` 返回 `"normal"`）。prelude 的访问器改为由 `__agbStylePropertyNames()`（`StylePropertyNames.h`）生成，不再靠手写白名单。复测：`tools/pages/cap_computed.html` + `check_computed.js`（40 条断言，接在 `run_layout_tests.ps1` 的 computed 组） |
| computed 值仍与 Chrome 不同的项 | `alignSelf:""`、`order:""`、`inset:""`、`gap:"0px"`、`transition:""`、`font-family` 只有第一个家族；多层背景的 `background-position/size/repeat/attachment` 只报第一层 | **缺口（R124 之后）**：①`inset`/`transition` 没有属性 id（`inset` 连解析都没有，`transition` 引擎不实现；R189 的百度输入框复现页就踩到 `inset:0` 被丢、绝对定位盒子缩成 2×2）；②`align-self` / `order` 有 id 但 computed switch 没有分支；③`gap` 的 initial 存成 `0` 分不出 `normal`；④`font-family` 只存第一个家族（`RenderStyle` 的 `FontFamily` 是单值，见 R123 的字体替换条）；⑤`display:flex` 仍报 `-webkit-box`；⑦grid 的 `grid-template-columns/rows/areas`、`grid-column/row/area` computed 仍返回空（R218 只做布局，Chrome 有值）；⑥多层背景的 `background-image/clip/origin` 已按层报列表（R189），但 position/size/repeat 仍是单层 |
| 百分比求值取整（`width:33.333%` vs `width:calc(33.333%)`） | 两条路径同值：800px 容器都是 `267px`（`round(266.664)`）；Chrome 是 266.656（分数像素，最后绘制才栅格化） | **已统一（R117）**：`Length::calcValue()` 的 `Percent` 与 `Calculated` 都走 `double` + 四舍五入（以前 Percent 整数截断，同一作者值会差 1px）。⚠ 百分比按 1/10000 定点存储（R118；`33.333%`/`33.336%`/`0.1%` 读回原值，`33.333%` 在 R115 时是 `33.3281%`）；`calcMinValue()` 与 `AutoTableLayout`/`RenderTableSection` 的表格百分比数学仍是整数截断（已改 64 位防溢出，取整方向未统一） |
| `var(--missing, rgb(7,8,9))` | `rgb(7, 8, 9)` | 支持（fallback 正常）；**级联/继承已按规范工作**（R39：元素级覆盖、`!important`、继承都对，`getComputedStyle(el).getPropertyValue('--x')` 可读）；`calc()` 内的 `var(--常量token)` 在解析期代入（R43），含 var() 的 calc 自 R214 起元素级求值；仍未做：`@property` |
| `box-sizing: border-box` | `border-box` | **已支持**（R39）：无前缀名此前整条被丢（只有 `-webkit-box-sizing` 有词条），现在走别名表；布局按 border-box 计算，`getComputedStyle(el).boxSizing` 可读 |
| `@media (prefers-color-scheme: dark)` | **默认 `light`**（不跟随系统）；`AGB_COLOR_SCHEME=dark` 时匹配 | **已支持**（R39，默认值见 R86）：`matchMedia` 与 CSS 用同一答案（`prefersDarkColorScheme()`）。**默认不跟随系统深浅色** —— 宿主不再按 `AppsUseLightTheme` 注入（那会让所有带 dark 块的站点在深色系统上整页变黑，css3test 就是例子）；要看系统值用 `AGB_COLOR_SCHEME=auto`（读注册表），或显式 `dark`/`light` 钉死 |
| `matchMedia('(min-width: …)')` | `matches` 正确 | **已支持**（R39）：width/height/device-*/orientation/resolution/prefers-* 都按真实视口求值，`not`/`only`/媒体类型/逗号列表也处理；未做：`addListener` 的变更回调（返回的 list 是静态快照） |
| 窗口 resize（`--resize WxH` / 拖窗口；1100x800 → 500x400） | `inner=500x400`、`pct=250`（50%）、`vwBox=500x200`、`calcBox=400x150`、`mediaCSS=rgb(200, 30, 40)`（移动端断点）、`mediaCSSwide` 回到基准色、`matchMedia=true`、三种 `resize` 监听都收到 `500x400` | **全部跟随（R69）**：`WM_SIZE → AGW_CMD_RESIZE → macross_view_resize` 走 `FrameView::resize`；`FrameView::layout()` 发现 `styleViewportSize` 变了就先 `Document::viewportSizeChanged()` + `updateStyleIfNeeded()`（selector 重建 → `@media` 按新视口重滤；vw/vh 变量换成新值），再正常布局并按尺寸变化全量重绘（放大到 1400x900 新区域是白的）。`resize` 事件在布局后由 `Frame::sendResizeEvent()` 派发，Ant 侧由 `AntRuntime::dispatchResizeEvent()` 送到页面的 `addEventListener("resize")`/`window.onresize`。代价：每次尺寸变化一次全文档样式重算 + 重排（拖动时按帧合并）。残留：`<body onresize>` 这类 HTML 属性 handler 跑在旧的 KJS 世界，读不到页面 JS 全局 |
| `@media (min-width: 1px)`（无媒体类型） | 生效 | **已支持**（R39）：`rewriteBareMediaQueries()` 补 `all and `；2008 的语法要求媒体类型在前，否则整块丢弃 |
| `align-items: safe center` | `center` | **已支持**（R42）：解析期删掉 `safe`/`unsafe` 溢出关键字，保留对齐关键字；否则两 token 会让整条声明被丢、`align-items` 退回 `stretch` |
| `width: unset`（CSS-wide keyword） | `width: auto`；图片按固有比例，150×51 的图在 `height:17px` 下是 **50×17**（百度 guide-bub 正是 `img{width:16px}` + 更高优先级 `img{width:unset}`） | **已支持（R78）**：`inherit`/`initial` 一直有；`unset` 没有进生成的关键字表，解析期按文本识别（`CSSParser::parseValue()`），继承属性→`inherit`、其余→`initial`（`isInheritedProperty()` 覆盖本引擎实现的属性，未知属性按非继承处理）。**未做**：`revert`/`revert-layer` —— 需要级联来源信息才能回滚到 UA/user 源，按丢弃声明处理 |
| `document.styleSheets` / `sheet.cssRules` / `<style>.sheet` | baidu 首页 `sheets=32 rules=3216`；deepseek 登录页 `sheets=4 rules=2006`；同一对象重复读取 `===` 成立；`insertRule`/`deleteRule` 后 `cssRules.length` 与级联立即变化 | **已支持（R79）**：live wrapper（与 node/canvas 同一套 `antb_wrap_native_as_owner` + class 模型，方法挂在 class 上，document 卸载时释放）；`document.styleSheets` 在文档对象的统一 getter 里分发，`style/link.sheet` 在 `nodeGetter` 里按 `ownerNode` 查找。rule 的 `type`/`selectorText`/`cssText`/`style`/`media`/内层 `cssRules`、`@font-face`、`CSSStyleDeclaration.getPropertyValue/getPropertyPriority/setProperty/removeProperty` 都可读/可改。**限制**：①不区分同源/跨域，跨域样式表的 `cssRules` 也能读（Chrome 会抛 `SecurityError`）；②`sheet.cssRules` 每次访问返回新的 `CSSRuleList`（WebCore 2008 的实现），缓存该列表后看不到后续 `insertRule`，重新读取即可；③`<style>` 无论在 `<head>`、body 里（解析器会搬到 head）还是脚本 appendChild 到 body/`<html>`（R90 起都进样式表，以前遍历在 `<body>` 停） |
| `CSS.supports('selector(…)' )` | `selector(::first-letter)` → `true`，`selector(!!!)` → `false`，`selector(:focus-visible)` → `true` | **已支持（R91/R214）**：`selector()` 参数交给真正的选择器解析器（临时 `<style>` 里包一层不匹配的 `@media` 解析，读完摘掉元素，`document.styleSheets` 不留空表）。以前按"名字:值"解析，被第一个冒号切碎 → 恒 `false`。**R214**：`CSS.supports('display','grid'/'inline-grid')` 不再硬编码 false；shorthand（如 `inset:0`）在 `getPropertyValue` 为空时用 `style.cssText` 非空判定，有效值不再误报 false |
| `@page` / `@page :left { margin: 2cm }` | CSSOM 里是 `PAGE_RULE`（`type=6`），`selectorText=":left"`，`style` 可读（`margin-left: 2cm`） | **已支持（R91）**：2008 语法只有 error 分支，解析前把块改写成 `agb-page-<n>` 占位规则（位置不变），解析完原地换成 `CSSPageRule`。**限制**：嵌在别的 at-rule 里的 `@page` 仍是占位符（规则丢失）；页边盒子（`@top-left {}` 等，CSS3 Paged Media）未实现；引擎没有分页布局，规则只存在于 CSSOM |
| `content: open-quote` / `quotes: "«" "»"` / `text-decoration: blink` | 都能解析（`el.style.getPropertyValue()` 有值），**渲染不实现** | **部分支持（R91）**：`content` 接受 `normal`/`none` 与四个 quote 关键字（`ContentData` 没有 OPEN_QUOTE 类型，渲染忽略）、`quotes` 新增 `parseQuotes()`（`CSSStyleSelector::applyProperty` 里 `CSS_PROP_QUOTES` 是显式 no-op，R114 加了 `return;`；此前 SVG 打开后会掉进 `applySVGProperty()` 的未实现断言，css3test 因此崩）、`blink` 保留但不闪 |
| 旧版 SVG 表现属性 `color-rendering` / `color-profile` / `enable-background` / `marker` | 不渲染；`color-rendering`/`color-profile` 的 ident 值仍会解析并留在 CSSOM | **不支持（按浏览器忽略）**：`RenderStyle`/`SVGRenderStyle` 没有对应字段，现代浏览器也已移除这些属性。R114 起不再触发 `applySVGProperty()` 的崩溃断言；`AGB_CSS_DEBUG=1` 时打 `unimplemented SVG propertyID: N` 便于发现其他未映射属性 |
| column flex 里的 `position:absolute` 子项 | 按 `align-items` 定 staticX | **已支持**（R42）：`RenderFlexibleBox::layoutVerticalBox()` 的 positioned 分支按 `boxAlign()` 修正 static position（`BCENTER` 居中、`BEND` 右对齐）；此前无条件贴左 |
| `iframe.frameBorder = "0"`（JS property） | `border-top-width: 0px` | **已支持**（R42）：`kReflectedAttributes` 加 `frameBorder→frameborder`，property 写入落到 `setAttribute()` → `parseMappedAttribute()` 的 `border-width:0` 呈现提示；静态 `frameborder="0"` 一直可用 |
| 8 位 hex `#RRGGBBAA` / `#RGBA` | `rgba(138, 71, 38, 0.945)` | **已支持（R51）**：`Color::parseHexColor()` 认 4/8 位；声明值与样式表里的 8 位 hex 还会在解析前改写成 `rgba()`（旧 tokenizer 只认 3/6 位）。alpha 是 8 位量化，序列化按 Chrome 的习惯给两位有效数字（`0.5`/`0.25`） |
| CSS Color 4 色彩函数：`hsl(200 60% 20%)`、`rgb(1 2 3)`、`hsl(... / .5)`、`rgb(8% 24% 32%)`、`hsl(200deg ...)` | 与 Chrome 逐字节一致（`hsl(200 60% 20%)` → `rgb(20, 61, 82)`） | **已支持（R83）**：2008 只认逗号形式，`parseColorParameters`/`parseHSLParameters` 改成"逗号或空格、alpha 用 `,` 或 `/`"的单循环；hue 支持 `deg`/`rad`/`grad`；hsl→rgb 改四舍五入（旧实现 `0.32*256` 截断成 81，Chrome 82）。**限制**：`turn` 单位没有 `CSS_TURN`（tokenizer 不接受，声明被丢）；alpha 8 位量化，`/ 50%` 序列化成 `0.5`、`/ 0.25` 序列化成 `0.25`（与 Chrome 一致），但 `0.125` 会变 `0.13` |
| `background: url() 0 0 / 16px 16px`、`center / cover`、`background-size: contain` | `background-size` = `16px 16px` / `cover` / `contain`；`background-position` 与 Chrome 一致 | **已支持（R84）**：简写的 `properties[]` 补出 `-webkit-background-size`，循环跳过 `/` 分隔符（以前整条声明被丢）；`cover`/`contain` 的 computed 以前返回空串，现在原样输出文本（新增 `CSS_IDENT_TEXT` 单位）；两个分量都是 auto 时只输出 `auto`。复测：`tools/pages/layout/background_shorthand.html`（12 case 对拍 Chrome）、`background_paint.html`（7 像素，接进 `run_layout_tests.ps1`） | 已支持 |
| `background: url(...) var(--color)`（色从变量来） | 与字面量色一致：图 + 底色都画 | **已修（R85）**：`var()` 展开的声明由 `applyExpandedProperty()` 用全新 `CSSParser` 重解析，以前没有 `styleElement`，`parseBackgroundImage()` 里 base 为空 → 相对 URL 变**空**（`[cssimg] url=[]`）→ 第二个永不加载的 `CachedImage`。现在 `CSSParser::setValueDocument()` + `document()->baseURL()` 兜底，展开后的 URL 与源声明完全相同（绝对 URL 本来就不受影响）。复测：`background_paint.html` 的 `#varrel`（相对 URL + `var(--tint)`）2 像素 |
| `data:` URI 图片 | 正常绘制（`<img src="data:…">`、`background: url(data:…)`） | **已修（R85）**：`ResourceHandleManager::add()` 在 file:// 之前加 data: 分支，本地解析 `data:[<mediatype>][;base64],<payload>`（base64 + 百分号解码，默认 `text/plain;charset=US-ASCII`），走与 cache hit/file 相同的异步 `CachedDelivery`。复测：`background_paint.html` 的 `#data`/`#dataimg` 2 像素 |
| 多层背景 + 逐层渐变：`background: linear-gradient(white,white) padding-box, linear-gradient(...) border-box` | 两层都在：`background-image` = `linear-gradient(...), linear-gradient(...)`，`background-clip/origin` = `padding-box, border-box`；绘制为白底 + 1.5px 渐变描边（百度文心输入框） | **已修（R189）**：渐变以前存在 `RenderStyle::m_backgroundGradient`（单值），每个 `background-image` 层都覆盖同一个字段，绘制只在最底层按它铺满 border box → 只留最后一个渐变、逐层 clip 失效（computed 也只报一层）。现在 `CSSGradientValue` 挂在 `BackgroundLayer`（拷贝/相等/`hasImage`/fill pattern 都算上），每层按自己的 `background-origin` 定几何、按 `background-clip` 取填充盒；`background` 简写里单个 `<box>` 按规范同时设 origin+clip（两个时第一个 origin、第二个 clip）。⚠ 多层 `background-position/size/repeat/attachment` 的 computed 仍只报第一层；picasso 的渐变画刷忽略 clip path，所以渐变按“圆角路径填充”而不是矩形+clip 实现。复测：`tools/pages/layout/background_layers.html` + `check_background_layers.js`（`run_layout_tests.ps1`） |
| `background` 简写 / `background-image: none|initial` 重置渐变；渐变语法的引擎前缀 | 与 Chrome 一致：后置 `background: <color>` 清掉渐变（纯色），无效的前缀/2011 语法不生效，`-webkit-` 2011 语法仍可用 | **已修（R195）**：`BackgroundLayer` 现在立“一层只有一张图”的不变量（设图清渐变、设渐变清图），此前 `setBackgroundImage()` 不清 `m_gradient`，简写的 `initial` 对渐变无效（163 导航高亮不是纯色）。语法侧：`-moz-/-o-/-ms-` 前缀渐变、非 `-webkit-` 名字里的裸方位关键字（`linear-gradient(top,…)`）按 Chrome 判为无效声明（早先声明保留），`-webkit-` 名字按 2011 语义映射角度，`-webkit-radial-gradient` 不再被当线性。复测：`tools/pages/css_background_override.html` + `check_background_override.js`（`run_layout_tests.ps1`，6 例与 `chrome_probe.py` 对拍一致）。⚠ **`-webkit-gradient(linear, left top, left bottom, from(a), to(b))` 仍画不出来**：解析失败但按“有效但空”处理（Chrome 支持这个 2011 形式；若判无效会连 `background: -webkit-gradient(...) #eee` 的颜色一起丢）。老站点只写这一种形式时背景会是空的 |
| `<textarea placeholder="…">` | 占位符文字画在值文本的基线 | **已修（R189）**：`RenderTextControl::paint()`/`updatePlaceholder()` 此前用 `!m_multiLine` 把 textarea 整条排除（只支持 input），现在两者都走 `HTMLInputElement`/`HTMLTextAreaElement` 的 `value()`+`placeholder` 分支。⚠ `::placeholder` 的 CSS 颜色/字号仍未接（画的是固定的 `#A9A9A9`），`getComputedStyle(el,'::placeholder')` 返回元素自身样式。复测：`background_layers.html` 的 textarea 区域像素计数 |
| `window.devicePixelRatio` | 用户缩放 × 显示 DPI/96（96 DPI、100% 缩放时是 `1`，150% 屏是 `1.5`） | **已修（R189/R194）**：R189 只是 prelude 兜底常量 1（先消掉裸标识符 `ReferenceError`）；R194 换成真值：`ChromeClientMC::scaleFactor()` 从 stub 改为读 `Frame::pageZoomFactor()`，prelude 的 getter 走 `__agbDevicePixelRatio(document)`。同一比例也喂给 `-webkit-device-pixel-ratio`、canvas backing store、`innerWidth`/`getBoundingClientRect` 的 CSS px 换算（[design-hidpi.md](design-hidpi.md)）。⚠ `screen.width`/`device-width`、`Range.getBoundingClientRect()` 仍是设备像素，没有除 dpr |
| 自定义属性：computed 序列化 + 程序化读写 | `getComputedStyle(root).getPropertyValue('--x')` 返回作者拼写；`el.style.setProperty('--x', v)` / `getPropertyValue` / `removeProperty` / `cssText` 都可用 | **已修（R87）**：以前读回来的是内部名 `-agb-…`（值里的 `var(-agb-y)` 也是），而且 name 版 `setProperty('--x')` 因 `propertyID('--x') == 0` 被静默丢弃。现在 `restoreCustomPropertyNames()` 在读/序列化时还原，`CSSMutableStyleDeclaration::setCustomProperty/customPropertyValue/removeCustomProperty` 支撑 name 版 API，`valueText()` 不再把逗号写成 `" , "`（那会让 `--tint: rgb(1,2,3)` 当中转值失效）。复测：`tools/pages/layout/custom_props.html`（对拍 Chrome，`data-props` 直接写 `--tint,--pad`）+ `check_custom_props.js`（接在 `run_layout_tests.ps1`）。**仍与 Chrome 不同**：`getComputedStyle('--alias')` 返回原文 `var(--tint)`，Chrome 会代换一层。**R215**：父元素自定义属性变化现在会把子树标为 Inherit 级样式变化（`RenderStyle::inheritedNotEqual` 比较 `m_customProperties`），运行时覆盖 `--x` 会驱动后代 calc/color-mix 重算 |
| `min-height: calc(18px + 4px)` | `22px` | **已支持**（R43）：解析期把纯常量的 `calc()` 折叠成单值（`+ - * /`、括号、绝对长度单位）；自定义属性值里的 `calc(var(--token) + 4px)` 先做 sheet 级常量代入再折叠（含 var() 的声明自 R214 起改走元素级模板，运行时覆盖也能跟随）。⚠ 历史限制 `%`/`em`/`rem` 混合单位已分别由 R54/R88/R165 补齐；`env()` 仍未识别 |
| `calc(100% - 130px - 1em)` / `calc(100% - 12em - 130px)`（混合百分比 + 字体单位） | 与 Chrome 一致：`max-width` = `calc(100% - 142px)` / `calc(100% - 274px)` | **已支持（R88）**：样式表解析时没有元素字体，这类 calc 会十六进制编码成 ident（`agbfontcalcx…`）留成 raw value，渲染该元素时再用 `style->fontSize()` 折算成既有的 `CSS_CALC_LENGTH`（percent+px）。`em` 按元素字体、`rem` 按根元素、`ex`/`ch` 近似 0.5em。⚠ 修前整条声明被丢（`max-width: none`，浮动元素因此换行）。复测：`tools/pages/layout/calc_terms.html`（7 case 对拍 Chrome）、`float_carbon.html` |
| `rem` 长度单位：`height:2.25rem`、`padding:1.25rem`、简写 `margin:0.5rem 1rem`、`margin:-1rem`、`width:calc(100% - 2rem)` | 根字号钉死时与 Chrome 逐项一致：`2.25rem`→`45px`、`-1rem`→`-20px`、`calc(100% - 2rem)`→`460px` | **已支持（R165）**：2008 的 tokenizer/语法没有 rem，`{num}{ident}` 是被所有长度分支拒绝的 `DIMEN` token，于是 `height`/`padding`/`max-height` 整条声明被丢（Tailwind 的 `h-9`/`py-5` 全中）。现在含 bare rem 的声明先留成 raw value，`CSSStyleSelector::applyExpandedProperty()` 用**根元素**字号折成 px（同 R88 的字体相关 calc 路线，负号经语法 `isInt` 保留）。**默认根字号已对齐 Chrome 16px（R202，`Settings::m_defaultFontSize`；固定字号 13px）**，此前是 14px、不自带 `html{font-size}` 的站点 rem 会整体小 12.5%。`@media` 前导里的 rem 也已支持（R166，按 CSS 初始 16px，与 Chrome 一致）。复测：`tools/pages/layout/rem_units.html`（14 case 对拍 Chrome，接进 `run_layout_tests.ps1`） |
| `width: min(640px, 86vw)` / `padding: clamp(56px, 15vh, 150px) 24px 48px` / `max()` / `vmin`/`vmax` | 1100x800 视口：`min(640px,86vw)`=640px、`min(24vmin,200px)`=192px、`clamp(56px,15vh,150px)` 的 padding-top=120px | **已支持（R200）**：`min()`/`max()`/`clamp()` 在 `CSSParser` 的文本折叠层求值（`CalcEvaluator` 现在认识这四个数学函数并支持嵌套 `calc()`），参数须是同一类绝对长度（px/pt/em…），含 `%` 的 min/max 仍无法在解析期定值、声明被丢。视口单位先由 R69 改写成 CSS 变量，元素级 var 展开后变成 px，再折叠。复测：`tools/pages/layout/css_math_blocks.html`（对拍 Chrome） |
| HTML5 区块元素（`main`/`section`/`article`/`header`/`footer`/`nav`/`figure`/`figcaption`/`aside`/`hgroup`/`details`）的默认 display | `section`/`main` 计算值 `block`，宽度撑满 containing block | **已修（R199）**：2008 的 UA 表早于 HTML5，这些标签落到 inline 兜底（宽度按内容收缩、`margin`/`border` 画在 inline 盒上），MiniShell 的设置页因此整页高度 1286 而不是 1672。`html4.css` 补了 block 规则（+`summary{display:list-item}`、`figure{margin:1em 40px}`、`address`）；改 `.css` 必须跑 `tools/gen-ua-stylesheets.py` 重新生成签入的字节数组 |
| `letter-spacing: -.02em`（亚像素） | 44px 字号下计算值 `-0.88px`，同文案宽度比 `normal` 窄 7px | **已支持（R205）**：`Font::m_letterSpacing`/`RenderStyle::letterSpacing` 从整数改 `float`，`CSSStyleSelector` 用 `computeLengthDouble` 存入；`WidthIterator` 本来就按 float 累加，所以排版宽度直接用亚像素值。⚠ 字形绘制仍按整像素栅格化（后续“亚像素布局”统一处理）。回归：`tools/pages/layout/css_math_blocks.html` 的 `letter-spacing-subpixel` case |
| 表单控件的 UA 度量（radio/checkbox 尺寸与 margin、`font: -webkit-small-control`） | 与 Chrome 一致：radio/checkbox 13×13、radio `margin:3px 3px 0 5px`、checkbox `3px 3px 3px 4px`；`<input>`/`<button>`/`<select>` 默认字号 13.3333px | **已修（R202）**：`RenderThemePS` 的 `BTN_WIDTH/BTN_HEIGHT` 14→13、`html4.css` 按 Chrome UA 写 margin、`RenderThemePS::systemFont()` 从 `notImplemented()` 改为把 `-webkit-mini-control`/`-webkit-small-control`/`-webkit-control` 解析成 13.3333px Arial（此前整条 `font:` 声明被丢，控件继承页面 16px）。⚠ radio 的 `border-radius:50%` 仍不支持（百分比半径，见下方圆角行）。 |
| HTML 文档里的内联 `<svg>`（`<svg><path …></svg>`） | 应像 Chrome 一样按 SVG 渲染 | **不支持（大缺口）**：HTML parser 没有 SVG foreign-content 分支，`<svg>`/`<path>` 被建成 XHTML 命名空间的 `HTMLUnknownElement`（`namespaceURI=http://www.w3.org/1999/xhtml`、`instanceof SVGElement` false、renderer 是普通 `RenderBlock`），所以内联图标/logo/水印整块不可见；只有独立的 `.svg` 文档走 XML+SVG 路径。MiniShell 新标签页的 logo 水印正是这个（192x0）。见 issues/INDEX.md |
| CSS `:nth-child()` / `:nth-of-type()` 用在样式表规则里 | 应当命中 | **已支持（R203/R204）**：`querySelectorAll` 走 `AgbSelector`，`:nth-child` 一直有，`:nth-of-type` / `:nth-last-of-type` / `:only-of-type` 在 R203 补齐；**样式表规则**在 R204 用文本重写补上——`CSSParser::rewriteNthSelectors()` 把 `:nth-child(an+b)` 等改写成 `:-agb-nth-c-<hex>` 这类 ident（避开 bison），`CSSSelector` 解出 `an+b`，`CSSStyleSelector` 按兄弟序号匹配；`selectorText()` 序列化回原文。⚠ 不支持 `:nth-child(2 of .foo)` 的 `of S` 形式；CSSOM 把 `2n+1` 规范化为 `odd`。回归：`tools/pages/layout/nth_selectors.html` |
| `filter: invert(1)`（以及其它 filter 函数） | 暗色主题下把黑色水印反相 | **不支持**：属性表里有 `filter`，但解析/绘制都没实现，计算值恒空（Chrome `none`/`invert(1)`）。MiniShell 新标签页用 `filter:var(--wm-filter)`（dark 时 `invert(1)`）把水印反过来，agave 里没有任何效果。见 issues/INDEX.md || computed margin：`getComputedStyle().marginRight`（固定 / auto / % / calc） | 与 Chrome 一致：固定 20px → `20px`；`auto` → used px（居中 492px）；`10%` → `108.4px`（Chrome `108.391px`，视口小数差）；`calc(10% + 5px)` → `113.4px` | **已修（R166）**：以前只要元素有 renderer 就一律报 `renderer->marginX()`（used 值），过约束块的 `margin-right` 被 CSS2.1 重算成填充值（1100 宽 body 里 `width:100px;margin:0 20px` 读 980px）。现在 `valueForMargin()`：`auto` 用 used 值，百分比/calc 按包含块宽度解成 px（绝对定位用 padding box），固定长度报指定值。复测：`debug/margin_computed.html` 与 Chrome 对拍（8 个 case），`rem_units.html` 的 `rem-margin` 已把 `margin-right=20px` 加回断言 |

| `indexedDB.open(...)` / `deleteDatabase(...)` | 请求异步 `onerror`；请求对象**没有 `addEventListener`**（issues #20） | **桩实现（R57 诊断）**：`window.indexedDB` 不存在时直接引用会抛 `ReferenceError`，所以提供 open/deleteDatabase/databases 都异步失败的桩 + `IDBKeyRange`；站点走“失败回退内存存储”的分支，而不是在 Promise 链里炸掉。真正的 IDB 存储未做 |

| `border-radius: 50%`（百分比半径） | 期望圆/椭圆；当前画成**方角** | **不支持**：`RenderStyle` 的四个角半径存的是 px `IntSize`，百分比在解析期就丢了（px 半径正常；半径和超过边长时按 CSS 缩小，见 R120）。本地 `debug/radius_test.html` 的 64×64 `#g` 复现。要支持得把半径改成 `Length`、布局后按盒子尺寸解算，再让 `scaledBorderRadii()` 接百分比结果。⚠ R125 起 **px 的四值/椭圆简写**（`8px 8px 0 0`、`4px / 2px`）能正确解析成四个角，以前被当成单个角的 h/v |

| 字体选择与字体盒（`font-family` 回退、`line-height: normal`） | 行盒 = hhea 的 asc/desc/lineGap 各自四舍五入后相加（与 Chrome/Skia 一致） | **部分支持（R123）**：字体盒已按字体文件度量（YaHei 12/14/16/20 → 16/19/21/26，与 Chrome 逐项一致），`line-height: var(--x)` 也会在字体确定后展开。⚠ 两个已知缺口：①`FontCachePS::createFontPlatformData()` 把 arial/segoe ui/times/… 整族替换成 CJK 可用的面（R123 起是 Microsoft YaHei，**R168 起默认是打包的 Noto Sans SC**，缺失时才退回 YaHei）；`AGB_FONT_NO_SUBST=1` 是临时对照开关，关掉后十组字体与 Chrome 全对，但混排行盒只按**主字体**度量（12px 中文 16 vs Chrome 20，需要按 run 的 fallback 字体取 max）。默认字体/`sans-serif`/无字体页现在都是 Noto Sans SC（R168，`fonts/` 随构建拷贝并在启动时进程内注册），与 Chrome zh-CN 一致；仍未做的是按字重选面（只有 Regular/Bold）；默认字号已在 R202 对齐 Chrome 16px（固定字号 13px）。②没有 web font 加载（`document.fonts` 只是桩） |
已确认可用的（别再当缺口重开）：块/inline-block/float/绝对定位/margin auto/padding/border-radius/
opacity/渐变（R11）、`var()` 含 fallback 与元素级级联（R39）、`box-sizing`（R39）、
`prefers-color-scheme` 与 `matchMedia` 的尺寸/方向查询（R39）、flex 子元素 blockify（R39）、
`gap`/`aspect-ratio`/`:is()`/`:where()`（R41）、`safe`/`unsafe` 对齐前缀与 flex 绝对定位子项对齐、
`frameBorder` 属性反射（R42）、常量 `calc()` 折叠（R43）、
百分比混合 `calc()`、`flex` 简写/`flex-basis`/`align-content`/`scrollbar-width`（R54）、
`classList.add/toggle`、`matches`、`closest`、`dataset`、
`append`、`remove`、`textContent`、`querySelectorAll`、`getElementsByClassName`、`document.cookie`。

## 3. 已知但另处详述（本页不重复）

- **worker 无网络**（worker 里没有 `fetch`/XHR，`importScripts` 只能预取字面量 URL，
  无 `SharedWorker`/`ServiceWorker`）：[plan-roadmap.md](plan-roadmap.md) P1-d / R22。
- **入口模块限制**（动态/async 入口、`import.meta.url` 伪装、DCL 之后的 inline 模块）：
  R7 / [arch-module-loading.md](arch-module-loading.md)。
- **wasm 是解释执行**：R19。

## 4. 修复后的收尾动作

1. 改代码 → 跑 §0 的对应命令，确认 `[exit]` 里的值变了。
2. 更新本页表格（把“当前值”改成新值，判定改为“已支持”，保留一行历史/或直接移到 §2 末尾的可用清单）。
3. 如果是一个缺陷（不是纯新增能力），在 [hist-lessons.md](hist-lessons.md) 追加 `R<n>`（现象/根因/修法/验证）。
4. 如果改变了站点兼容性判断（比如 grid 可用了），同步 [arch-status.md](arch-status.md) §2 的 CSS 边界。

## 5. 把 shim 拿掉，看真实报错（诊断手法）

JS 侧 shim 在 `prelude.js`（window/document/XHR/storage）和 `polyfills.js`（DOM 构造器、`append`、
console guard 等）。它们让页面"看起来能跑"，缺的 API 被静默补上，控制台往往没有错误。
诊断时**只关 polyfills**（prelude 必须保留，否则连 `window`/`document` 都没有）：

```powershell
'/* shims disabled */' | Set-Content build-zig-native\polyfills_off.js
$env:AGB_POLYFILLS = 'E:\mybrowsers\agave\build-zig-native\polyfills_off.js'
agave_shell.exe --probe https://chat.deepseek.com/sign_in --wait 12000 --eval "probeExit(document.title)"
```

DeepSeek 登录页的对照组：开 polyfills `inputs=2 all=124`；关掉后 `inputs=0 all=68`，并出现
`ResizeObserver: parameter 1 is not of type 'Element'` —— 这是被 shim 遮住的第一层失败。

**注意**：不是所有 gap 都会变成异常。被页面 `try/catch` 吞掉的、缺失的事件（`onload`）、
不支持的属性选择器都可能完全静默。这时要靠 `cap_*` 探测页做"有/无"对照，而不是只看控制台。

## 6. 案例：DeepSeek 登录页的微信二维码

现象：登录页主体正常，但"微信扫码登录"右侧的框一直空白；控制台只有一条空消息
`[con-call] Error: `，看不出原因。

排查链：

1. 二维码由微信 `WxLogin` 组件创建 iframe 并塞进 `#wxLogin`；DeepSeek 的 wechat-login 模块在
   `script.onload` 里 resolve 加载 Promise，然后才 `new WxLogin(...)`。
2. 引擎此前把 `el.onload = fn` 当普通 expando，**从不触发**（同一元素的 `addEventListener('load')`
   正常），Promise 永不 resolve → iframe 从不创建 → 控制台无错误。见 `tools/pages/cap_script.html`
   （修前 `hits=1`，修后 `hits=11`）。
3. R27 修复后：`iframes=1 wxKids=1`；`open.weixin.qq.com/connect/qrconnect` 返回 200 并 commit；
   该 URL 单独打开能画出二维码，放进跨域 iframe（`debug/frame_cross.html`）也能画出。
4. 现在二维码**能画出来**了，剩下两层都已定位并修掉前两层：
   - **`:empty` 不失效**（R28）：`#wxLogin` 在 React 重渲染时是空的，解析成 `display:none`、
     没有 renderer；二维码 iframe 插进去后 `:empty` 不再匹配却没人重算 → 一直 0×0。
   - **CSS 缩放的图片画成鬼影**（R29）：二维码图片按 160×160 缩放显示时，黑色模块被画成透明，
     白底上只剩轮廓、深色底上"看着像二维码"，扫码器读不出来。
   - **iframe 视口取了父页的**（R30）：`outerWidth` 是 prelude 执行时复制的 1100，微信页按它排版，
     塞进 200×200 的 iframe 就溢出。
5. 滚动条（R132）：根因不是布局，而是子 frame 的 `location.href` 读到了父页，微信页拿不到
   `stylelite=1`，回退到 280px 旧 UI；修好后选 160px 新 UI，`clientWidth == scrollWidth == 200`。
   仍未完成：子 frame 的跨文档 `history.back/forward` 仍是 no-op（只保证 `length`/`state`/
   `pushState` 独立）；`parent` 仍转发到父 realm 的 global，不是完整 WindowProxy（S4）。




