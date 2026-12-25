/*!
 * number-box.js · 数值框
 * ------------------------------------------------------------------
 * 交互口径（对齐 Blender / Unity 的数值框）：
 *   拖动     改值，1 步 = 4px
 *   滚轮     ±1 步，停手 260ms 后提交
 *   Shift    ×10；Ctrl ×0.1
 *   中键     重置到 def（缺省 min）
 *   ↑↓        ±1 步；PageUp/Down ±10 步
 *   Enter    提交；Esc 还原；blur 提交
 *
 * 关键约束：**输入中不重写**。用户正在敲字时，外部 set()/update() 不能把
 * 半截文本替换掉，否则输入法、光标位置、选区全乱。用 _editing 挡住。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { SOURCE, ORIGIN } from '../core/types.js';
import { resolveDomain, inDomain } from '../core/behaviors/domain.js';
import { coerce, formatValue, parseValue } from '../core/behaviors/value-policy.js';
import { Gestures } from '../core/behaviors/gestures.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; width: 96px; }
.nb-wrap { display: flex; align-items: center; gap: 4px; }

.nb-input {
  flex: 1 1 auto; width: 100%; min-width: 0;
  height: var(--wb-ctl-h); margin: 0; padding: 0 8px;
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2); color: var(--wb-txt);
  font: inherit; font-size: var(--wb-fs-s); font-variant-numeric: tabular-nums;
  text-align: right; touch-action: none;
  transition: border-color .12s, color .12s;
}
.nb-input:hover { border-color: var(--wb-line-2); }
.nb-input:not(:focus) { cursor: ew-resize; }
.nb-input:focus { border-color: var(--wb-accent-line); }
.nb-input:disabled { opacity: .5; cursor: not-allowed; }
.nb-input::selection { background: var(--wb-accent-dim); }

.nb-unit { flex: 0 0 auto; color: var(--wb-txt-3); font-size: var(--wb-fs-xs); }
.nb-unit[hidden] { display: none; }

:host(.is-dirty) .nb-input { border-color: var(--wb-accent-line); }
:host(.is-out) .nb-input { border-color: var(--wb-danger); color: var(--wb-danger); }
`;

export class NumberBox extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;

    const wrap = document.createElement('div');
    wrap.className = 'nb-wrap';

    const inp = document.createElement('input');
    inp.type = 'text';
    inp.className = 'nb-input';
    inp.setAttribute('role', 'spinbutton');
    inp.autocomplete = 'off';
    inp.spellcheck = false;
    inp.inputMode = 'decimal';
    if (o.placeholder) inp.placeholder = String(o.placeholder);

    const unit = document.createElement('span');
    unit.className = 'nb-unit';

    wrap.append(inp, unit);
    this.shadow.append(wrap);
    this._inp = inp;
    this._unit = unit;

    this._editing = false;
    this._dirty = false;
    this._out = false;
    this._composing = false;
    this._moved = false;
    this._committed = this._initialValue();
    this.opts.value = this._committed;

    const sig = this._ac.signal;

    inp.addEventListener('input', () => this._onType(), { signal: sig });
    inp.addEventListener('compositionstart', () => { this._composing = true; }, { signal: sig });
    inp.addEventListener('compositionend', () => {
      this._composing = false;
      this._onType();
    }, { signal: sig });

    inp.addEventListener('focus', () => {
      inp.select();
    }, { signal: sig });
    inp.addEventListener('blur', () => {
      this._commit(ORIGIN.TYPE);
    }, { signal: sig });

    inp.addEventListener('keydown', (ev) => {
      if (ev.isComposing) return;
      if (ev.key === 'Enter') {
        ev.preventDefault();
        this._commit(ORIGIN.KEY);
        inp.select();
      } else if (ev.key === 'Escape') {
        ev.preventDefault();
        this._revert();
      }
    }, { signal: sig });

    // 拖动会 preventDefault 掉 pointerdown 的默认行为（否则会顺带选文本），
    // 所以"点一下进入编辑"要自己做：在宿主上按下、且没拖动过，才把焦点交给 input。
    this.on('pointerdown', () => {
      this._moved = false;
      this._downInside = true;
    });
    this.on('pointerup', () => {
      const inside = this._downInside;
      this._downInside = false;
      if (!inside || this._moved) return;
      this._focusInput();
    });

    this.use(Gestures, {
      el: this.el,
      get: () => this._committed,
      step: () => this._policy().step,
      min: () => this._policy().min,
      max: () => this._policy().max,
      resetValue: () => {
        const o2 = this.opts;
        if (o2.spec && o2.spec.def != null) return Number(o2.spec.def);
        return o2.def != null ? Number(o2.def) : null;
      },
      enabled: () => !this.opts.disabled,
      // 正在输入时关掉滚轮：否则一次误滚就会把没提交的文本换掉
      wheel: () => !this._editing,
      onInput: (v, meta) => this._gestureInput(v, meta),
      onCommit: (v, meta) => this._gestureCommit(v, meta),
    });

    this.update();
  }

  /* ── 取值口径 ─────────────────────────────────────────────── */

  _domain() {
    const o = this.opts;
    return resolveDomain(o.spec || o, o.ctx);
  }

  _digits() {
    const o = this.opts;
    const fd = o.spec ? o.spec.fractionDigits : o.fractionDigits;
    return fd == null ? 2 : Math.max(0, Math.round(Number(fd) || 0));
  }

  _policy(mode) {
    const d = this._domain();
    const fd = this._digits();
    // 没写 step 时按显示精度给一个：整数框步进 1，两位小数框步进 0.01
    const step = d.step != null ? d.step : (fd === 0 ? 1 : Math.pow(10, -Math.min(fd, 6)));
    return { min: d.min, max: d.max, step, fractionDigits: fd, mode: mode || 'hard' };
  }

  _initialValue() {
    const o = this.opts;
    let v = o.value;
    if (v == null && o.spec && o.spec.def != null) v = o.spec.def;
    if (v == null && o.def != null) v = o.def;
    if (v == null) v = 0;
    const res = coerce(v, this._policy());
    return res.invalid ? 0 : res.value;
  }

  /* ── 渲染 ─────────────────────────────────────────────────── */

  update() {
    const o = this.opts;
    const inp = this._inp;
    const d = this._domain();

    inp.disabled = !!o.disabled;
    if (d.min != null) inp.setAttribute('aria-valuemin', String(d.min));
    else inp.removeAttribute('aria-valuemin');
    if (d.max != null) inp.setAttribute('aria-valuemax', String(d.max));
    else inp.removeAttribute('aria-valuemax');

    const label = o.label || o.ariaLabel;
    if (label) inp.setAttribute('aria-label', String(label));
    else inp.removeAttribute('aria-label');

    this._unit.textContent = o.unit ? String(o.unit) : '';
    this._unit.hidden = !o.unit;

    if (o.width != null) {
      this.el.style.width = typeof o.width === 'number' ? `${o.width}px` : String(o.width);
    }

    if (!this._editing) {
      const res = coerce(o.value == null ? this._committed : o.value, this._policy());
      if (!res.invalid) {
        // 程序化赋值也按策略归一，但不发事件 —— 界面显示与存档值保持一致
        this.opts.value = res.value;
        this._committed = res.value;
        this._write(res.value);
      }
    }
    this._paintState();
  }

  _write(v) {
    this._inp.value = formatValue(v, { fractionDigits: this._digits() });
    this._inp.setAttribute('aria-valuenow', String(v));
  }

  _paintState() {
    this.el.classList.toggle('is-dirty', this._dirty);
    this.el.classList.toggle('is-out', this._out);
    if (this._out) this._inp.setAttribute('aria-invalid', 'true');
    else this._inp.removeAttribute('aria-invalid');
  }

  /* ── 用户交互 ─────────────────────────────────────────────── */

  _focusInput() {
    if (this.opts.disabled) return;
    this._inp.focus();
    this._inp.select();
  }

  /** 输入中：只更新 dirty / outOfDomain 状态并发 input，不回写文本 */
  _onType() {
    if (this._composing) return;
    const text = this._inp.value;
    const parsed = parseValue(text);
    const prev = this._committed;

    this._editing = true;
    this._dirty = text.trim() !== formatValue(prev, { fractionDigits: this._digits() });
    this._out = isFinite(parsed) && !inDomain(parsed, this._domain());
    this._paintState();

    if (isFinite(parsed)) {
      this.emit('input', {
        value: parsed, previous: prev, source: SOURCE.USER, origin: ORIGIN.TYPE,
      });
    }
  }

  _commit(origin) {
    const prev = this._committed;
    const res = coerce(parseValue(this._inp.value), this._policy());
    const next = res.invalid ? prev : res.value;

    this._editing = false;
    this._dirty = false;
    this._out = false;
    this.opts.value = next;
    this._committed = next;
    this._write(next);
    this._paintState();

    if (next !== prev) this._emitChange(next, prev, origin);
  }

  _revert() {
    this._editing = false;
    this._dirty = false;
    this._out = false;
    this._write(this._committed);
    this._paintState();
  }

  _gestureInput(v, meta) {
    this._moved = true;
    const res = coerce(v, this._policy());
    if (res.invalid) return;
    const prev = meta && meta.previous != null ? meta.previous : this._committed;

    this._editing = false;
    this._dirty = false;
    this._out = false;
    this.opts.value = res.value;
    this._committed = res.value;
    this._write(res.value);
    this._paintState();

    this._emitInput(res.value, prev, meta ? meta.origin : ORIGIN.DRAG);
  }

  _gestureCommit(v, meta) {
    const res = coerce(v, this._policy());
    if (res.invalid) return;
    const prev = meta && meta.previous != null ? meta.previous : this._committed;

    this._editing = false;
    this._dirty = false;
    this._out = false;
    this.opts.value = res.value;
    this._committed = res.value;
    this._write(res.value);
    this._paintState();

    if (res.value !== prev) {
      this._emitChange(res.value, prev, meta ? meta.origin : ORIGIN.DRAG);
    }
  }

  /** 是否有未提交的输入 */
  get dirty() { return this._dirty; }

  /** 当前文本是否越界（只提示，不写回） */
  get outOfDomain() { return this._out; }
}

define('NumberBox', NumberBox);
