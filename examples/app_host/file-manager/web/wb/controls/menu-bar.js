/*!
 * menu-bar.js · 菜单栏
 * ------------------------------------------------------------------
 * 顶级项是原生 <button role="menuitem">，子菜单交给
 * core/services/overlay.js（定位、翻边、点外关闭、Esc、焦点归还），
 * 控件只画条目并管键盘：
 *   ← →   在顶级之间移动（菜单已开时顺手切换）
 *   ↓/Enter/Space 打开当前顶级
 *   ↑↓/Home/End   在子菜单里移动（RovingFocus）
 *   Enter 选择、Esc 关闭（Esc 由 Overlay 的栈统一处理）
 *
 * 结构：items = [{ id, label, disabled, items: [{ label, action, hint, icon,
 *   danger, disabled, separator }] }]
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';
import { RovingFocus } from '../core/behaviors/roving-focus.js';
import { getOverlay } from '../core/services/overlay.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; }
.mb {
  display: flex; align-items: stretch; gap: 2px;
  min-width: 0;
}
.mb-item {
  display: inline-flex; align-items: center; justify-content: center; gap: 4px;
  margin: 0; padding: 0 10px; height: var(--wb-ctl-h);
  border: 1px solid transparent; border-radius: var(--wb-r-m);
  background: transparent; color: var(--wb-txt-2);
  font: inherit; font-size: var(--wb-fs-s); cursor: pointer;
  white-space: nowrap; user-select: none;
  transition: background .12s, color .12s;
}
.mb-chev { display: inline-flex; align-items: center; color: var(--wb-txt-3); }
.mb-item:hover { background: var(--wb-bg-3); color: var(--wb-txt); }
.mb-item[aria-expanded="true"] {
  background: var(--wb-accent-dim); color: var(--wb-accent-hi);
  border-color: var(--wb-accent-line);
}
.mb-item:disabled { opacity: .45; cursor: not-allowed; }

.mb-menu {
  min-width: 178px; max-width: 300px; padding: 4px;
  border: 1px solid var(--wb-line-2); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2);
  box-shadow: 0 12px 30px color-mix(in srgb, var(--wb-bg-0) 62%, transparent);
}
.mb-menu[hidden] { display: none; }

.mb-opt {
  display: flex; align-items: center; gap: 8px; width: 100%;
  margin: 0; padding: 5px 8px;
  border: 0; border-radius: var(--wb-r-s); background: transparent;
  color: var(--wb-txt); font: inherit; font-size: var(--wb-fs-s);
  text-align: left; cursor: pointer;
}
.mb-opt:hover, .mb-opt:focus-visible { background: var(--wb-bg-4); }
.mb-opt:disabled { opacity: .4; cursor: not-allowed; }
.mb-opt[data-danger="true"] { color: var(--wb-danger); }

.mb-icon { display: inline-flex; flex: 0 0 auto; color: var(--wb-txt-3); }
.mb-icon:empty { display: none; }
.mb-label { flex: 1 1 auto; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.mb-hint { flex: 0 0 auto; color: var(--wb-txt-4); font-size: var(--wb-fs-2xs); font-family: var(--wb-mono); }

.mb-sep { height: 1px; margin: 4px 2px; background: var(--wb-line); }
`;

export class MenuBar extends Control {
  static styles = [STYLES];

  build() {
    const bar = document.createElement('div');
    bar.className = 'mb';
    bar.setAttribute('role', 'menubar');
    if (this.opts.label) bar.setAttribute('aria-label', String(this.opts.label));

    const menu = document.createElement('div');
    menu.className = 'mb-menu';
    menu.setAttribute('role', 'menu');
    menu.hidden = true;

    this.shadow.append(bar, menu);
    this._bar = bar;
    this._menu = menu;
    this._btns = [];
    this._itemEls = [];
    this._sig = '';
    this._handle = null;
    this._openAt = -1;

    this._roving = RovingFocus.attach(this, {
      container: bar,
      getItems: () => this._btns,
      orientation: 'horizontal',
      wrap: true,
      onChange: (index) => {
        // 菜单已经开着时，←→ 直接切到相邻顶级的下拉，和桌面菜单一致
        if (this._handle && index !== this._openAt) this._openIndex(index, { focusFirst: true });
      },
    });

    this._menuRoving = RovingFocus.attach(this, {
      container: menu,
      getItems: () => this._itemEls,
      orientation: 'vertical',
      wrap: true,
    });

    const sig = this._ac.signal;

    bar.addEventListener('click', (ev) => {
      const btn = ev.target && ev.target.closest ? ev.target.closest('.mb-item') : null;
      if (!btn) return;
      const i = Number(btn.dataset.index);
      if (!Number.isInteger(i) || i < 0) return;
      this._toggle(i);
    }, { signal: sig });

    bar.addEventListener('keydown', (ev) => {
      const k = ev.key;
      if (k === 'ArrowDown' || k === 'Enter' || k === ' ') {
        const i = this._roving.index;
        if (i < 0) return;
        ev.preventDefault();
        this._openIndex(i, { focusFirst: true });
        return;
      }
      if (k === 'Escape' && this._handle) {
        ev.preventDefault();
        this.close('esc');
      }
    }, { signal: sig });

    menu.addEventListener('keydown', (ev) => {
      if (ev.key !== 'ArrowLeft' && ev.key !== 'ArrowRight') return;
      if (!this._btns.length) return;
      ev.preventDefault();
      const dir = ev.key === 'ArrowRight' ? 1 : -1;
      const n = this._btns.length;
      this._openIndex(((this._openAt + dir) % n + n) % n, { focusFirst: true });
    }, { signal: sig });

    this.update();
  }

  _items() {
    return Array.isArray(this.opts.items) ? this.opts.items : [];
  }

  _sigOf(items) {
    return items.map((it) => {
      const id = it && it.id != null ? it.id : '';
      const label = it && it.label != null ? it.label : '';
      const n = it && Array.isArray(it.items) ? it.items.length : 0;
      const chev = it && it.chevron ? 1 : 0;
      return `${id}\u0001${label}\u0001${it && it.disabled ? 1 : 0}\u0001${n}\u0001${chev}`;
    }).join('\u0002');
  }

  _render(items) {
    this._bar.textContent = '';
    this._btns = [];

    items.forEach((item, i) => {
      if (!item) return;
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'mb-item';
      btn.setAttribute('role', 'menuitem');
      btn.setAttribute('aria-haspopup', 'true');
      btn.setAttribute('aria-expanded', 'false');
      btn.dataset.index = String(i);
      const labelText = item.label == null ? String(item.id == null ? '' : item.id) : String(item.label);
      if (item.chevron) {
        const label = document.createElement('span');
        label.textContent = labelText;
        const chev = document.createElement('span');
        chev.className = 'mb-chev';
        chev.innerHTML = iconSvg('chevron', 11);
        btn.append(label, chev);
      } else {
        btn.textContent = labelText;
      }
      btn.disabled = !!item.disabled;
      this._bar.append(btn);
      this._btns.push(btn);
    });
  }

  _paintExpanded() {
    this._btns.forEach((btn, i) => {
      const on = i === this._openAt && !!this._handle;
      btn.setAttribute('aria-expanded', on ? 'true' : 'false');
    });
  }

  _loadMenu(items) {
    this._menu.textContent = '';
    this._itemEls = [];

    for (const item of items) {
      if (!item) continue;
      if (item.separator) {
        const sep = document.createElement('div');
        sep.className = 'mb-sep';
        sep.setAttribute('role', 'separator');
        this._menu.append(sep);
        continue;
      }

      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'mb-opt';
      btn.setAttribute('role', 'menuitem');
      if (item.danger) btn.dataset.danger = 'true';
      btn.disabled = !!item.disabled;

      const icon = document.createElement('span');
      icon.className = 'mb-icon';
      if (item.icon) icon.innerHTML = iconSvg(item.icon, 13);
      const label = document.createElement('span');
      label.className = 'mb-label';
      label.textContent = item.label == null ? String(item.action || '') : String(item.label);
      const hint = document.createElement('span');
      hint.className = 'mb-hint';
      hint.textContent = item.hint == null ? '' : String(item.hint);

      btn.append(icon, label, hint);
      btn.addEventListener('click', () => this._choose(item), { signal: this._ac.signal });
      this._menu.append(btn);
      this._itemEls.push(btn);
    }
  }

  _choose(item) {
    if (!item || item.disabled) return;
    const barItem = this._items()[this._openAt] || null;
    this.emit('action', {
      action: item.action || 'choose',
      item,
      value: item.value,
      group: barItem ? barItem.id : null,
    });
    this.close('item');
  }

  _toggle(i) {
    if (this._handle && this._openAt === i) {
      this.close('toggle');
      return;
    }
    this._openIndex(i, { focusFirst: false });
  }

  /** 打开第 i 个顶级项的下拉；菜单已开时先静默关掉旧的 */
  _openIndex(i, { focusFirst = true } = {}) {
    const items = this._items();
    const item = items[i];
    if (!item || item.disabled) return;

    if (this._handle) this._handle.close('switch', { refocus: false });

    this._openAt = i;
    this._loadMenu(Array.isArray(item.items) ? item.items : []);
    this._menu.hidden = false;

    const anchor = this._btns[i];
    const overlay = this.opts.overlay || getOverlay();
    this._handle = overlay.open({
      anchor,
      el: this._menu,
      container: this.shadow,
      placement: this.opts.placement || 'bottom-start',
      closeOnOutside: true,
      closeOnEsc: true,
      returnFocus: true,
      returnFocusEl: anchor,
      onClose: () => {
        this._menu.hidden = true;
        this._handle = null;
        this._openAt = -1;
        this._paintExpanded();
      },
    });

    this._paintExpanded();
    this._menuRoving.index = 0;
    this._menuRoving.sync();
    if (focusFirst) {
      const first = this._itemEls.find((el) => !el.disabled);
      if (first) first.focus();
      else this._menu.focus();
    }
    this.emit('action', { action: 'open', id: item.id, index: i });
  }

  close(reason = 'api') {
    if (this._handle) this._handle.close(reason);
    return this;
  }

  update() {
    const items = this._items();
    const sig = this._sigOf(items);
    if (sig !== this._sig) {
      this._sig = sig;
      if (this._handle) this.close('rebuild');
      this._render(items);
      this._roving.sync();
    }
    this._paintExpanded();
  }

  get isOpen() { return !!this._handle; }

  dispose() {
    if (this._handle) this._handle.close('dispose');
    super.dispose();
  }
}

define('MenuBar', MenuBar);
