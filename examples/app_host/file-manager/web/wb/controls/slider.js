/*!
 * slider.js · 滑杆
 * ------------------------------------------------------------------
 * 用原生 <input type="range">：拖拽、方向键、Home/End、屏幕阅读器全都由浏览器给。
 * 自绘轨道只会把这些做漏，所以这里只做三件事：套皮肤、补显示值、把
 * input/change 翻译成 WB 的事件契约。
 *
 * 值语义：拖拽过程发 input，松手由原生 change 收口发 change。
 * 键盘每次按键原生会同时发 input + change，所以一次按键 = 一次提交。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { SOURCE, ORIGIN } from '../core/types.js';
import { resolveDomain } from '../core/behaviors/domain.js';
import { coerce, formatValue, digitsOf } from '../core/behaviors/value-policy.js';

const STYLES = `
:host { display: block; }
.sl { display: flex; align-items: center; gap: 8px; }

.sl-range {
  flex: 1 1 auto; min-width: 0; width: 100%;
  height: 14px; margin: 0; padding: 0;
  background: transparent; cursor: ew-resize;
  -webkit-appearance: none; appearance: none;
}
.sl-range:disabled { opacity: .45; cursor: not-allowed; }

.sl-range::-webkit-slider-runnable-track {
  height: 3px; border-radius: 2px;
  background: linear-gradient(to right,
    var(--wb-accent) 0%, var(--wb-accent) var(--p, 50%),
    var(--wb-bg-4) var(--p, 50%), var(--wb-bg-4) 100%);
}
.sl-range::-webkit-slider-thumb {
  -webkit-appearance: none; appearance: none;
  width: 12px; height: 12px; margin-top: -4.5px;
  border: none; border-radius: 50%; background: var(--wb-txt);
  transition: background .12s;
}
.sl-range:hover::-webkit-slider-thumb { background: var(--wb-accent-hi); }
.sl-range:active::-webkit-slider-thumb { background: var(--wb-accent); }

.sl-range::-moz-range-track { height: 3px; border-radius: 2px; background: var(--wb-bg-4); }
.sl-range::-moz-range-progress { height: 3px; border-radius: 2px; background: var(--wb-accent); }
.sl-range::-moz-range-thumb {
  width: 12px; height: 12px; border: none; border-radius: 50%;
  background: var(--wb-txt);
}

.sl-val {
  flex: 0 0 auto; min-width: 42px; text-align: right;
  color: var(--wb-txt-2); font-size: var(--wb-fs-xs);
  font-variant-numeric: tabular-nums;
}
.sl-val[hidden] { display: none; }
`;

export class Slider extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;

    const row = document.createElement('div');
    row.className = 'sl';

    const inp = document.createElement('input');
    inp.type = 'range';
    inp.className = 'sl-range';

    const val = document.createElement('span');
    val.className = 'sl-val';

    row.append(inp, val);
    this.shadow.append(row);
    this._inp = inp;
    this._val = val;

    this._gesturing = false;
    this._gesturePrev = 0;
    this._origin = ORIGIN.DRAG;
    this._committed = this._initialValue();
    this.opts.value = this._committed;

    const sig = this._ac.signal;
    const begin = (origin) => {
      if (this._gesturing) return;
      this._gesturing = true;
      this._gesturePrev = this._committed;
      this._origin = origin;
    };

    inp.addEventListener('pointerdown', () => begin(ORIGIN.DRAG), { signal: sig });
    inp.addEventListener('keydown', () => begin(ORIGIN.KEY), { signal: sig });

    inp.addEventListener('input', () => {
      begin(ORIGIN.DRAG);
      const v = this._read();
      const prev = this._gesturePrev;
      this.opts.value = v;
      this._committed = v;
      this._write(v);
      this._emitInput(v, prev, this._origin);
    }, { signal: sig });

    inp.addEventListener('change', () => {
      begin(ORIGIN.DRAG);
      const prev = this._gesturePrev;
      const res = coerce(this._read(), this._policy());
      this._gesturing = false;
      if (res.invalid) return;
      this.opts.value = res.value;
      this._committed = res.value;
      this._write(res.value);
      if (res.value !== prev) this._emitChange(res.value, prev, this._origin);
    }, { signal: sig });

    this.update();
  }

  /* ── 取值口径 ─────────────────────────────────────────────── */

  _domain() {
    const o = this.opts;
    return resolveDomain(o.spec || o, o.ctx);
  }

  _policy() {
    const d = this._domain();
    const step = d.step != null ? d.step : 0.01;
    const o = this.opts;
    const fd = o.fractionDigits != null
      ? Math.max(0, Math.round(Number(o.fractionDigits) || 0))
      : digitsOf(step);
    return { min: d.min, max: d.max, step, fractionDigits: fd, mode: 'hard' };
  }

  _initialValue() {
    const o = this.opts;
    const d = this._domain();
    let v = o.value;
    if (v == null && o.spec && o.spec.def != null) v = o.spec.def;
    if (v == null && o.def != null) v = o.def;
    if (v == null) v = d.min != null ? d.min : 0;
    const res = coerce(v, this._policy());
    return res.invalid ? 0 : res.value;
  }

  _read() {
    return Number(this._inp.value);
  }

  /* ── 渲染 ─────────────────────────────────────────────────── */

  update() {
    const o = this.opts;
    const p = this._policy();
    const inp = this._inp;

    inp.min = String(p.min != null ? p.min : 0);
    inp.max = String(p.max != null ? p.max : 1);
    inp.step = String(p.step);
    inp.disabled = !!o.disabled;

    const label = o.label || o.ariaLabel;
    if (label) inp.setAttribute('aria-label', String(label));
    else inp.removeAttribute('aria-label');

    if (o.width != null) {
      this.el.style.width = typeof o.width === 'number' ? `${o.width}px` : String(o.width);
    }

    if (!this._gesturing) {
      const res = coerce(o.value == null ? this._committed : o.value, p);
      if (!res.invalid) {
        this.opts.value = res.value;
        this._committed = res.value;
        this._write(res.value);
      }
    }
    this._val.hidden = !o.showValue;
  }

  _write(v) {
    const p = this._policy();
    this._inp.value = String(v);
    const min = p.min != null ? p.min : 0;
    const max = p.max != null ? p.max : 1;
    const span = (max - min) || 1;
    const pct = Math.max(0, Math.min(100, ((v - min) / span) * 100));
    this._inp.style.setProperty('--p', `${pct.toFixed(2)}%`);
    if (this.opts.showValue) {
      this._val.textContent = formatValue(v, { fractionDigits: p.fractionDigits });
    }
    this._inp.setAttribute('aria-valuetext', formatValue(v, { fractionDigits: p.fractionDigits }));
  }
}

define('Slider', Slider);
