/*!
 * segmented.js · 分段选择（2–4 项互斥）
 * ------------------------------------------------------------------
 * 语义是单选组：radiogroup > radio（aria-checked），键盘走 roving focus，
 * ←→ 移动并选中、Home/End 首尾。Space/Enter 由原生 <button> 给。
 *
 * 与 Tabs 的区别：Tabs 切的是"视图"，Segmented 选的是"值"，所以这里
 * 的 change 更像表单控件（value 是 item 的 v），并补一个 action: 'select'。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { RovingFocus } from '../core/behaviors/roving-focus.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; }
.seg {
  display: inline-flex; align-items: stretch;
  padding: 2px; gap: 2px;
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-1);
}
.seg-item {
  margin: 0; padding: 0 9px; height: calc(var(--wb-ctl-h) - 6px);
  border: 0; border-radius: var(--wb-r-s); background: transparent;
  color: var(--wb-txt-3); font: inherit; font-size: var(--wb-fs-xs);
  cursor: pointer; white-space: nowrap; user-select: none;
  transition: background .12s, color .12s;
}
.seg-item:hover { color: var(--wb-txt); background: var(--wb-bg-3); }
.seg-item[aria-checked="true"] {
  background: var(--wb-accent-dim); color: var(--wb-accent-hi);
  box-shadow: inset 0 0 0 1px var(--wb-accent-line);
}
.seg-item:disabled { opacity: .4; cursor: not-allowed; }
`;

export class Segmented extends Control {
  static styles = [STYLES];

  build() {
    const box = document.createElement('div');
    box.className = 'seg';
    box.setAttribute('role', 'radiogroup');
    this.shadow.append(box);

    this._box = box;
    this._items = [];
    this._sig = '';
    this._value = this.opts.value;

    this._roving = RovingFocus.attach(this, {
      container: box,
      getItems: () => this._items,
      orientation: 'horizontal',
      wrap: true,
      onChange: (index, el) => {
        if (!el) return;
        this._select(el.dataset.value, 'key');
      },
    });

    this.update();
  }

  _items_() {
    return Array.isArray(this.opts.items) ? this.opts.items : [];
  }

  _sigOf(items) {
    return items.map((it) => {
      const v = it && it.v !== undefined ? it.v : it;
      const t = it && it.t !== undefined ? it.t : v;
      return `${v}\u0001${t}\u0001${it && it.disabled ? 1 : 0}`;
    }).join('\u0002');
  }

  _render(items) {
    this._box.textContent = '';
    this._items = [];

    for (const it of items) {
      if (it == null) continue;
      const v = typeof it === 'object' && it.v !== undefined ? it.v : it;
      const t = typeof it === 'object' && it.t !== undefined ? it.t : v;
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'seg-item';
      btn.setAttribute('role', 'radio');
      btn.dataset.value = String(v);
      btn._wbValue = v;
      btn.textContent = String(t);
      if (it && it.disabled) btn.disabled = true;
      btn.addEventListener('click', () => this._select(v, 'click'), { signal: this._ac.signal });
      this._box.append(btn);
      this._items.push(btn);
    }
  }

  _find(v) {
    return this._items.find((el) => String(el._wbValue) === String(v) && !el.disabled) || null;
  }

  _select(v, origin) {
    const el = this._find(v);
    if (!el) return;
    const prev = this._value;
    if (Object.is(prev, v)) {
      this._paint();
      return;
    }
    this._value = v;
    this.opts.value = v;
    this._paint();
    this.emit('change', {
      value: v, previous: prev, source: 'user', origin,
    });
    this.emit('action', { action: 'select', value: v, previous: prev });
  }

  _paint() {
    for (const el of this._items) {
      const on = String(el._wbValue) === String(this._value);
      el.setAttribute('aria-checked', on ? 'true' : 'false');
    }
    const at = this._items.findIndex((el) => String(el._wbValue) === String(this._value) && !el.disabled);
    if (at >= 0) {
      this._roving.index = at;
      this._roving.sync();
    }
  }

  update() {
    const items = this._items_();
    const sig = this._sigOf(items);
    if (sig !== this._sig) {
      this._sig = sig;
      this._render(items);
    }

    const o = this.opts;
    if (o.value !== undefined) this._value = o.value;

    if (!this._find(this._value)) {
      const first = this._items.find((el) => !el.disabled);
      this._value = first ? first._wbValue : null;
      this.opts.value = this._value;
    }

    this._paint();
  }

  get value() { return this._value; }

  set value(v) {
    this.opts.value = v;
    this.update();
  }
}

define('Segmented', Segmented);
