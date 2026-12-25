/*!
 * toggle-button.js · 开关按钮
 * ------------------------------------------------------------------
 * 布尔值控件，但外观是按钮：pressed 由 aria-pressed 表达，点击/Enter/Space
 * 由原生 <button> 给。一次点击 = 一次提交，所以只发 change，不发 input。
 * 同时发 action: 'toggle'，让"这是动作而不是值"的消费方也能订阅。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; }
.tb {
  display: inline-flex; align-items: center; justify-content: center; gap: 6px;
  height: var(--wb-ctl-h); min-width: var(--wb-ctl-h);
  margin: 0; padding: 0 10px;
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2); color: var(--wb-txt);
  font: inherit; font-size: var(--wb-fs-s); line-height: 1;
  cursor: pointer; user-select: none;
  transition: background .12s, border-color .12s, color .12s;
}
.tb:hover { background: var(--wb-bg-3); border-color: var(--wb-line-2); }
.tb:active { background: var(--wb-bg-4); }
.tb:disabled { opacity: .45; cursor: not-allowed; }
.tb[data-variant="ghost"] { background: transparent; border-color: transparent; color: var(--wb-txt-2); }
.tb[data-variant="ghost"]:hover { background: var(--wb-bg-3); color: var(--wb-txt); }
.tb[aria-pressed="true"] {
  background: var(--wb-accent-dim); border-color: var(--wb-accent-line); color: var(--wb-accent-hi);
}
.tb-icon { display: inline-flex; align-items: center; }
.tb-icon:empty { display: none; }
.tb-icon svg { display: block; pointer-events: none; }
.tb-text:empty { display: none; }

:host([data-size="s"]) .tb { height: var(--wb-ctl-h-s); min-width: var(--wb-ctl-h-s); padding: 0 8px; font-size: var(--wb-fs-xs); }
:host([data-size="l"]) .tb { height: var(--wb-ctl-h-l); min-width: var(--wb-ctl-h-l); padding: 0 14px; font-size: var(--wb-fs-m); }
`;

export class ToggleButton extends Control {
  static styles = [STYLES];

  build() {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'tb';

    const icon = document.createElement('span');
    icon.className = 'tb-icon';
    const text = document.createElement('span');
    text.className = 'tb-text';
    btn.append(icon, text);

    this.shadow.append(btn);
    this._btn = btn;
    this._icon = icon;
    this._text = text;
    this._iconName = null;
    this._pressed = !!this.opts.pressed;

    this.on('click', (ev) => {
      if (this.opts.disabled) return;
      const prev = this._pressed;
      const next = !prev;
      this._pressed = next;
      this.opts.pressed = next;
      this._paint();
      this.emit('change', {
        value: next, previous: prev, source: 'user', origin: 'click',
      });
      this.emit('action', { action: 'toggle', pressed: next, originalEvent: ev });
    });

    this.update();
  }

  _paint() {
    const btn = this._btn;
    btn.setAttribute('aria-pressed', this._pressed ? 'true' : 'false');
    btn.dataset.variant = this.opts.variant || 'default';
    btn.disabled = !!this.opts.disabled;
    this.el.dataset.size = this.opts.size || 'm';
    this.el.classList.toggle('is-on', this._pressed);
  }

  update() {
    const o = this.opts;
    // 程序化赋值：只同步外观，不发事件
    if (o.pressed !== undefined) this._pressed = !!o.pressed;

    const label = o.text == null ? '' : String(o.text);
    if (this._text.textContent !== label) this._text.textContent = label;

    const iconName = o.icon ? String(o.icon) : '';
    if (iconName !== this._iconName) {
      this._iconName = iconName;
      const size = o.size === 's' ? 12 : o.size === 'l' ? 16 : 14;
      this._icon.innerHTML = iconName ? iconSvg(iconName, o.iconSize || size) : '';
    }

    const aria = o.label || o.ariaLabel || label || (iconName ? '开关按钮' : '');
    if (aria) this._btn.setAttribute('aria-label', String(aria));
    else this._btn.removeAttribute('aria-label');
    if (o.title) this._btn.title = String(o.title);
    else this._btn.removeAttribute('title');

    this._paint();
  }

  get pressed() { return this._pressed; }

  // 对外把"值"定义成布尔，set({pressed}) 与 value = true 口径一致
  get value() { return this._pressed; }

  set value(v) {
    this.opts.pressed = !!v;
    this.update();
  }
}

define('ToggleButton', ToggleButton);
