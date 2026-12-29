/*!
 * tree-view.js · 树
 * ------------------------------------------------------------------
 * 行用 KeyedList 就地更新（结构签名 = 层级 / 是否有子节点 / 标签），
 * 键盘导航交给 RovingFocus，选中走 Selection（含 range：Shift 连选），
 * 展开态交给注入的 Persist（没注入就只活在内存里）。
 *
 * 键盘：↑↓ 移动（并选中）、← 收起或回到父级、→ 展开或进入子级、
 *       Home/End 首尾、Enter 展开/触发 open。
 * 多选：Ctrl/Cmd 点选切换，Shift 点选按可见顺序连选。
 * 右键：preventDefault 后发 action:'menu'（命中项 {id, ids, node, x, y}，
 *       空白 {id:null, ids:[], x, y}）；命中未选项时先单选。
 * 拖放：HTML5 DnD，行上三个落点区（上 28% before / 下 28% after / 中间 inside），
 *       用 data-drop 画落点提示；移动完成后发 action: 'move'。
 *       externalDrop:true 时也接收来自 ListView/AssetGrid 的外部拖拽：dragover
 *       只高亮 inside，drop 后发 action:'drop'（{ids, targetId, node}），
 *       由应用调用模型；本控件不改外部数据。
 *
 * 数据：nodes = [{ id, label, disabled?, icon?, children?: [...] }]
 * 展开态键默认 tree:expanded，可用 persistKey 覆盖。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';
import { KeyedList } from '../core/behaviors/keyed-list.js';
import { RovingFocus } from '../core/behaviors/roving-focus.js';
import { createSelection } from '../core/services/selection.js';

const STYLES = `
:host { display: block; min-width: 0; }
.tv {
  min-width: 0; padding: 2px 0;
  outline: none;
}
.tv-row {
  position: relative;
  display: flex; align-items: center; gap: 4px;
  min-width: 0; height: calc(var(--wb-ctl-h) - 2px);
  padding: 0 6px 0 calc(6px + var(--tv-depth, 0) * 14px);
  border-radius: var(--wb-r-s);
  color: var(--wb-txt-2); font-size: var(--wb-fs-s);
  cursor: default; user-select: none;
}
.tv-row:hover { background: var(--wb-bg-2); }
.tv-row[data-selected="true"] {
  background: var(--wb-accent-dim); color: var(--wb-accent-hi);
}
.tv-row[data-selected="true"]:focus-visible {
  background: var(--wb-accent-dim);
}
.tv-row[aria-disabled="true"] { opacity: .45; cursor: not-allowed; }

.tv-chev {
  flex: 0 0 auto; display: inline-flex; align-items: center; justify-content: center;
  width: 14px; height: 14px; color: var(--wb-txt-3);
  transition: transform .12s;
}
.tv-row[data-has-children="false"] .tv-chev { visibility: hidden; }
.tv-row[data-expanded="true"] .tv-chev { transform: rotate(0deg); }
.tv-row[data-expanded="false"] .tv-chev { transform: rotate(-90deg); }

.tv-label {
  flex: 1 1 auto; min-width: 0;
  overflow: hidden; text-overflow: ellipsis; white-space: nowrap;
}
.tv-row[data-has-children="false"] .tv-label { padding-left: 0; }
.tv-row[data-has-children="true"] .tv-label { font-weight: 500; }

/* 落点提示：上/下为一条线，中间为目标行描边 */
.tv-row[data-drop="before"]::before,
.tv-row[data-drop="after"]::after {
  content: ''; position: absolute; left: 4px; right: 4px; height: 2px;
  border-radius: 1px; background: var(--wb-accent); z-index: 2;
}
.tv-row[data-drop="before"]::before { top: -1px; }
.tv-row[data-drop="after"]::after { bottom: -1px; }
.tv-row[data-drop="inside"] {
  outline: 1px dashed var(--wb-accent-line); outline-offset: -2px;
  background: var(--wb-accent-dim);
}

:host(.is-dragging) .tv-row { cursor: grabbing; }
`;

/** 落点判定：上 28% 之前、下 28% 之后、中间放进目标 */
const EDGE = 0.28;

export class TreeView extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;

    const list = document.createElement('div');
    list.className = 'tv';
    list.setAttribute('role', 'tree');
    list.setAttribute('aria-multiselectable', 'true');
    list.setAttribute('aria-label', String(o.label || o.ariaLabel || '树'));
    this.shadow.append(list);

    this._list = list;
    this._seq = 0;
    this._roots = [];
    this._byId = new Map();
    this._sid = new Map();       // String(id) → 原始 id：DOM dataset 永远是字符串
    this._parent = new Map();
    this._expanded = new Set();
    this._visibleEntries = [];
    this._nodesRef = null;
    this._persist = null;
    this._focusId = null;
    this._dragId = null;
    this._ownsSelection = !o.selection;

    this._selection = o.selection || createSelection({
      multi: true,
      order: () => this._visibleIds(),
    });
    this._selSub = this._selection.subscribe(() => this._paintSelection());

    this._kl = new KeyedList({
      container: list,
      key: (entry) => entry.node.id,
      signature: (entry) => this._sigOf(entry),
      renderRow: (entry) => this._renderRow(entry),
      patchRow: (row, entry) => this._patchRow(row, entry),
    });

    this._roving = RovingFocus.attach(this, {
      container: list,
      getItems: () => this._rowsInOrder(),
      orientation: 'vertical',
      wrap: false,
      onChange: (index, el) => this._onFocusMove(el),
    });

    const sig = this._ac.signal;

    list.addEventListener('click', (ev) => this._onClick(ev), { signal: sig });
    list.addEventListener('contextmenu', (ev) => this._onContextMenu(ev), { signal: sig });
    list.addEventListener('keydown', (ev) => this._onKey(ev), { signal: sig });

    // 拖放：dragstart 记下来源；dragover 画落点；drop 改结构
    list.addEventListener('dragstart', (ev) => this._onDragStart(ev), { signal: sig });
    list.addEventListener('dragover', (ev) => this._onDragOver(ev), { signal: sig });
    list.addEventListener('dragleave', (ev) => this._onDragLeave(ev), { signal: sig });
    list.addEventListener('drop', (ev) => this._onDrop(ev), { signal: sig });
    list.addEventListener('dragend', () => this._clearDropHints(), { signal: sig });

    this.update();
  }

  /* ── 数据 ─────────────────────────────────────────────────── */

  _normalizeNodes(list) {
    const out = [];
    for (const raw of Array.isArray(list) ? list : []) {
      if (!raw) continue;
      const id = raw.id != null ? raw.id : `n${++this._seq}`;
      out.push({
        id,
        label: raw.label == null ? String(id) : String(raw.label),
        disabled: !!raw.disabled,
        icon: raw.icon || '',
        children: this._normalizeNodes(raw.children),
        raw,
      });
    }
    return out;
  }

  _rebuildIndex() {
    this._byId = new Map();
    this._sid = new Map();
    this._parent = new Map();
    const walk = (arr, parent) => {
      for (const node of arr) {
        this._byId.set(node.id, node);
        this._sid.set(String(node.id), node.id);
        this._parent.set(node.id, { parent, list: arr });
        walk(node.children, node);
      }
    };
    walk(this._roots, null);
  }

  /** dataset 里取回原始 id（数字 id 也能命中） */
  _canonId(raw) {
    if (this._byId.has(raw)) return raw;
    const hit = this._sid.get(String(raw));
    return hit === undefined ? raw : hit;
  }

  _allIds() {
    return new Set(this._byId.keys());
  }

  _visibleEntries_() {
    const out = [];
    const walk = (arr, depth, parent) => {
      for (const node of arr) {
        out.push({ node, depth, parent });
        if (node.children.length && this._expanded.has(node.id)) {
          walk(node.children, depth + 1, node);
        }
      }
    };
    walk(this._roots, 0, null);
    return out;
  }

  _visibleIds() {
    return this._visibleEntries.map((e) => e.node.id);
  }

  _rowsInOrder() {
    return this._visibleEntries
      .map((e) => this._kl.get(e.node.id))
      .filter(Boolean);
  }

  /* ── 展开态持久化 ─────────────────────────────────────────── */

  _readExpanded() {
    const o = this.opts;
    const fallback = Array.isArray(o.expanded) ? o.expanded.slice() : [];
    const p = o.persist;
    if (!p || typeof p.define !== 'function') return fallback;

    this._persist = p.define(o.persistKey || 'tree:expanded', {
      version: 1,
      def: fallback,
      sanitize: (saved, def) => {
        if (!Array.isArray(saved)) return def;
        const all = this._allIds();
        // 只把不存在的 id 丢掉，其余保留：一个坏 id 不该清空整份展开态
        return saved.filter((id) => all.has(id));
      },
    });
    return this._persist.get();
  }

  _saveExpanded() {
    if (this._persist) this._persist.set([...this._expanded]);
    this.opts.expanded = [...this._expanded];
  }

  /* ── 行渲染 ───────────────────────────────────────────────── */

  _sigOf(entry) {
    const { node, depth } = entry;
    return `${depth}\u0001${node.children.length ? 1 : 0}\u0001${node.disabled ? 1 : 0}\u0001${node.label}`;
  }

  _renderRow(entry) {
    const { node, depth } = entry;
    const row = document.createElement('div');
    row.className = 'tv-row';
    row.setAttribute('role', 'treeitem');
    row.setAttribute('aria-selected', 'false');
    row.dataset.id = String(node.id);
    row.dataset.depth = String(depth);
    row.dataset.hasChildren = node.children.length ? 'true' : 'false';
    row.style.setProperty('--tv-depth', String(depth));
    row.draggable = !node.disabled;

    const chev = document.createElement('span');
    chev.className = 'tv-chev';
    chev.setAttribute('aria-hidden', 'true');
    chev.innerHTML = iconSvg('chevron', 12);

    const label = document.createElement('span');
    label.className = 'tv-label';
    label.textContent = node.label;

    row.append(chev, label);
    return row;
  }

  _patchRow(row, entry) {
    const { node, depth } = entry;
    row.dataset.depth = String(depth);
    row.style.setProperty('--tv-depth', String(depth));
    row.dataset.hasChildren = node.children.length ? 'true' : 'false';
    row.draggable = !node.disabled;
    const label = row.querySelector('.tv-label');
    if (label && label.textContent !== node.label) label.textContent = node.label;
  }

  _paintSelection() {
    for (const { node } of this._visibleEntries) {
      const row = this._kl.get(node.id);
      if (!row) continue;
      const on = this._selection.has(node.id);
      row.setAttribute('aria-selected', on ? 'true' : 'false');
      row.dataset.selected = on ? 'true' : 'false';
    }
  }

  _paint() {
    for (const { node, depth } of this._visibleEntries) {
      const row = this._kl.get(node.id);
      if (!row) continue;
      const hasKids = node.children.length > 0;
      const open = this._expanded.has(node.id);

      row.setAttribute('aria-level', String(depth + 1));
      row.setAttribute('aria-disabled', node.disabled ? 'true' : 'false');
      row.dataset.hasChildren = hasKids ? 'true' : 'false';
      row.dataset.expanded = open ? 'true' : 'false';
      if (hasKids) row.setAttribute('aria-expanded', open ? 'true' : 'false');
      else row.removeAttribute('aria-expanded');

      const sel = this._selection.has(node.id);
      row.setAttribute('aria-selected', sel ? 'true' : 'false');
      row.dataset.selected = sel ? 'true' : 'false';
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

  /* ── 选择 ─────────────────────────────────────────────────── */

  _select(id, { additive = false, range = false, source = 'api', notify = true } = {}) {
    const node = this._byId.get(id);
    if (!node || node.disabled) return;
    const before = this._selection.ids.join('\u0001');
    this._selection.select(id, { additive, range, source });
    this._focusId = id;
    if (notify && this._selection.ids.join('\u0001') !== before) {
      this.emit('action', { action: 'select', id, ids: this._selection.ids, node });
    }
  }

  _onClick(ev) {
    const row = ev.target && ev.target.closest ? ev.target.closest('.tv-row') : null;
    if (!row) return;
    const id = this._canonId(row.dataset.id);
    const node = this._byId.get(id);
    if (!node || node.disabled) return;

    const rows = this._rowsInOrder();
    const at = rows.indexOf(row);
    if (at >= 0) {
      this._roving.index = at;
      this._roving.sync();
    }
    if (typeof row.focus === 'function') row.focus();

    if (ev.shiftKey) this._select(id, { range: true, additive: ev.ctrlKey || ev.metaKey, source: 'click' });
    else if (ev.ctrlKey || ev.metaKey) {
      this._selection.toggle(id, { source: 'click' });
      this._focusId = id;
      this.emit('action', { action: 'select', id, ids: this._selection.ids, node });
    } else this._select(id, { source: 'click' });
  }

  _onContextMenu(ev) {
    ev.preventDefault();
    const row = this._rowOfEvent(ev);
    if (!row) {
      this.emit('action', { action: 'menu', id: null, ids: [], node: null, x: ev.clientX, y: ev.clientY });
      return;
    }
    const id = this._canonId(row.dataset.id);
    const node = this._byId.get(id);
    if (!node || node.disabled) return;
    // 右键未选项 → 先单选；右键已选项 → 保留现有多选
    if (!this._selection.has(id)) this._select(id, { source: 'context', notify: false });
    else this._focusId = id;
    this.emit('action', {
      action: 'menu', id, ids: this._selection.ids, node, x: ev.clientX, y: ev.clientY,
    });
  }

  _onFocusMove(el) {
    if (!el) return;
    const id = this._canonId(el.dataset.id);
    const node = this._byId.get(id);
    if (!node || node.disabled) return;
    this._focusId = id;
    this._select(id, { source: 'key' });
  }

  /* ── 键盘 ─────────────────────────────────────────────────── */

  _rowOfEvent(ev) {
    return ev.target && ev.target.closest ? ev.target.closest('.tv-row') : null;
  }

  _onKey(ev) {
    if (ev.isComposing) return;
    const row = this._rowOfEvent(ev);
    if (!row) return;
    const id = this._canonId(row.dataset.id);
    const node = this._byId.get(id);
    if (!node) return;

    if (ev.key === 'ArrowLeft') {
      ev.preventDefault();
      if (node.children.length && this._expanded.has(id)) {
        this._toggleExpand(id);
        return;
      }
      const up = this._parent.get(id);
      if (up && up.parent) this._focusNode(up.parent.id);
      return;
    }

    if (ev.key === 'ArrowRight') {
      ev.preventDefault();
      if (node.children.length && !this._expanded.has(id)) {
        this._toggleExpand(id);
        return;
      }
      if (node.children.length) this._focusNode(node.children[0].id);
      return;
    }

    if (ev.key === 'Enter') {
      ev.preventDefault();
      if (node.children.length) {
        this._toggleExpand(id);
        return;
      }
      this.emit('action', { action: 'open', id, node });
    }
  }

  _focusNode(id) {
    const rows = this._rowsInOrder();
    const at = rows.findIndex((el) => el.dataset.id === String(id));
    if (at < 0) return false;
    this._focusId = id;
    this._roving.index = at;
    this._roving.sync();
    const row = rows[at];
    if (row && typeof row.focus === 'function') row.focus();
    return true;
  }

  _toggleExpand(id) {
    const node = this._byId.get(id);
    if (!node || !node.children.length) return false;
    const open = !this._expanded.has(id);
    if (open) this._expanded.add(id);
    else this._expanded.delete(id);
    this._saveExpanded();
    this.update();
    this._focusNode(id);
    this.emit('action', { action: open ? 'expand' : 'collapse', id, node });
    return true;
  }

  expand(id) {
    if (this._expanded.has(id)) return this;
    const node = this._byId.get(id);
    if (!node || !node.children.length) return this;
    this._expanded.add(id);
    this._saveExpanded();
    this.update();
    return this;
  }

  collapse(id) {
    if (!this._expanded.has(id)) return this;
    this._expanded.delete(id);
    this._saveExpanded();
    this.update();
    return this;
  }

  /** 一次写入整份展开态（展开全部 / 折叠全部 / 重置演示数据用） */
  setExpanded(ids) {
    const next = Array.isArray(ids) ? ids : [];
    this._expanded = new Set(next.filter((id) => this._byId.has(id)));
    this._saveExpanded();
    this.update();
    return this;
  }

  /** 程序化选中：只同步状态，不发 action（事件只属于用户交互） */
  select(id, opts = {}) {
    const key = this._canonId(id);
    const node = this._byId.get(key);
    if (!node || node.disabled) return this;
    this._selection.select(key, opts);
    this._focusId = key;
    this._paintRoving();
    return this;
  }

  /** 当前选中 id（数组副本） */
  get selected() { return this._selection.ids; }

  /* ── 拖放排序 ─────────────────────────────────────────────── */

  _dropPos(row, ev) {
    const r = row.getBoundingClientRect();
    const ratio = (ev.clientY - r.top) / (r.height || 1);
    if (ratio < EDGE) return 'before';
    if (ratio > 1 - EDGE) return 'after';
    return 'inside';
  }

  _clearDropHints(except = null) {
    for (const row of this._kl.rows()) {
      if (row === except) continue;
      delete row.dataset.drop;
    }
  }

  _onDragStart(ev) {
    const row = this._rowOfEvent(ev);
    if (!row) return;
    const id = this._canonId(row.dataset.id);
    const node = this._byId.get(id);
    if (!node || node.disabled) {
      ev.preventDefault();
      return;
    }
    this._dragId = id;
    this.el.classList.add('is-dragging');
    if (ev.dataTransfer) {
      ev.dataTransfer.effectAllowed = 'move';
      try { ev.dataTransfer.setData('text/plain', String(id)); } catch { /* 某些环境只读 */ }
    }
    this.emit('action', { action: 'dragstart', id, node });
  }

  _onDragOver(ev) {
    if (!this._dragId) {
      if (!this.opts.externalDrop || !this._externalTypes(ev)) return;
      const extRow = this._rowOfEvent(ev);
      if (!extRow) return;
      ev.preventDefault();
      if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'move';
      this._clearDropHints(extRow);
      if (extRow.dataset.drop !== 'inside') extRow.dataset.drop = 'inside';
      return;
    }
    const row = this._rowOfEvent(ev);
    if (!row) return;
    const id = this._canonId(row.dataset.id);
    if (String(id) === String(this._dragId)) return;

    ev.preventDefault();
    if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'move';
    const pos = this._dropPos(row, ev);
    this._clearDropHints(row);
    if (row.dataset.drop !== pos) row.dataset.drop = pos;
  }

  _onDragLeave(ev) {
    const row = this._rowOfEvent(ev);
    if (!row) return;
    const to = ev.relatedTarget;
    if (to && row.contains && row.contains(to)) return;
    delete row.dataset.drop;
  }

  _onDrop(ev) {
    if (!this._dragId) {
      if (!this.opts.externalDrop) return;
      const extRow = this._rowOfEvent(ev);
      if (!extRow) return;
      const ids = this._readDragIds(ev.dataTransfer);
      const targetId = this._canonId(extRow.dataset.id);
      this._clearDropHints();
      if (!ids.length) return;
      ev.preventDefault();
      this.emit('action', {
        action: 'drop', ids, targetId, node: this._byId.get(targetId) || null,
      });
      return;
    }
    const row = this._rowOfEvent(ev);
    if (!row) return;
    ev.preventDefault();
    const targetId = this._canonId(row.dataset.id);
    const pos = this._dropPos(row, ev);
    const dragId = this._dragId;
    this._dragId = null;
    this.el.classList.remove('is-dragging');
    this._clearDropHints();
    const moved = this._move(dragId, targetId, pos);
    if (moved) {
      this.emit('action', {
        action: 'move', id: dragId, targetId, position: pos,
      });
    }
  }

  _externalTypes(ev) {
    const dt = ev.dataTransfer;
    if (!dt || !dt.types) return false;
    const types = Array.from(dt.types);
    return types.includes('application/x-wb-list') || types.includes('text/plain');
  }

  _readDragIds(dt) {
    if (!dt) return [];
    let text = '';
    try { text = dt.getData('application/x-wb-list'); } catch { /* 只读环境 */ }
    if (!text) {
      try { text = dt.getData('text/plain'); } catch { /* 只读环境 */ }
    }
    const raw = String(text || '').trim();
    if (!raw) return [];
    try {
      const parsed = JSON.parse(raw);
      if (Array.isArray(parsed)) return parsed.map((x) => String(x)).filter(Boolean);
    } catch { /* 不是 JSON：按分隔符拆 */ }
    return raw.split(/[\n,]/).map((s) => s.trim()).filter(Boolean);
  }

  _isDescendant(node, ancestorId) {
    let cur = node;
    while (cur) {
      if (String(cur.id) === String(ancestorId)) return true;
      const up = this._parent.get(cur.id);
      cur = up ? up.parent : null;
    }
    return false;
  }

  _move(id, targetId, pos) {
    if (String(id) === String(targetId)) return false;
    const node = this._byId.get(id);
    const target = this._byId.get(targetId);
    if (!node || !target) return false;
    // 不能把节点拖进自己的子树
    if (this._isDescendant(target, id)) return false;

    const src = this._parent.get(id);
    if (!src) return false;
    const si = src.list.indexOf(node);
    if (si >= 0) src.list.splice(si, 1);

    if (pos === 'inside') {
      target.children.push(node);
    } else {
      const info = this._parent.get(targetId);
      if (!info) return false;
      const at = info.list.indexOf(target);
      if (at < 0) return false;
      info.list.splice(at + (pos === 'after' ? 1 : 0), 0, node);
    }

    this._rebuildIndex();
    this.update();
    this._focusNode(id);
    return true;
  }

  /* ── 更新 / 生命周期 ─────────────────────────────────────── */

  update() {
    const o = this.opts;

    if (o.nodes !== this._nodesRef) {
      this._nodesRef = o.nodes;
      this._roots = this._normalizeNodes(o.nodes);
      this._rebuildIndex();
      const saved = this._readExpanded();
      this._expanded = new Set(Array.isArray(saved) ? saved : []);
    }

    this._visibleEntries = this._visibleEntries_();
    this._kl.update(this._visibleEntries);
    this._paint();
    this._paintRoving();

    if (o.label || o.ariaLabel) {
      this._list.setAttribute('aria-label', String(o.label || o.ariaLabel));
    }
  }

  dispose() {
    if (typeof this._selSub === 'function') this._selSub();
    if (this._ownsSelection) this._selection.dispose();
    this._kl.dispose();
    super.dispose();
  }
}

define('TreeView', TreeView);
