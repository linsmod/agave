/*!
 * breadcrumb.js · 面包屑
 * ------------------------------------------------------------------
 * 一行路径：除最后一项外都可点，最后一项是当前位置（aria-current="page"）。
 * 用 KeyedList 就地更新：路径变化时只补/删/改单元格，不整体重建。
 *
 * 条目：{ id?, label, action?, disabled? }；点击发 action { action, item, index }。
 * 组件自身不认识业务层级，也不猜"能不能跳转"。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { KeyedList } from '../core/behaviors/keyed-list.js';

const STYLES = `
:host { display: block; min-width: 0; }
.bc-nav { min-width: 0; }
.bc {
  display: flex; align-items: center; flex-wrap: nowrap;
  min-width: 0; margin: 0; padding: 0; list-style: none;
  font-size: var(--wb-fs-xs); line-height: var(--wb-ctl-h);
}
.bc-cell {
  display: flex; align-items: center; min-width: 0;
}
.bc-sep {
  flex: 0 0 auto; padding: 0 5px;
  color: var(--wb-txt-4); user-select: none;
}
.bc-sep[hidden] { display: none; }
.bc-btn {
  max-width: 220px; margin: 0; padding: 0 3px;
  border: 0; border-radius: var(--wb-r-s); background: transparent;
  color: var(--wb-txt-3); font: inherit; font-size: inherit;
  white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
  cursor: pointer;
}
.bc-btn:hover { color: var(--wb-txt); background: var(--wb-bg-3); }
.bc-btn[data-current="true"] {
  color: var(--wb-txt); font-weight: 600; cursor: default; background: transparent;
}
.bc-btn[disabled] { opacity: .45; cursor: not-allowed; }
`;

export class Breadcrumb extends Control {
  static styles = [STYLES];

  build() {
    const nav = document.createElement('nav');
    nav.className = 'bc-nav';
    nav.setAttribute('role', 'navigation');
    nav.setAttribute('aria-label', String(this.opts.label || '路径'));

    const list = document.createElement('ol');
    list.className = 'bc';
    list.setAttribute('role', 'list');
    nav.append(list);
    this.shadow.append(nav);

    this._nav = nav;
    this._list = list;
    this._items = [];

    this._list.addEventListener('click', (ev) => {
      const btn = ev.target && ev.target.closest ? ev.target.closest('.bc-btn') : null;
      if (!btn || btn.disabled || btn.dataset.current === 'true') return;
      const i = Number(btn.dataset.index);
      const item = this._items[i];
      if (!item) return;
      this.emit('action', {
        action: item.action || 'navigate',
        item,
        index: i,
      });
    }, { signal: this._ac.signal });

    this._list.addEventListener('keydown', (ev) => {
      if (ev.key !== 'ArrowLeft' && ev.key !== 'ArrowRight') return;
      const btn = ev.target && ev.target.closest ? ev.target.closest('.bc-btn') : null;
      if (!btn) return;
      ev.preventDefault();
      const btns = [...this._list.querySelectorAll('.bc-btn')].filter((b) => !b.disabled);
      const at = btns.indexOf(btn);
      const next = btns[at + (ev.key === 'ArrowRight' ? 1 : -1)];
      if (next) next.focus();
    }, { signal: this._ac.signal });

    this._kl = new KeyedList({
      container: list,
      key: (item) => item.__k,
      signature: (item) => `${item.label}\u0001${item.disabled ? 1 : 0}`,
      renderRow: (item) => this._renderCell(item),
      patchRow: (row, item) => this._patchCell(row, item),
    });

    this.update();
  }

  _renderCell(item) {
    const cell = document.createElement('li');
    cell.className = 'bc-cell';
    cell.setAttribute('role', 'listitem');

    const sep = document.createElement('span');
    sep.className = 'bc-sep';
    sep.setAttribute('aria-hidden', 'true');
    sep.textContent = '›';

    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'bc-btn';
    btn.textContent = item.label == null ? '' : String(item.label);
    btn.disabled = !!item.disabled;

    cell.append(sep, btn);
    if (item.id != null) cell.dataset.id = String(item.id);
    return cell;
  }

  _patchCell(row, item) {
    const btn = row.querySelector('.bc-btn');
    if (!btn) return;
    const label = item.label == null ? '' : String(item.label);
    if (btn.textContent !== label) btn.textContent = label;
    btn.disabled = !!item.disabled;
    if (item.id != null) row.dataset.id = String(item.id);
    else delete row.dataset.id;
  }

  /** 当前项 / 分隔符 / index 只在同步阶段改，不重建行 */
  _paint() {
    const cells = this._list.children;
    const total = this._items.length;
    for (let i = 0; i < cells.length; i += 1) {
      const cell = cells[i];
      const btn = cell.querySelector('.bc-btn');
      const sep = cell.querySelector('.bc-sep');
      if (!btn) continue;
      const item = this._items[i] || {};
      const current = i === total - 1;
      btn.dataset.index = String(i);
      btn.dataset.current = current ? 'true' : 'false';
      if (current) btn.setAttribute('aria-current', 'page');
      else btn.removeAttribute('aria-current');
      if (sep) sep.hidden = i === 0;
      if (item.id != null) cell.dataset.id = String(item.id);
      else delete cell.dataset.id;
    }
  }

  update() {
    const items = (Array.isArray(this.opts.items) ? this.opts.items : []).filter(Boolean);
    this._items = items;

    // KeyedList 只能看到单个 item，所以键在归一阶段算好：
    // 有 id 用 id，没有就把"位置 + 标签"当键（标签变了就换一行，语义上等价于重建该项）
    const rows = items.map((it, i) => ({
      __k: it.id != null ? `id:${it.id}` : `i${i}:${it.label}`,
      label: it.label,
      disabled: !!it.disabled,
      id: it.id,
    }));

    this._kl.update(rows);
    this._paint();

    if (this.opts.label != null) {
      this._nav.setAttribute('aria-label', String(this.opts.label));
    }
  }

  get items() { return this._items.slice(); }

  set items(list) {
    this.opts.items = list;
    this.update();
  }
}

define('Breadcrumb', Breadcrumb);
