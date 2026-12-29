/*!
 * switch.js · 开关
 * ------------------------------------------------------------------
 * 用 <button role="switch"> 而不是自绘 div：Space / Enter、焦点、disabled
 * 全由浏览器给，aria-checked 表达状态。一次切换 = 一次提交，只发 change。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; }
.sw {
  display: inline-flex; align-items: center; gap: 8px;
  margin: 0; padding: 0; border: 0; background: transparent;
  color: var(--wb-txt); font: inherit; font-size: var(--wb-fs-s);
  cursor: pointer;
}
.sw:disabled { opacity: .45; cursor: not-allowed; }

.sw-track {
  position: relative; flex: 0 0 auto;
  width: 30px; height: 16px; border-radius: 999px;
  background: var(--wb-bg-4);
  border: 1px solid var(--wb-line);
  transition: background .14s, border-color .14s;
}
.sw-knob {
  position: absolute; top: 1px; left: 1px;
  width: 12px; height: 12px; border-radius: 50%;
  background: var(--wb-txt-3);
  transition: transform .14s, background .14s;
}
.sw[aria-checked="true"] .sw-track {
  background: var(--wb-accent-dim); border-color: var(--wb-accent-line);
}
.sw[aria-checked="true"] .sw-knob {
  transform: translateX(14px); background: var(--wb-accent-hi);
}
.sw-text:empty { display: none; }
`;

export class Switch extends Control {
  static styles = [STYLES];

  build() {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'sw';
    btn.setAttribute('role', 'switch');

    const track = document.createElement('span');
    track.className = 'sw-track';
    const knob = document.createElement('span');
    knob.className = 'sw-knob';
    track.append(knob);

    const text = document.createElement('span');
    text.className = 'sw-text';

    btn.append(track, text);
    this.shadow.append(btn);
    this._btn = btn;
    this._text = text;
    this._on = !!this.opts.checked;

    this.on('click', () => {
      if (this.opts.disabled) return;
      const prev = this._on;
      const next = !prev;
      this._on = next;
      this.opts.checked = next;
      this._paint();
      this.emit('change', {
        value: next, previous: prev, source: 'user', origin: 'click',
      });
      this.emit('action', { action: 'toggle', checked: next });
    });

    this.update();
  }

  _paint() {
    this._btn.setAttribute('aria-checked', this._on ? 'true' : 'false');
    this._btn.disabled = !!this.opts.disabled;
    this.el.classList.toggle('is-on', this._on);
  }

  update() {
    const o = this.opts;
    if (o.checked !== undefined) this._on = !!o.checked;

    const label = o.text == null ? '' : String(o.text);
    if (this._text.textContent !== label) this._text.textContent = label;

    const aria = o.label || o.ariaLabel || (label ? null : '开关');
    if (aria) this._btn.setAttribute('aria-label', String(aria));
    else this._btn.removeAttribute('aria-label');

    this._paint();
  }

  get value() { return this._on; }

  set value(v) {
    this.opts.checked = !!v;
    this.update();
  }
}

define('Switch', Switch);
