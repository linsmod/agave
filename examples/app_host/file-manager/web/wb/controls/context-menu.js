/*!
 * context-menu.js · 右键菜单
 * ------------------------------------------------------------------
 * 定位、翻边、点外关闭、Esc 全部走 core/services/overlay.js；菜单自己只
 * 负责条目渲染与键盘导航（roving focus + 原生 button 的 Enter/Space）。
 *
 * 打开位置可以是坐标（右键）或某个元素（"更多"按钮）：
 *   menu.openAt(x, y) / menu.open(anchorEl)
 * 关闭后焦点回到打开前的元素（overlay 的 returnFocusEl）。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';
import { RovingFocus } from '../core/behaviors/roving-focus.js';
import { getOverlay } from '../core/services/overlay.js';

const STYLES = `
:host { display: contents; }
.cm {
  min-width: 170px; max-width: 280px; padding: 4px;
  border: 1px solid var(--wb-line-2); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2);
  box-shadow: 0 12px 30px color-mix(in srgb, var(--wb-bg-0) 62%, transparent);
}
.cm[hidden] { display: none; }

.cm-item {
  display: flex; align-items: center; gap: 8px; width: 100%;
  margin: 0; padding: 5px 8px;
  border: 0; border-radius: var(--wb-r-s); background: transparent;
  color: var(--wb-txt); font: inherit; font-size: var(--wb-fs-s);
  text-align: left; cursor: pointer;
}
.cm-item:hover, .cm-item:focus-visible { background: var(--wb-bg-4); }
.cm-item:disabled { opacity: .4; cursor: not-allowed; }
.cm-item[data-danger="true"] { color: var(--wb-danger); }

.cm-icon { display: inline-flex; flex: 0 0 auto; color: var(--wb-txt-3); }
.cm-icon:empty { display: none; }
.cm-label { flex: 1 1 auto; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.cm-hint { flex: 0 0 auto; color: var(--wb-txt-4); font-size: var(--wb-fs-2xs); font-family: var(--wb-mono); }

.cm-sep { height: 1px; margin: 4px 2px; background: var(--wb-line); }
`;

export class ContextMenu extends Control {
  static styles = [STYLES];

  build() {
    const list = document.createElement('div');
    list.className = 'cm';
    list.setAttribute('role', 'menu');
    this.shadow.append(list);
    this._list = list;
    this._setListVisible(false);
    this._items = [];
    this._handle = null;
    this._returnFocus = null;

    this._roving = RovingFocus.attach(this, {
      container: list,
      getItems: () => this._items,
      orientation: 'vertical',
      wrap: true,
    });

    list.addEventListener('keydown', (ev) => {
      if (ev.key === 'Tab') this._close('tab');
    }, { signal: this._ac.signal });

    this.update();
  }

  _render() {
    const items = Array.isArray(this.opts.items) ? this.opts.items : [];
    this._list.textContent = '';
    this._items = [];

    for (const item of items) {
      if (!item) continue;
      if (item.separator) {
        const sep = document.createElement('div');
        sep.className = 'cm-sep';
        sep.setAttribute('role', 'separator');
        this._list.append(sep);
        continue;
      }

      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'cm-item';
      btn.setAttribute('role', 'menuitem');
      if (item.danger) btn.dataset.danger = 'true';
      btn.disabled = !!item.disabled;

      const icon = document.createElement('span');
      icon.className = 'cm-icon';
      if (item.icon) icon.innerHTML = iconSvg(item.icon, 13);
      const label = document.createElement('span');
      label.className = 'cm-label';
      label.textContent = item.label == null ? String(item.action || '') : String(item.label);
      const hint = document.createElement('span');
      hint.className = 'cm-hint';
      hint.textContent = item.hint == null ? '' : String(item.hint);

      btn.append(icon, label, hint);
      btn.addEventListener('click', () => this._choose(item), { signal: this._ac.signal });
      this._list.append(btn);
      this._items.push(btn);
    }
  }

  _choose(item) {
    if (item.disabled) return;
    this.emit('action', {
      action: item.action || 'choose',
      item,
      value: item.value,
    });
    if (item.close !== false) this._close('item');
  }

  _fakeAnchor(x, y) {
    const left = Number(x) || 0;
    const top = Number(y) || 0;
    return {
      isConnected: true,
      getBoundingClientRect: () => ({
        left, top, right: left, bottom: top, width: 0, height: 0,
      }),
    };
  }

  _setListVisible(visible) {
    const list = this._list;
    if (visible) {
      if (typeof list.removeAttribute === 'function') list.removeAttribute('hidden');
      list.style.display = 'block';
    } else {
      list.setAttribute('hidden', '');
      list.style.display = 'none';
    }
  }

  /** 以坐标打开（右键菜单） */
  openAt(x, y) {
    if (this._handle) this._close('reopen');
    this._returnFocus = this.opts.returnFocusEl || document.activeElement;

    this._render();
    this._setListVisible(true);

    const overlay = this.opts.overlay || getOverlay();
    this._handle = overlay.open({
      anchor: this._fakeAnchor(x, y),
      el: this._list,
      container: this.shadow,
      placement: this.opts.placement || 'bottom-start',
      closeOnOutside: true,
      closeOnEsc: true,
      returnFocus: true,
      returnFocusEl: this._returnFocus,
      onClose: () => {
        this._setListVisible(false);
        this._handle = null;
      },
    });

    const first = this._items.find((el) => !el.disabled);
    if (first) {
      const at = this._items.indexOf(first);
      this._roving.index = at;
      this._roving.sync();
      first.focus();
    }
    return this;
  }

  /** 以元素为锚点打开（"更多"按钮） */
  open(anchor) {
    const el = anchor && anchor.el ? anchor.el : anchor;
    if (!el || typeof el.getBoundingClientRect !== 'function') return this;
    const r = el.getBoundingClientRect();
    return this.openAt(r.left, r.bottom);
  }

  _close(reason = 'api') {
    if (this._handle) this._handle.close(reason);
  }

  update() {
    this._render();
    if (this._handle) this._roving.sync();
  }

  get isOpen() { return !!this._handle; }

  dispose() {
    if (this._handle) this._handle.close('dispose');
    super.dispose();
  }
}

define('ContextMenu', ContextMenu);
