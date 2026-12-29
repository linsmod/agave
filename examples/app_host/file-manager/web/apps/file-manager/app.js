/*!
 * app.js · 文件管理器应用
 * ------------------------------------------------------------------
 * 这是**客户程序层**：可以直接 import 具体控件，也可以把应用 DOM 挂到面板
 * body 上；但库侧的依赖方向不受影响（app 不被任何库文件 import）。
 *
 * 结构：
 *   Studio 六区 → top toolbar / left 文件树 / center 列表或网格 / right 属性 /
 *   bottom 操作日志 / status 状态栏。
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
import { Checkbox } from '../../wb/controls/checkbox.js';
import { Segmented } from '../../wb/controls/segmented.js';
import { Panel } from '../../wb/controls/panel.js';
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
import { PropertyGrid } from '../../wb/composite/property-grid.js';
import { iconSvg } from '../../wb/core/icons.js';
import { createSelection } from '../../wb/core/services/selection.js';
import { isTyping } from '../../wb/core/util.js';
import { FileModel, validateName } from './model.js';
import { DEFAULT_EXPANDED } from './seed.js';
import { runSelfTest as runChecks } from './selftest.js';

const SORT_KEYS = ['name', 'size', 'mtime', 'kind'];
const LOG_MAX = 50;
const UI_DEF = Object.freeze({ view: 'list', sortKey: 'name', sortDir: 'asc' });
const ICON_BY_EXT = Object.freeze({
  png: 'image', jpg: 'image', jpeg: 'image', gif: 'image', webp: 'image', svg: 'image',
  zip: 'archive', rar: 'archive', '7z': 'archive', gz: 'archive', tar: 'archive',
  md: 'fileText', txt: 'fileText', json: 'fileText', js: 'fileText', css: 'fileText',
  html: 'fileText', obj: 'fileText', gltf: 'fileText', xlsx: 'fileText', pdf: 'fileText',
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
  align-items: center;
  color: var(--wb-txt-2);
  font-size: var(--wb-fs-s);
}
.fm-cell {
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}
.fm-name { display: flex; flex-direction: column; gap: 1px; }
.fm-name-main { display: flex; align-items: center; gap: 6px; min-width: 0; }
.fm-kind-icon { flex: 0 0 auto; display: inline-flex; color: var(--wb-txt-3); }
.fm-name-text { min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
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
.fm-size { text-align: right; font-family: var(--wb-mono); }
.fm-mtime { display: var(--fm-mtime-disp); font-family: var(--wb-mono); }
.fm-empty {
  margin: 40px auto;
  max-width: 380px;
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

function formatTime(ms) {
  const n = Number(ms);
  if (!isFinite(n) || n <= 0) return '—';
  const d = new Date(n);
  return `${d.getFullYear()}-${pad2(d.getMonth() + 1)}-${pad2(d.getDate())} ${pad2(d.getHours())}:${pad2(d.getMinutes())}`;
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

function iconForNode(node) {
  if (!node) return 'file';
  if (node.kind === 'folder') return 'folder';
  return ICON_BY_EXT[extOf(node.name)] || 'file';
}

function typeLabelOf(node) {
  if (!node) return '—';
  if (node.kind === 'folder') return '文件夹';
  const ext = extOf(node.name);
  return ext ? `${ext.toUpperCase()} 文件` : '文件';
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
        };
      },
    });
    const loadedUi = this._ui.get();
    this._view = loadedUi.view;
    this._sortKey = loadedUi.sortKey;
    this._sortDir = loadedUi.sortDir;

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
    const bar = document.createElement('div');
    bar.className = 'fm-topbar';
    bar.dataset.fm = 'top';
    area.append(bar);
    this._topbar = bar;

    this.menu = this._add(new MenuBar({ parent: bar, label: '主菜单', items: this._menuItems() }));
    this.menu.el.classList.add('fm-menu');
    this.menu.el.dataset.fm = 'menu';
    this.menu.on('action', (ev) => this._onMenu(ev.detail.action));

    const nav = document.createElement('div');
    nav.className = 'fm-nav';
    bar.append(nav);
    this.backBtn = this._add(new IconButton({ parent: nav, icon: 'back', title: '后退', size: 's' }));
    this.backBtn.el.dataset.fm = 'nav-back';
    this.backBtn.on('action', () => this.back());
    this.forwardBtn = this._add(new IconButton({ parent: nav, icon: 'forward', title: '前进', size: 's' }));
    this.forwardBtn.el.dataset.fm = 'nav-forward';
    this.forwardBtn.on('action', () => this.forward());
    this.upBtn = this._add(new IconButton({ parent: nav, icon: 'up', title: '上一级', size: 's' }));
    this.upBtn.el.dataset.fm = 'nav-up';
    this.upBtn.on('action', () => this.up());
    this.refreshBtn = this._add(new IconButton({ parent: nav, icon: 'spin', title: '刷新', size: 's' }));
    this.refreshBtn.el.dataset.fm = 'nav-refresh';
    this.refreshBtn.on('action', () => this._refreshNow());

    this.crumb = this._add(new Breadcrumb({ parent: bar, items: [], label: '路径' }));
    this.crumb.el.classList.add('fm-crumb');
    this.crumb.el.dataset.fm = 'breadcrumb';
    this.crumb.on('action', (ev) => this.navigate(ev.detail.item.id));

    this.search = this._add(new SearchBox({
      parent: bar,
      value: '',
      placeholder: '搜索名称…  ( / )',
      delay: 240,
      label: '搜索文件',
    }));
    this.search.el.classList.add('fm-search');
    this.search.el.dataset.fm = 'search';
    this.search.on('search', (ev) => {
      this._query = ev.detail && ev.detail.value != null ? String(ev.detail.value) : '';
      this.refresh();
    });

    this.recursive = this._add(new Checkbox({
      parent: bar,
      text: this.hostMode ? '仅当前目录' : '子文件夹',
      checked: !this.hostMode,
      disabled: !!this.hostMode,
      label: this.hostMode ? '本地模式搜索只覆盖当前目录' : '搜索包含子文件夹',
    }));
    this.recursive.el.classList.add('fm-recursive');
    this.recursive.el.dataset.fm = 'recursive';
    this.recursive.on('change', (ev) => {
      this._recursive = !!(ev.detail && ev.detail.value);
      if (this._query) this.refresh();
    });

    this.seg = this._add(new Segmented({
      parent: bar,
      value: this._view,
      label: '视图',
      items: [{ v: 'list', t: '列表' }, { v: 'grid', t: '网格' }],
    }));
    this.seg.el.classList.add('fm-view-switch');
    this.seg.el.dataset.fm = 'view-switch';
    this.seg.on('change', (ev) => this._setView(ev.detail.value));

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
      bar.append(controls);
    }
  }

  _menuItems() {
    const m = this._model;
    const sel = this._selection.ids;
    const hasSel = sel.length > 0;
    const canClip = !!this._clipboard.mode && this._clipboard.ids.length > 0;
    const busy = this._busy > 0;
    const sortHint = (key) => (this._sortKey === key ? (this._sortDir === 'asc' ? '↑' : '↓') : '');

    return [
      {
        id: 'file',
        label: '文件',
        items: [
          { label: '新建文件夹', action: 'new-folder', hint: 'Ctrl+N', icon: 'folder' },
          { label: '新建文件', action: 'new-file', icon: 'file' },
          { separator: true },
          { label: '刷新', action: 'refresh', hint: 'F5', icon: 'spin' },
          ...(this.hostMode ? [] : [
            { label: '重置演示数据', action: 'reset', icon: 'reset', disabled: busy },
          ]),
          { separator: true },
          { label: '关于', action: 'about', icon: 'info' },
        ],
      },
      {
        id: 'edit',
        label: '编辑',
        items: [
          {
            label: m.canUndo ? `撤销：${m.historyLabel}` : '撤销',
            action: 'undo', hint: 'Ctrl+Z', icon: 'undo', disabled: !m.canUndo || busy,
          },
          {
            label: m.canRedo ? `重做：${m.redoLabel}` : '重做',
            action: 'redo', hint: 'Ctrl+Shift+Z', icon: 'redo', disabled: !m.canRedo || busy,
          },
          { separator: true },
          { label: '复制', action: 'copy', hint: 'Ctrl+C', icon: 'copy', disabled: !hasSel },
          { label: '剪切', action: 'cut', hint: 'Ctrl+X', icon: 'cut', disabled: !hasSel },
          { label: '粘贴', action: 'paste', hint: 'Ctrl+V', icon: 'paste', disabled: !canClip || busy },
          { separator: true },
          { label: '移动到…', action: 'move-to', icon: 'forward', disabled: !hasSel || busy },
          { label: '重命名', action: 'rename', hint: 'F2', icon: 'edit', disabled: sel.length !== 1 || busy },
          { label: '删除', action: 'delete', hint: 'Delete', icon: 'trash', danger: true, disabled: !hasSel || busy },
        ],
      },
      {
        id: 'view',
        label: '查看',
        items: [
          { label: '列表', action: 'view-list', icon: 'list' },
          { label: '网格', action: 'view-grid', icon: 'grid' },
          { separator: true },
          { label: '按名称排序', action: 'sort-name', hint: sortHint('name') },
          { label: '按类型排序', action: 'sort-kind', hint: sortHint('kind') },
          { label: '按大小排序', action: 'sort-size', hint: sortHint('size') },
          { label: '按时间排序', action: 'sort-mtime', hint: sortHint('mtime') },
          ...(this.hostMode ? [] : [
            { separator: true },
            { label: '展开全部', action: 'expand-all' },
          ]),
          { separator: true },
          { label: '折叠全部', action: 'collapse-all' },
        ],
      },
      {
        id: 'help',
        label: '帮助',
        items: [
          { label: '快捷键', action: 'shortcuts', icon: 'info' },
          ...(this.hostMode ? [] : [{ label: '运行自检', action: 'selftest', icon: 'check' }]),
          { separator: true },
          { label: '关于', action: 'about', icon: 'info' },
        ],
      },
    ];
  }

  /* ── 左栏 ─────────────────────────────────────────────────── */

  _buildLeft() {
    const area = this.studio.area('left');
    const wrap = document.createElement('div');
    wrap.className = 'fm-left';
    wrap.dataset.fm = 'left';
    area.append(wrap);
    this._leftWrap = wrap;

    const locPanel = this._add(new Panel({
      parent: wrap, title: '位置', flat: true, collapsible: false,
    }));
    locPanel.el.classList.add('fm-loc-panel');
    locPanel.el.dataset.fm = 'locations';
    const locList = document.createElement('div');
    locList.className = 'fm-loc-list';
    locList.dataset.fm = 'location-list';
    locPanel.body.append(locList);
    this._locList = locList;

    this.leftPanel = this._add(new Panel({
      parent: wrap, title: '文件夹', flat: true, collapsible: false,
    }));
    this.leftPanel.el.classList.add('fm-left-panel');
    this.leftPanel.el.dataset.fm = 'tree-panel';

    this.tree = this._add(new TreeView({
      parent: this.leftPanel.body,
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
      ico.innerHTML = iconSvg(icon, 14);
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
      pictures: 'image', music: 'archive', videos: 'image',
    };
    if (this._locations.known.length) {
      makeGroup('快速访问');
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
    openBtn.innerHTML = `${iconSvg('folderOpen', 14)}<span>打开文件夹…</span>`;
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

    const head = document.createElement('div');
    head.className = 'fm-center-head';
    const title = document.createElement('div');
    title.className = 'fm-center-title';
    title.dataset.fm = 'center-title';
    const stats = document.createElement('div');
    stats.className = 'fm-center-stats';
    stats.dataset.fm = 'center-stats';
    const top = document.createElement('div');
    top.className = 'fm-center-top';
    top.append(title, stats);

    const cols = document.createElement('div');
    cols.className = 'fm-cols';
    cols.dataset.fm = 'center-cols';
    cols.setAttribute('role', 'row');
    this._colBtns = new Map();
    for (const [key, label] of [['name', '名称'], ['kind', '类型'], ['size', '大小'], ['mtime', '修改时间']]) {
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
    head.append(top, cols);

    const viewport = document.createElement('div');
    viewport.className = 'fm-viewport';
    viewport.dataset.fm = 'viewport';

    box.append(head, viewport);
    this._titleEl = title;
    this._statsEl = stats;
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
    const icon = document.createElement('span');
    icon.className = 'fm-kind-icon';
    icon.innerHTML = iconSvg(iconForNode(item), 13);
    const text = document.createElement('span');
    text.className = 'fm-name-text';
    text.textContent = item.label;
    main.append(icon, text);
    name.append(main);
    if (item.search) {
      const sub = document.createElement('div');
      sub.className = 'fm-sub';
      sub.textContent = item.pathText || '当前文件夹';
      name.append(sub);
    }

    const kind = document.createElement('div');
    kind.className = 'fm-cell fm-kind';
    kind.textContent = typeLabelOf(item);

    const size = document.createElement('div');
    size.className = 'fm-cell fm-size';
    size.textContent = (this._isHost() && item.kind === 'folder') ? '—' : formatBytes(item.size);

    const mtime = document.createElement('div');
    mtime.className = 'fm-cell fm-mtime';
    mtime.textContent = formatTime(item.mtime);

    row.append(name, kind, size, mtime);
    return row;
  }

  /* ── 右栏 ─────────────────────────────────────────────────── */

  _buildRight() {
    const area = this.studio.area('right');
    this.rightPanel = this._add(new Panel({
      parent: area, title: '详细信息', flat: true, collapsible: false, padded: false,
    }));
    this.rightPanel.el.classList.add('fm-right-panel');
    this.rightPanel.el.dataset.fm = 'right';

    const body = this.rightPanel.body;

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

    this._emptyDetail = document.createElement('div');
    this._emptyDetail.className = 'fm-detail-empty';
    this._emptyDetail.dataset.fm = 'detail-empty';
    this._emptyDetail.textContent = '未选择项目';

    body.append(this._preview, this._multiEl, this._emptyDetail);

    this.props = this._add(new PropertyGrid({
      parent: body,
      label: '项目属性',
      params: [
        { key: 'name', label: '名称', control: { type: 'TextInput' } },
        { key: 'type', label: '类型', control: { type: 'TextInput', disabled: true } },
        { key: 'size', label: '大小', control: { type: 'TextInput', disabled: true } },
        { key: 'mtime', label: '修改时间', control: { type: 'TextInput', disabled: true } },
        { key: 'ctime', label: '创建时间', control: { type: 'TextInput', disabled: true } },
        { key: 'path', label: '位置', control: { type: 'TextInput', disabled: true } },
      ],
      values: {},
    }));
    this.props.el.dataset.fm = 'props';
    this.props.on('change', (ev) => this._onPropChange(ev.detail));

    this._preview.hidden = true;
    this._multiEl.hidden = true;
    this.props.el.hidden = true;
  }

  /* ── 底栏 ─────────────────────────────────────────────────── */

  _buildBottom() {
    const area = this.studio.area('bottom');
    this.bottomPanel = this._add(new Panel({
      parent: area, title: '操作记录', flat: true, collapsible: false,
      scrollable: true, maxHeight: 146,
    }));
    this.bottomPanel.el.classList.add('fm-bottom-panel');
    this.bottomPanel.el.dataset.fm = 'bottom';

    const wrap = document.createElement('div');
    wrap.className = 'fm-log-wrap';
    this.bottomPanel.body.append(wrap);

    this.logView = this._add(new ListView({
      parent: wrap,
      items: [],
      multi: false,
      label: '操作日志',
    }));
    this.logView.el.classList.add('fm-log-list');
    this.logView.el.dataset.fm = 'log';

    const side = document.createElement('div');
    side.className = 'fm-log-side';
    wrap.append(side);

    this.progress = this._add(new ProgressBar({
      parent: side,
      indeterminate: true,
      label: '处理中',
      min: 0,
      max: 100,
    }));
    this.progress.el.classList.add('fm-progress');
    this.progress.el.dataset.fm = 'progress';
    this.progress.el.hidden = true;

    this.cancelOpBtn = this._add(new Button({
      parent: side,
      text: '取消',
      size: 's',
      variant: 'ghost',
    }));
    this.cancelOpBtn.el.classList.add('fm-op-cancel');
    this.cancelOpBtn.el.dataset.fm = 'op-cancel';
    this.cancelOpBtn.el.hidden = true;
    this.cancelOpBtn.on('action', () => this._cancelActiveOp());

    const btns = document.createElement('div');
    btns.className = 'fm-log-btns';
    side.append(btns);
    this.undoBtn = this._add(new IconButton({ parent: btns, icon: 'undo', title: '撤销', size: 's' }));
    this.undoBtn.el.dataset.fm = 'log-undo';
    this.undoBtn.on('action', () => this.undo());
    this.redoBtn = this._add(new IconButton({ parent: btns, icon: 'redo', title: '重做', size: 's' }));
    this.redoBtn.el.dataset.fm = 'log-redo';
    this.redoBtn.on('action', () => this.redo());
    this.clearLogBtn = this._add(new IconButton({ parent: btns, icon: 'trash', title: '清空日志', size: 's' }));
    this.clearLogBtn.el.dataset.fm = 'log-clear';
    this.clearLogBtn.on('action', () => this.clearLog());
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
      return {
        id: n.id,
        label: n.name,
        kind: n.kind,
        size,
        mtime: n.mtime,
        pathText,
        search: searching,
        sig: `${n.kind}\u0001${size}\u0001${n.mtime}\u0001${pathText}\u0001${searching ? 1 : 0}`,
      };
    });

    const current = m.node(this._currentId);
    const stats = m.stats(this._currentId);
    this._titleEl.textContent = current ? (current.name || '根目录') : '根目录';
    this._statsEl.textContent = loading
      ? '正在读取目录…'
      : searching
        ? `${this._listItems.length} 个结果`
        : `${stats.folders} 个文件夹 · ${stats.files} 个文件 · ${formatBytes(stats.bytes)}`;

    this.listView.set({ items: this._listItems });
    this.gridView.set({
      items: this._listItems.map((it) => ({
        id: it.id,
        label: it.label,
        icon: iconForNode(it),
        badge: formatBytes(it.size),
        sig: it.sig,
      })),
    });

    const has = this._listItems.length > 0;
    const grid = this._view === 'grid';
    this.listView.el.hidden = !has || grid;
    this.gridView.el.hidden = !has || !grid;
    this.emptyFolder.el.hidden = has || searching || loading;
    this.emptySearch.el.hidden = !(searching && !has);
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
      return {
        id: n.id,
        label: n.name,
        kind: n.kind,
        size,
        mtime: n.mtime,
        pathText,
        search: searching,
        sig: `${n.kind}\u0001${size}\u0001${n.mtime}\u0001${pathText}\u0001${searching ? 1 : 0}`,
      };
    });

    const path = m.path(activeId);
    const stats = m.stats(activeId);
    const title = current ? (current.name || m.rootName || '根目录')
      : (path.length ? path[path.length - 1].name : (m.rootName || '根目录'));
    this._titleEl.textContent = title || '根目录';
    this._statsEl.textContent = loading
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

  _syncSelection() {
    const ids = this._selection.ids;
    const m = this._model;

    if (ids.length === 1) {
      const id = ids[0];
      const node = m.node(id);
      if (!node) { this._showNoDetail(); return; }
      this._detailId = id;
      this._preview.hidden = false;
      this._previewIcon.innerHTML = iconSvg(iconForNode(node), 34);
      this._previewName.textContent = node.name;
      this._multiEl.hidden = true;
      this._emptyDetail.hidden = true;
      this.props.el.hidden = false;
      this.props.setValues({
        name: node.name,
        type: typeLabelOf(node),
        size: (this._isHost() && node.kind === 'folder') ? '—' : formatBytes(m.sizeOf(id)),
        mtime: formatTime(node.mtime),
        ctime: node.createdMs ? formatTime(node.createdMs) : '—',
        path: m.pathText(id) || '根目录',
      });
      return;
    }

    if (ids.length > 1) {
      this._detailId = null;
      this._preview.hidden = false;
      this._previewIcon.innerHTML = iconSvg('info', 34);
      this._previewName.textContent = `${ids.length} 个项目`;
      const total = ids.reduce((sum, id) => sum + m.sizeOf(id), 0);
      this._multiEl.textContent = this._isHost()
        ? `已选 ${ids.length} 项 · 文件合计 ${formatBytes(total)}`
        : `已选 ${ids.length} 项 · 合计 ${formatBytes(total)}`;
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
    if (!this.menu) return;
    const m = this._model;
    this.backBtn.disabled = this._histAt <= 0;
    this.forwardBtn.disabled = this._histAt >= this._history.length - 1;
    const parent = m.parentOf(this._currentId);
    this.upBtn.disabled = this._isHost()
      ? this._currentId === 'root'
      : (!parent || parent.id === 'root');
    this.undoBtn.disabled = !m.canUndo;
    this.redoBtn.disabled = !m.canRedo;
    this.menu.set({ items: this._menuItems() });
  }

  _syncStatus() {
    const current = this._model.stats(this._currentId);
    this.studio.setStatus({
      left: `${this._listItems.length} 项 · 选中 ${this._selection.ids.length} 项`,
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
    this._ui.set({ view: this._view, sortKey: this._sortKey, sortDir: this._sortDir });
  }

  _setView(view) {
    const next = view === 'grid' ? 'grid' : 'list';
    if (next === this._view) return;
    this._view = next;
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

  _onPropChange(detail) {
    const d = detail || {};
    if (d.key !== 'name') return;
    const id = this._detailId;
    if (!id) return;
    const node = this._model.node(id);
    if (!node) return;
    const parent = this._model.parentOf(id);
    if (!parent) return;
    const next = d.value == null ? '' : String(d.value);
    if (next === node.name) return;

    const siblings = this._isHost() ? this._model.currentEntries() : parent.children;
    const checked = validateName(next, siblings, id);
    if (!checked.ok) {
      this._notice(checked.message, 'danger');
      this.props.setValues({ name: node.name });
      return;
    }
    this._op(`重命名「${node.name}」`, () => this._model.rename(id, checked.name)).then((r) => {
      if (!r.ok) {
        this._notice(r.message || '重命名失败', 'danger');
        const live = this._model.node(id);
        if (live) this.props.setValues({ name: live.name });
      }
    });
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
    return this._promptName({
      kind: 'new-file',
      title: '新建文件',
      initial: '新建文件.txt',
      folderId,
      label: '新建文件',
      onCommit: (name) => this._op('新建文件', () => this._model.createFile(folderId, name)),
    });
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
    this._setStatusMessage(`已复制 ${ids.length} 项`);
    this._syncChrome();
  }

  cutSelection() {
    const ids = this._selection.ids.slice();
    if (!ids.length) return;
    this._clipboard = { mode: 'cut', ids, root: this._model.rootPath || '' };
    this._setStatusMessage(`已剪切 ${ids.length} 项`);
    this._syncChrome();
  }

  pasteClipboard() {
    const { mode, ids, root } = this._clipboard;
    if (!mode || !ids.length) return;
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
    if (this.recursive) {
      this._recursive = true;
      this.recursive.checked = true;
    }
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
        ? '本地文件管理器 · FM1（app_host）\n异步直读本地文件系统，不维护目录树缓存；有界面修改直接落盘，删除会移到系统回收站。\n双击文件用系统默认程序打开；搜索只覆盖当前目录；文件夹不递归统计大小；不会枚举整棵目录树。'
        : 'WBKit 文件管理器 · FM1\n虚拟文件系统 Demo：模型、持久化、撤销重做、列表/网格、搜索排序、拖放与右键菜单。\n数据保存在当前浏览器，不读写真实磁盘。',
      buttons: [{ text: '关闭', action: 'close' }],
    });
  }

  _showShortcuts() {
    const lines = [
      'F2  重命名',
      'Delete  删除',
      'Backspace  上一级',
      'Ctrl+A  全选',
      'Ctrl+C / X / V  复制 / 剪切 / 粘贴',
      'Ctrl+Z  撤销 · Ctrl+Shift+Z 重做',
      'Ctrl+N  新建文件夹',
      'F5  刷新',
      '/  聚焦搜索',
      'Esc  关闭菜单 / 取消对话框',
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

  /* ── 键盘 ─────────────────────────────────────────────────── */

  _onKeyDown(ev) {
    if (!ev || this._disposed) return;
    if (this._hasModal() || isTyping(ev)) return;
    if (this.ctxMenu && this.ctxMenu.isOpen && ev.key !== 'Escape') return;

    const key = ev.key;
    const lower = String(key || '').toLowerCase();
    const ctrl = ev.ctrlKey || ev.metaKey;
    const busy = this._busy > 0;

    if (key === 'F5') {
      ev.preventDefault();
      this._refreshNow();
      return;
    }
    if (key === '/') {
      ev.preventDefault();
      this.search.focusInput();
      return;
    }
    if (key === 'F2') {
      ev.preventDefault();
      if (!busy) this.renameSelected();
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
      this.openNewFolder();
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
    }
  }

  /* ── 释放 ─────────────────────────────────────────────────── */

  dispose() {
    if (this._disposed || this._disposing) return;
    this._disposing = true;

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