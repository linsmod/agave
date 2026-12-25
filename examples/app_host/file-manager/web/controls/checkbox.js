/*!
 * checkbox.js · 复选
 * ------------------------------------------------------------------
 * 用原生 <input type="checkbox"> 自绘外观（appearance:none）：键盘 Space、
 * 焦点顺序、表单语义、屏幕阅读器全部由浏览器给，只把方块与对勾换成 token。
 * 一次点击 = 一次提交，所以只发 change。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; }
.cb { display: inline-flex; align-items: center; gap: 7px; cursor: pointer; }
.cb.is-disabled { opacity: .5; cursor: not-allowed; }

.cb-input {
  appearance: none; -webkit-appearance: none;
  flex: 0 0 auto; width: 14px; height: 14px; margin: 0;
  display: inline-grid; place-content: center;
  border: 1px solid var(--wb-line-2); border-radius: var(--wb-r-s);
  background: var(--wb-bg-2); cursor: inherit;
  transition: background .12s, border-color .12s;
}
.cb-input:hover { border-color: var(--wb-accent-line); }
.cb-input:checked, .cb-input:indeterminate {
  background: var(--wb-accent); border-color: var(--wb-accent);
}
.cb-input::after {
  content: ''; width: 4px; height: 8px;
  border: solid var(--wb-on-accent); border-width: 0 2px 2px 0;
  transform: rotate(45deg) scale(0); transform-origin: center;
  transition: transform .1s;
}
.cb-input:checked::after { transform: rotate(45deg) scale(1) translateY(-1px); }
.cb-input:indeterminate::after {
  width: 8px; height: 0; border-width: 0 0 2px 0;
  transform: none;
}

.cb-text { color: var(--wb-txt); font-size: var(--wb-fs-s); line-height: 1.4; }
.cb-text:empty { display: none; }
`;

export class Checkbox extends Control {
  static styles = [STYLES];

  build() {
    const label = document.createElement('label');
    label.className = 'cb';

    const inp = document.createElement('input');
    inp.type = 'checkbox';
    inp.className = 'cb-input';

    const text = document.createElement('span');
    text.className = 'cb-text';

    label.append(inp, text);
    this.shadow.append(label);
    this._label = label;
    this._inp = inp;
    this._text = text;
    this._checked = !!this.opts.checked;

    inp.addEventListener('change', () => {
      if (this.opts.disabled) return;
      const prev = this._checked;
      const next = inp.checked;
      if (next === prev) return;
      this._checked = next;
      this.opts.checked = next;
      this.emit('change', {
        value: next, previous: prev, source: 'user', origin: 'click',
      });
      this.emit('action', { action: 'toggle', checked: next });
    }, { signal: this._ac.signal });

    this.update();
  }

  update() {
    const o = this.opts;
    if (o.checked !== undefined) this._checked = !!o.checked;

    this._inp.checked = this._checked;
    this._inp.indeterminate = !!o.indeterminate;
    this._inp.disabled = !!o.disabled;
    this._label.classList.toggle('is-disabled', !!o.disabled);

    const label = o.text == null ? '' : String(o.text);
    if (this._text.textContent !== label) this._text.textContent = label;

    const aria = o.label || o.ariaLabel || (label ? null : '复选框');
    if (aria) this._inp.setAttribute('aria-label', String(aria));
    else this._inp.removeAttribute('aria-label');
  }

  get value() { return this._checked; }

  set value(v) {
    this.opts.checked = !!v;
    this.update();
  }
}

define('Checkbox', Checkbox);
