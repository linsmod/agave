/*!
 * split-pane.js · 分栏
 * ------------------------------------------------------------------
 * direction: 'horizontal' = 左右分栏（分隔条竖直），'vertical' = 上下分栏。
 * 拖动用 pointer capture：指针移出分隔条、移出窗口都不会丢事件；拖动期间
 * 宿主加 .is-drag 关掉文本选择。键盘：方向键 ±step，Home/End 到两端。
 *
 * 事件口径与 Slider 一致：拖动过程 input，松手 change；键盘一次按键 =
 * input + change（一次提交）。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { clamp, round } from '../core/util.js';

const STYLES = `
:host { display: block; min-width: 0; min-height: 0; }
.sp {
  display: flex; width: 100%; height: 100%;
  min-width: 0; min-height: 0;
}
:host([data-dir="vertical"]) .sp { flex-direction: column; }

.sp-a { flex: 0 0 50%; min-width: 0; min-height: 0; overflow: auto; }
.sp-b { flex: 1 1 auto; min-width: 0; min-height: 0; overflow: auto; }

.sp-bar {
  position: relative; flex: 0 0 auto;
  border: 0; background: var(--wb-bg-1);
  touch-action: none;
}
:host([data-dir="horizontal"]) .sp-bar {
  width: 6px; cursor: col-resize;
  border-left: 1px solid var(--wb-line); border-right: 1px solid var(--wb-line);
}
:host([data-dir="vertical"]) .sp-bar {
  height: 6px; cursor: row-resize;
  border-top: 1px solid var(--wb-line); border-bottom: 1px solid var(--wb-line);
}
.sp-bar:hover, .sp-bar:focus-visible { background: var(--wb-accent-dim); }

:host(.is-drag) { user-select: none; }
:host(.is-drag) .sp-bar { background: var(--wb-accent-line); }
`;

export class SplitPane extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;
    const dir = o.direction === 'vertical' ? 'vertical' : 'horizontal';

    const box = document.createElement('div');
    box.className = 'sp';

    const a = document.createElement('div');
    a.className = 'sp-a';
    const b = document.createElement('div');
    b.className = 'sp-b';

    const bar = document.createElement('div');
    bar.className = 'sp-bar';
    bar.tabIndex = 0;
    bar.setAttribute('role', 'separator');
    bar.setAttribute('aria-orientation', dir === 'horizontal' ? 'vertical' : 'horizontal');
    bar.setAttribute('aria-label', '拖动或方向键调整分栏比例');

    box.append(a, bar, b);
    this.shadow.append(box);

    this._box = box;
    this._a = a;
    this._b = b;
    this._bar = bar;
    this._dir = dir;
    this._drag = null;

    const initial = o.hratio != null ? o.hratio : o.ratio;
    this._ratio = this._clamp(initial == null ? 0.5 : initial);
    this._committed = this._ratio;
    this.opts.hratio = this._ratio;

    this.el.dataset.dir = dir;

    if (o.first) this._a.append(o.first && o.first.el ? o.first.el : o.first);
    if (o.second) this._b.append(o.second && o.second.el ? o.second.el : o.second);

    const sig = this._ac.signal;

    bar.addEventListener('pointerdown', (ev) => {
      if (this.opts.disabled || ev.button !== 0) return;
      ev.preventDefault();
      this._drag = { prev: this._committed };
      this.el.classList.add('is-drag');
      try { bar.setPointerCapture(ev.pointerId); } catch { /* 未连接时忽略 */ }
      bar.focus();
    }, { signal: sig });

    bar.addEventListener('pointermove', (ev) => {
      if (!this._drag) return;
      const r = box.getBoundingClientRect();
      const raw = this._dir === 'horizontal'
        ? (ev.clientX - r.left) / (r.width || 1)
        : (ev.clientY - r.top) / (r.height || 1);
      this._apply(raw, { input: true, origin: 'drag' });
    }, { signal: sig });

    const end = (ev) => {
      if (!this._drag) return;
      this._drag = null;
      this.el.classList.remove('is-drag');
      try { bar.releasePointerCapture(ev.pointerId); } catch { /* 已释放 */ }
      this._apply(this._ratio, { change: true, origin: 'drag' });
    };
    bar.addEventListener('pointerup', end, { signal: sig });
    bar.addEventListener('pointercancel', end, { signal: sig });

    bar.addEventListener('keydown', (ev) => {
      if (this.opts.disabled || ev.isComposing) return;
      const horiz = this._dir === 'horizontal';
      const step = this._step();
      let next = null;
      if ((horiz && ev.key === 'ArrowRight') || (!horiz && ev.key === 'ArrowDown')) next = this._ratio + step;
      else if ((horiz && ev.key === 'ArrowLeft') || (!horiz && ev.key === 'ArrowUp')) next = this._ratio - step;
      else if (ev.key === 'Home') next = this._min();
      else if (ev.key === 'End') next = this._max();
      if (next == null) return;
      ev.preventDefault();
      this._apply(next, { input: true, change: true, origin: 'key' });
    }, { signal: sig });

    this.update();
  }

  _min() {
    return this.opts.minRatio != null ? Number(this.opts.minRatio) : 0.05;
  }

  _max() {
    return this.opts.maxRatio != null ? Number(this.opts.maxRatio) : 0.95;
  }

  _step() {
    const s = this.opts.step != null ? Number(this.opts.step) : 0.02;
    return isFinite(s) && s > 0 ? s : 0.02;
  }

  _clamp(v) {
    return round(clamp(Number(v), this._min(), this._max()), 4);
  }

  _apply(raw, { input = false, change = false, origin = 'api' } = {}) {
    const prev = this._committed;
    const next = this._clamp(raw);
    this._ratio = next;
    this.opts.hratio = next;
    this._paint();

    if (input) {
      this.emit('input', {
        value: next, previous: prev, source: 'user', origin,
      });
    }
    if (change) {
      this._committed = next;
      if (next !== prev) {
        this.emit('change', {
          value: next, previous: prev, source: 'user', origin,
        });
      }
    }
  }

  _paint() {
    this._a.style.flexBasis = `${(this._ratio * 100).toFixed(2)}%`;
    const bar = this._bar;
    bar.setAttribute('aria-valuenow', String(Math.round(this._ratio * 100)));
    bar.setAttribute('aria-valuemin', String(Math.round(this._min() * 100)));
    bar.setAttribute('aria-valuemax', String(Math.round(this._max() * 100)));
    bar.setAttribute('aria-valuetext', `${Math.round(this._ratio * 100)}%`);
  }

  update() {
    const o = this.opts;
    if (o.disabled) this._bar.setAttribute('aria-disabled', 'true');
    else this._bar.removeAttribute('aria-disabled');

    if (o.hratio != null) {
      const r = this._clamp(o.hratio);
      this._ratio = r;
      this._committed = r;
    }
    this._paint();
  }

  get paneA() { return this._a; }

  get paneB() { return this._b; }

  get value() { return this._ratio; }

  set value(v) {
    this.opts.hratio = v;
    this.update();
  }
}

define('SplitPane', SplitPane);
