/*!
 * list-view.js · 列表
 * ------------------------------------------------------------------
 * KeyedList（就地更新） + Selection（含 range） + RovingFocus（单一 tabindex）。
 * 键盘：↑↓ / Home / End 移动并选中，Enter 触发 open。
 * 多选：Ctrl/Cmd 点选切换、Shift 点选连选（顺序 = 当前列表顺序）。
 *
 * 条目：{ id, label, desc?, disabled? }；也可以给 renderRow(item) 自定义行内容，
 * 此时行容器与 aria 仍由 ListView 负责，应用只返回内容节点或填充回调。
 * 自定义内容在本控件 shadow 里，宿主样式表够不着：应用可另给 styleText 一段
 * 只含自己类名的 CSS（颜色/尺寸仍走 --wb-*），本控件把它注入 shadow。
 *
 * 交互事件：
 * - 双击行 → action:'open'（{id, item}，禁用项不发）。
 * - 右键 → preventDefault 后发 action:'menu'（命中项 {id, ids, item, x, y}，
 *   空白 {id:null, ids:[], x, y}）。命中未选中项时先单选它，命中已选项时
 *   保留现有多选，菜单因此能对整组选择生效。
 * - draggable:true 时行可拖：dataTransfer 写 text/plain + application/x-wb-list
 *   （id 数组的 JSON），并发 action:'dragstart'（{id, ids, item}）。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { KeyedList } from '../core/behaviors/keyed-list.js';
import { RovingFocus } from '../core/behaviors/roving-focus.js';
import { createSelection } from '../core/services/selection.js';

const STYLES = `
:host { display: block; min-width: 0; }
.lv {
  min-width: 0; padding: 2px 0; outline: none;
}
.lv-rows { min-width: 0; }
.lv-space { pointer-events: none; }
.lv-row {
  display: flex; align-items: center; gap: 8px;
  min-width: 0; padding: 4px 8px;
  border-radius: var(--wb-r-s);
  color: var(--wb-txt-2); font-size: var(--wb-fs-s);
  cursor: default; user-select: none;
}
.lv-row:hover { background: var(--wb-bg-2); }
.lv-row[data-selected="true"] {
  background: var(--wb-accent-dim); color: var(--wb-accent-hi);
}
.lv-row[aria-disabled="true"] { opacity: .45; cursor: not-allowed; }

.lv-main { flex: 1 1 auto; min-width: 0; }
.lv-label { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.lv-desc { color: var(--wb-txt-4); font-size: var(--wb-fs-2xs); }
.lv-badge { flex: 0 0 auto; color: var(--wb-txt-4); font-size: var(--wb-fs-2xs); font-family: var(--wb-mono); }
`;

export class ListView extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;

    // 应用给的自定义行内容在本控件 shadow 里，宿主样式表够不着；
    // styleText 让应用把行内布局注入进来（只清色值，不碰控件自身样式）。
    if (typeof o.styleText === 'string' && o.styleText.trim()) {
      const st = document.createElement('style');
      st.textContent = o.styleText;
      this.shadow.append(st);
    }

    const list = document.createElement('div');
    list.className = 'lv';
    list.setAttribute('role', 'listbox');
    list.setAttribute('aria-label', String(o.label || o.ariaLabel || '列表'));

    const spacerTop = document.createElement('div');
    spacerTop.className = 'lv-space';
    spacerTop.setAttribute('aria-hidden', 'true');
    spacerTop.style.height = '0px';
    const rows = document.createElement('div');
    rows.className = 'lv-rows';
    const spacerBottom = document.createElement('div');
    spacerBottom.className = 'lv-space';
    spacerBottom.setAttribute('aria-hidden', 'true');
    spacerBottom.style.height = '0px';
    list.append(spacerTop, rows, spacerBottom);
    this.shadow.append(list);

    this._list = list;
    this._rowsEl = rows;
    this._spacerTop = spacerTop;
    this._spacerBottom = spacerBottom;
    this._virtualCfg = o.virtual && typeof o.virtual === 'object' ? o.virtual : (o.virtual ? {} : null);
    this._scrollEl = this._virtualCfg ? (this._virtualCfg.scroll || null) : null;
    this._virtualOverscan = Number(this._virtualCfg && this._virtualCfg.overscan) || 6;
    this._virtualThreshold = Number(this._virtualCfg && this._virtualCfg.threshold) || 120;
    this._rowHeight = Number(this._virtualCfg && this._virtualCfg.rowHeight) || 0;
    this._virtualStart = 0;
    this._virtualEnd = 0;
    this._virtualBaseTop = null;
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
      container: rows,
      key: (item) => this._keyOf(item),
      signature: (item) => this._sigOf(item),
      renderRow: (item) => this._renderRow(item),
      patchRow: (row, item) => this._patchRow(row, item),
    });

    this._roving = RovingFocus.attach(this, {
      container: list,
      getItems: () => this._rowsInOrder(),
      orientation: 'vertical',
      wrap: true,
      onChange: (index, el) => this._onFocusMove(el),
    });

    const sig = this._ac.signal;
    if (this._scrollEl) {
      this._scrollEl.addEventListener('scroll', () => this._scheduleVirtualRender(), { signal: sig });
    }
    list.addEventListener('click', (ev) => this._onClick(ev), { signal: sig });
    list.addEventListener('dblclick', (ev) => this._onDblClick(ev), { signal: sig });
    list.addEventListener('auxclick', (ev) => this._onAuxClick(ev), { signal: sig });
    list.addEventListener('contextmenu', (ev) => this._onContextMenu(ev), { signal: sig });
    list.addEventListener('dragstart', (ev) => this._onDragStart(ev), { signal: sig });
    list.addEventListener('keydown', (ev) => {
      if (ev.isComposing || ev.key !== 'Enter') return;
      const row = ev.target && ev.target.closest ? ev.target.closest('.lv-row') : null;
      if (!row) return;
      const item = this._itemAt(row.dataset.id);
      if (!item || item.disabled) return;
      ev.preventDefault();
      const id = this._keyOf(item);
      this._focusId = id;
      this.emit('action', { action: 'open', id, item });
    }, { signal: sig });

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
    return `${item.label}\u0001${item.desc || ''}\u0001${item.badge || ''}\u0001${item.disabled ? 1 : 0}\u0001${item.sig || ''}`;
  }

  _renderRow(item) {
    const row = document.createElement('div');
    row.className = 'lv-row';
    row.setAttribute('role', 'option');
    row.setAttribute('aria-selected', 'false');
    row.dataset.id = String(this._keyOf(item));
    row.setAttribute('aria-disabled', item && item.disabled ? 'true' : 'false');
    if (this.opts.draggable) row.draggable = !(item && item.disabled);

    const main = document.createElement('div');
    main.className = 'lv-main';

    const custom = typeof this.opts.renderRow === 'function' ? this.opts.renderRow(item) : null;
    if (custom && custom.nodeType === 1) {
      main.append(custom);
      row.dataset.custom = 'true';
    } else {
      const label = document.createElement('div');
      label.className = 'lv-label';
      label.textContent = item && item.label != null ? String(item.label) : String(this._keyOf(item));
      main.append(label);
      row.dataset.custom = 'false';
    }

    row.append(main);

    const desc = item && item.desc != null ? String(item.desc) : '';
    if (desc) {
      const d = document.createElement('div');
      d.className = 'lv-desc';
      d.textContent = desc;
      main.append(d);
    }

    const badge = item && item.badge != null ? String(item.badge) : '';
    if (badge) {
      const b = document.createElement('span');
      b.className = 'lv-badge';
      b.textContent = badge;
      row.append(b);
    }

    return row;
  }

  _patchRow(row, item) {
    row.setAttribute('aria-disabled', item && item.disabled ? 'true' : 'false');
    if (row.dataset.custom === 'true') return;
    const label = row.querySelector('.lv-label');
    if (label) {
      const text = item && item.label != null ? String(item.label) : String(this._keyOf(item));
      if (label.textContent !== text) label.textContent = text;
    }
    const desc = row.querySelector('.lv-desc');
    if (desc && item && item.desc != null && desc.textContent !== String(item.desc)) {
      desc.textContent = String(item.desc);
    }
  }

  _virtualActive() {
    return !!(this._scrollEl && this._items.length > this._virtualThreshold);
  }

  _listTopInScroll() {
    if (this._virtualBaseTop != null) return this._virtualBaseTop;
    let top = 0;
    try {
      top = this._list.getBoundingClientRect().top - this._scrollEl.getBoundingClientRect().top
        + this._scrollEl.scrollTop;
    } catch { top = 0; }
    this._virtualBaseTop = top + 2;
    return this._virtualBaseTop;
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

    if (!this._rowHeight) {
      const probeEnd = Math.min(total, 12);
      this._kl.update(items.slice(0, probeEnd));
      const row = this._rowsEl.firstElementChild;
      let h = 0;
      if (row) {
        try { h = row.getBoundingClientRect().height || 0; } catch { h = 0; }
        if (!(h > 0)) h = row.offsetHeight || 0;
      }
      this._rowHeight = h > 0 ? h : 24;
    }

    const rowH = this._rowHeight;
    const scrollEl = this._scrollEl;
    const viewH = scrollEl.clientHeight || 600;
    const relTop = Math.max(0, scrollEl.scrollTop - this._listTopInScroll());
    const first = Math.floor(relTop / rowH);
    const last = Math.ceil((relTop + viewH) / rowH);
    let start = Math.max(0, first - this._virtualOverscan);
    let end = Math.min(total, last + this._virtualOverscan);
    if (end < start) end = start;

    if (!force && start === this._virtualStart && end === this._virtualEnd) return false;

    const keepTop = scrollEl.scrollTop;
    this._virtualStart = start;
    this._virtualEnd = end;
    this._spacerTop.style.height = `${start * rowH}px`;
    this._spacerBottom.style.height = `${Math.max(0, total - end) * rowH}px`;
    this._virtualRendered = items.slice(start, end);
    this._kl.update(this._virtualRendered);
    this._paintSelection();
    this._paintRoving();
    // Agave 在虚拟窗口替换行节点后会把共享滚动容器位置重置为 0；保持窗口渲染前的滚动位置。
    if (scrollEl.scrollTop !== keepTop) scrollEl.scrollTop = keepTop;
    this._virtualTop = keepTop;
    return true;
  }

  _rowsInOrder() {
    return this._virtualRendered.map((it) => this._kl.get(this._keyOf(it))).filter(Boolean);
  }

  _paintSelection() {
    for (const item of this._virtualRendered) {
      const key = this._keyOf(item);
      const row = this._kl.get(key);
      if (!row) continue;
      const on = this._selection.has(key);
      row.setAttribute('aria-selected', on ? 'true' : 'false');
      row.dataset.selected = on ? 'true' : 'false';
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

  _select(id, { additive = false, range = false, source = 'api', mods = null } = {}) {
    const item = this._itemAt(id);
    if (!item || item.disabled) return;
    const key = this._keyOf(item);
    const before = this._selection.ids.join('\u0001');
    this._selection.select(key, { additive, range, source });
    this._focusId = key;
    if (this._selection.ids.join('\u0001') !== before) {
      this.emit('action', { action: 'select', id: key, ids: this._selection.ids, item, mods });
    }
  }

  _onFocusMove(el) {
    if (!el) return;
    const item = this._itemAt(el.dataset.id);
    if (!item || item.disabled) return;
    const id = this._keyOf(item);
    this._focusId = id;
    this._select(id, { source: 'key' });
  }

  _onClick(ev) {
    const row = ev.target && ev.target.closest ? ev.target.closest('.lv-row') : null;
    if (!row) return;
    const item = this._itemAt(row.dataset.id);
    if (!item || item.disabled) return;
    const id = this._keyOf(item);

    const rows = this._rowsInOrder();
    const at = rows.indexOf(row);
    if (at >= 0) {
      this._roving.index = at;
      this._roving.sync();
    }
    if (typeof row.focus === 'function') row.focus();

    const mods = {
      shiftKey: ev.shiftKey,
      ctrlKey: ev.ctrlKey,
      metaKey: ev.metaKey,
      altKey: ev.altKey,
    };
    if (ev.shiftKey) this._select(id, { range: true, additive: ev.ctrlKey || ev.metaKey, source: 'click', mods });
    else if (ev.ctrlKey || ev.metaKey) {
      this._selection.toggle(id, { source: 'click' });
      this._focusId = id;
      this.emit('action', { action: 'select', id, ids: this._selection.ids, item, mods });
    } else this._select(id, { source: 'click', mods });
  }

  _onAuxClick(ev) {
    if (ev.button !== 1) return;
    const row = ev.target && ev.target.closest ? ev.target.closest('.lv-row') : null;
    if (!row) return;
    const item = this._itemAt(row.dataset.id);
    if (!item || item.disabled) return;
    ev.preventDefault();
    this.emit('action', {
      action: 'open-background',
      id: this._keyOf(item),
      item,
      mods: { ctrlKey: false, metaKey: false, shiftKey: false, altKey: false, button: 1 },
    });
  }

  _rowHit(ev) {
    const row = ev.target && ev.target.closest ? ev.target.closest('.lv-row') : null;
    if (!row) return null;
    const item = this._itemAt(row.dataset.id);
    return item ? { row, item } : null;
  }

  _onDblClick(ev) {
    const hit = this._rowHit(ev);
    if (!hit || hit.item.disabled) return;
    const id = this._keyOf(hit.item);
    this._focusId = id;
    this.emit('action', { action: 'open', id, item: hit.item });
  }

  _onContextMenu(ev) {
    ev.preventDefault();
    const hit = this._rowHit(ev);
    if (!hit) {
      this.emit('action', { action: 'menu', id: null, ids: [], x: ev.clientX, y: ev.clientY });
      return;
    }
    if (hit.item.disabled) return;
    const id = this._keyOf(hit.item);
    // 右键未选项 → 先单选；右键已选项 → 保留现有多选，菜单对整组生效
    if (!this._selection.has(id)) this._select(id, { source: 'click' });
    else this._focusId = id;
    this.emit('action', {
      action: 'menu', id, ids: this._selection.ids, item: hit.item, x: ev.clientX, y: ev.clientY,
    });
  }

  _onDragStart(ev) {
    if (!this.opts.draggable) return;
    const hit = this._rowHit(ev);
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

  update() {
    const o = this.opts;
    const items = (Array.isArray(o.items) ? o.items : []).filter((it) => it != null);
    this._items = items;
    this._byId = new Map(items.map((it) => [this._keyOf(it), it]));
    this._sid = new Map(items.map((it) => [String(this._keyOf(it)), this._keyOf(it)]));

    this._multi = o.multi !== false;
    if (this._multi) this._list.setAttribute('aria-multiselectable', 'true');
    else this._list.removeAttribute('aria-multiselectable');

    if (this._virtualActive()) {
      if (this._scrollEl && this._scrollEl.scrollTop === 0) this._virtualBaseTop = null;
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
      this._list.setAttribute('aria-label', String(o.label || o.ariaLabel));
    }
  }

  get selected() { return this._selection.ids; }

  clearSelection() {
    this._selection.clear();
    this._focusId = null;
    this._paintSelection();
    return this;
  }

  select(id, opts = {}) {
    this._select(id, opts);
    return this;
  }

  /** 把某一行滚到可见区（block: start / center / nearest） */
  scrollTo(id, { block = 'nearest', behavior = 'auto' } = {}) {
    const key = this._keyOf(id);
    let row = this._kl.get(key) || this._kl.get(String(key));
    if (!row && this._virtualActive()) {
      const item = this._itemAt(id);
      const at = item ? this._items.indexOf(item) : -1;
      if (at >= 0 && this._rowHeight) {
        this._scrollEl.scrollTop = this._listTopInScroll() + at * this._rowHeight;
        this._renderVirtualWindow(true);
        row = this._kl.get(key) || this._kl.get(String(key));
      }
    }
    if (!row || typeof row.scrollIntoView !== 'function') return this;
    row.scrollIntoView({ block, behavior });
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

define('ListView', ListView);
