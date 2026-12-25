/*!
 * progress-bar.js · 进度条
 * ------------------------------------------------------------------
 * 纯展示：role="progressbar" + aria-valuenow/valuetext；indeterminate 时去掉
 * aria-valuenow（屏幕阅读器会说"忙碌"），视觉上用一段来回扫的填充。
 *
 * 不占 Tab 序列，不接收键盘 —— 进度不是可操作的值，别让用户 Tab 到它。
 * 颜色只用 --wb-*，tone 通过 data-tone 选语义色，换皮肤不需要改这个文件。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { clamp, round } from '../core/util.js';

const STYLES = `
:host { display: block; min-width: 0; }
.pb { display: flex; flex-direction: column; gap: 4px; min-width: 0; }

.pb-head {
  display: flex; align-items: baseline; gap: 8px; min-width: 0;
  color: var(--wb-txt-3); font-size: var(--wb-fs-xs);
}
.pb-head[hidden] { display: none; }
.pb-name { flex: 1 1 auto; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.pb-val { flex: 0 0 auto; color: var(--wb-txt-2); font-family: var(--wb-mono); font-size: var(--wb-fs-2xs); }

.pb-track {
  position: relative; overflow: hidden;
  height: 5px; width: 100%;
  border-radius: 999px; background: var(--wb-bg-3);
}
:host([data-size="l"]) .pb-track { height: 8px; }
.pb-fill {
  height: 100%; width: 0%;
  border-radius: inherit; background: var(--wb-accent);
  transition: width .18s ease-out, background .12s;
}
:host([data-tone="ok"]) .pb-fill { background: var(--wb-ok); }
:host([data-tone="info"]) .pb-fill { background: var(--wb-info); }
:host([data-tone="danger"]) .pb-fill { background: var(--wb-danger); }

:host([data-indeterminate="true"]) .pb-fill {
  width: 34%;
  animation: pb-sweep 1.1s ease-in-out infinite;
}
@keyframes pb-sweep {
  0% { transform: translateX(-110%); }
  100% { transform: translateX(320%); }
}
`;

export class ProgressBar extends Control {
  static styles = [STYLES];

  build() {
    const box = document.createElement('div');
    box.className = 'pb';

    const head = document.createElement('div');
    head.className = 'pb-head';
    head.hidden = true;
    const name = document.createElement('span');
    name.className = 'pb-name';
    const val = document.createElement('span');
    val.className = 'pb-val';
    head.append(name, val);

    const track = document.createElement('div');
    track.className = 'pb-track';
    track.setAttribute('role', 'progressbar');
    const fill = document.createElement('div');
    fill.className = 'pb-fill';
    track.append(fill);

    box.append(head, track);
    this.shadow.append(box);

    this._box = box;
    this._head = head;
    this._name = name;
    this._val = val;
    this._track = track;
    this._fill = fill;

    this.update();
  }

  _min() {
    const n = Number(this.opts.min);
    return isFinite(n) ? n : 0;
  }

  _max() {
    const n = Number(this.opts.max);
    return isFinite(n) && n > this._min() ? n : 100;
  }

  _value() {
    const min = this._min();
    const max = this._max();
    const n = Number(this.opts.value);
    return clamp(isFinite(n) ? n : min, min, max);
  }

  update() {
    const o = this.opts;
    const min = this._min();
    const max = this._max();
    const v = this._value();
    const span = (max - min) || 1;
    const pct = ((v - min) / span) * 100;
    const ind = !!o.indeterminate;

    this.el.dataset.tone = o.tone || 'default';
    this.el.dataset.size = o.size || 'm';
    this.el.dataset.indeterminate = ind ? 'true' : 'false';

    const label = o.label == null ? '' : String(o.label);
    this._track.setAttribute('aria-label', String(o.ariaLabel || label || '进度'));
    this._track.setAttribute('aria-valuemin', String(min));
    this._track.setAttribute('aria-valuemax', String(max));

    if (ind) {
      this._track.removeAttribute('aria-valuenow');
      this._track.setAttribute('aria-busy', 'true');
      this._track.removeAttribute('aria-valuetext');
    } else {
      this._track.setAttribute('aria-valuenow', String(v));
      this._track.removeAttribute('aria-busy');
      this._track.setAttribute('aria-valuetext', `${round(pct, 0)}%`);
    }

    const showVal = o.showValue === true && !ind;
    this._name.textContent = label;
    this._val.textContent = showVal ? `${round(pct, 0)}%` : '';
    this._head.hidden = !label && !showVal;

    this._fill.style.width = ind ? '' : `${pct.toFixed(2)}%`;
  }

  get value() { return this._value(); }

  set value(v) {
    this.opts.value = v;
    this.update();
  }
}

define('ProgressBar', ProgressBar);
