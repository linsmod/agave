/*!
 * resize-handle.js · 调整手柄
 * ------------------------------------------------------------------
 * 只做"手柄 + 键盘 ±"这一件小事，供后续 SplitPane / Dock 复用；
 * SplitPane 现有拖动逻辑保持不变（先用它，再考虑替换）。
 *
 * 方向语义：
 *   orientation='vertical'  手柄是竖条，等价于左右分栏 → ←→ 调值
 *   orientation='horizontal'手柄是横条，等价于上下分栏 → ↑↓ 调值
 * 键盘一次按键 = input + change（一次提交），与 SplitPane 的口径一致。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { clamp, round } from '../core/util.js';

const STYLES = `
:host { display: block; flex: 0 0 auto; }
:host([data-orientation="vertical"]) { width: 6px; align-self: stretch; }
:host([data-orientation="horizontal"]) { height: 6px; width: 100%; }

.rh {
  position: relative; width: 100%; height: 100%;
  margin: 0; padding: 0;
  border: 0; background: var(--wb-bg-1);
  touch-action: none;
}
:host([data-orientation="vertical"]) .rh {
  cursor: col-resize;
  border-left: 1px solid var(--wb-line);
  border-right: 1px solid var(--wb-line);
}
:host([data-orientation="horizontal"]) .rh {
  cursor: row-resize;
  border-top: 1px solid var(--wb-line);
  border-bottom: 1px solid var(--wb-line);
}
.rh:hover, .rh:focus-visible { background: var(--wb-accent-dim); }
.rh:disabled { opacity: .45; cursor: not-allowed; }
`;

export class ResizeHandle extends Control {
  static styles = [STYLES];

  build() {
    const handle = document.createElement('div');
    handle.className = 'rh';
    handle.tabIndex = 0;
    handle.setAttribute('role', 'separator');
    this.shadow.append(handle);

    this._handle = handle;
    this._value = this._clamp(this.opts.value == null ? 0.5 : this.opts.value);
    this.opts.value = this._value;

    const sig = this._ac.signal;
    handle.addEventListener('keydown', (ev) => {
      if (this.opts.disabled || ev.isComposing) return;
      const h = this._orientation() === 'vertical';
      const step = this._step();
      let next = null;
      if ((h && ev.key === 'ArrowRight') || (!h && ev.key === 'ArrowDown')) next = this._value + step;
      else if ((h && ev.key === 'ArrowLeft') || (!h && ev.key === 'ArrowUp')) next = this._value - step;
      else if (ev.key === 'Home') next = this._min();
      else if (ev.key === 'End') next = this._max();
      if (next == null) return;
      ev.preventDefault();
      this._apply(next, { origin: 'key' });
    }, { signal: sig });

    this.update();
  }

  _orientation() {
    return this.opts.orientation === 'horizontal' ? 'horizontal' : 'vertical';
  }

  _min() {
    const n = Number(this.opts.min);
    return isFinite(n) ? n : 0;
  }

  _max() {
    const n = Number(this.opts.max);
    return isFinite(n) && n > this._min() ? n : 1;
  }

  _step() {
    const s = Number(this.opts.step);
    return isFinite(s) && s > 0 ? s : 0.02;
  }

  _clamp(v) {
    const n = Number(v);
    return round(clamp(isFinite(n) ? n : this._min(), this._min(), this._max()), 4);
  }

  _apply(raw, { origin = 'key' } = {}) {
    const prev = this._value;
    const next = this._clamp(raw);
    if (Object.is(next, prev)) return;
    this._value = next;
    this.opts.value = next;
    this._paint();
    this._emitInput(next, prev, origin);
    this._emitChange(next, prev, origin);
  }

  _paint() {
    const v = this._value;
    this._handle.setAttribute('aria-valuemin', String(this._min()));
    this._handle.setAttribute('aria-valuemax', String(this._max()));
    this._handle.setAttribute('aria-valuenow', String(v));
    this._handle.setAttribute('aria-valuetext', `${Math.round(v * 100)}%`);
  }

  update() {
    const o = this.opts;
    const ori = this._orientation();
    this.el.dataset.orientation = ori;
    this._handle.setAttribute('aria-orientation', ori);
    this._handle.setAttribute('aria-label', String(o.label || o.ariaLabel || '调整大小'));
    this._handle.disabled = !!o.disabled;
    this._handle.setAttribute('aria-disabled', o.disabled ? 'true' : 'false');

    if (o.value != null) this._value = this._clamp(o.value);
    this._paint();
  }

  get value() { return this._value; }

  set value(v) {
    this.opts.value = v;
    this.update();
  }

  /** 供 SplitPane 之类的宿主在拖动后同步（程序化，不发事件） */
  sync(v) {
    this.opts.value = v;
    this.update();
    return this;
  }
}

define('ResizeHandle', ResizeHandle);
