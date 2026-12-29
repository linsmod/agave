/*!
 * asset-grid.js · 缩略图网格
 * ------------------------------------------------------------------
 * 行/格用 KeyedList 就地更新，选中走 Selection（含 range），键盘导航以
 * RovingFocus 为唯一的 tabindex 管理者：
 *   ←→ Home/End 由 RovingFocus 处理；↑↓ 需要按"列数"跳，本控件算完列数
 *   后调用 roving.focus(index)，tabindex 仍由 RovingFocus 统一维护。
 *
 * 选中：单击单选、Ctrl/Cmd 切换、Shift 按可见顺序连选（不做框选）。
 * 事件：action: 'select' / 'open'，外加 change（value = 选中 id 数组）。
 *
 * 交互事件与 ListView 对齐：
 * - 双击单元格 → action:'open'（{id, item}，禁用项不发）。
 * - 右键 → preventDefault 后发 action:'menu'（命中项 {id, ids, item, x, y}，
 *   空白 {id:null, ids:[], x, y}）；命中未选项时先单选。
 * - draggable:true 时单元格可拖，dataTransfer 写 id 数组的 JSON，并发
 *   action:'dragstart'（{id, ids, item}）。
 *
 * 条目：{ id, label, thumb?, icon?, badge?, disabled?, sig? }；
 * 也可给 renderCell(item) 自定义单元格内容（.ag-cell 外壳、选中、键盘与拖拽
 * 仍由本控件管理，应用只返回内容节点；与 ListView.renderRow 对齐）。
 * 自定义内容在本控件 shadow 里，宿主样式表够不着：应用可另给 styleText 一段
 * 只含自己类名的 CSS，本控件把它注入 shadow。
 * scrollTo(id, { block, behavior }) 可把某条目滚到可见区（含虚拟窗口定位）。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';
import { KeyedList } from '../core/behaviors/keyed-list.js';
import { RovingFocus } from '../core/behaviors/roving-focus.js';
import { createSelection } from '../core/services/selection.js';

const STYLES = `
:host { display: block; min-width: 0; }
.ag-space { pointer-events: none; }
.ag {
  display: grid;
  grid-template-columns: repeat(auto-fill, minmax(var(--ag-size, 92px), 1fr));
  gap: 8px; min-width: 0; padding: 4px;
  outline: none;
}
.ag-cell {
  display: flex; flex-direction: column; align-items: center; gap: 5px;
  min-width: 0; padding: 6px;
  border: 1px solid transparent; border-radius: var(--wb-r-m);
  color: var(--wb-txt-2); font-size: var(--wb-fs-2xs);
  cursor: default; user-select: none;
}
.ag-cell:hover { background: var(--wb-bg-2); }
.ag-cell[data-selected="true"] {
  background: var(--wb-accent-dim); border-color: var(--wb-accent-line);
  color: var(--wb-accent-hi);
}
.ag-cell[aria-disabled="true"] { opacity: .45; cursor: not-allowed; }

.ag-thumb {
  position: relative; width: 100%; aspect-ratio: 1 / 1;
  display: flex; align-items: center; justify-content: center;
  overflow: hidden; border-radius: var(--wb-r-s);
  background: var(--wb-bg-2); color: var(--wb-txt-4);
}
.ag-thumb img { width: 100%; height: 100%; object-fit: cover; display: block; }
.ag-thumb .ag-glyph { font-family: var(--wb-mono); font-size: var(--wb-fs-l); }

.ag-label {
  max-width: 100%; overflow: hidden; text-overflow: ellipsis; white-space: nowrap;
}
.ag-badge {
  position: absolute; right: 3px; bottom: 3px;
  padding: 0 4px; border-radius: var(--wb-r-s);
  background: color-mix(in srgb, var(--wb-bg-0) 70%, transparent);
  color: var(--wb-txt-3); font-family: var(--wb-mono); font-size: var(--wb-fs-2xs);
}
`;

export class AssetGrid extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;

    // 应用给的自定义单元格内容在本控件 shadow 里，宿主样式表够不着；
    // styleText 让应用把格内布局注入进来（只写自己的类名，不碰控件自身样式）。
    if (typeof o.styleText === 'string' && o.styleText.trim()) {
      const st = document.createElement('style');
      st.textContent = o.styleText;
      this.shadow.append(st);
    }

    const grid = document.createElement('div');
    grid.className = 'ag';
    grid.setAttribute('role', 'listbox');
    grid.setAttribute('aria-label', String(o.label || o.ariaLabel || '资源'));

    const spacerTop = document.createElement('div');
    spacerTop.className = 'ag-space';
    spacerTop.setAttribute('aria-hidden', 'true');
    spacerTop.style.height = '0px';
    const spacerBottom = document.createElement('div');
    spacerBottom.className = 'ag-space';
    spacerBottom.setAttribute('aria-hidden', 'true');
    spacerBottom.style.height = '0px';
    this.shadow.append(spacerTop, grid, spacerBottom);

    this._grid = grid;
    this._spacerTop = spacerTop;
    this._spacerBottom = spacerBottom;
    this._virtualCfg = o.virtual && typeof o.virtual === 'object' ? o.virtual : (o.virtual ? {} : null);
    this._scrollEl = this._virtualCfg ? (this._virtualCfg.scroll || null) : null;
    this._virtualOverscan = Number(this._virtualCfg && this._virtualCfg.overscan) || 2;
    this._virtualThreshold = Number(this._virtualCfg && this._virtualCfg.threshold) || 120;
    this._rowHeight = Number(this._virtualCfg && this._virtualCfg.rowHeight) || 0;
    this._virtualCols = 0;
    this._virtualStart = 0;
    this._virtualEnd = 0;
    this._virtualRendered = [];
    this._virtualPending = 0;
    this._virtualPendingKind = '';
    this._virtualTop = -1;
    this._items = [];
    this._byId = new Map();
    this._sid = new Map();       // String(key) → 原始 key
    this._focusId = null;
    this._multi = o.multi !== false;
    this._ownsSelection = !o.selection;

    this._selection = o.selection || createSelection({
      multi: this._multi,
      order: () => this._items.map((it) => this._keyOf(it)),
    });
    this._selSub = this._selection.subscribe(() => this._paintSelection());

    this._kl = new KeyedList({
      container: grid,
      key: (item) => this._keyOf(item),
      signature: (item) => this._sigOf(item),
      renderRow: (item) => this._renderCell(item),
      patchRow: (cell, item) => this._patchCell(cell, item),
    });

    this._roving = RovingFocus.attach(this, {
      container: grid,
      getItems: () => this._rowsInOrder(),
      orientation: 'horizontal',
      wrap: false,
      onChange: (index, el) => this._onFocusMove(el),
    });

    const sig = this._ac.signal;
    if (this._scrollEl) {
      this._scrollEl.addEventListener('scroll', () => this._scheduleVirtualRender(), { signal: sig });
    }
    grid.addEventListener('click', (ev) => this._onClick(ev), { signal: sig });
    grid.addEventListener('dblclick', (ev) => this._onDblClick(ev), { signal: sig });
    grid.addEventListener('contextmenu', (ev) => this._onContextMenu(ev), { signal: sig });
    grid.addEventListener('dragstart', (ev) => this._onDragStart(ev), { signal: sig });
    grid.addEventListener('keydown', (ev) => this._onKey(ev), { signal: sig });

    this.update();
  }

  _keyOf(item) {
    if (item && typeof item === 'object') {
      if (item.id !== undefined) return item.id;
      if (item.key !== undefined) return item.key;
    }
    return item;
  }

  _sigOf(item) {
    if (!item || typeof item !== 'object') return `v\u0001${item}`;
    return `${item.label}\u0001${item.thumb || ''}\u0001${item.icon || ''}\u0001${item.badge || ''}\u0001${item.disabled ? 1 : 0}\u0001${item.sig || ''}`;
  }

  _renderCell(item) {
    const cell = document.createElement('div');
    cell.className = 'ag-cell';
    cell.setAttribute('role', 'option');
    cell.setAttribute('aria-selected', 'false');
    cell.dataset.id = String(this._keyOf(item));
    cell.setAttribute('aria-disabled', item && item.disabled ? 'true' : 'false');
    if (this.opts.draggable) cell.draggable = !(item && item.disabled);

    const custom = typeof this.opts.renderCell === 'function' ? this.opts.renderCell(item) : null;
    if (custom && custom.nodeType === 1) {
      cell.append(custom);
      cell.dataset.custom = 'true';
      return cell;
    }
    cell.dataset.custom = 'false';

    const thumb = document.createElement('div');
    thumb.className = 'ag-thumb';

    if (item && item.thumb) {
      const img = document.createElement('img');
      img.alt = '';
      img.loading = 'lazy';
      img.draggable = false;
      img.src = String(item.thumb);
      thumb.append(img);
    } else if (item && item.icon) {
      thumb.innerHTML = iconSvg(String(item.icon), 22);
    } else {
      const glyph = document.createElement('span');
      glyph.className = 'ag-glyph';
      const label = item && item.label != null ? String(item.label) : String(this._keyOf(item));
      glyph.textContent = label.slice(0, 1).toUpperCase() || '?';
      thumb.append(glyph);
    }

    if (item && item.badge != null) {
      const badge = document.createElement('span');
      badge.className = 'ag-badge';
      badge.textContent = String(item.badge);
      thumb.append(badge);
    }

    const label = document.createElement('div');
    label.className = 'ag-label';
    label.textContent = item && item.label != null ? String(item.label) : String(this._keyOf(item));

    cell.append(thumb, label);
    return cell;
  }

  _patchCell(cell, item) {
    cell.setAttribute('aria-disabled', item && item.disabled ? 'true' : 'false');
    if (cell.dataset.custom === 'true') return;
    const label = cell.querySelector('.ag-label');
    if (label) {
      const text = item && item.label != null ? String(item.label) : String(this._keyOf(item));
      if (label.textContent !== text) label.textContent = text;
    }
  }

  _virtualActive() {
    return !!(this._scrollEl && this._items.length > this._virtualThreshold);
  }

  _gridTopInScroll() {
    let top = 0;
    try {
      const spacer = parseFloat(this._spacerTop.style.height) || 0;
      top = this._grid.getBoundingClientRect().top - this._scrollEl.getBoundingClientRect().top
        + this._scrollEl.scrollTop - spacer;
    } catch { top = 0; }
    return top + 4;
  }

  _scheduleVirtualRender() {
    if (this.el && this.el.hidden) return;
    if (this._scrollEl && this._scrollEl.scrollTop === this._virtualTop) return;
    if (!this._virtualActive() || this._virtualPending) return;
    const run = () => {
      this._virtualPending = 0;
      this._virtualPendingKind = '';
      if (!this._disposed) this._renderVirtualWindow();
    };
    if (typeof requestAnimationFrame === 'function') {
      this._virtualPendingKind = 'raf';
      this._virtualPending = requestAnimationFrame(run);
    } else {
      this._virtualPendingKind = 'timer';
      this._virtualPending = setTimeout(run, 0);
    }
  }

  _renderVirtualWindow(force = false) {
    if (!this._virtualActive()) return false;
    const items = this._items;
    const total = items.length;
    const o = this.opts;
    const minSize = typeof o.cellSize === 'number' ? o.cellSize : 92;
    let cols = this._virtualCols;
    if (!cols) {
      const width = this._grid.clientWidth || 0;
      cols = width > 0 ? Math.max(1, Math.floor(width / (minSize + 8))) : 4;
      this._virtualCols = cols;
    }

    if (!this._rowHeight) {
      const probeEnd = Math.min(total, cols * 2);
      this._kl.update(items.slice(0, probeEnd));
      const cell = this._grid.firstElementChild;
      let h = 0;
      if (cell) {
        try { h = cell.getBoundingClientRect().height || 0; } catch { h = 0; }
        if (!(h > 0)) h = cell.offsetHeight || 0;
      }
      this._rowHeight = h > 0 ? h + 8 : 120;
    }

    const totalRows = Math.max(1, Math.ceil(total / cols));
    const rowH = this._rowHeight;
    const scrollEl = this._scrollEl;
    const viewH = scrollEl.clientHeight || 600;
    const relTop = Math.max(0, scrollEl.scrollTop - this._gridTopInScroll());
    const firstRow = Math.floor(relTop / rowH);
    const lastRow = Math.ceil((relTop + viewH) / rowH);
    const startRow = Math.max(0, firstRow - this._virtualOverscan);
    const endRow = Math.min(totalRows, lastRow + this._virtualOverscan);
    const start = Math.min(total, startRow * cols);
    const end = Math.min(total, endRow * cols);

    if (!force && start === this._virtualStart && end === this._virtualEnd) return false;

    this._virtualStart = start;
    this._virtualEnd = end;
    this._spacerTop.style.height = `${startRow * rowH}px`;
    this._spacerBottom.style.height = `${Math.max(0, totalRows - endRow) * rowH}px`;
    this._virtualRendered = items.slice(start, end);
    this._kl.update(this._virtualRendered);
    this._paintSelection();
    this._paintRoving();
    this._virtualTop = scrollEl.scrollTop;
    return true;
  }

  _rowsInOrder() {
    return this._virtualRendered.map((it) => this._kl.get(this._keyOf(it))).filter(Boolean);
  }

  _paintSelection() {
    for (const item of this._virtualRendered) {
      const key = this._keyOf(item);
      const cell = this._kl.get(key);
      if (!cell) continue;
      const on = this._selection.has(key);
      cell.setAttribute('aria-selected', on ? 'true' : 'false');
      cell.dataset.selected = on ? 'true' : 'false';
    }
  }

  _paintRoving() {
    const rows = this._rowsInOrder();
    if (!rows.length) return;
    let at = rows.findIndex((el) => el.dataset.id === String(this._focusId));
    if (at < 0) {
      at = 0;
      this._focusId = rows[0].dataset.id;
    }
    this._roving.index = at;
    this._roving.sync();
  }

  _itemAt(raw) {
    if (this._byId.has(raw)) return this._byId.get(raw);
    const key = this._sid.get(String(raw));
    return key === undefined ? null : this._byId.get(key);
  }

  /** 当前列数：靠同一 offsetTop 的格子数算，窗口缩放后自然跟着变 */
  _columns() {
    if (this._virtualActive() && this._virtualCols) return this._virtualCols;
    const rows = this._rowsInOrder();
    if (!rows.length) return 1;
    const top = rows[0].offsetTop;
    let n = 0;
    for (const el of rows) {
      if (el.offsetTop !== top) break;
      n += 1;
    }
    return Math.max(1, n);
  }

  /** 用户交互后的统一出口：程序化 select() 不走这里，因此不会发事件 */
  _commitSelection(previous, source, { notify = true } = {}) {
    const next = this._selection.ids;
    if (next.join('\u0001') === previous.join('\u0001')) return;
    this.emit('change', {
      value: next, previous, source: 'user', origin: source,
    });
    if (notify) {
      this.emit('action', {
        action: 'select',
        id: next.length ? next[next.length - 1] : null,
        ids: next,
        item: this._itemAt(next[next.length - 1]),
      });
    }
  }

  _userSelect(raw, { additive = false, range = false, source = 'click' } = {}) {
    const item = this._itemAt(raw);
    if (!item || item.disabled) return;
    const id = this._keyOf(item);
    const previous = this._selection.ids;
    this._selection.select(id, { additive, range, source });
    this._focusId = id;
    this._commitSelection(previous, source);
  }

  _onFocusMove(el) {
    if (!el) return;
    const item = this._itemAt(el.dataset.id);
    if (!item || item.disabled) return;
    const id = this._keyOf(item);
    this._focusId = id;
    this._userSelect(id, { source: 'key' });
  }

  _onClick(ev) {
    const cell = ev.target && ev.target.closest ? ev.target.closest('.ag-cell') : null;
    if (!cell) return;
    const item = this._itemAt(cell.dataset.id);
    if (!item || item.disabled) return;
    const id = this._keyOf(item);

    const rows = this._rowsInOrder();
    const at = rows.indexOf(cell);
    if (at >= 0) {
      this._roving.index = at;
      this._roving.sync();
    }
    if (typeof cell.focus === 'function') cell.focus();

    if (ev.shiftKey) {
      this._userSelect(id, { range: true, additive: ev.ctrlKey || ev.metaKey, source: 'click' });
      return;
    }
    if (ev.ctrlKey || ev.metaKey) {
      const previous = this._selection.ids;
      this._selection.toggle(id, { source: 'click' });
      this._focusId = id;
      this._commitSelection(previous, 'click');
      return;
    }
    this._userSelect(id, { source: 'click' });
  }

  _cellHit(ev) {
    const cell = ev.target && ev.target.closest ? ev.target.closest('.ag-cell') : null;
    if (!cell) return null;
    const item = this._itemAt(cell.dataset.id);
    return item ? { cell, item } : null;
  }

  _onDblClick(ev) {
    const hit = this._cellHit(ev);
    if (!hit || hit.item.disabled) return;
    const id = this._keyOf(hit.item);
    this._focusId = id;
    this.emit('action', { action: 'open', id, item: hit.item });
  }

  _onContextMenu(ev) {
    ev.preventDefault();
    const hit = this._cellHit(ev);
    if (!hit) {
      this.emit('action', { action: 'menu', id: null, ids: [], x: ev.clientX, y: ev.clientY });
      return;
    }
    if (hit.item.disabled) return;
    const id = this._keyOf(hit.item);
    // 右键未选项 → 先单选；右键已选项 → 保留现有多选，菜单对整组生效
    if (!this._selection.has(id)) {
      const previous = this._selection.ids;
      this._selection.select(id, { source: 'context' });
      this._focusId = id;
      this._commitSelection(previous, 'context', { notify: false });
    } else this._focusId = id;
    this.emit('action', {
      action: 'menu', id, ids: this._selection.ids, item: hit.item, x: ev.clientX, y: ev.clientY,
    });
  }

  _onDragStart(ev) {
    if (!this.opts.draggable) return;
    const hit = this._cellHit(ev);
    if (!hit || hit.item.disabled) {
      ev.preventDefault();
      return;
    }
    const id = this._keyOf(hit.item);
    const ids = this._selection.has(id) && this._selection.ids.length
      ? this._selection.ids.slice()
      : [id];
    if (ev.dataTransfer) {
      ev.dataTransfer.effectAllowed = 'copyMove';
      const text = JSON.stringify(ids);
      try { ev.dataTransfer.setData('text/plain', text); } catch { /* 只读环境 */ }
      try { ev.dataTransfer.setData('application/x-wb-list', text); } catch { /* 只读环境 */ }
    }
    this.emit('action', { action: 'dragstart', id, ids, item: hit.item });
  }

  _onKey(ev) {
    if (ev.isComposing) return;
    const cell = ev.target && ev.target.closest ? ev.target.closest('.ag-cell') : null;
    if (!cell) return;
    const rows = this._rowsInOrder();
    const at = rows.indexOf(cell);
    if (at < 0) return;

    if (ev.key === 'Enter') {
      const item = this._itemAt(cell.dataset.id);
      if (!item || item.disabled) return;
      ev.preventDefault();
      this.emit('action', { action: 'open', id: this._keyOf(item), item });
      return;
    }

    if (ev.key !== 'ArrowUp' && ev.key !== 'ArrowDown') return;
    ev.preventDefault();
    const cols = this._columns();
    const target = ev.key === 'ArrowDown' ? at + cols : at - cols;
    if (target < 0 || target >= rows.length) return;
    this._roving.focus(target);
  }

  update() {
    const o = this.opts;
    const items = (Array.isArray(o.items) ? o.items : []).filter((it) => it != null);
    this._items = items;
    this._byId = new Map(items.map((it) => [this._keyOf(it), it]));
    this._sid = new Map(items.map((it) => [String(this._keyOf(it)), this._keyOf(it)]));

    this._multi = o.multi !== false;
    if (this._multi) this._grid.setAttribute('aria-multiselectable', 'true');
    else this._grid.removeAttribute('aria-multiselectable');

    if (o.cellSize != null) {
      this._grid.style.setProperty('--ag-size', typeof o.cellSize === 'number'
        ? `${o.cellSize}px` : String(o.cellSize));
    }

    if (this._virtualActive()) {
      this._renderVirtualWindow(true);
    } else {
      this._virtualStart = 0;
      this._virtualEnd = items.length;
      this._virtualRendered = items;
      this._spacerTop.style.height = '0px';
      this._spacerBottom.style.height = '0px';
      this._kl.update(items);
      this._paintSelection();
      this._paintRoving();
    }

    if (o.label || o.ariaLabel) {
      this._grid.setAttribute('aria-label', String(o.label || o.ariaLabel));
    }
  }

  get selected() { return this._selection.ids; }

  select(id, opts = {}) {
    this._selection.select(id, opts);
    this._focusId = id;
    return this;
  }

  /** 把某个条目滚到可见区（block: start / center / nearest） */
  scrollTo(id, { block = 'nearest', behavior = 'auto' } = {}) {
    const key = this._keyOf(id);
    let cell = this._kl.get(key) || this._kl.get(String(key));
    if (!cell && this._virtualActive()) {
      const item = this._itemAt(id);
      const at = item ? this._items.indexOf(item) : -1;
      const cols = this._columns();
      if (at >= 0 && this._rowHeight) {
        const row = Math.floor(at / cols);
        this._scrollEl.scrollTop = this._gridTopInScroll() + row * this._rowHeight;
        this._renderVirtualWindow(true);
        cell = this._kl.get(key) || this._kl.get(String(key));
      }
    }
    if (!cell || typeof cell.scrollIntoView !== 'function') return this;
    cell.scrollIntoView({ block, behavior });
    return this;
  }

  dispose() {
    if (this._virtualPending) {
      try {
        if (this._virtualPendingKind === 'raf' && typeof cancelAnimationFrame === 'function') {
          cancelAnimationFrame(this._virtualPending);
        } else clearTimeout(this._virtualPending);
      } catch { /* 忽略 */ }
    }
    if (typeof this._selSub === 'function') this._selSub();
    if (this._ownsSelection) this._selection.dispose();
    this._kl.dispose();
    super.dispose();
  }
}

define('AssetGrid', AssetGrid);
