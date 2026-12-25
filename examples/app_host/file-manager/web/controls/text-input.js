/*!
 * text-input.js · 文本输入
 * ------------------------------------------------------------------
 * 单行用 <input>、多行用 <textarea>：选区、输入法、撤销栈都由浏览器给。
 *
 * 提交口径：
 *   单行 Enter 提交、Esc 还原、blur 提交；
 *   多行 Enter 换行，Ctrl/Cmd+Enter 提交、Esc 还原、blur 提交。
 * 输入法组合期间不发 input，也不提交 —— 否则拼音会被当成最终值。
 *
 * 用户正在输入时（_editing）外部 set()/update() 不覆盖文本，避免光标跳走。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; width: 160px; }
.ti-wrap { display: block; }

.ti {
  display: block; width: 100%; margin: 0; padding: 0 8px;
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2); color: var(--wb-txt);
  font: inherit; font-size: var(--wb-fs-s); line-height: 1.5;
  transition: border-color .12s;
}
input.ti { height: var(--wb-ctl-h); }
textarea.ti {
  min-height: calc(var(--wb-ctl-h) * 2); padding: 5px 8px;
  resize: vertical; line-height: 1.6;
}
.ti:hover { border-color: var(--wb-line-2); }
.ti:focus { border-color: var(--wb-accent-line); }
.ti:disabled { opacity: .5; cursor: not-allowed; }
.ti::placeholder { color: var(--wb-txt-4); }
.ti.is-mono { font-family: var(--wb-mono); font-size: var(--wb-fs-xs); }
`;

export class TextInput extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;

    const wrap = document.createElement('div');
    wrap.className = 'ti-wrap';

    const multiline = !!o.multiline;
    const el = document.createElement(multiline ? 'textarea' : 'input');
    el.className = 'ti';
    if (!multiline) el.type = 'text';
    else el.rows = o.rows == null ? 3 : Math.max(1, Number(o.rows) || 3);
    el.autocomplete = 'off';
    el.spellcheck = o.spellcheck === true;
    if (o.placeholder) el.placeholder = String(o.placeholder);
    if (o.maxlength != null) el.maxLength = Math.max(0, Number(o.maxlength) || 0);
    if (o.monospace) el.classList.add('is-mono');

    wrap.append(el);
    this.shadow.append(wrap);
    this._inp = el;
    this._multiline = multiline;
    this._editing = false;
    this._composing = false;
    this._committed = o.value == null ? '' : String(o.value);
    this.opts.value = this._committed;

    const sig = this._ac.signal;

    el.addEventListener('focus', () => { this._editing = true; }, { signal: sig });
    el.addEventListener('blur', () => {
      this._editing = false;
      this._commit('blur');
    }, { signal: sig });

    el.addEventListener('compositionstart', () => { this._composing = true; }, { signal: sig });
    el.addEventListener('compositionend', () => {
      this._composing = false;
      this._onType();
    }, { signal: sig });

    el.addEventListener('input', () => {
      if (this._composing) return;
      this._onType();
    }, { signal: sig });

    el.addEventListener('keydown', (ev) => {
      if (ev.isComposing) return;
      if (ev.key === 'Escape') {
        ev.preventDefault();
        this._revert();
        return;
      }
      if (ev.key !== 'Enter') return;
      if (this._multiline && !(ev.ctrlKey || ev.metaKey)) return; // 多行里 Enter 是换行
      ev.preventDefault();
      this._commit('key');
      el.select();
    }, { signal: sig });

    this.update();
  }

  _onType() {
    const value = this._inp.value;
    const prev = this._committed;
    this.emit('input', {
      value, previous: prev, source: 'user', origin: 'type',
    });
  }

  _commit(origin) {
    const prev = this._committed;
    const next = this._inp.value;
    this._committed = next;
    this.opts.value = next;
    if (next !== prev) {
      this.emit('change', {
        value: next, previous: prev, source: 'user', origin,
      });
    }
  }

  _revert() {
    this._inp.value = this._committed;
    this.opts.value = this._committed;
    this.emit('action', { action: 'revert' });
  }

  /** 当前输入框里的文本，含尚未提交的编辑（对话框点“确定”时读） */
  getDraft() {
    return this._inp ? this._inp.value : (this.value == null ? '' : String(this.value));
  }

  /** 程序化聚焦到内部输入框；不让调用方去摸 shadow 里的 <input> */
  focusInput() {
    if (typeof this._inp.focus === 'function') this._inp.focus();
    if (typeof this._inp.select === 'function') this._inp.select();
    return this;
  }

  update() {
    const o = this.opts;
    const inp = this._inp;

    inp.disabled = !!o.disabled;
    if (o.placeholder !== undefined) inp.placeholder = String(o.placeholder);
    if (o.maxlength != null) inp.maxLength = Math.max(0, Number(o.maxlength) || 0);

    const label = o.label || o.ariaLabel;
    if (label) inp.setAttribute('aria-label', String(label));
    else inp.removeAttribute('aria-label');

    if (o.width != null) {
      this.el.style.width = typeof o.width === 'number' ? `${o.width}px` : String(o.width);
    }

    // 输入中不重写：光标与选区比"界面最新值"更重要
    if (!this._editing) {
      const next = o.value == null ? '' : String(o.value);
      if (inp.value !== next) inp.value = next;
      this._committed = next;
    }
  }
}

define('TextInput', TextInput);
