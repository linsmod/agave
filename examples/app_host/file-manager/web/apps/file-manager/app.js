/*!
 * app.js · 文件管理器应用
 * ------------------------------------------------------------------
 * 这是**客户程序层**：可以直接 import 具体控件，也可以把应用 DOM 挂到面板
 * body 上；但库侧的依赖方向不受影响（app 不被任何库文件 import）。
 *
 * 结构（Windows 11 资源管理器风格）：
 *   Studio 六区 → top 命令栏 + 地址栏 / left 单导航窗格（位置 + 可折叠文件夹树）/
 *   center 列表或网格（列头 + 搜索范围条）/ right 详细信息（按需，F9）/
 *   bottom 操作记录抽屉（按需，状态栏入口）/ status 状态栏（进度与日志入口在右侧）。
 *
 * 三条接线口径：
 * 1. 模型只通过 subscribe 通知；应用收到通知就 refresh，视图/树/统计同源。
 * 2. 所有异步变更串行排队（_op），日志先记 running、完成再改结果；失败走 Notice。
 * 3. 选中集合是应用自己的 createSelection，同时注入列表与网格；程序化导航
 *    清空它是公开调用，不摸控件内部。
 */

import { Studio } from '../../wb/studio.js';
import { MenuBar } from '../../wb/controls/menu-bar.js';
import { IconButton } from '../../wb/controls/icon-button.js';
import { Breadcrumb } from '../../wb/controls/breadcrumb.js';
import { SearchBox } from '../../wb/controls/search-box.js';
import { Segmented } from '../../wb/controls/segmented.js';
import { TextInput } from '../../wb/controls/text-input.js';
import { Modal } from '../../wb/controls/modal.js';
import { ContextMenu } from '../../wb/controls/context-menu.js';
import { Notice } from '../../wb/controls/notice.js';
import { EmptyState } from '../../wb/controls/empty-state.js';
import { ProgressBar } from '../../wb/controls/progress-bar.js';
import { Button } from '../../wb/controls/button.js';
import { TreeView } from '../../wb/composite/tree-view.js';
import { ListView } from '../../wb/composite/list-view.js';
import { AssetGrid } from '../../wb/composite/asset-grid.js';
import { iconSvg } from '../../wb/core/icons.js';
import { createSelection } from '../../wb/core/services/selection.js';
import { isTyping } from '../../wb/core/util.js';
import { FileModel, validateName } from './model.js';
import { DEFAULT_EXPANDED } from './seed.js';
import { runSelfTest as runChecks } from './selftest.js';

const SORT_KEYS = ['name', 'size', 'mtime', 'kind'];
const LOG_MAX = 50;
const UI_DEF = Object.freeze({ view: 'list', sortKey: 'name', sortDir: 'asc', detail: false });

/* 文件类型 → 行内图标类别（与 Windows 一致按大类分色，图标本身仍在行内自绘） */
const CAT_BY_EXT = Object.freeze({
  png: 'image', jpg: 'image', jpeg: 'image', gif: 'image', webp: 'image', svg: 'image',
  bmp: 'image', ico: 'image', avif: 'image',
  zip: 'archive', rar: 'archive', '7z': 'archive', gz: 'archive', tar: 'archive', bz2: 'archive', xz: 'archive',
  md: 'doc', txt: 'doc', json: 'doc', js: 'doc', ts: 'doc', css: 'doc', html: 'doc', htm: 'doc',
  xml: 'doc', yml: 'doc', yaml: 'doc', ini: 'doc', log: 'doc', csv: 'doc',
  pdf: 'doc', doc: 'doc', docx: 'doc', xls: 'doc', xlsx: 'doc', ppt: 'doc', pptx: 'doc',
  obj: 'doc', gltf: 'doc',
  mp3: 'audio', wav: 'audio', flac: 'audio', aac: 'audio', ogg: 'audio', m4a: 'audio', wma: 'audio',
  mp4: 'video', mkv: 'video', avi: 'video', mov: 'video', wmv: 'video', webm: 'video', flv: 'video', m4v: 'video',
  exe: 'app', msi: 'app', bat: 'app', cmd: 'app', com: 'app', lnk: 'app',
});
const CAT_ICON = Object.freeze({
  folder: 'folder', image: 'image', archive: 'archive', doc: 'fileText',
  audio: 'music', video: 'video', app: 'app', file: 'file',
});
const APP_ICON_PATHS = Object.freeze({
  music: 'M6 12.2 V4.2 L12 3 V11 M6 12.2 A1.5 1.5 0 1 1 3 12.2 A1.5 1.5 0 1 1 6 12.2 M12 11 A1.5 1.5 0 1 1 9 11 A1.5 1.5 0 1 1 12 11',
  video: 'M2.6 4.4 H9.6 V11.6 H2.6 Z M9.6 7 L13.4 5 V11 L9.6 9',
  app: 'M2.6 3.4 H13.4 V12.6 H2.6 Z M2.6 6 H13.4 M4.4 4.7 H4.7 M6 4.7 H6.3',
});

/**
 * 列表行的自定义内容在 ListView 的 shadow 里，宿主样式表够不着，
 * 所以由应用把这套"行内布局"交给 ListView.styleText 注入。
 * 颜色/尺寸全走 --wb-*；断点行为由 file-manager.css 的 --fm-* 变量统一控制。
 */
const LIST_CSS = `
.fm-row {
  display: grid;
  grid-template-columns: var(--fm-list-cols);
  gap: 8px;
  width: 100%;
  min-width: 0;
  min-height: 26px;
  align-items: center;
  color: var(--wb-txt-2);
  font-size: var(--wb-fs-s);
}
.lv-row { padding: 2px 10px; border-radius: 4px; }
.lv-row:hover { background: var(--wb-bg-2); }
.lv-row[data-selected="true"] {
  background: var(--wb-accent-dim); color: var(--wb-txt);
}
.lv-row.fm-drop-target {
  outline: 1px solid var(--wb-accent);
  outline-offset: -1px;
  background: var(--wb-accent-dim);
}
.fm-cell {
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.fm-name { display: flex; flex-direction: column; gap: 1px; min-width: 0; }
.fm-name-main { display: flex; align-items: center; gap: 7px; min-width: 0; }
.fm-kind-icon { flex: 0 0 auto; display: inline-flex; color: var(--wb-txt-3); }
.fm-kind-icon[data-kind="folder"] { color: #d99b1c; }
.fm-kind-icon[data-kind="image"] { color: #0e7490; }
.fm-kind-icon[data-kind="archive"] { color: #92400e; }
.fm-kind-icon[data-kind="doc"] { color: #1d6fd0; }
.fm-kind-icon[data-kind="audio"] { color: #be185d; }
.fm-kind-icon[data-kind="video"] { color: #7c3aed; }
.fm-kind-icon[data-kind="app"] { color: #15803d; }
.fm-name-text { min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.fm-inline-input {
  flex: 1 1 auto;
  min-width: 0;
  height: 22px;
  margin: 0;
  padding: 0 4px;
  border: 1px solid var(--wb-accent);
  border-radius: 3px;
  background: var(--wb-bg-0);
  color: var(--wb-txt);
  font: inherit;
  font-size: var(--wb-fs-s);
  line-height: 20px;
  outline: none;
  user-select: text;
}
.fm-sub {
  color: var(--wb-txt-4);
  font-size: var(--wb-fs-2xs);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.fm-kind,
.fm-size,
.fm-mtime {
  color: var(--wb-txt-3);
  font-size: var(--wb-fs-xs);
}
.fm-kind { display: var(--fm-kind-disp); }
.fm-size { text-align: right; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.fm-mtime { display: var(--fm-mtime-disp); overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.fm-empty {
  margin: 40px auto;
  max-width: 380px;
}
`;

/* 网格单元格同样在 AssetGrid 的 shadow 内，由 styleText 注入应用自己的格里布局 */
const GRID_CSS = `
.fm-gcell {
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 4px;
  width: 100%;
  min-width: 0;
}
.fm-gthumb {
  position: relative;
  width: 100%;
  height: 64px;
  display: flex;
  align-items: center;
  justify-content: center;
}
.fm-gthumb .fm-kind-icon { display: inline-flex; }
.fm-kind-icon[data-kind="folder"] { color: #d99b1c; }
.fm-kind-icon[data-kind="image"] { color: #0e7490; }
.fm-kind-icon[data-kind="archive"] { color: #92400e; }
.fm-kind-icon[data-kind="doc"] { color: #1d6fd0; }
.fm-kind-icon[data-kind="audio"] { color: #be185d; }
.fm-kind-icon[data-kind="video"] { color: #7c3aed; }
.fm-kind-icon[data-kind="app"] { color: #15803d; }
.fm-gbadge {
  position: absolute;
  right: 4px;
  bottom: 0;
  color: var(--wb-txt-4);
  font-size: var(--wb-fs-2xs);
}
.fm-glabel-row {
  display: flex;
  justify-content: center;
  width: 100%;
  min-width: 0;
}
.fm-glabel {
  max-width: 100%;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  color: var(--wb-txt-2);
  font-size: var(--wb-fs-xs);
  line-height: 18px;
}
.ag-cell[data-selected="true"] .fm-glabel { color: var(--wb-txt); }
.fm-gsub {
  max-width: 100%;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  color: var(--wb-txt-4);
  font-size: var(--wb-fs-2xs);
}
.fm-gcell .fm-inline-input {
  flex: 0 0 auto;
  width: 100%;
  height: 22px;
  text-align: center;
}
.ag-cell.fm-drop-target {
  outline: 1px solid var(--wb-accent);
  outline-offset: -1px;
  background: var(--wb-accent-dim);
}
`;

function pad2(n) { return String(n).padStart(2, '0'); }

function baseName(rel) {
  const s = String(rel == null ? '' : rel);
  const i = Math.max(s.lastIndexOf('/'), s.lastIndexOf('\\'));
  return i < 0 ? s : s.slice(i + 1);
}

function formatBytes(bytes) {
  const n = Math.max(0, Number(bytes) || 0);
  if (n < 1024) return `${n} B`;
  const units = ['KB', 'MB', 'GB', 'TB'];
  let v = n / 1024;
  let i = 0;
  while (v >= 1024 && i < units.length - 1) { v /= 1024; i += 1; }
  return `${v.toFixed(v >= 10 ? 1 : 2)} ${units[i]}`;
}

/* Windows 资源管理器的日期格式：2026/12/30 14:05 */
function formatTime(ms) {
  const n = Number(ms);
  if (!isFinite(n) || n <= 0) return '—';
  const d = new Date(n);
  return `${d.getFullYear()}/${pad2(d.getMonth() + 1)}/${pad2(d.getDate())} ${pad2(d.getHours())}:${pad2(d.getMinutes())}`;
}

function formatClock(d = new Date()) {
  return `${pad2(d.getHours())}:${pad2(d.getMinutes())}:${pad2(d.getSeconds())}`;
}

function extOf(name) {
  const text = String(name == null ? '' : name);
  const at = text.lastIndexOf('.');
  if (at <= 0 || at === text.length - 1) return '';
  return text.slice(at + 1).toLowerCase();
}

function categoryOf(node) {
  if (!node) return 'file';
  if (node.kind === 'folder') return 'folder';
  return CAT_BY_EXT[extOf(node.name)] || 'file';
}

function fmIconSvg(name, size = 14) {
  if (APP_ICON_PATHS[name]) {
    const s = Number(size) || 14;
    return `<svg viewBox="0 0 16 16" width="${s}" height="${s}" fill="none" stroke="currentColor"`
      + ` stroke-width="1.15" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">`
      + `<path d="${APP_ICON_PATHS[name]}"/></svg>`;
  }
  return iconSvg(name, size);
}

/** 网格/预览用核心图标名（AssetGrid 只认 icons.js 已有的名字） */
function iconForNode(node) {
  const cat = categoryOf(node);
  if (cat === 'folder' || cat === 'image' || cat === 'archive' || cat === 'doc') return CAT_ICON[cat];
  if (cat === 'audio' || cat === 'video' || cat === 'app') return 'file';
  return 'file';
}

const TYPE_LABEL_BY_EXT = Object.freeze({
  txt: '文本文档', md: 'Markdown 文档', log: '日志文件', ini: '配置设置',
  pdf: 'PDF 文档', doc: 'Word 文档', docx: 'Word 文档',
  xls: 'Excel 工作表', xlsx: 'Excel 工作表', ppt: 'PowerPoint 演示文稿', pptx: 'PowerPoint 演示文稿',
  exe: '应用程序', msi: 'Windows 安装包', bat: 'Windows 批处理文件', cmd: 'Windows 命令脚本',
  lnk: '快捷方式',
});

function typeLabelOf(node) {
  if (!node) return '—';
  if (node.kind === 'folder') return '文件夹';
  const ext = extOf(node.name);
  if (!ext) return '文件';
  if (TYPE_LABEL_BY_EXT[ext]) return TYPE_LABEL_BY_EXT[ext];
  const cat = CAT_BY_EXT[ext] || 'file';
  if (cat === 'image') return `${ext.toUpperCase()} 图片`;
  if (cat === 'archive') return `${ext.toUpperCase()} 压缩文件`;
  if (cat === 'audio') return `${ext.toUpperCase()} 音频`;
  if (cat === 'video') return `${ext.toUpperCase()} 视频`;
  return `${ext.toUpperCase()} 文件`;
}

export class FileManagerApp {
  /**
   * @param {{
   *   parent?: Element, title?: string, latency?: number,
   *   storage?: Storage, seed?: object,
   * }} opts
   */
  constructor({
    parent = null,
    title = '文件管理器',
    latency = 60,
    storage = null,
    seed = null,
    model = null,
    initialId = 'f-workspace',
    hostMode = false,
    hostWindow = null,
  } = {}) {
    this.opts = { parent, title, latency, storage, seed, model, initialId, hostMode, hostWindow };
    this.latency = Math.max(0, Number(latency) || 0);
    this.hostMode = !!hostMode || !!model;
    this._hostWindow = hostWindow || null;
    this._homeId = initialId || 'f-workspace';
    this._ac = new AbortController();
    this._disposed = false;
    this._disposing = false;
    this._controls = [];
    this._modals = new Set();
    this._notices = [];

    this._logs = [];
    this._logSeq = 0;
    this._busy = 0;
    this._tail = Promise.resolve();
    this._activeCtl = null;
    this._jobProgress = null;
    this._message = '就绪';
    this._clipboard = { mode: null, ids: [], root: '' };
    this._locations = { known: [], volumes: [], recent: [], active: null };
    this._locVersion = 0;
    this._locRenderedSig = '';
    this._locationsLoaded = false;
    this._locationsPending = null;
    this._rootTreeState = new Map();

    this._view = UI_DEF.view;
    this._sortKey = UI_DEF.sortKey;
    this._sortDir = UI_DEF.sortDir;
    this._query = '';
    this._recursive = !this.hostMode;

    this._currentId = this._homeId;
    this._history = this.hostMode ? [] : [this._homeId];
    this._histAt = this.hostMode ? -1 : 0;
    this._listItems = [];
    this._detailId = null;
    this._ctx = null;
    this._selftestRunning = false;
    this._hostLoading = false;
    this._hostError = '';
    this._hostTreeExpanded = new Set();
    this._navSeq = 0;

    // 新增：Windows 风格的按需面板 / 行内编辑 / 地址栏输入 / 首字母定位
    this._detailOpen = false;
    this._logOpen = false;
    this._treeSectionOpen = true;
    this._inlineEdit = null;     // { mode: 'rename'|'new-folder'|'new-file', id, folderId }
    this._pathEditing = false;
    this._typeBuf = '';
    this._typeTimer = 0;
    this._dropTargetEl = null;
    this._dropTargetStyle = '';
    this._folderTitle = '';
    this._statsText = '';

    this.studio = new Studio({
      parent,
      title,
      persistPrefix: 'wb-fm:',
      storage,
    });
    this.studio.root.dataset.fm = 'app';

    const store = this.studio.store;
    this._ui = store.define('ui', {
      version: 1,
      def: { ...UI_DEF },
      sanitize: (saved, def) => {
        if (!saved || typeof saved !== 'object') return { ...def };
        return {
          view: saved.view === 'grid' ? 'grid' : 'list',
          sortKey: SORT_KEYS.includes(saved.sortKey) ? saved.sortKey : 'name',
          sortDir: saved.sortDir === 'desc' ? 'desc' : 'asc',
          detail: !!saved.detail,
        };
      },
    });
    const loadedUi = this._ui.get();
    this._view = loadedUi.view;
    this._sortKey = loadedUi.sortKey;
    this._sortDir = loadedUi.sortDir;
    this._detailOpen = !!loadedUi.detail;

    this._model = model || new FileModel({ store, seed, latency: this.latency });
    this._selection = createSelection({
      multi: true,
      order: () => this._listItems.map((it) => it.id),
    });
    this._treeSelection = createSelection({ multi: false });
    this._treeExpanded = this.hostMode ? [] : DEFAULT_EXPANDED.slice();
    if (this._isHost() && typeof this._model.setExpandedProvider === 'function') {
      this._model.setExpandedProvider(() => [...this._hostTreeExpanded]);
    }

    this._buildTop();
    this._buildLeft();
    this._buildCenter();
    this._buildRight();
    this._buildBottom();
    this._buildOverlays();
    this._bind();

        this._modelSub = this._model.subscribe(() => {
      if (this._disposed) return;
      if (this._isHost()) {
        if (this._model.currentId && this._model.currentId !== this._currentId) {
          this._currentId = this._model.currentId;
        }
        for (const id of [...this._hostTreeExpanded]) {
          if (!this._model.treeLoaded(id)) this._hostTreeExpanded.delete(id);
        }
      }
      this.refresh();
    });
    this._selOff = this._selection.subscribe(() => {
      if (!this._disposed) {
        this._syncSelection();
        this._syncChrome();
        this._syncStatus();
      }
    });

    this._refreshTree();
    this.refresh();
    this._setStatusMessage('就绪');
  }

  _add(ctl) {
    if (ctl) this._controls.push(ctl);
    return ctl;
  }

  /** 本地 host 模式：异步直读 OS，不维护目录树缓存。 */
  _isHost() {
    return !!(this.hostMode && this._model && typeof this._model.openDir === 'function');
  }

  /* ── 顶部 ─────────────────────────────────────────────────── */

  _buildTop() {
    const area = this.studio.area('top');
    const wrap = document.createElement('div');
    wrap.className = 'fm-top';
    wrap.dataset.fm = 'top';
    area.append(wrap);
    this._topbar = wrap;

    /* 第一行：标题栏（整行可拖窗，右侧窗口按钮 no-drag） */
    const titlebar = document.createElement('div');
    titlebar.className = 'fm-titlebar';
    titlebar.dataset.fm = 'titlebar';
    wrap.append(titlebar);

    const appIcon = document.createElement('span');
    appIcon.className = 'fm-app-icon';
    appIcon.innerHTML = fmIconSvg('folder', 16);
    const appTitle = document.createElement('span');
    appTitle.className = 'fm-app-title';
    appTitle.textContent = this.opts.title || '文件管理器';
    titlebar.append(appIcon, appTitle);

    if (this._hostWindow) {
      const controls = document.createElement('div');
      controls.className = 'fm-win-controls';
      controls.dataset.fm = 'window-controls';
      const addBtn = (name, icon, title, run) => {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'fm-win-btn';
        btn.dataset.fm = name;
        btn.title = title;
        btn.setAttribute('aria-label', title);
        btn.innerHTML = iconSvg(icon, 12);
        btn.addEventListener('click', run, { signal: this._ac.signal });
        controls.append(btn);
      };
      addBtn('win-min', 'minus', '最小化', () => this._hostWindow.minimize());
      addBtn('win-max', 'fit', '最大化 / 还原', () => this._hostWindow.toggleMaximize());
      addBtn('win-close', 'close', '关闭', () => this._hostWindow.close());
      titlebar.append(controls);
    }

    /* 第二行：命令栏（新建 / 剪切复制粘贴重命名删除 / 排序 查看 / 搜索） */
    const cmd = document.createElement('div');
    cmd.className = 'fm-cmdbar';
    cmd.dataset.fm = 'command-bar';
    wrap.append(cmd);

    this.newBtn = document.createElement('button');
    this.newBtn.type = 'button';
    this.newBtn.className = 'fm-cmd fm-cmd-new';
    this.newBtn.dataset.fm = 'cmd-new';
    this.newBtn.innerHTML = `<span class="fm-cmd-ico">${iconSvg('plus', 15)}</span><span>新建</span><span class="fm-cmd-chev">${iconSvg('chevron', 11)}</span>`;
    this.newBtn.addEventListener('click', () => {
      if (this._busy > 0 || !this.newMenu) return;
      this.newMenu.set({ items: this._newMenuItems() });
      this.newMenu.open(this.newBtn);
    }, { signal: this._ac.signal });
    cmd.append(this.newBtn);

    const sep = () => {
      const s = document.createElement('span');
      s.className = 'fm-cmd-sep';
      s.setAttribute('aria-hidden', 'true');
      return s;
    };
    cmd.append(sep());

    const addCmd = (fm, icon, title, run) => {
      const btn = this._add(new IconButton({ parent: cmd, icon, title }));
      btn.el.classList.add('fm-cmd-btn');
      btn.el.dataset.fm = fm;
      btn.on('action', run);
      return btn;
    };
    this.cutBtn = addCmd('cmd-cut', 'cut', '剪切 (Ctrl+X)', () => { if (this._busy <= 0) this.cutSelection(); });
    this.copyBtn = addCmd('cmd-copy', 'copy', '复制 (Ctrl+C)', () => this.copySelection());
    this.pasteBtn = addCmd('cmd-paste', 'paste', '粘贴 (Ctrl+V)', () => { if (this._busy <= 0) this.pasteClipboard(); });
    this.renameBtn = addCmd('cmd-rename', 'edit', '重命名 (F2)', () => { if (this._busy <= 0) this.renameSelected(); });
    this.deleteBtn = addCmd('cmd-delete', 'trash', '删除 (Delete)', () => { if (this._busy <= 0) this.deleteSelected(); });

    cmd.append(sep());

    this.viewMenu = this._add(new MenuBar({ parent: cmd, label: '排序与查看', items: this._topMenuItems() }));
    this.viewMenu.el.classList.add('fm-view-menu');
    this.viewMenu.el.dataset.fm = 'view-menu';
    this.viewMenu.on('action', (ev) => {
      const a = ev.detail && ev.detail.action;
      if (a && a !== 'open') this._onMenu(a);
    });

    const spacer = document.createElement('div');
    spacer.className = 'fm-cmd-spacer';
    cmd.append(spacer);

    this.search = this._add(new SearchBox({
      parent: cmd,
      value: '',
      placeholder: '搜索当前文件夹…',
      delay: 240,
      label: '搜索文件',
    }));
    this.search.el.classList.add('fm-search');
    this.search.el.dataset.fm = 'search';
    this.search.on('search', (ev) => {
      this._query = ev.detail && ev.detail.value != null ? String(ev.detail.value) : '';
      this.refresh();
    });

    /* 第三行：地址栏（导航按钮 + 面包屑/路径输入 + 视图切换 + 详细信息开关） */
    const addrbar = document.createElement('div');
    addrbar.className = 'fm-addrbar';
    addrbar.dataset.fm = 'address-bar';
    wrap.append(addrbar);

    const nav = document.createElement('div');
    nav.className = 'fm-nav';
    addrbar.append(nav);
    this.backBtn = this._add(new IconButton({ parent: nav, icon: 'back', title: '后退 (Alt+←)', size: 's' }));
    this.backBtn.el.dataset.fm = 'nav-back';
    this.backBtn.on('action', () => this.back());
    this.forwardBtn = this._add(new IconButton({ parent: nav, icon: 'forward', title: '前进 (Alt+→)', size: 's' }));
    this.forwardBtn.el.dataset.fm = 'nav-forward';
    this.forwardBtn.on('action', () => this.forward());
    this.upBtn = this._add(new IconButton({ parent: nav, icon: 'up', title: '上一级 (Alt+↑)', size: 's' }));
    this.upBtn.el.dataset.fm = 'nav-up';
    this.upBtn.on('action', () => this.up());
    this.refreshBtn = this._add(new IconButton({ parent: nav, icon: 'spin', title: '刷新 (F5)', size: 's' }));
    this.refreshBtn.el.dataset.fm = 'nav-refresh';
    this.refreshBtn.on('action', () => this._refreshNow());

    const addr = document.createElement('div');
    addr.className = 'fm-addr';
    addrbar.append(addr);

    this.crumb = this._add(new Breadcrumb({ parent: addr, items: [], label: '路径' }));
    this.crumb.el.classList.add('fm-crumb');
    this.crumb.el.dataset.fm = 'breadcrumb';
    this.crumb.on('action', (ev) => this.navigate(ev.detail.item.id));

    this.pathInput = this._add(new TextInput({
      parent: addr,
      value: '',
      placeholder: '输入路径，回车跳转',
      label: '路径输入',
      width: '100%',
    }));
    this.pathInput.el.classList.add('fm-path-input');
    this.pathInput.el.dataset.fm = 'path-input';
    this.pathInput.el.hidden = true;
    this.pathInput.on('change', (ev) => this._commitPathEdit(ev.detail && ev.detail.value));
    this.pathInput.on('action', (ev) => { if (ev.detail && ev.detail.action === 'revert') this._endPathEdit(); });
    this.pathInput.el.addEventListener('focusout', () => {
      if (!this._pathEditing) return;
      setTimeout(() => { if (this._pathEditing) this._endPathEdit(); }, 0);
    }, { signal: this._ac.signal });

    this.seg = this._add(new Segmented({
      parent: addrbar,
      value: this._view,
      label: '视图',
      items: [{ v: 'list', t: '列表' }, { v: 'grid', t: '网格' }],
    }));
    this.seg.el.classList.add('fm-view-switch');
    this.seg.el.dataset.fm = 'view-switch';
    this.seg.on('change', (ev) => this._setView(ev.detail.value));

    this.detailToggle = document.createElement('button');
    this.detailToggle.type = 'button';
    this.detailToggle.className = 'fm-tbtn';
    this.detailToggle.dataset.fm = 'toggle-detail';
    this.detailToggle.title = '详细信息窗格 (F9)';
    this.detailToggle.setAttribute('aria-label', '详细信息窗格');
    this.detailToggle.innerHTML = '<svg viewBox="0 0 16 16" width="15" height="15" fill="none" stroke="currentColor"'
      + ' stroke-width="1.15" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">'
      + '<path d="M3.2 3.6 H12.8 A1 1 0 0 1 13.8 4.6 V11.4 A1 1 0 0 1 12.8 12.4 H3.2 A1 1 0 0 1 2.2 11.4 V4.6 A1 1 0 0 1 3.2 3.6 Z M9.8 3.8 V12.2"/></svg>';
    this.detailToggle.addEventListener('click', () => this._setDetailOpen(!this._detailOpen), { signal: this._ac.signal });
    addrbar.append(this.detailToggle);
  }

  _newMenuItems() {
    return [
      { label: '文件夹', action: 'new-folder', hint: 'Ctrl+Shift+N', icon: 'folder' },
      { label: '文本文档', action: 'new-file', icon: 'file' },
    ];
  }

  _topMenuItems() {
    const m = this._model;
    const busy = this._busy > 0;
    const sortHint = (key) => (this._sortKey === key ? (this._sortDir === 'asc' ? '↑' : '↓') : '');
    const viewHint = (v) => (this._view === v ? '✓' : '');
    return [
      {
        id: 'sort',
        label: '排序',
        chevron: true,
        items: [
          { label: '名称', action: 'sort-name', hint: sortHint('name') },
          { label: '修改日期', action: 'sort-mtime', hint: sortHint('mtime') },
          { label: '类型', action: 'sort-kind', hint: sortHint('kind') },
          { label: '大小', action: 'sort-size', hint: sortHint('size') },
        ],
      },
      {
        id: 'view',
        label: '查看',
        chevron: true,
        items: [
          { label: '列表', action: 'view-list', icon: 'list', hint: viewHint('list') },
          { label: '网格', action: 'view-grid', icon: 'grid', hint: viewHint('grid') },
          { separator: true },
          { label: '详细信息窗格', action: 'toggle-detail', hint: this._detailOpen ? 'F9 ✓' : 'F9' },
          { label: this._logOpen ? '隐藏操作记录' : '显示操作记录', action: 'toggle-log' },
          ...(this.hostMode ? [] : [{ separator: true }, { label: '展开全部', action: 'expand-all' }]),
          { separator: true },
          { label: '折叠全部', action: 'collapse-all' },
        ],
      },
      {
        id: 'more',
        label: '⋯',
        items: [
          { label: '移动到…', action: 'move-to', icon: 'forward', disabled: !this._selection.ids.length || busy },
          { separator: true },
          {
            label: m.canUndo ? `撤销：${m.historyLabel}` : '撤销',
            action: 'undo', hint: 'Ctrl+Z', icon: 'undo', disabled: !m.canUndo || busy,
          },
          {
            label: m.canRedo ? `重做：${m.redoLabel}` : '重做',
            action: 'redo', hint: 'Ctrl+Shift+Z', icon: 'redo', disabled: !m.canRedo || busy,
          },
          { separator: true },
          { label: '刷新', action: 'refresh', hint: 'F5', icon: 'spin' },
          ...(this.hostMode ? [] : [{ label: '重置演示数据', action: 'reset', icon: 'reset', disabled: busy }]),
          { separator: true },
          { label: '快捷键', action: 'shortcuts', icon: 'info' },
          ...(this.hostMode ? [] : [{ label: '运行自检', action: 'selftest', icon: 'check' }]),
          { label: '关于', action: 'about', icon: 'info' },
        ],
      },
    ];
  }

  /* ── 左栏 ─────────────────────────────────────────────────── */

  _buildLeft() {
    const area = this.studio.area('left');
    const wrap = document.createElement('div');
    wrap.className = 'fm-side';
    wrap.dataset.fm = 'left';
    area.append(wrap);
    this._leftWrap = wrap;

    /* 单一导航窗格：快速访问/此电脑/最近位置 → 打开文件夹… → 可折叠的文件夹树 */
    const locList = document.createElement('div');
    locList.className = 'fm-loc-list';
    locList.dataset.fm = 'location-list';
    wrap.append(locList);
    this._locList = locList;

    const treeSection = document.createElement('div');
    treeSection.className = 'fm-tree-section';
    treeSection.dataset.fm = 'tree-panel';
    wrap.append(treeSection);
    this.leftPanel = { el: treeSection };

    this.treeToggle = document.createElement('button');
    this.treeToggle.type = 'button';
    this.treeToggle.className = 'fm-tree-toggle';
    this.treeToggle.dataset.fm = 'tree-toggle';
    this.treeToggle.setAttribute('aria-expanded', 'true');
    this.treeToggle.innerHTML = `<span class="fm-tree-chev">${iconSvg('chevron', 11)}</span><span>文件夹</span>`;
    this.treeToggle.addEventListener('click', () => this._setTreeSectionOpen(!this._treeSectionOpen), { signal: this._ac.signal });
    treeSection.append(this.treeToggle);

    const treeWrap = document.createElement('div');
    treeWrap.className = 'fm-tree-wrap';
    treeSection.append(treeWrap);
    this._treeWrap = treeWrap;

    this.tree = this._add(new TreeView({
      parent: treeWrap,
      label: '文件夹树',
      nodes: [],
      persist: this.hostMode ? null : this.studio.store,
      persistKey: 'tree',
      expanded: this.hostMode ? [] : this._treeExpanded.slice(),
      selection: this._treeSelection,
      externalDrop: true,
    }));
    this.tree.el.dataset.fm = 'tree';
    this.tree.on('action', (ev) => this._onTree(ev.detail));

    if (this._isHost()) {
      this._renderLocations();
      this._loadLocations();
    }
  }

  _setTreeSectionOpen(open) {
    this._treeSectionOpen = !!open;
    if (this._treeWrap) this._treeWrap.hidden = !this._treeSectionOpen;
    if (this.treeToggle) {
      this.treeToggle.setAttribute('aria-expanded', this._treeSectionOpen ? 'true' : 'false');
      this.treeToggle.dataset.collapsed = this._treeSectionOpen ? 'false' : 'true';
    }
  }

  _locKey(path) {
    let s = String(path == null ? '' : path).replace(/\//g, '\\').replace(/\\+$/, '');
    if (/^[A-Za-z]:$/.test(s)) s += '\\';
    return s.toLowerCase();
  }

  async _loadLocations() {
    if (!this._isHost() || typeof this._model.locations !== 'function') return;
    if (this._locationsPending) return this._locationsPending;
    this._locationsPending = this._model.locations().then((res) => {
      this._locationsPending = null;
      if (this._disposed || !res || !res.ok) return;
      this._locations = {
        known: Array.isArray(res.known) ? res.known : [],
        volumes: Array.isArray(res.volumes) ? res.volumes : [],
        recent: Array.isArray(res.recent) ? res.recent : [],
        active: res.active || null,
      };
      this._locationsLoaded = true;
      this._locVersion += 1;
      this._syncLocationsChrome();
    }, () => {
      this._locationsPending = null;
    });
    return this._locationsPending;
  }

  _syncLocationsChrome() {
    if (!this._locList) return;
    const sig = `${this._locVersion}|${this._locKey(this._model.rootPath || '')}`;
    if (sig !== this._locRenderedSig) this._renderLocations();
  }

  _renderLocations() {
    if (!this._locList) return;
    const el = this._locList;
    el.replaceChildren();
    const activeKey = this._locKey(this._model.rootPath || '');
    this._locRenderedSig = `${this._locVersion}|${activeKey}`;

    const makeGroup = (title) => {
      const h = document.createElement('div');
      h.className = 'fm-loc-group';
      h.textContent = title;
      el.append(h);
    };
    const addItem = (icon, label, sub, path, { kind = '', disabled = false } = {}) => {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'fm-loc-item';
      btn.dataset.fmLoc = kind;
      btn.dataset.path = String(path || '');
      if (disabled) btn.disabled = true;
      const active = activeKey && this._locKey(path) === activeKey;
      if (active) {
        btn.classList.add('is-active');
        btn.setAttribute('aria-current', 'location');
      }
      const ico = document.createElement('span');
      ico.className = 'fm-loc-ico';
      ico.innerHTML = fmIconSvg(icon, 14);
      const text = document.createElement('span');
      text.className = 'fm-loc-text';
      const name = document.createElement('span');
      name.className = 'fm-loc-name';
      name.textContent = label;
      text.append(name);
      if (sub) {
        const subEl = document.createElement('span');
        subEl.className = 'fm-loc-sub';
        subEl.textContent = sub;
        text.append(subEl);
      }
      btn.append(ico, text);
      btn.addEventListener('click', () => {
        if (btn.disabled) return;
        this.switchLocation(path);
      }, { signal: this._ac.signal });
      el.append(btn);
    };

    const knownIcons = {
      home: 'home', desktop: 'grid', documents: 'fileText', downloads: 'download',
      pictures: 'image', music: 'music', videos: 'video',
    };
    if (this._locations.known.length) {
      /* Windows 11：常用位置直接列在导航窗格顶部，不加分组标题 */
      for (const k of this._locations.known) {
        if (!k || !k.path) continue;
        addItem(knownIcons[k.id] || 'folder', k.name || k.path, '', k.path, { kind: 'known' });
      }
    }
    if (this._locations.volumes.length) {
      makeGroup('此电脑');
      for (const v of this._locations.volumes) {
        if (!v || !v.path) continue;
        const label = v.name ? `${v.name} (${v.id})` : `本地磁盘 (${v.id})`;
        const sub = v.ready
          ? `${formatBytes(v.freeBytes)} 可用，共 ${formatBytes(v.totalBytes)}`
          : '未就绪';
        addItem('folder', label, sub, v.path, { kind: 'volume', disabled: !v.ready });
      }
    }
    const recent = (this._locations.recent || [])
      .filter((p) => p && this._locKey(p) !== activeKey)
      .slice(0, 6);
    if (recent.length) {
      makeGroup('最近位置');
      for (const p of recent) {
        const clean = String(p).replace(/[\\/]+$/, '');
        const label = baseName(clean.replace(/\\/g, '/')) || p;
        addItem('folder', label, String(p), p, { kind: 'recent' });
      }
    }
    const openBtn = document.createElement('button');
    openBtn.type = 'button';
    openBtn.className = 'fm-loc-open';
    openBtn.dataset.fm = 'open-folder';
    openBtn.innerHTML = `<span class="fm-loc-ico">${fmIconSvg('folderOpen', 14)}</span><span class="fm-loc-text"><span class="fm-loc-name">打开文件夹…</span></span>`;
    openBtn.addEventListener('click', () => this.openFolderLocation(), { signal: this._ac.signal });
    el.append(openBtn);
  }

  switchLocation(path) {
    if (!this._isHost()) return Promise.resolve(this);
    if (this._locKey(path) === this._locKey(this._model.rootPath || '')) {
      return this._navigateHost('root', { push: false });
    }
    return this._navigateHost('root', { push: true, root: path });
  }

  async openFolderLocation() {
    if (!this._isHost() || typeof this._model.openFolderDialog !== 'function') return this;
    const seq = ++this._navSeq;
    const res = await this._model.openFolderDialog();
    if (this._disposed || seq !== this._navSeq) return this;
    if (!res || !res.ok) {
      if (!res || res.code !== 'CANCELLED')
        this._notice(`打开文件夹失败：${(res && res.message) || '未知错误'}`, 'danger');
      return this;
    }
    await this._loadLocations();
    return this._navigateHost('root', { push: true });
  }

  /* ── 中栏 ─────────────────────────────────────────────────── */

  _buildCenter() {
    const area = this.studio.area('center');
    const box = document.createElement('div');
    box.className = 'fm-center';
    box.dataset.fm = 'center';
    area.append(box);

    /* 搜索范围条：只在有搜索词时出现（替代原来的“仅当前目录”复选框） */
    const searchBar = document.createElement('div');
    searchBar.className = 'fm-searchbar';
    searchBar.dataset.fm = 'searchbar';
    searchBar.hidden = true;
    const searchText = document.createElement('span');
    searchText.className = 'fm-searchbar-text';
    searchText.dataset.fm = 'search-scope';
    const searchClear = document.createElement('button');
    searchClear.type = 'button';
    searchClear.className = 'fm-link';
    searchClear.dataset.fm = 'search-clear';
    searchClear.textContent = '清除';
    searchClear.addEventListener('click', () => this.search.clear(), { signal: this._ac.signal });
    searchBar.append(searchText, searchClear);
    box.append(searchBar);
    this._searchBar = searchBar;
    this._searchText = searchText;

    /* 列头（Windows 顺序：名称 / 修改日期 / 类型 / 大小） */
    const cols = document.createElement('div');
    cols.className = 'fm-cols';
    cols.dataset.fm = 'center-cols';
    cols.setAttribute('role', 'row');
    this._colBtns = new Map();
    for (const [key, label] of [['name', '名称'], ['mtime', '修改日期'], ['kind', '类型'], ['size', '大小']]) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'fm-col';
      btn.dataset.fmCol = key;
      btn.setAttribute('role', 'columnheader');
      const text = document.createElement('span');
      text.textContent = label;
      const icon = document.createElement('span');
      icon.className = 'fm-col-icon';
      btn.append(text, icon);
      btn.addEventListener('click', () => this._setSort(key), { signal: this._ac.signal });
      cols.append(btn);
      this._colBtns.set(key, btn);
    }
    box.append(cols);

    /* 加载 / 错误提示（替代原来的标题 + 统计行） */
    const centerMsg = document.createElement('div');
    centerMsg.className = 'fm-center-msg';
    centerMsg.dataset.fm = 'center-msg';
    centerMsg.hidden = true;
    box.append(centerMsg);
    this._centerMsg = centerMsg;

    const viewport = document.createElement('div');
    viewport.className = 'fm-viewport';
    viewport.dataset.fm = 'viewport';
    box.append(viewport);

    this._colsEl = cols;
    this._viewport = viewport;

    this.listView = this._add(new ListView({
      parent: viewport,
      items: [],
      multi: true,
      selection: this._selection,
      draggable: true,
      label: '文件列表',
      styleText: LIST_CSS,
      renderRow: (item) => this._renderListRow(item),
      virtual: { scroll: viewport, threshold: 150 },
    }));
    this.listView.el.classList.add('fm-list');
    this.listView.el.dataset.fm = 'view-list';

    this.gridView = this._add(new AssetGrid({
      parent: viewport,
      items: [],
      multi: true,
      selection: this._selection,
      draggable: true,
      label: '文件网格',
      cellSize: 96,
      styleText: GRID_CSS,
      renderCell: (item) => this._renderGridCell(item),
      virtual: { scroll: viewport, threshold: 150 },
    }));
    this.gridView.el.classList.add('fm-grid');
    this.gridView.el.dataset.fm = 'view-grid';

    this.emptyFolder = this._add(new EmptyState({
      parent: viewport,
      icon: 'folderOpen',
      title: '这个文件夹是空的',
      description: '新建文件夹或文件，或者把项目拖到这里。',
      actionText: '新建文件夹',
      action: 'new-folder',
    }));
    this.emptyFolder.el.dataset.fm = 'empty';
    this.emptyFolder.on('action', () => this.openNewFolder());

    this.emptySearch = this._add(new EmptyState({
      parent: viewport,
      icon: 'search',
      title: '没有匹配项',
      description: '换个关键词，或清除搜索后重试。',
      actionText: '清除搜索',
      action: 'clear-search',
    }));
    this.emptySearch.el.dataset.fm = 'empty-search';
    this.emptySearch.on('action', () => this.search.clear());

    this.emptyFolder.el.hidden = true;
    this.emptySearch.el.hidden = true;
  }

  _renderListRow(item) {
    const row = document.createElement('div');
    row.className = 'fm-row';

    const name = document.createElement('div');
    name.className = 'fm-cell fm-name';
    const main = document.createElement('div');
    main.className = 'fm-name-main';
    const cat = categoryOf(item);
    const icon = document.createElement('span');
    icon.className = 'fm-kind-icon';
    icon.dataset.kind = cat;
    icon.innerHTML = fmIconSvg(CAT_ICON[cat] || 'file', 15);
    main.append(icon);

    const editing = !!(this._inlineEdit && this._inlineEdit.id === item.id);
    if (editing) {
      main.append(this._makeInlineInput(item));
    } else {
      const text = document.createElement('span');
      text.className = 'fm-name-text';
      text.textContent = item.label;
      main.append(text);
    }
    name.append(main);
    if (item.search) {
      const sub = document.createElement('div');
      sub.className = 'fm-sub';
      sub.textContent = item.pathText || '当前文件夹';
      name.append(sub);
    }

    const mtime = document.createElement('div');
    mtime.className = 'fm-cell fm-mtime';
    mtime.textContent = formatTime(item.mtime);

    const kind = document.createElement('div');
    kind.className = 'fm-cell fm-kind';
    kind.textContent = typeLabelOf(item);

    const size = document.createElement('div');
    size.className = 'fm-cell fm-size';
    size.textContent = item.kind === 'folder' ? '' : formatBytes(item.size);

    row.append(name, mtime, kind, size);
    return row;
  }

  /* 列表/网格共用的行内名称输入框（Enter 提交、Esc 取消、失焦提交） */
  _makeInlineInput(item) {
    const input = document.createElement('input');
    input.type = 'text';
    input.className = 'fm-inline-input';
    input.dataset.fm = 'inline-input';
    input.value = item.label;
    input.draggable = false;
    input.setAttribute('aria-label', '重命名');
    input.addEventListener('keydown', (ev) => {
      ev.stopPropagation();
      if (ev.key === 'Enter') { ev.preventDefault(); this._commitInline(input.value); }
      else if (ev.key === 'Escape') { ev.preventDefault(); this._cancelInline(); }
    }, { signal: this._ac.signal });
    input.addEventListener('blur', () => {
      if (!this._inlineEdit || this._inlineEdit.id !== item.id) return;
      this._commitInline(input.value);
    }, { signal: this._ac.signal });
    input.addEventListener('click', (ev) => ev.stopPropagation(), { signal: this._ac.signal });
    input.addEventListener('dblclick', (ev) => ev.stopPropagation(), { signal: this._ac.signal });
    input.addEventListener('dragstart', (ev) => { ev.preventDefault(); ev.stopPropagation(); }, { signal: this._ac.signal });
    return input;
  }

  /* 网格单元格（AssetGrid.renderCell 自定义内容，外壳 .ag-cell 仍由控件管理） */
  _renderGridCell(item) {
    const wrap = document.createElement('div');
    wrap.className = 'fm-gcell';

    const cat = categoryOf(item);
    const thumb = document.createElement('div');
    thumb.className = 'fm-gthumb';
    const icon = document.createElement('span');
    icon.className = 'fm-kind-icon';
    icon.dataset.kind = cat;
    icon.innerHTML = fmIconSvg(CAT_ICON[cat] || 'file', 40);
    thumb.append(icon);

    if (item.kind !== 'folder') {
      const badge = document.createElement('span');
      badge.className = 'fm-gbadge';
      badge.textContent = formatBytes(item.size);
      thumb.append(badge);
    }

    const labelRow = document.createElement('div');
    labelRow.className = 'fm-glabel-row';
    const editing = !!(this._inlineEdit && this._inlineEdit.id === item.id);
    if (editing) {
      labelRow.append(this._makeInlineInput(item));
    } else {
      const label = document.createElement('span');
      label.className = 'fm-glabel';
      label.textContent = item.label;
      label.title = item.label;
      labelRow.append(label);
    }
    wrap.append(thumb, labelRow);

    if (item.search) {
      const sub = document.createElement('div');
      sub.className = 'fm-gsub';
      sub.textContent = item.pathText || '当前文件夹';
      wrap.append(sub);
    }
    return wrap;
  }

  /* ── 右栏（按需：详细信息） ──────────────────────────────── */

  _buildRight() {
    const area = this.studio.area('right');
    const panel = document.createElement('div');
    panel.className = 'fm-detail';
    panel.dataset.fm = 'right';
    area.append(panel);
    this._detailEl = panel;
    this.rightPanel = { el: panel, body: panel };

    const head = document.createElement('div');
    head.className = 'fm-detail-head';
    const title = document.createElement('div');
    title.className = 'fm-detail-title';
    title.textContent = '详细信息';
    this._detailCloseBtn = this._add(new IconButton({ parent: head, icon: 'close', title: '关闭详细信息 (F9)', size: 's' }));
    this._detailCloseBtn.el.dataset.fm = 'detail-close';
    this._detailCloseBtn.on('action', () => this._setDetailOpen(false));
    head.append(title);
    head.insertBefore(title, this._detailCloseBtn.el);
    panel.append(head);

    const body = document.createElement('div');
    body.className = 'fm-detail-body';
    panel.append(body);

    this._preview = document.createElement('div');
    this._preview.className = 'fm-preview';
    this._preview.dataset.fm = 'detail-preview';
    this._previewIcon = document.createElement('span');
    this._previewIcon.className = 'fm-preview-icon';
    this._previewName = document.createElement('div');
    this._previewName.className = 'fm-preview-name';
    this._previewName.dataset.fm = 'detail-name';
    this._preview.append(this._previewIcon, this._previewName);

    this._multiEl = document.createElement('div');
    this._multiEl.className = 'fm-multi';
    this._multiEl.dataset.fm = 'detail-multi';

    /* 只读属性列表（Windows 详细信息窗格；名称不再就地编辑，重命名走 F2 / 行内输入） */
    const propWrap = document.createElement('dl');
    propWrap.className = 'fm-props';
    propWrap.dataset.fm = 'props';
    this._propRows = [['name', '名称'], ['type', '类型'], ['size', '大小'], ['mtime', '修改时间'], ['ctime', '创建时间'], ['path', '位置']]
      .map(([key, label]) => {
        const dt = document.createElement('dt');
        dt.textContent = label;
        const dd = document.createElement('dd');
        dd.dataset.fmProp = key;
        propWrap.append(dt, dd);
        return { key, dd };
      });
    this.props = { el: propWrap };

    this._emptyDetail = document.createElement('div');
    this._emptyDetail.className = 'fm-detail-empty';
    this._emptyDetail.dataset.fm = 'detail-empty';
    this._emptyDetail.textContent = '未选择项目';

    body.append(this._preview, this._multiEl, propWrap, this._emptyDetail);

    this._preview.hidden = true;
    this._multiEl.hidden = true;
    propWrap.hidden = true;
    panel.hidden = !this._detailOpen;
    if (this.detailToggle) {
      this.detailToggle.setAttribute('aria-pressed', this._detailOpen ? 'true' : 'false');
      if (this._detailOpen) this.detailToggle.classList.add('is-on');
      else this.detailToggle.classList.remove('is-on');
    }
  }

  _renderProps(values) {
    if (!this._propRows) return;
    for (const { key, dd } of this._propRows) {
      const v = values && values[key] != null ? String(values[key]) : '—';
      dd.textContent = v;
      dd.title = v;
    }
  }

  /* ── 底栏（按需：操作记录抽屉） ──────────────────────────── */

  _buildBottom() {
    const area = this.studio.area('bottom');
    const drawer = document.createElement('div');
    drawer.className = 'fm-drawer';
    drawer.dataset.fm = 'bottom';
    drawer.hidden = !this._logOpen;
    area.append(drawer);
    this._logDrawer = drawer;
    this.bottomPanel = { el: drawer, body: drawer };

    const head = document.createElement('div');
    head.className = 'fm-drawer-head';
    const title = document.createElement('div');
    title.className = 'fm-drawer-title';
    title.textContent = '操作记录';
    const btns = document.createElement('div');
    btns.className = 'fm-drawer-btns';
    head.append(title, btns);
    drawer.append(head);

    this.undoBtn = this._add(new IconButton({ parent: btns, icon: 'undo', title: '撤销 (Ctrl+Z)', size: 's' }));
    this.undoBtn.el.dataset.fm = 'log-undo';
    this.undoBtn.on('action', () => this.undo());
    this.redoBtn = this._add(new IconButton({ parent: btns, icon: 'redo', title: '重做 (Ctrl+Shift+Z)', size: 's' }));
    this.redoBtn.el.dataset.fm = 'log-redo';
    this.redoBtn.on('action', () => this.redo());
    this.clearLogBtn = this._add(new IconButton({ parent: btns, icon: 'trash', title: '清空日志', size: 's' }));
    this.clearLogBtn.el.dataset.fm = 'log-clear';
    this.clearLogBtn.on('action', () => this.clearLog());
    const closeBtn = this._add(new IconButton({ parent: btns, icon: 'close', title: '隐藏操作记录', size: 's' }));
    closeBtn.el.dataset.fm = 'log-close';
    closeBtn.on('action', () => this._setLogOpen(false));

    const body = document.createElement('div');
    body.className = 'fm-drawer-body';
    drawer.append(body);

    this.logView = this._add(new ListView({
      parent: body,
      items: [],
      multi: false,
      label: '操作日志',
    }));
    this.logView.el.classList.add('fm-log-list');
    this.logView.el.dataset.fm = 'log';

    /* 状态栏右侧：进度 / 取消 / 操作记录入口（不再占用底部常驻面板） */
    const statusArea = this.studio.area('status');
    const extra = document.createElement('div');
    extra.className = 'fm-status-extra';
    extra.dataset.fm = 'status-extra';
    statusArea.append(extra);
    this._statusExtra = extra;

    this.progress = this._add(new ProgressBar({
      parent: extra,
      indeterminate: true,
      label: '处理中',
      min: 0,
      max: 100,
    }));
    this.progress.el.classList.add('fm-progress');
    this.progress.el.dataset.fm = 'progress';
    this.progress.el.hidden = true;

    this.cancelOpBtn = this._add(new Button({
      parent: extra,
      text: '取消',
      size: 's',
      variant: 'ghost',
    }));
    this.cancelOpBtn.el.classList.add('fm-op-cancel');
    this.cancelOpBtn.el.dataset.fm = 'op-cancel';
    this.cancelOpBtn.el.hidden = true;
    this.cancelOpBtn.on('action', () => this._cancelActiveOp());

    this.logToggle = document.createElement('button');
    this.logToggle.type = 'button';
    this.logToggle.className = 'fm-status-btn';
    this.logToggle.dataset.fm = 'log-toggle';
    this.logToggle.title = '操作记录';
    this.logToggle.setAttribute('aria-expanded', this._logOpen ? 'true' : 'false');
    this.logToggle.innerHTML = `<span class="fm-status-btn-ico">${iconSvg('fileText', 13)}</span><span>操作记录</span>`;
    this.logToggle.addEventListener('click', () => this._setLogOpen(!this._logOpen), { signal: this._ac.signal });
    extra.append(this.logToggle);
  }

  _setDetailOpen(open) {
    this._detailOpen = !!open;
    if (this._detailEl) this._detailEl.hidden = !this._detailOpen;
    if (this.detailToggle) {
      this.detailToggle.setAttribute('aria-pressed', this._detailOpen ? 'true' : 'false');
      if (this._detailOpen) this.detailToggle.classList.add('is-on');
      else this.detailToggle.classList.remove('is-on');
    }
    this._saveUi();
    if (this._detailOpen) this._syncSelection();
  }

  _setLogOpen(open) {
    this._logOpen = !!open;
    if (this._logDrawer) this._logDrawer.hidden = !this._logOpen;
    if (this.logToggle) this.logToggle.setAttribute('aria-expanded', this._logOpen ? 'true' : 'false');
  }

  /* ── 浮层 ─────────────────────────────────────────────────── */

  _buildOverlays() {
    this._toasts = document.createElement('div');
    this._toasts.className = 'fm-toasts';
    this._toasts.dataset.fm = 'toasts';
    document.body.append(this._toasts);

    this.ctxMenu = this._add(new ContextMenu({ parent: document.body }));
    this.ctxMenu.el.dataset.fm = 'context';
    this.ctxMenu.on('action', (ev) => this._onCtxAction(ev.detail.action));

    this.newMenu = this._add(new ContextMenu({ parent: document.body }));
    this.newMenu.el.dataset.fm = 'new-menu';
    this.newMenu.on('action', (ev) => this._onMenu(ev.detail.action));

    if (this.studio.status) this.studio.status.el.dataset.fm = 'status';
  }

  /* ── 接线 ─────────────────────────────────────────────────── */

  _bind() {
    this.listView.on('action', (ev) => this._onViewAction(ev.detail, 'list'));
    this.gridView.on('action', (ev) => this._onViewAction(ev.detail, 'grid'));

    document.addEventListener('keydown', (ev) => this._onKeyDown(ev), { signal: this._ac.signal });

    const dropTarget = (ev) => this._crumbTarget(ev);
    const allow = (ev) => {
      if (!this._hasListDrag(ev)) return false;
      const target = dropTarget(ev);
      if (!target) return false;
      ev.preventDefault();
      if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'move';
      return true;
    };
    this.crumb.el.addEventListener('dragover', allow, { signal: this._ac.signal });
    this.crumb.el.addEventListener('drop', (ev) => {
      if (!this._hasListDrag(ev)) return;
      const target = dropTarget(ev);
      if (!target) return;
      ev.preventDefault();
      const ids = this._dragIds(ev.dataTransfer).filter((id) => this._model.node(id));
      if (!ids.length) return;
      this._startTransfer(false, ids, target, { label: '移动到面包屑' }).then((r) => {
        if (r && r.ok) this._setStatusMessage(r.label);
      });
    }, { signal: this._ac.signal });

    /* 拖放到列表/网格里的文件夹项 */
    this._bindItemDrop();

    /* 空白区右键：列表/网格视图下方的空白、左侧位置列表外的空白。
       列表行/网格格和树节点自己的 contextmenu 会先 preventDefault 并走 action=menu，
       这里只兜底没有被控件消费的右键事件。 */
    this._viewport.addEventListener('contextmenu', (ev) => {
      if (ev.defaultPrevented) return;
      ev.preventDefault();
      const kind = this._view === 'grid' ? 'grid' : 'list';
      this._openContext({ id: null, ids: [], x: ev.clientX, y: ev.clientY }, kind);
    }, { signal: this._ac.signal });

    this._leftWrap.addEventListener('contextmenu', (ev) => {
      if (ev.defaultPrevented) return;
      const t = ev.target;
      if (t && typeof t.closest === 'function' && t.closest('.fm-loc-list')) return;
      ev.preventDefault();
      this._openContext({ id: null, ids: [], x: ev.clientX, y: ev.clientY }, 'tree');
    }, { signal: this._ac.signal });
  }

  _bindItemDrop() {
    const rowOrCell = (ev) => {
      const check = (n) => {
        if (!n || !n.classList) return null;
        return (n.classList.contains('lv-row') || n.classList.contains('ag-cell')) ? n : null;
      };
      const path = (ev && typeof ev.composedPath === 'function' && ev.composedPath()) || [];
      for (const n of path) {
        const hit = check(n);
        if (hit) return hit;
      }
      /* 某些引擎的合成事件 composedPath 为空，回退用 target 沿父链（穿 shadow host）查找 */
      let cur = ev && ev.target;
      while (cur) {
        const hit = check(cur);
        if (hit) return hit;
        cur = cur.parentNode || cur.host || null;
      }
      return null;
    };
    const targetFolder = (ev) => {
      const el = rowOrCell(ev);
      if (!el || !el.dataset) return null;
      const id = el.dataset.id || '';
      if (!id) return null;
      const node = this._model.node(id);
      if (!node || node.kind !== 'folder') return null;
      const drag = this._dragIds(ev.dataTransfer);
      if (!drag.length || drag.includes(id)) return null;
      return { id, el };
    };
    const over = (ev) => {
      if (!this._hasListDrag(ev)) return;
      const t = targetFolder(ev);
      if (!t) { this._clearDropTarget(); return; }
      ev.preventDefault();
      if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'move';
      this._setDropTarget(t.el);
    };
    const leave = (ev) => {
      if (!targetFolder(ev)) this._clearDropTarget();
    };
    const drop = (ev) => {
      if (!this._hasListDrag(ev)) return;
      const t = targetFolder(ev);
      this._clearDropTarget();
      if (!t) return;
      ev.preventDefault();
      const ids = this._dragIds(ev.dataTransfer).filter((id) => this._model.node(id));
      if (!ids.length) return;
      this._startTransfer(false, ids, t.id, { label: '移动到文件夹' }).then((r) => {
        if (r && r.ok) this._setStatusMessage(r.label);
      });
    };
    for (const el of [this.listView.el, this.gridView.el]) {
      el.addEventListener('dragover', over, { signal: this._ac.signal });
      el.addEventListener('dragleave', leave, { signal: this._ac.signal });
      el.addEventListener('drop', drop, { signal: this._ac.signal });
      el.addEventListener('dragend', () => this._clearDropTarget(), { signal: this._ac.signal });
    }
  }

  _setDropTarget(el) {
    if (this._dropTargetEl === el) return;
    this._clearDropTarget();
    this._dropTargetEl = el;
    if (el.classList.contains('lv-row')) {
      el.classList.add('fm-drop-target');
    } else {
      el.style.outline = '1px solid var(--wb-accent)';
      el.style.outlineOffset = '-1px';
      el.style.borderRadius = '6px';
    }
  }

  _clearDropTarget() {
    const el = this._dropTargetEl;
    if (!el) return;
    this._dropTargetEl = null;
    el.classList.remove('fm-drop-target');
    if (!el.classList.contains('lv-row')) {
      el.style.outline = '';
      el.style.outlineOffset = '';
      el.style.borderRadius = '';
    }
  }

  _hasListDrag(ev) {
    const dt = ev.dataTransfer;
    if (!dt || !dt.types) return false;
    const types = Array.from(dt.types);
    return types.includes('application/x-wb-list') || types.includes('text/plain');
  }

  _dragIds(dt) {
    if (!dt) return [];
    let text = '';
    try { text = dt.getData('application/x-wb-list'); } catch { /* 只读环境 */ }
    if (!text) {
      try { text = dt.getData('text/plain'); } catch { /* 只读环境 */ }
    }
    const raw = String(text || '').trim();
    if (!raw) return [];
    try {
      const arr = JSON.parse(raw);
      if (Array.isArray(arr)) return arr.map((x) => String(x)).filter(Boolean);
    } catch { /* 不是 JSON：按分隔符拆 */ }
    return raw.split(/[\n,]/).map((s) => s.trim()).filter(Boolean);
  }

  _crumbTarget(ev) {
    const path = (ev && typeof ev.composedPath === 'function' && ev.composedPath()) || [ev && ev.target];
    for (const node of path) {
      if (!node || !node.classList || !node.classList.contains('bc-cell')) continue;
      const id = node.dataset && node.dataset.id;
      if (id && id !== 'root') return id;
    }
    return null;
  }

  _onViewAction(detail, kind) {
    if (!detail) return;
    const action = detail.action;
    if (action === 'open') {
      this._openItem(detail.id);
      return;
    }
    if (action === 'menu') {
      this._openContext(detail, kind);
      return;
    }
    if (action === 'dragstart') {
      this._setStatusMessage(`拖动 ${detail.ids && detail.ids.length ? detail.ids.length : 1} 项`);
    }
  }

  _onTree(detail) {
    if (!detail) return;
    if (this._isHost()) return this._onTreeHost(detail);
    if (detail.action === 'expand') {
      const m = this._model;
      if (detail.id != null && typeof m.loadFolder === 'function' && !m.isLoaded(detail.id)) {
        m.loadFolder(detail.id).then(() => {
          if (!this._disposed) this._refreshTree();
        });
      }
      return;
    }
    if (detail.action === 'select') {
      const node = this._model.node(detail.id);
      if (node && node.kind === 'folder' && detail.id !== this._currentId) this.navigate(detail.id);
      return;
    }
    if (detail.action === 'menu') {
      this._openContext(detail, 'tree');
      return;
    }
    if (detail.action === 'drop') {
      const ids = (detail.ids || []).filter((id) => this._model.node(id));
      const target = detail.targetId;
      if (!ids.length || !target || target === 'root') return;
      this._startTransfer(false, ids, target, { label: '移动到文件夹' }).then((r) => {
        if (r && r.ok) this._setStatusMessage(r.label);
      });
      return;
    }
    if (detail.action === 'move') {
      const target = detail.position === 'inside'
        ? detail.targetId
        : (this._model.parentOf(detail.targetId) || {}).id;
      if (!target || target === 'root') { this.refresh(); return; }
      this._startTransfer(false, [detail.id], target, { label: '移动文件夹' }).then((r) => {
        if (r && r.ok) this._setStatusMessage(r.label);
      });
    }
  }

  _onTreeHost(detail) {
    const action = detail.action;
    if (action === 'expand') {
      const id = detail.id;
      if (id == null) return Promise.resolve();
      return this._model.loadTree(id).then((ok) => {
        if (this._disposed) return;
        if (ok) {
          this._hostTreeExpanded.add(id);
        } else {
          this._notice('读取文件夹失败', 'danger');
        }
        this._refreshTree();
      });
    }
    if (action === 'collapse') {
      const id = detail.id;
      this._hostTreeExpanded.delete(id);
      this._model.dropTree(id);
      const rel = this._model.relOf(id);
      if (rel) {
        const prefix = rel + '/';
        for (const other of [...this._hostTreeExpanded]) {
          const orel = this._model.relOf(other);
          if (orel && orel.startsWith(prefix)) this._hostTreeExpanded.delete(other);
        }
      }
      this._refreshTree();
      return;
    }
    if (action === 'select') {
      const node = this._model.node(detail.id);
      if (node && node.kind === 'folder' && detail.id !== this._currentId) return this.navigate(detail.id);
      return;
    }
    if (action === 'menu') {
      this._openContext(detail, 'tree');
      return;
    }
    if (action === 'drop') {
      const ids = (detail.ids || []).filter((id) => this._model.node(id));
      const target = detail.targetId;
      if (!ids.length || !target || target === 'root') return;
      return this._startTransfer(false, ids, target, { label: '移动到文件夹' }).then((r) => {
        if (r && r.ok) this._setStatusMessage(r.label);
      });
    }
    if (action === 'move') {
      const target = detail.position === 'inside'
        ? detail.targetId
        : (this._model.parentOf(detail.targetId) || {}).id;
      if (!target || target === 'root') { this.refresh(); return; }
      return this._startTransfer(false, [detail.id], target, { label: '移动文件夹' }).then((r) => {
        if (r && r.ok) this._setStatusMessage(r.label);
      });
    }
  }

  /* ── 刷新 / 同步 ──────────────────────────────────────────── */

  _folderNodes() {
    if (this._isHost()) return this._hostFolderTree('root');
    const build = (folderId) => this._model.children(folderId)
      .filter((n) => n.kind === 'folder')
      .map((n) => ({
        id: n.id,
        label: n.name,
        icon: 'folder',
        children: build(n.id),
      }));
    return build('root');
  }

  _hostFolderTree(folderId) {
    const list = this._model.treeFolders(folderId);
    if (!list) return [];
    return list.map((n) => {
      const loaded = this._model.treeLoaded(n.id);
      return {
        id: n.id,
        label: n.name,
        icon: 'folder',
        // 未展开的分支放一个禁用占位子项：TreeView 才会显示展开箭头；展开时再实时读 OS。
        children: loaded
          ? this._hostFolderTree(n.id)
          : [{ id: `${n.id}::lazy`, label: '正在加载…', disabled: true }],
      };
    });
  }

  _refreshTree() {
    const nodes = this._folderNodes();
    this.tree.set({ nodes });
    const path = this._model.path(this._currentId);
    for (const p of path) this.tree.expand(p.id);
    this.tree.select(this._currentId);
  }

  refresh() {
    if (this._disposed) return this;
    if (this._isHost()) return this._refreshHost();
    const m = this._model;
    const currentNode = m.node(this._currentId);
    if (!currentNode || currentNode.kind !== 'folder') {
      this._currentId = this._homeId;
      if (!m.node(this._currentId)) return this;
    }
    const loading = typeof m.isLoaded === 'function' && !m.isLoaded(this._currentId);
    if (loading && typeof m.loadFolder === 'function') m.loadFolder(this._currentId);

    const searching = !!this._query;
    const entries = searching
      ? m.list(this._currentId, {
        sortKey: this._sortKey,
        sortDir: this._sortDir,
        query: this._query,
        recursive: this._recursive,
      })
      : m.list(this._currentId, { sortKey: this._sortKey, sortDir: this._sortDir });

    this._listItems = entries.map((n) => {
      const folder = n.kind === 'folder';
      const size = folder ? (n.pathText != null ? Number(n.size) || 0 : m.sizeOf(n.id)) : Number(n.size) || 0;
      const pathText = searching ? (n.pathText || '') : '';
      const editing = !!(this._inlineEdit && this._inlineEdit.id === n.id);
      return {
        id: n.id,
        label: n.name,
        kind: n.kind,
        size,
        mtime: n.mtime,
        pathText,
        search: searching,
        sig: `${n.kind}\u0001${size}\u0001${n.mtime}\u0001${pathText}\u0001${searching ? 1 : 0}\u0001${editing ? 1 : 0}`,
      };
    });

    const current = m.node(this._currentId);
    const stats = m.stats(this._currentId);
    this._folderTitle = current ? (current.name || '根目录') : '根目录';
    this._statsText = loading
      ? '正在读取目录…'
      : searching
        ? `${this._listItems.length} 个结果`
        : `${stats.folders} 个文件夹 · ${stats.files} 个文件 · ${formatBytes(stats.bytes)}`;

    this.listView.set({ items: this._listItems });
    this.gridView.set({
      items: this._listItems.map((it) => ({
        id: it.id,
        label: it.label,
        name: it.label,
        kind: it.kind,
        size: it.size,
        search: it.search,
        pathText: it.pathText,
        icon: iconForNode(it),
        badge: it.kind === 'folder' ? '' : formatBytes(it.size),
        sig: it.sig,
      })),
    });

    const has = this._listItems.length > 0;
    const grid = this._view === 'grid';
    this.listView.el.hidden = !has || grid;
    this.gridView.el.hidden = !has || !grid;
    this.emptyFolder.el.hidden = has || searching || loading;
    this.emptySearch.el.hidden = !(searching && !has);
    this._syncCenterChrome(searching, loading, '');
    this._paintCols();

    const segs = m.path(this._currentId).filter((p) => p.id !== 'root');
    this.crumb.items = segs.map((p, i) => ({
      id: p.id,
      label: p.name,
      disabled: i === segs.length - 1,
    }));
    this._refreshTree();

    const alive = new Set(this._listItems.map((it) => it.id));
    this._selection.setOrder(() => this._listItems.map((it) => it.id));
    const kept = this._selection.ids.filter((id) => alive.has(id));
    if (kept.length !== this._selection.ids.length) this._selection.select(kept);

    this._syncSelection();
    this._syncChrome();
    this._syncStatus();
    return this;
  }

  _refreshHost() {
    const m = this._model;
    if (!this._locationsLoaded && !this._locationsPending) this._loadLocations();
    if (this._histAt < 0 && m.rootPath) {
      this._history = [{ root: m.rootPath, id: this._currentId || 'root' }];
      this._histAt = 0;
    }
    this._syncLocationsChrome();
    const loading = !!(this._hostLoading || m.loading);
    const err = !loading ? (this._hostError || m.error || '') : '';
    let activeId = this._currentId;
    let current = m.node(activeId);
    if (!loading && !err && (!current || current.kind !== 'folder')) {
      if (activeId !== this._homeId && m.node(this._homeId)) {
        activeId = this._homeId;
        this._currentId = activeId;
        current = m.node(activeId);
        if (this._query) {
          this._query = '';
          if (this.search) this.search.value = '';
        }
      } else if (activeId !== this._homeId) {
        return this;
      }
    }

    const searching = !!this._query;
    const entries = (loading || err) ? [] : m.list(activeId, {
      sortKey: this._sortKey,
      sortDir: this._sortDir,
      query: this._query,
      recursive: false,
    });

    this._listItems = entries.map((n) => {
      const folder = n.kind === 'folder';
      const size = folder ? 0 : (Number(n.size) || 0);
      const pathText = searching ? (n.pathText || '') : '';
      const editing = !!(this._inlineEdit && this._inlineEdit.id === n.id);
      return {
        id: n.id,
        label: n.name,
        kind: n.kind,
        size,
        mtime: n.mtime,
        pathText,
        search: searching,
        sig: `${n.kind}\u0001${size}\u0001${n.mtime}\u0001${pathText}\u0001${searching ? 1 : 0}\u0001${editing ? 1 : 0}`,
      };
    });

    const path = m.path(activeId);
    const stats = m.stats(activeId);
    const title = current ? (current.name || m.rootName || '根目录')
      : (path.length ? path[path.length - 1].name : (m.rootName || '根目录'));
    this._folderTitle = title || '根目录';
    this._statsText = loading
      ? '正在读取目录…'
      : err
        ? `读取失败：${err}`
        : searching
          ? `${this._listItems.length} 个结果`
          : `${stats.folders} 个文件夹 · ${stats.files} 个文件 · ${formatBytes(stats.bytes)}`;

    const has = this._listItems.length > 0;
    const grid = this._view === 'grid';
    this.listView.el.hidden = !has || grid;
    this.gridView.el.hidden = !has || !grid;
    this.emptyFolder.el.hidden = has || searching || loading || !!err;
    this.emptySearch.el.hidden = !(searching && !has);
    this._syncCenterChrome(searching, loading, err);
    this._paintCols();
    this._renderHostView(grid);

    const segs = this._isHost()
      ? [{ id: 'root', name: m.rootName || '根目录' }, ...path]
      : path.filter((p) => p.id !== 'root');
    this.crumb.items = segs.map((p, i) => ({
      id: p.id,
      label: p.name,
      disabled: i === segs.length - 1,
    }));
    this._refreshTree();

    const alive = new Set(this._listItems.map((it) => it.id));
    this._selection.setOrder(() => this._listItems.map((it) => it.id));
    const kept = this._selection.ids.filter((id) => alive.has(id));
    if (kept.length !== this._selection.ids.length) this._selection.select(kept);

    this._syncSelection();
    this._syncChrome();
    this._syncStatus();
    return this;
  }

  /* 只渲染当前可见的列表/网格，隐藏视图等切换时再建，避免大目录翻倍构建。 */
  _renderHostView(grid) {
    if (grid) {
      this.gridView.set({
        items: this._listItems.map((it) => ({
          id: it.id,
          label: it.label,
          name: it.label,
          kind: it.kind,
          size: it.size,
          search: it.search,
          pathText: it.pathText,
          icon: iconForNode(it),
          badge: (it.kind === 'folder') ? '—' : formatBytes(it.size),
          sig: it.sig,
        })),
      });
    } else {
      this.listView.set({ items: this._listItems });
    }
  }

  _paintCols() {
    const list = this._view === 'list';
    this._colsEl.hidden = !list;
    for (const [key, btn] of this._colBtns) {
      const active = this._sortKey === key;
      btn.dataset.active = active ? 'true' : 'false';
      btn.dataset.sortDir = active ? this._sortDir : '';
      const icon = btn.querySelector('.fm-col-icon');
      if (icon) icon.innerHTML = active ? iconSvg(this._sortDir === 'asc' ? 'sortAsc' : 'sortDesc', 12) : '';
      btn.setAttribute('aria-sort', active ? (this._sortDir === 'asc' ? 'ascending' : 'descending') : 'none');
    }
  }

  /* 搜索范围条 + 加载/错误提示（Windows 没有“仅当前目录”复选框，范围由结果条表达） */
  _syncCenterChrome(searching, loading, err) {
    if (this._searchBar) {
      this._searchBar.hidden = !searching;
      if (searching && this._searchText) {
        this._searchText.textContent = `在「${this._folderTitle || '当前文件夹'}」中搜索 “${this._query}” · ${this._listItems.length} 个结果`;
      }
    }
    if (this._centerMsg) {
      const msg = loading ? '正在读取目录…' : (err ? `读取失败：${err}` : '');
      this._centerMsg.textContent = msg;
      this._centerMsg.hidden = !msg;
      this._centerMsg.dataset.error = err ? 'true' : 'false';
    }
  }

  _syncSelection() {
    const ids = this._selection.ids;
    const m = this._model;

    if (ids.length === 1) {
      const id = ids[0];
      const node = m.node(id);
      if (!node) { this._showNoDetail(); return; }
      this._detailId = id;
      const cat = categoryOf(node);
      this._preview.hidden = false;
      this._previewIcon.dataset.kind = cat;
      this._previewIcon.innerHTML = fmIconSvg(CAT_ICON[cat] || 'file', 34);
      this._previewName.textContent = node.name;
      this._multiEl.hidden = true;
      this._emptyDetail.hidden = true;
      this.props.el.hidden = false;
      this._renderProps({
        name: node.name,
        type: typeLabelOf(node),
        size: node.kind === 'folder' ? '—' : formatBytes(m.sizeOf(id)),
        mtime: formatTime(node.mtime),
        ctime: node.createdMs ? formatTime(node.createdMs) : '—',
        path: m.pathText(id) || '根目录',
      });
      return;
    }

    if (ids.length > 1) {
      this._detailId = null;
      this._preview.hidden = false;
      delete this._previewIcon.dataset.kind;
      this._previewIcon.innerHTML = iconSvg('info', 34);
      this._previewName.textContent = `${ids.length} 个项目`;
      const total = ids.reduce((sum, id) => sum + m.sizeOf(id), 0);
      this._multiEl.textContent = `已选择 ${ids.length} 个项目 · ${formatBytes(total)}`;
      this._multiEl.hidden = false;
      this._emptyDetail.hidden = true;
      this.props.el.hidden = true;
      return;
    }

    this._showNoDetail();
  }

  _showNoDetail() {
    this._detailId = null;
    this._preview.hidden = true;
    this._multiEl.hidden = true;
    this._emptyDetail.hidden = false;
    this.props.el.hidden = true;
  }

  _syncChrome() {
    const m = this._model;
    const busy = this._busy > 0;
    const sel = this._selection.ids;
    const canPaste = !!(this._clipboard && this._clipboard.ids && this._clipboard.ids.length);
    this.backBtn.disabled = this._histAt <= 0;
    this.forwardBtn.disabled = this._histAt >= this._history.length - 1;
    const parent = m.parentOf(this._currentId);
    this.upBtn.disabled = this._isHost()
      ? this._currentId === 'root'
      : (!parent || parent.id === 'root');
    if (this.cutBtn) this.cutBtn.disabled = !sel.length || busy;
    if (this.copyBtn) this.copyBtn.disabled = !sel.length || busy;
    if (this.pasteBtn) this.pasteBtn.disabled = busy || !canPaste;
    if (this.renameBtn) this.renameBtn.disabled = sel.length !== 1 || busy;
    if (this.deleteBtn) this.deleteBtn.disabled = !sel.length || busy;
    this.undoBtn.disabled = !m.canUndo || busy;
    this.redoBtn.disabled = !m.canRedo || busy;
    if (this.viewMenu) this.viewMenu.set({ items: this._topMenuItems() });
  }

  _syncStatus() {
    const current = this._model.stats(this._currentId);
    const sel = this._selection.ids;
    let left = `${this._listItems.length} 个项目`;
    if (sel.length) {
      let bytes = 0;
      for (const id of sel) bytes += Number(this._model.sizeOf(id)) || 0;
      left += ` · 已选择 ${sel.length} 个项目 ${formatBytes(bytes)}`;
    }
    this.studio.setStatus({
      left,
      center: this._message,
      right: `合计 ${formatBytes(current.bytes)}`,
    });
  }

  _setStatusMessage(text) {
    this._message = String(text == null ? '' : text);
    this._syncStatus();
  }

  _syncProgress() {
    if (!this.progress) return;
    const busy = this._busy > 0;
    this.progress.el.hidden = !busy;
    if (busy) {
      const p = this._jobProgress;
      if (p && p.total > 0) {
        let done = p.done;
        let total = p.total;
        if (p.phase === 'copy' && p.bytesTotal > 0) {
          done = p.bytesDone;
          total = p.bytesTotal;
        }
        const pct = total > 0 ? Math.max(0, Math.min(100, (done / total) * 100)) : 0;
        const verb = this._phaseVerb(p);
        const label = p.current ? `${verb} · ${p.current}` : verb;
        this.progress.set({
          indeterminate: false,
          value: pct,
          label,
          showValue: true,
        });
      } else {
        const label = p ? this._phaseVerb(p) : '处理中';
        this.progress.set({ indeterminate: true, label: label + (p ? '…' : '') });
      }
    }
    if (this.cancelOpBtn) {
      const canCancel = !!(this._activeCtl && !this._activeCtl.signal.aborted);
      this.cancelOpBtn.el.hidden = !canCancel;
      this.cancelOpBtn.set({ disabled: !canCancel });
    }
  }

  _phaseVerb(p) {
    if (!p) return '处理中';
    if (p.phase === 'scan') return '统计中';
    if (p.phase === 'copy') return p.op === 'move' ? '移动中 · 复制' : '复制中';
    return p.op === 'move' ? '移动中 · 清理源' : '删除中';
  }

  _cancelActiveOp() {
    const ctl = this._activeCtl;
    if (!ctl || ctl.signal.aborted) return;
    try { ctl.abort(); } catch { /* 已中止 */ }
    this._setStatusMessage('正在取消…');
    this._syncProgress();
  }

  _saveUi() {
    this._ui.set({ view: this._view, sortKey: this._sortKey, sortDir: this._sortDir, detail: this._detailOpen });
  }

  _setView(view) {
    const next = view === 'grid' ? 'grid' : 'list';
    if (next === this._view) return;
    this._inlineEdit = null;
    this._view = next;
    if (this.seg) this.seg.value = next;
    this._saveUi();
    this.refresh();
  }

  _setSort(key) {
    if (!SORT_KEYS.includes(key)) return;
    if (this._sortKey === key) {
      this._sortDir = this._sortDir === 'asc' ? 'desc' : 'asc';
    } else {
      this._sortKey = key;
      this._sortDir = key === 'size' || key === 'mtime' ? 'desc' : 'asc';
    }
    this._saveUi();
    this.refresh();
  }

  _refreshNow() {
    if (this._isHost()) {
      const id = this._currentId;
      this._hostLoading = true;
      this._hostError = '';
      this.refresh();
      return this._model.openDir(id).then(async (res) => {
        if (this._disposed) return;
        if (res && res.stale) return;
        this._hostLoading = false;
        if (!res || !res.ok) {
          this._hostError = (res && res.message) || '读取目录失败';
          this._notice(`刷新失败：${this._hostError}`, 'danger');
          this.refresh();
          return;
        }
        const expanded = [...this._hostTreeExpanded].filter((x) => x !== id);
        await this._model.reloadTree(expanded, id);
        if (this._disposed) return;
        this.refresh();
        this._setStatusMessage('已刷新');
      });
    }
    this.studio.store.flushAll();
    this.refresh();
    this._setStatusMessage('已刷新');
  }

  /* ── 导航 ─────────────────────────────────────────────────── */

  navigate(id, { push = true, select = null } = {}) {
    if (this._isHost()) return this._navigateHost(id, { push, select });
    const node = this._model.node(id);
    if (!node || node.kind !== 'folder') return this;
    this._inlineEdit = null;
    this._endPathEdit();
    if (this._query) {
      this._query = '';
      this.search.value = '';
    }
    if (push) {
      if (this._history[this._histAt] !== id) {
        this._history = this._history.slice(0, this._histAt + 1);
        this._history.push(id);
        this._histAt = this._history.length - 1;
      }
    } else if (this._history[this._histAt] !== id) {
      this._history[this._histAt] = id;
    }
    this._currentId = id;
    this._selection.clear();
    this.refresh();
    return this;
  }

  _histEntry(root, id) {
    return this._isHost() ? { root: root || this._model.rootPath || '', id } : id;
  }

  _histSame(a, b) {
    if (!a || !b) return false;
    if (typeof a === 'string' || typeof b === 'string') return a === b;
    return a.id === b.id && this._locKey(a.root) === this._locKey(b.root);
  }

  _pushHostHistory(root, id) {
    const entry = this._histEntry(root, id);
    if (this._histAt >= 0 && this._histSame(this._history[this._histAt], entry)) return;
    this._history = this._history.slice(0, this._histAt + 1);
    this._history.push(entry);
    this._histAt = this._history.length - 1;
  }

  _navigateHost(id, { push = true, select = null, root = null } = {}) {
    if (this._disposed) return Promise.resolve(this);
    const rel = typeof this._model.relOf === 'function' ? this._model.relOf(id) : null;
    if (rel == null) return Promise.resolve(this);
    const known = this._model.node(id);
    if (known && known.kind !== 'folder') return Promise.resolve(this);
    this._inlineEdit = null;
    this._endPathEdit();
    if (this._query) {
      this._query = '';
      if (this.search) this.search.value = '';
    }
    const seq = ++this._navSeq;
    const activeRoot = this._model.rootPath || '';
    const targetRoot = root || activeRoot;
    const needRoot = !!targetRoot && !!activeRoot &&
      this._locKey(targetRoot) !== this._locKey(activeRoot);
    this._hostLoading = true;
    this._hostError = '';
    if (!needRoot) this.refresh();

    const run = async () => {
      if (needRoot) {
        this._rootTreeState.set(this._locKey(activeRoot), new Set(this._hostTreeExpanded));
        const switched = await this._model.switchRoot(targetRoot);
        if (this._disposed || seq !== this._navSeq) return;
        if (!switched || !switched.ok) {
          this._hostLoading = false;
          this._hostError = (switched && switched.message) || '切换位置失败';
          this._notice(`打开位置失败：${this._hostError}`, 'danger');
          this.refresh();
          this._setStatusMessage(`操作失败：${this._hostError}`);
          return;
        }
        const saved = this._rootTreeState.get(this._locKey(this._model.rootPath || ''));
        this._hostTreeExpanded = saved ? new Set(saved) : new Set();
        this._currentId = 'root';
        this._selection.clear();
        await this._loadLocations();
        if (this._disposed || seq !== this._navSeq) return;
      }
      const currentRoot = this._model.rootPath || '';
      if (push) this._pushHostHistory(currentRoot, id);
      this._currentId = id;
      this._selection.clear();
      this._hostLoading = true;
      this._hostError = '';
      this.refresh();
      // 非根目录：当前目录直读与根/祖先树分支并行读 OS；根目录的 openDir 已覆盖 root 树分支。
      const treeReady = rel ? this._model.ensureTreePath(id) : Promise.resolve(true);
      const res = await this._model.openDir(id);
      if (this._disposed || seq !== this._navSeq) return;
      if (res && res.stale) return;
      this._hostLoading = false;
      if (!res || !res.ok) {
        this._hostError = (res && res.message) || '读取目录失败';
        this._notice(`打开文件夹失败：${this._hostError}`, 'danger');
        this.refresh();
        this._setStatusMessage(`操作失败：${this._hostError}`);
        return;
      }
      this._hostError = '';
      if (rel) await treeReady;
      if (this._disposed || seq !== this._navSeq) return;
      for (const p of this._model.path(id)) {
        if (p.id !== id) this._hostTreeExpanded.add(p.id);
      }
      this.refresh();
      if (select && this._listItems.some((it) => it.id === select)) {
        this._selection.select([select]);
      }
    };
    return run().then(() => this);
  }

  back() {
    if (this._isHost()) {
      if (this._histAt <= 0) return this;
      this._histAt -= 1;
      const entry = this._history[this._histAt];
      this._selection.clear();
      if (typeof entry === 'string') return this._navigateHost(entry, { push: false });
      return this._navigateHost(entry.id, { push: false, root: entry.root });
    }
    if (this._histAt <= 0) return this;
    this._histAt -= 1;
    this._currentId = this._history[this._histAt];
    this._selection.clear();
    this.refresh();
    return this;
  }

  forward() {
    if (this._isHost()) {
      if (this._histAt >= this._history.length - 1) return this;
      this._histAt += 1;
      const entry = this._history[this._histAt];
      this._selection.clear();
      if (typeof entry === 'string') return this._navigateHost(entry, { push: false });
      return this._navigateHost(entry.id, { push: false, root: entry.root });
    }
    if (this._histAt >= this._history.length - 1) return this;
    this._histAt += 1;
    this._currentId = this._history[this._histAt];
    this._selection.clear();
    this.refresh();
    return this;
  }

  up() {
    const parent = this._model.parentOf(this._currentId);
    if (!parent) return this;
    if (!this._isHost() && parent.id === 'root') return this;
    return this.navigate(parent.id);
  }

  _openItem(id) {
    const node = this._model.node(id);
    if (!node) return;
    const parent = this._model.parentOf(id);

    if (this._query) {
      if (parent && parent.id !== 'root') {
        this.navigate(parent.id, { push: true, select: id });
      } else if (node.kind === 'folder') {
        this.navigate(id);
      } else {
        this._selection.select([id]);
      }
      return;
    }

    if (node.kind === 'folder') {
      this.navigate(id);
      return;
    }
    if (this._isHost() && this._model && typeof this._model.open === 'function') {
      this._op(`打开「${node.name}」`, () => this._model.open(id));
      return;
    }
    this._notice(`已打开 ${node.name}`);
    this._setStatusMessage(`已打开 ${node.name}`);
  }

  /* ── 异步队列 / 日志 / 提示 ───────────────────────────────── */

  _pushLog(label) {
    const entry = {
      id: String(++this._logSeq),
      label: String(label || ''),
      desc: '进行中…',
    };
    this._logs.unshift(entry);
    if (this._logs.length > LOG_MAX) this._logs.length = LOG_MAX;
    this._renderLogs();
    return entry;
  }

  _finishLog(entry, text, ok) {
    if (!entry) return;
    entry.desc = `${formatClock()} · ${text}`;
    entry.ok = !!ok;
    this._renderLogs();
  }

  _renderLogs() {
    if (!this.logView) return;
    this.logView.set({
      items: this._logs.map((e) => ({ id: e.id, label: e.label, desc: e.desc })),
    });
  }

  clearLog() {
    this._logs.length = 0;
    this._renderLogs();
    this._setStatusMessage('已清空日志');
  }

  _op(label, fn, { silent = false, progress = false } = {}) {
    if (this._disposed) {
      return Promise.resolve({ ok: false, code: 'DISPOSED', message: '应用已释放' });
    }
    const entry = silent ? null : this._pushLog(label);
    this._busy += 1;
    this._syncProgress();
    this._syncChrome();
    this._setStatusMessage(`${label}…`);

    const task = async () => {
      let ctl = null;
      let ctx = null;
      if (progress) {
        ctl = new AbortController();
        this._activeCtl = ctl;
        this._jobProgress = null;
        ctx = {
          signal: ctl.signal,
          onProgress: (p) => {
            if (this._disposed || this._activeCtl !== ctl || !p) return;
            this._jobProgress = p;
            const verb = this._phaseVerb(p);
            const frac = p.total > 0 ? ` ${p.done}/${p.total}` : '';
            this._setStatusMessage(`${verb}${frac}…`);
            this._syncProgress();
          },
        };
        this._syncProgress();
      }
      try {
        try {
          const result = await Promise.resolve().then(() => fn(ctx));
          const ok = !!(result && result.ok);
          const canceled = !!(result && !result.ok && result.code === 'CANCELLED');
          if (entry) {
            this._finishLog(
              entry,
              ok ? (result.label || '成功') : (canceled ? '已取消' : ((result && result.message) || '失败')),
              ok,
            );
          }
          if (result && !result.ok && !silent && !canceled) {
            this._notice(`操作失败：${result.message || '未知错误'}`, 'danger');
          }
          this._setStatusMessage(ok
            ? (result.label || label)
            : (canceled ? '操作已取消' : `操作失败：${(result && result.message) || ''}`));
          return result;
        } catch (err) {
          const msg = (err && err.message) || String(err);
          if (entry) this._finishLog(entry, `出错：${msg}`, false);
          if (!silent) this._notice(`操作失败：${msg}`, 'danger');
          this._setStatusMessage(`操作失败：${msg}`);
          return { ok: false, code: 'ERROR', message: msg };
        }
      } finally {
        if (progress && this._activeCtl === ctl) {
          this._activeCtl = null;
          this._jobProgress = null;
        }
        this._busy = Math.max(0, this._busy - 1);
        this._syncProgress();
        this._syncChrome();
      }
    };

    const run = this._tail.then(task, task);
    this._tail = run.then(() => undefined, () => undefined);
    return run;
  }

  async whenIdle() {
    await this._tail;
    this.studio.store.flushAll();
    return this;
  }

  _notice(text, tone = 'info') {
    if (this._disposed) return;
    const n = new Notice({
      parent: this._toasts,
      text: String(text == null ? '' : text),
      tone: ['info', 'ok', 'warn', 'danger'].includes(tone) ? tone : 'info',
      duration: tone === 'danger' ? 5000 : 2800,
    });
    this._notices.push(n);
    n.on('action', () => {
      const at = this._notices.indexOf(n);
      if (at >= 0) this._notices.splice(at, 1);
    });
  }

  /* ── 编辑动作 ─────────────────────────────────────────────── */

  /* ── 编辑动作（Windows 风格：列表内联改名 / 新建） ────────── */

  _siblingsOf(folderId) {
    const folder = this._model.node(folderId);
    if (!folder || folder.kind !== 'folder') return [];
    if (this._isHost()) {
      return folderId === this._currentId
        ? this._model.currentEntries()
        : (this._model.treeFolders(folderId) || []);
    }
    return folder.children || [];
  }

  _uniqueName(base, siblings) {
    const exists = (name) => (siblings || []).some((n) => n && n.name === name);
    if (!exists(base)) return base;
    const dot = base.lastIndexOf('.');
    const stem = dot > 0 ? base.slice(0, dot) : base;
    const ext = dot > 0 ? base.slice(dot) : '';
    for (let i = 2; i < 1000; i += 1) {
      const name = `${stem} (${i})${ext}`;
      if (!exists(name)) return name;
    }
    return `${stem} (${Date.now()})${ext}`;
  }

  _canInlineEdit(folderId) {
    return folderId === this._currentId && !this._query;
  }

  _beginInlineRename(id) {
    const node = this._model.node(id);
    if (!node) return null;
    this._inlineEdit = { mode: 'rename', id, folderId: this._currentId, original: node.name };
    this.refresh();
    this._focusInlineInput(node.name);
    this._setStatusMessage(`重命名「${node.name}」：Enter 确认，Esc 取消`);
    return { inline: true, id };
  }

  _focusInlineInput(name) {
    const activeView = () => (this._view === 'grid' ? this.gridView : this.listView);
    const rowSel = this._view === 'grid' ? '.ag-cell' : '.lv-row';
    const find = () => {
      const view = activeView();
      const root = view && view.el && view.el.shadowRoot;
      if (!root) return null;
      const rows = root.querySelectorAll(rowSel);
      for (const row of rows) {
        if (row.dataset && row.dataset.id === (this._inlineEdit && this._inlineEdit.id)) {
          return row.querySelector('.fm-inline-input');
        }
      }
      return null;
    };
    const focus = () => {
      const input = find();
      if (!input) return false;
      input.focus();
      if (typeof input.select === 'function') {
        const node = this._inlineEdit ? this._model.node(this._inlineEdit.id) : null;
        const isFile = !!(node && node.kind !== 'folder');
        const base = String(name == null ? '' : name);
        const dot = base.lastIndexOf('.');
        if (isFile && dot > 0) {
          try { input.setSelectionRange(0, dot); } catch { input.select(); }
        } else {
          input.select();
        }
      }
      return true;
    };
    if (!focus()) {
      /* 虚拟视图可能还没渲染到这一项：滚到它再试 */
      const id = this._inlineEdit && this._inlineEdit.id;
      const view = activeView();
      if (id && view && typeof view.scrollTo === 'function') view.scrollTo(id);
      setTimeout(() => { if (!this._disposed) focus(); }, 0);
    }
  }

  _commitInline(value) {
    const ed = this._inlineEdit;
    if (!ed) return;
    const raw = value == null ? '' : String(value);
    const node = this._model.node(ed.id);
    if (!node) { this._cancelInline(); return; }
    if (raw === node.name) {
      if (ed.mode !== 'rename') this._setStatusMessage(`已创建「${node.name}」`);
      this._inlineEdit = null;
      this.refresh();
      return;
    }
    const siblings = this._siblingsOf(ed.folderId);
    const checked = validateName(raw, siblings, ed.id);
    if (!checked.ok) {
      this._notice(checked.message, 'danger');
      this._setStatusMessage(`名称无效：${checked.message}`);
      this.refresh();
      this._focusInlineInput(node.name);
      return;
    }
    this._inlineEdit = null;
    this._op(`重命名「${node.name}」`, () => this._model.rename(ed.id, checked.name));
    this.refresh();
  }

  _cancelInline() {
    const ed = this._inlineEdit;
    if (!ed) return;
    this._inlineEdit = null;
    if (ed.mode === 'rename') {
      const node = this._model.node(ed.id);
      this._setStatusMessage(node ? `已取消重命名「${node.name}」` : '已取消重命名');
    } else {
      this._setStatusMessage(ed.mode === 'new-folder' ? '已创建文件夹（保留默认名称）' : '已创建文件（保留默认名称）');
    }
    this.refresh();
  }

  renameSelected() {
    const ids = this._selection.ids;
    if (ids.length !== 1) {
      if (ids.length > 1) this._notice('一次只能重命名一个项目');
      return null;
    }
    return this._promptRename(ids[0]);
  }

  openNewFolder(folderId = this._currentId) {
    const target = this._model.node(folderId);
    if (!target || target.kind !== 'folder') return null;
    if (this._canInlineEdit(folderId)) return this._createInline(folderId, 'folder');
    return this._promptName({
      kind: 'new-folder',
      title: '新建文件夹',
      initial: '新建文件夹',
      folderId,
      label: '新建文件夹',
      onCommit: (name) => this._op('新建文件夹', () => this._model.createFolder(folderId, name)),
    });
  }

  openNewFile(folderId = this._currentId) {
    const target = this._model.node(folderId);
    if (!target || target.kind !== 'folder') return null;
    if (this._canInlineEdit(folderId)) return this._createInline(folderId, 'file');
    return this._promptName({
      kind: 'new-file',
      title: '新建文件',
      initial: '新建文件.txt',
      folderId,
      label: '新建文件',
      onCommit: (name) => this._op('新建文件', () => this._model.createFile(folderId, name)),
    });
  }

  /* Windows 行为：新建后立刻以默认名落盘，并让新行进入行内编辑；Esc 保留默认名 */
  async _createInline(folderId, kind) {
    const base = kind === 'folder' ? '新建文件夹' : '新建文本文档.txt';
    const name = this._uniqueName(base, this._siblingsOf(folderId));
    const label = kind === 'folder' ? '新建文件夹' : '新建文件';
    const res = await this._op(label, () => (
      kind === 'folder'
        ? this._model.createFolder(folderId, name)
        : this._model.createFile(folderId, name)
    ));
    if (!res || !res.ok) return res;
    const item = this._listItems.find((it) => it.label === name);
    if (!item) return res;
    this._inlineEdit = { mode: kind === 'folder' ? 'new-folder' : 'new-file', id: item.id, folderId, original: name };
    this._selection.select([item.id]);
    this.refresh();
    this._focusInlineInput(name);
    this._setStatusMessage(`${label}「${name}」：输入名称后 Enter 确认，Esc 保留默认名`);
    return res;
  }

  deleteSelected() {
    const ids = this._selection.ids.slice();
    if (!ids.length) return null;
    return this._confirmDelete(ids);
  }

  _confirmDelete(ids) {
    const nodes = ids.map((id) => this._model.node(id)).filter(Boolean);
    if (!nodes.length) return null;
    const names = nodes.map((n) => `「${n.name}」`).join('、');
    const at = this._listItems.findIndex((it) => ids.includes(it.id));
    const curHit = this._model.path(this._currentId).find((p) => ids.includes(p.id));
    const dest = curHit ? (this._model.parentOf(curHit.id) || {}).id : null;

    return this._modal({
      kind: 'delete',
      title: '删除项目',
      width: 440,
      text: this.hostMode
        ? `确定要删除 ${names} 吗？\n项目将移到系统回收站。`
        : `确定要删除 ${names} 吗？\n删除后可以 Ctrl+Z 撤销。`,
      buttons: [
        { text: '取消', action: 'cancel' },
        {
          text: this.hostMode ? '移到回收站' : '删除',
          action: 'confirm',
          variant: 'danger',
          onClick: ({ modal }) => this._op(
            nodes.length === 1 ? `删除「${nodes[0].name}」` : `删除 ${nodes.length} 项`,
            (ctx) => this._model.remove(ids, ctx),
            { progress: true },
          ).then((r) => {
            if (!r.ok) {
              modal.showError(r.message || '删除失败');
              return false;
            }
            if (dest) {
              this.navigate(dest === 'root' ? this._homeId : dest, { push: false });
            } else {
              const next = this._listItems;
              if (next.length) {
                const pick = next[Math.min(Math.max(at, 0), next.length - 1)];
                this._selection.select([pick.id]);
              }
            }
            return true;
          }),
        },
      ],
    });
  }

  undo() {
    const m = this._model;
    if (!m.canUndo) return;
    this._op('撤销', () => m.undo()).then((r) => {
      if (r.ok) this._setStatusMessage(`撤销：${r.label}`);
    });
  }

  redo() {
    const m = this._model;
    if (!m.canRedo) return;
    this._op('重做', () => m.redo()).then((r) => {
      if (r.ok) this._setStatusMessage(`重做：${r.label}`);
    });
  }

  copySelection() {
    const ids = this._selection.ids.slice();
    if (!ids.length) return;
    this._clipboard = { mode: 'copy', ids, root: this._model.rootPath || '' };
    this._writeSystemClipboard(ids);
    this._setStatusMessage(`已复制 ${ids.length} 项`);
    this._syncChrome();
  }

  cutSelection() {
    const ids = this._selection.ids.slice();
    if (!ids.length) return;
    this._clipboard = { mode: 'cut', ids, root: this._model.rootPath || '' };
    this._writeSystemClipboard(ids);
    this._setStatusMessage(`已剪切 ${ids.length} 项`);
    this._syncChrome();
  }

  /* 系统文件剪贴板（host.clipboard，能力未授予时静默忽略；内部剪贴板仍独立可用） */
  _absPathOf(id) {
    if (!this._isHost()) return '';
    const rel = typeof this._model.relOf === 'function' ? this._model.relOf(id) : null;
    if (rel == null) return '';
    const root = String(this._model.rootPath || '').replace(/[\\/]+$/, '');
    if (!root) return '';
    if (!rel) return root;
    return `${root}\\${String(rel).split('/').join('\\')}`;
  }

  _clipboardApi() {
    try {
      if (this._isHost() && typeof host !== 'undefined' && host && host.clipboard) return host.clipboard;
    } catch (err) { /* host 不可用 */ }
    return null;
  }

  _writeSystemClipboard(ids) {
    const cb = this._clipboardApi();
    if (!cb || typeof cb.writeFiles !== 'function') return;
    const paths = ids.map((id) => this._absPathOf(id)).filter(Boolean);
    if (!paths.length) return;
    try { Promise.resolve(cb.writeFiles(paths)).then(() => {}, () => {}); } catch (err) { /* 忽略 */ }
  }

  async _readSystemClipboard() {
    const cb = this._clipboardApi();
    if (!cb || typeof cb.readFiles !== 'function') return null;
    try {
      const res = await cb.readFiles();
      const list = Array.isArray(res) ? res : (res && Array.isArray(res.paths) ? res.paths : []);
      if (!list.length) return null;
      const root = String(this._model.rootPath || '').replace(/[\\/]+$/, '');
      if (!root) return null;
      const norm = (s) => String(s || '').replace(/\//g, '\\').replace(/\\+$/, '').toLowerCase();
      const rootNorm = norm(root);
      const ids = [];
      for (const p of list) {
        const s = String(p || '');
        const sn = norm(s);
        if (sn !== rootNorm && !sn.startsWith(rootNorm + '\\')) continue;
        const relRaw = s.slice(root.length).replace(/^[\\/]+/, '').replace(/\\/g, '/');
        if (!relRaw) continue;
        const id = this._model.idOf(relRaw);
        if (id && this._model.node(id)) ids.push(id);
      }
      return ids.length ? { mode: 'copy', ids, root } : null;
    } catch (err) {
      return null;
    }
  }

  pasteClipboard() {
    const { mode, ids, root } = this._clipboard;
    if (!mode || !ids.length) {
      if (this._isHost()) {
        this._readSystemClipboard().then((sys) => {
          if (this._disposed) return;
          if (sys && sys.ids.length) {
            this._clipboard = sys;
            this._setStatusMessage(`已读取系统剪贴板 ${sys.ids.length} 项`);
            this.pasteClipboard();
          } else {
            this._setStatusMessage('剪贴板为空');
          }
        });
      }
      return;
    }
    const sameRoot = !this.hostMode || !root ||
      this._locKey(root) === this._locKey(this._model.rootPath || '');
    const live = sameRoot ? ids.filter((id) => this._model.node(id)) : ids.slice();
    if (!live.length) {
      this._clipboard = { mode: null, ids: [], root: '' };
      this._syncChrome();
      return;
    }
    const target = this._currentId;
    const copy = mode === 'copy';
    this._startTransfer(copy, live, target, {
      label: copy ? '粘贴（复制）' : '粘贴（移动）',
      sourceRoot: sameRoot ? null : root,
    }).then((r) => {
      if (r && r.ok) {
        if (!copy) this._clipboard = { mode: null, ids: [], root: '' };
        this._setStatusMessage(r.label);
        this._syncChrome();
      }
    });
  }

  _promptConflict(conflicts, copy) {
    return new Promise((resolve) => {
      let settled = false;
      const finish = (choice) => {
        if (settled) return;
        settled = true;
        try { modal.close('choice'); } catch { /* 已关闭 */ }
        resolve(choice);
      };
      const shown = conflicts.slice(0, 4).map((c) => `「${c.name}」`).join('、');
      const more = conflicts.length > 4 ? ` 等 ${conflicts.length} 项` : '';
      const modal = this._modal({
        kind: 'conflict',
        title: '目标位置已存在同名项目',
        width: 460,
        text: `${copy ? '复制' : '移动'}目标中已存在 ${shown}${more}。\n请选择处理方式：`,
        buttons: [
          { text: '取消', action: 'cancel', onClick: () => { finish(null); return true; } },
          { text: '跳过', action: 'skip', onClick: () => { finish('skip'); return true; } },
          { text: '保留两者', action: 'keep-both', onClick: () => { finish('rename'); return true; } },
          { text: '覆盖', action: 'overwrite', variant: 'danger', onClick: () => { finish('overwrite'); return true; } },
        ],
      });
      modal.on('action', (ev) => {
        const action = ev && ev.detail && ev.detail.action;
        if (action === 'close') finish(null);
      });
    });
  }

  async _startTransfer(copy, ids, targetId, { label = null, sourceRoot = null } = {}) {
    const baseLabel = label || (copy ? '粘贴（复制）' : '粘贴（移动）');
    const activeRoot = this.hostMode ? (this._model.rootPath || '') : '';
    const srcRoot = this.hostMode ? (sourceRoot || activeRoot) : '';
    const crossRoot = !!this.hostMode && !!srcRoot && !!activeRoot &&
      this._locKey(srcRoot) !== this._locKey(activeRoot);
    let conflict = '';
    if (this._isHost() && typeof this._model.conflicts === 'function') {
      const checked = await this._model.conflicts(
        ids, targetId, copy ? 'copy' : 'move', crossRoot ? srcRoot : null);
      if (checked && checked.ok && checked.conflicts && checked.conflicts.length) {
        const choice = await this._promptConflict(checked.conflicts, copy);
        if (!choice) return { ok: false, code: 'CANCELLED', message: '已取消' };
        conflict = choice;
      } else if (checked && !checked.ok && checked.code && checked.code !== 'NOOP') {
        return this._op(baseLabel, () => checked);
      }
    }
    return this._op(baseLabel, (ctx) => {
      const opts = {
        signal: ctx ? ctx.signal : null,
        onProgress: ctx ? ctx.onProgress : null,
        conflict: conflict,
      };
      if (crossRoot) opts.sourceRoot = srcRoot;
      return copy
        ? this._model.copy(ids, targetId, opts)
        : this._model.move(ids, targetId, opts);
    }, { progress: true });
  }

  _selectAll() {
    const ids = this._listItems.map((it) => it.id);
    if (!ids.length) return;
    this._selection.select(ids);
    this._setStatusMessage(`已选择 ${ids.length} 项`);
  }

  /* ── 菜单 / 右键菜单 ──────────────────────────────────────── */

  _onMenu(action) {
    const name = String(action || '');
    if (this._busy > 0 && ['delete', 'rename', 'paste', 'move-to', 'undo', 'redo', 'reset'].includes(name)) {
      this._notice('还有操作没完成，稍等一下');
      return;
    }
    switch (name) {
      case 'new-folder': this.openNewFolder(); break;
      case 'new-file': this.openNewFile(); break;
      case 'refresh': this._refreshNow(); break;
      case 'reset': this._confirmReset(); break;
      case 'about': this._showAbout(); break;
      case 'undo': this.undo(); break;
      case 'redo': this.redo(); break;
      case 'copy': this.copySelection(); break;
      case 'cut': this.cutSelection(); break;
      case 'paste': this.pasteClipboard(); break;
      case 'move-to': this.promptMoveSelected(); break;
      case 'rename': this.renameSelected(); break;
      case 'delete': this.deleteSelected(); break;
      case 'view-list': this._setView('list'); this.seg.value = 'list'; break;
      case 'view-grid': this._setView('grid'); this.seg.value = 'grid'; break;
      case 'toggle-detail': this._setDetailOpen(!this._detailOpen); break;
      case 'toggle-log': this._setLogOpen(!this._logOpen); break;
      case 'sort-name':
      case 'sort-kind':
      case 'sort-size':
      case 'sort-mtime': this._setSort(name.slice(5)); break;
      case 'expand-all': this.expandAll(); break;
      case 'collapse-all': this.collapseAll(); break;
      case 'shortcuts': this._showShortcuts(); break;
      case 'selftest': this.runSelfTest(); break;
      default: break;
    }
  }

  _openContext(detail, kind) {
    const d = detail || {};
    const id = d.id == null ? null : d.id;
    const ids = Array.isArray(d.ids) ? d.ids.slice() : (id == null ? [] : [id]);
    const hit = id == null ? null : this._model.node(id);
    let folderId = this._currentId;
    if (kind === 'tree') {
      folderId = hit && hit.kind === 'folder' ? hit.id : this._currentId;
    } else if (hit && hit.kind === 'folder') {
      folderId = hit.id;
    }
    this._ctx = {
      kind,
      id,
      ids,
      node: hit,
      x: Number(d.x) || 0,
      y: Number(d.y) || 0,
      folderId,
    };
    this.ctxMenu.set({ items: this._ctxItems() });
    this.ctxMenu.openAt(this._ctx.x, this._ctx.y);
  }

  _ctxItems() {
    const ctx = this._ctx || { kind: 'list', ids: [], id: null, node: null };
    const busy = this._busy > 0;
    const hasSel = ctx.ids.length > 0;
    const one = ctx.ids.length === 1;
    const hasClip = !!this._clipboard.mode && this._clipboard.ids.length > 0;

    if (ctx.kind === 'tree') {
      const top = ctx.node ? (this._model.parentOf(ctx.node.id) || {}).id === 'root' : false;
      if (!ctx.node) {
        return [
          { label: '新建文件夹', action: 'new-folder', icon: 'folder' },
          { label: '新建文件', action: 'new-file', icon: 'file' },
          { separator: true },
          { label: '展开全部', action: 'expand-all' },
          { label: '折叠全部', action: 'collapse-all' },
          { separator: true },
          { label: '刷新', action: 'refresh', icon: 'spin' },
        ];
      }
      return [
        { label: '新建文件夹', action: 'new-folder', icon: 'folder' },
        { label: '新建文件', action: 'new-file', icon: 'file' },
        ...(this._isHost() ? [{ label: '在资源管理器中显示', action: 'reveal', icon: 'folderOpen' }] : []),
        { separator: true },
        { label: '重命名', action: 'rename', icon: 'edit', disabled: busy },
        { label: '删除', action: 'delete', icon: 'trash', danger: true, disabled: top || busy },
        { separator: true },
        { label: '展开', action: 'tree-expand' },
        { label: '折叠', action: 'tree-collapse' },
        { separator: true },
        { label: '刷新', action: 'refresh', icon: 'spin' },
      ];
    }

    if (ctx.id == null) {
      return [
        { label: '新建文件夹', action: 'new-folder', icon: 'folder' },
        { label: '新建文件', action: 'new-file', icon: 'file' },
        { separator: true },
        { label: '粘贴', action: 'paste', icon: 'paste', disabled: !hasClip || busy },
        { separator: true },
        { label: '全选', action: 'select-all' },
        { label: '刷新', action: 'refresh', icon: 'spin' },
      ];
    }

    return [
      { label: '打开', action: 'open', icon: 'folderOpen', disabled: !one },
      ...(this._isHost() ? [{ label: '在资源管理器中显示', action: 'reveal', icon: 'folderOpen', disabled: !one }] : []),
      { separator: true },
      { label: '新建文件夹', action: 'new-folder', icon: 'folder' },
      { label: '新建文件', action: 'new-file', icon: 'file' },
      { separator: true },
      { label: '复制', action: 'copy', icon: 'copy', disabled: !hasSel },
      { label: '剪切', action: 'cut', icon: 'cut', disabled: !hasSel },
      { label: '粘贴', action: 'paste', icon: 'paste', disabled: !hasClip || busy },
      { label: '移动到…', action: 'move-to', icon: 'forward', disabled: !hasSel || busy },
      { separator: true },
      { label: '重命名', action: 'rename', icon: 'edit', disabled: !one || busy },
      { label: '删除', action: 'delete', icon: 'trash', danger: true, disabled: !hasSel || busy },
    ];
  }

  _onCtxAction(action) {
    const ctx = this._ctx;
    if (!ctx) return;
    const name = String(action || '');
    switch (name) {
      case 'open': if (ctx.id != null) this._openItem(ctx.id); break;
      case 'reveal':
        if (ctx.id != null && this._isHost() && typeof this._model.reveal === 'function') {
          this._op('在资源管理器中显示', () => this._model.reveal(ctx.id));
        }
        break;
      case 'new-folder': this.openNewFolder(ctx.folderId); break;
      case 'new-file': this.openNewFile(ctx.folderId); break;
      case 'copy': this.copySelection(); break;
      case 'cut': this.cutSelection(); break;
      case 'paste': this.pasteClipboard(); break;
      case 'move-to': this.promptMoveSelected(); break;
      case 'rename':
        if (ctx.kind === 'tree') { if (ctx.id != null) this._promptRename(ctx.id); } else this.renameSelected();
        break;
      case 'delete':
        if (ctx.kind === 'tree') { if (ctx.id != null) this._confirmDelete([ctx.id]); } else this.deleteSelected();
        break;
      case 'select-all': this._selectAll(); break;
      case 'refresh': this._refreshNow(); break;
      case 'tree-expand':
        if (ctx.id != null) {
          if (this._isHost()) this._onTree({ action: 'expand', id: ctx.id });
          else this.tree.expand(ctx.id);
        }
        break;
      case 'tree-collapse':
        if (ctx.id != null) {
          if (this._isHost()) this._onTree({ action: 'collapse', id: ctx.id });
          else this.tree.collapse(ctx.id);
        }
        break;
      case 'expand-all': this.expandAll(); break;
      case 'collapse-all': this.collapseAll(); break;
      default: break;
    }
  }

  expandAll() {
    if (this._isHost()) {
      // 不枚举整棵树：只展开当前路径上已经读到的分支。
      for (const p of this._model.path(this._currentId)) {
        if (p.id !== this._currentId) {
          this._hostTreeExpanded.add(p.id);
        }
      }
      this._refreshTree();
      this._setStatusMessage('已展开当前路径（本地模式不枚举整棵树）');
      return this;
    }
    const ids = this._model.allNodes()
      .filter((n) => n.kind === 'folder' && n.id !== 'root')
      .map((n) => n.id);
    this.tree.setExpanded(ids);
    this._setStatusMessage('已展开全部文件夹');
    return this;
  }

  collapseAll() {
    if (this._isHost()) {
      for (const id of [...this._hostTreeExpanded]) this._model.dropTree(id);
      this._hostTreeExpanded.clear();
    }
    this.tree.setExpanded([]);
    return this;
  }

  /* ── 确认 / 提示面板 ──────────────────────────────────────── */

  _confirmReset() {
    return this._modal({
      kind: 'reset',
      title: '重置演示数据',
      width: 440,
      text: '将丢弃所有改动并回到种子数据，展开态、选择和日志也会重置。\n此操作本身不计入撤销历史。',
      buttons: [
        { text: '取消', action: 'cancel' },
        {
          text: '重置',
          action: 'confirm',
          variant: 'danger',
          onClick: ({ modal }) => this.resetDemo().then((r) => {
            if (!r || !r.ok) {
              modal.showError((r && r.message) || '重置失败');
              return false;
            }
            return true;
          }),
        },
      ],
    });
  }

  async resetDemo() {
    const result = await this._op('重置演示数据', () => this._model.reset());
    if (!result || !result.ok) return result;

    this._query = '';
    if (this.search) this.search.value = '';
    this._inlineEdit = null;
    this._endPathEdit();
    this._clipboard = { mode: null, ids: [] };
    this._selection.clear();
    this._history = ['f-workspace'];
    this._histAt = 0;
    this._currentId = 'f-workspace';
    this._view = UI_DEF.view;
    this._sortKey = UI_DEF.sortKey;
    this._sortDir = UI_DEF.sortDir;
    if (this.seg) this.seg.value = UI_DEF.view;
    this._saveUi();
    this._treeExpanded = DEFAULT_EXPANDED.slice();
    this.tree.setExpanded(DEFAULT_EXPANDED);
    this._logs.length = 0;
    this._renderLogs();
    this.refresh();
    this._setStatusMessage('演示数据已重置');
    return result;
  }

  _showAbout() {
    return this._modal({
      kind: 'about',
      title: '关于',
      width: 460,
      text: this.hostMode
        ? '本地文件管理器 · FM1（app_host）\nWindows 风格布局：命令栏 + 地址栏 + 导航窗格；详细信息窗格 F9，操作记录在状态栏右侧展开。\n异步直读本地文件系统，不维护目录树缓存；删除会移到系统回收站；搜索只覆盖当前目录。'
        : '文件管理器 · FM1（虚拟演示）\nWindows 风格布局：命令栏 + 地址栏 + 导航窗格；F2 行内重命名，新建后在列表内直接命名。\n数据保存在当前浏览器，不读写真实磁盘。',
      buttons: [{ text: '关闭', action: 'close' }],
    });
  }

  _showShortcuts() {
    const lines = [
      'F2  行内重命名（Enter 确认 · Esc 取消）',
      'Delete  删除',
      'Backspace / Alt+↑  上一级',
      'Alt+← / Alt+→  后退 / 前进',
      'Ctrl+L  地址栏输入路径',
      'Ctrl+A  全选',
      'Ctrl+C / X / V  复制 / 剪切 / 粘贴',
      'Ctrl+Z  撤销 · Ctrl+Shift+Z 重做',
      'Ctrl+N / Ctrl+Shift+N  新建文件夹',
      'F5  刷新',
      'F9  详细信息窗格',
      '/  聚焦搜索（输入框留空后显示搜索范围条）',
      '首字母  按名称定位列表项',
      'Esc  关闭菜单 / 取消行内编辑 / 取消对话框',
    ];
    return this._modal({
      kind: 'shortcuts',
      title: '快捷键',
      width: 420,
      text: lines.join('\n'),
      buttons: [{ text: '关闭', action: 'close' }],
    });
  }

  async runSelfTest() {
    if (this._selftestRunning) return window.__WB_FM_CHECKS || [];
    this._selftestRunning = true;
    let entries = [];
    try {
      const result = await runChecks(this);
      entries = Array.isArray(result) ? result : (result && Array.isArray(result.entries) ? result.entries : []);
    } catch (err) {
      entries = [{
        name: '自检运行器',
        ok: false,
        detail: (err && err.message) || String(err),
      }];
      window.__WB_FM_CHECKS = entries;
    }
    this._selftestRunning = false;

    const failed = entries.filter((e) => !e.ok);
    const lines = [
      `共 ${entries.length} 项 · 通过 ${entries.length - failed.length} · 失败 ${failed.length}`,
      '',
      ...failed.slice(0, 12).map((e) => `✗ ${e.name}${e.detail ? ` · ${e.detail}` : ''}`),
      failed.length > 12 ? `…另有 ${failed.length - 12} 项失败` : '',
      '',
      '自检已把演示数据恢复到种子状态。',
    ].filter((s, i, arr) => !(s === '' && arr[i - 1] === ''));
    this._modal({
      kind: 'selftest',
      title: failed.length ? '自检未通过' : '自检通过',
      width: 560,
      text: lines.join('\n'),
      buttons: [{ text: '关闭', action: 'close' }],
    });
    return entries;
  }

  /* ── 对话框：新建 / 重命名 / 移动 ─────────────────────────── */

  promptMoveSelected() {
    const ids = this._selection.ids.slice();
    if (!ids.length) return null;
    return this._promptMove(ids);
  }

  _promptMove(ids) {
    const nodes = ids.map((id) => this._model.node(id)).filter(Boolean);
    if (!nodes.length) return null;

    const pick = createSelection({ multi: false });
    // host 模式的根目录是唯一的沙箱根，也是“移动到…”需要能选中的目标；
    // 原版虚拟模型的根是演示工作区，保持原有树结构。
    const moveNodes = this.hostMode
      ? [{ id: 'root', label: '根目录', icon: 'folder', children: this._folderNodes() }]
      : this._folderNodes();
    const tree = new TreeView({
      parent: null,
      nodes: moveNodes,
      multi: false,
      label: '选择目标文件夹',
      expanded: ['root', ...this._model.allNodes()
        .filter((n) => n.kind === 'folder' && n.id !== 'root')
        .map((n) => n.id)],
      selection: pick,
    });
    tree.el.classList.add('fm-move-tree');
    tree.select(this._currentId);

    const label = nodes.length === 1 ? `移动「${nodes[0].name}」` : `移动 ${nodes.length} 项`;
    const modal = this._modal({
      kind: 'move',
      title: '移动到…',
      content: tree.el,
      width: 420,
      extras: [tree, pick],
      buttons: [
        { text: '取消', action: 'cancel' },
        {
          text: '移动',
          action: 'confirm',
          variant: 'primary',
          onClick: ({ modal: m }) => {
            const target = pick.ids[0];
            if (!target) {
              m.showError('请先选择目标文件夹');
              return false;
            }
            return this._startTransfer(false, ids, target, { label }).then((r) => {
              if (!r || !r.ok) {
                if (r && r.code === 'CANCELLED') return false;
                throw new Error((r && r.message) || '移动失败');
              }
              this._setStatusMessage(r.label || label);
              return true;
            });
          },
        },
      ],
    });
    return modal;
  }

  _promptRename(id) {
    const node = this._model.node(id);
    const parent = this._model.parentOf(id);
    if (!node || !parent) return null;
    if (this._canInlineEdit(parent.id) && this._listItems.some((it) => it.id === id) && !this._busy) {
      return this._beginInlineRename(id);
    }
    return this._promptName({
      kind: 'rename',
      title: '重命名',
      initial: node.name,
      folderId: parent.id,
      selfId: id,
      label: `重命名「${node.name}」`,
      onCommit: (name) => this._op(`重命名「${node.name}」`, () => this._model.rename(id, name)),
    });
  }

  _promptName({
    kind, title, initial, folderId, selfId = null, label, onCommit,
  }) {
    const folder = this._model.node(folderId);
    if (!folder || folder.kind !== 'folder') return null;
    const siblings = this._isHost()
      ? (folderId === this._currentId
        ? this._model.currentEntries()
        : (this._model.treeFolders(folderId) || []))
      : folder.children;

    const input = new TextInput({
      label: '名称',
      value: initial,
      placeholder: '输入名称',
      maxlength: 64,
      width: '100%',
    });
    input.el.dataset.fm = 'dialog-name';

    const modal = this._modal({
      kind,
      title,
      content: input.el,
      width: 420,
      initialFocus: 'first',
      extras: [input],
      buttons: [
        { text: '取消', action: 'cancel' },
        {
          text: kind === 'new-file' ? '创建' : '确定',
          action: 'confirm',
          variant: 'primary',
          onClick: ({ modal: m }) => {
            const raw = input.getDraft();
            const checked = validateName(raw, siblings, selfId);
            if (!checked.ok) {
              m.showError(checked.message);
              input.focusInput();
              return false;
            }
            return Promise.resolve(onCommit(checked.name)).then((r) => {
              if (!r || !r.ok) throw new Error((r && r.message) || '操作失败');
              this._setStatusMessage(label);
              return true;
            });
          },
        },
      ],
    });

    input.focusInput();
    return { modal, input };
  }

  _modal({
    kind = 'dialog', title = '', text = null, width = 420, content = null,
    buttons = null, extras = [], initialFocus = null, closeOnAction = undefined,
  }) {
    const modal = new Modal({
      parent: document.body,
      title,
      text: text == null ? undefined : text,
      content: content || undefined,
      width,
      buttons: buttons || [{ text: '关闭', action: 'close' }],
      initialFocus: initialFocus || undefined,
      closeOnAction,
    });
    const record = { kind, modal, extras: extras.slice() };
    this._modals.add(record);

    const cleanup = () => {
      if (!this._modals.has(record)) return;
      this._modals.delete(record);
      for (const extra of record.extras) {
        try { if (extra && typeof extra.dispose === 'function') extra.dispose(); } catch { /* 已释放 */ }
      }
      record.extras.length = 0;
      queueMicrotask(() => { if (!modal.isOpen) modal.dispose(); });
    };

    modal.on('action', (ev) => {
      const action = ev && ev.detail && ev.detail.action;
      if (action === 'close') cleanup();
    });
    modal.open();
    return modal;
  }

  _hasModal() {
    return this._modals.size > 0;
  }

  /* ── 地址栏路径输入（Ctrl+L，Windows/GNOME 通用：根内相对路径） ── */

  _currentPathText() {
    if (this._isHost()) {
      const rel = typeof this._model.relOf === 'function' ? this._model.relOf(this._currentId) : '';
      return rel ? String(rel) : '';
    }
    const path = this._model.path(this._currentId).filter((p) => p.id !== 'root');
    return path.map((p) => p.name).join('/');
  }

  _beginPathEdit() {
    if (!this.pathInput || this._pathEditing) return;
    this._pathEditing = true;
    if (this.crumb) this.crumb.el.hidden = true;
    this.pathInput.el.hidden = false;
    this.pathInput.value = this._currentPathText();
    this.pathInput.focusInput();
    this._setStatusMessage('输入路径后回车跳转（当前根内的相对路径），Esc 取消');
  }

  _endPathEdit() {
    if (!this._pathEditing) return;
    this._pathEditing = false;
    if (this.pathInput) this.pathInput.el.hidden = true;
    if (this.crumb) this.crumb.el.hidden = false;
  }

  _commitPathEdit(value) {
    if (!this._pathEditing) return Promise.resolve(false);
    const raw = String(value == null ? '' : value).trim().replace(/\\/g, '/').replace(/^\/+|\/+$/g, '');
    const cur = this._currentPathText();
    this._endPathEdit();
    if (raw === cur) return Promise.resolve(false);
    return this._resolveAndGo(raw);
  }

  async _resolveAndGo(raw) {
    if (this._isHost()) {
      const rootName = String(this._model.rootName || '');
      let rel = raw;
      if (rootName && (rel === rootName || rel.indexOf(rootName + '/') === 0)) {
        rel = rel.slice(rootName.length).replace(/^\/+/, '');
      }
      const id = typeof this._model.idOf === 'function' ? this._model.idOf(rel) : null;
      if (!id) { this._notice(`路径无效：${raw}`, 'warn'); return false; }
      const known = this._model.node(id);
      if (known && known.kind !== 'folder') { this._notice(`不是文件夹：${raw}`, 'warn'); return false; }
      if (!known) {
        const probe = await this._model.openDir(id);
        if (this._disposed) return false;
        if (!probe || !probe.ok) {
          this._notice(`路径不存在：${raw}`, 'warn');
          return false;
        }
      }
      await this._navigateHost(id, { push: true });
      return true;
    }
    const segs = raw ? raw.split('/').filter(Boolean) : [];
    let cur = 'root';
    for (let i = 0; i < segs.length; i += 1) {
      const name = segs[i];
      const node = this._model.node(cur);
      const kids = node && Array.isArray(node.children) ? node.children : [];
      const hit = kids.find((k) => k && String(k.name).toLowerCase() === name.toLowerCase());
      if (!hit) { this._notice(`路径不存在：${raw}`, 'warn'); return false; }
      if (hit.kind !== 'folder' && i < segs.length - 1) { this._notice(`不是文件夹：${name}`, 'warn'); return false; }
      cur = hit.id;
    }
    const target = this._model.node(cur);
    if (!target || target.kind !== 'folder') { this._notice(`不是文件夹：${raw}`, 'warn'); return false; }
    this.navigate(cur);
    return true;
  }

  /* ── 键盘 ─────────────────────────────────────────────────── */

  _onKeyDown(ev) {
    if (!ev || this._disposed) return;
    if (this._hasModal() || isTyping(ev)) return;
    if (this.ctxMenu && this.ctxMenu.isOpen && ev.key !== 'Escape') return;
    if (this._inlineEdit && ev.key === 'Escape') { this._cancelInline(); return; }

    const key = ev.key;
    const lower = String(key || '').toLowerCase();
    const ctrl = ev.ctrlKey || ev.metaKey;
    const alt = ev.altKey;
    const busy = this._busy > 0;

    /* Windows 导航键：Alt+←/→/↑ */
    if (alt && key === 'ArrowLeft') { ev.preventDefault(); this.back(); return; }
    if (alt && key === 'ArrowRight') { ev.preventDefault(); this.forward(); return; }
    if (alt && key === 'ArrowUp') { ev.preventDefault(); this.up(); return; }

    if (key === 'F5') {
      ev.preventDefault();
      this._refreshNow();
      return;
    }
    if (key === 'F9') {
      ev.preventDefault();
      this._setDetailOpen(!this._detailOpen);
      return;
    }
    if (ctrl && lower === 'l') {
      ev.preventDefault();
      this._beginPathEdit();
      return;
    }
    if (key === '/') {
      ev.preventDefault();
      this.search.focusInput();
      return;
    }
    if (key === 'F2') {
      ev.preventDefault();
      if (!busy && !this._inlineEdit) this.renameSelected();
      return;
    }
    if (key === 'Delete') {
      ev.preventDefault();
      if (!busy) this.deleteSelected();
      return;
    }
    if (key === 'Backspace') {
      ev.preventDefault();
      this.up();
      return;
    }
    if (key === 'Escape') {
      if (this._inlineEdit) { this._cancelInline(); return; }
      if (this._pathEditing) { this._endPathEdit(); return; }
      return;
    }
    if (ctrl && lower === 'a') {
      ev.preventDefault();
      this._selectAll();
      return;
    }
    if (ctrl && lower === 'c') {
      ev.preventDefault();
      this.copySelection();
      return;
    }
    if (ctrl && lower === 'x') {
      ev.preventDefault();
      this.cutSelection();
      return;
    }
    if (ctrl && lower === 'v') {
      ev.preventDefault();
      if (!busy) this.pasteClipboard();
      return;
    }
    if (ctrl && lower === 'n') {
      ev.preventDefault();
      if (!busy) this.openNewFolder();
      return;
    }
    if (ctrl && lower === 'd') {
      // Windows：Ctrl+D 删除（未接回收站前不处理，保留给后续）
      return;
    }
    if (ctrl && lower === 'z') {
      ev.preventDefault();
      if (!busy) {
        if (ev.shiftKey) this.redo();
        else this.undo();
      }
      return;
    }
    if (ctrl && lower === 'y') {
      ev.preventDefault();
      if (!busy) this.redo();
      return;
    }
    if (ctrl || alt || ev.metaKey || key.length !== 1) return;

    /* 首字母定位（type-ahead）：输入 800ms 内的字符序列，选中最先匹配的项目 */
    if (key === ' ' || key.trim().length === 1) {
      this._typeBuf += lower;
      if (this._typeTimer) clearTimeout(this._typeTimer);
      this._typeTimer = setTimeout(() => { this._typeBuf = ''; this._typeTimer = 0; }, 800);
      const buf = this._typeBuf;
      const hit = this._listItems.find((it) => String(it.label || '').toLowerCase().startsWith(buf));
      if (hit) {
        ev.preventDefault();
        this._selection.select([hit.id]);
        if (this._view === 'list' && typeof this.listView.scrollTo === 'function') this.listView.scrollTo(hit.id);
        if (this._view === 'grid' && typeof this.gridView.scrollTo === 'function') this.gridView.scrollTo(hit.id);
      }
    }
  }

  /* ── 释放 ─────────────────────────────────────────────────── */

  dispose() {
    if (this._disposed || this._disposing) return;
    this._disposing = true;

    if (this._typeTimer) { clearTimeout(this._typeTimer); this._typeTimer = 0; }
    if (typeof this._modelSub === 'function') this._modelSub();
    if (typeof this._selOff === 'function') this._selOff();
    this._modelSub = null;
    this._selOff = null;

    this._ac.abort();

    for (const record of [...this._modals]) {
      try { record.modal.dispose(); } catch { /* 已释放 */ }
      for (const extra of record.extras) {
        try { if (extra && typeof extra.dispose === 'function') extra.dispose(); } catch { /* 已释放 */ }
      }
    }
    this._modals.clear();

    for (const notice of this._notices.splice(0)) {
      try { notice.dispose(); } catch { /* 已释放 */ }
    }

    if (this._toasts) this._toasts.remove();

    for (const ctl of [...this._controls].reverse()) {
      try { if (ctl && typeof ctl.dispose === 'function') ctl.dispose(); } catch { /* 单个控件失败不拦整体 */ }
    }
    this._controls.length = 0;

    try { this._model.dispose(); } catch { /* 已释放 */ }
    try { this._selection.dispose(); } catch { /* 已释放 */ }
    try { this._treeSelection.dispose(); } catch { /* 已释放 */ }
    this._logs.length = 0;

    try { this.studio.dispose(); } catch { /* 已释放 */ }

    this._disposed = true;
    this._disposing = false;
  }
}
