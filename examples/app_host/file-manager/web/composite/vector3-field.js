/*!
 * vector3-field.js · 三维向量输入
 * ------------------------------------------------------------------
 * x / y / z 三个 NumberBox 通过**注册表** create('NumberBox') 创建，
 * 共享同一份 domain / step / 精度；拖动、滚轮、键盘都由 NumberBox 自己处理
 * （它已经挂了 Gestures），本控件只做聚合与事件归一：
 *   value = { x, y, z }
 *   input  —— 任一轴拖动/输入中
 *   change —— 任一轴提交
 * 子控件的事件在本层截住（stopPropagation），对外只发一份，避免同一改动
 * 在冒泡路径上被消费两次。
 */

import { Control } from '../core/control.js';
import { define, create, has } from '../core/registry.js';
import { isNum, num } from '../core/util.js';

const STYLES = `
:host { display: block; min-width: 0; }
.v3 {
  display: flex; align-items: center; gap: 6px; min-width: 0;
}
.v3-cell {
  display: flex; align-items: center; gap: 4px;
  flex: 1 1 0; min-width: 0;
}
.v3-axis {
  flex: 0 0 auto; width: 10px; text-align: center;
  color: var(--wb-txt-4); font-family: var(--wb-mono); font-size: var(--wb-fs-2xs);
  text-transform: uppercase; user-select: none;
}
.v3-fallback {
  flex: 1 1 auto; min-width: 0; height: var(--wb-ctl-h); line-height: var(--wb-ctl-h);
  padding: 0 6px; overflow: hidden; white-space: nowrap; text-overflow: ellipsis;
  border: 1px dashed var(--wb-line-2); border-radius: var(--wb-r-m);
  color: var(--wb-txt-4); font-size: var(--wb-fs-2xs); font-family: var(--wb-mono);
}
`;

const AXES = ['x', 'y', 'z'];

export class Vector3Field extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;
    const box = document.createElement('div');
    box.className = 'v3';
    box.setAttribute('role', 'group');
    box.setAttribute('aria-label', String(o.label || o.ariaLabel || '向量'));
    this.shadow.append(box);

    this._box = box;
    this._boxes = { x: null, y: null, z: null };
    this._axisEls = { x: null, y: null, z: null };
    this._value = this._readValue(o.value);

    for (const axis of AXES) {
      const cell = document.createElement('div');
      cell.className = 'v3-cell';

      const tag = document.createElement('span');
      tag.className = 'v3-axis';
      tag.setAttribute('aria-hidden', 'true');
      tag.textContent = axis;

      cell.append(tag);
      box.append(cell);
      this._axisEls[axis] = tag;

      if (!has('NumberBox')) {
        const fallback = document.createElement('div');
        fallback.className = 'v3-fallback';
        fallback.textContent = `${axis}=${this._value[axis]}`;
        cell.append(fallback);
        continue;
      }

      const nbx = create('NumberBox', {
        ...this._boxOpts(),
        value: this._value[axis],
        label: `${o.label || o.ariaLabel || '向量'} ${axis}`,
      });
      nbx.el.style.width = '100%';
      nbx.el.style.display = 'block';
      cell.append(nbx.el);
      this._boxes[axis] = nbx;

      const relay = (kind) => (ev) => {
        // 子控件的 input/change 会穿过本层宿主冒泡出去，这里截住，只发一份
        ev.stopPropagation();
        this._onAxis(axis, kind, ev.detail);
      };
      nbx.on('input', relay('input'));
      nbx.on('change', relay('change'));
    }

    this.update();
  }

  _boxOpts() {
    const o = this.opts;
    const spec = o.spec && typeof o.spec === 'object' ? o.spec : null;
    const out = {};
    if (spec) out.spec = spec;
    if (o.min !== undefined) out.min = o.min;
    if (o.max !== undefined) out.max = o.max;
    if (o.step !== undefined) out.step = o.step;
    if (o.fractionDigits !== undefined) out.fractionDigits = o.fractionDigits;
    if (o.disabled !== undefined) out.disabled = o.disabled;
    return out;
  }

  _readValue(raw) {
    if (Array.isArray(raw)) {
      return { x: num(raw[0], 0), y: num(raw[1], 0), z: num(raw[2], 0) };
    }
    const src = raw && typeof raw === 'object' ? raw : {};
    return {
      x: isNum(src.x) ? src.x : num(src.x, 0),
      y: isNum(src.y) ? src.y : num(src.y, 0),
      z: isNum(src.z) ? src.z : num(src.z, 0),
    };
  }

  _onAxis(axis, kind, detail) {
    const previous = { ...this._value };
    const value = this._readValue(detail && detail.value != null ? { ...this._value, [axis]: detail.value } : this._value);
    this._value = value;
    this.opts.value = { ...value };

    const payload = {
      value: { ...value },
      previous,
      axis,
      source: (detail && detail.source) || 'user',
      origin: (detail && detail.origin) || 'type',
    };
    this.emit(kind, payload);
  }

  update() {
    const o = this.opts;
    if (o.value !== undefined) this._value = this._readValue(o.value);
    this.opts.value = { ...this._value };

    for (const axis of AXES) {
      const nbx = this._boxes[axis];
      if (nbx) {
        nbx.set(this._boxOpts());
        nbx.value = this._value[axis];
        const tag = this._axisEls[axis];
        if (tag) tag.textContent = axis;
      } else if (this._axisEls[axis]) {
        const fallback = this._axisEls[axis].nextElementSibling;
        if (fallback) fallback.textContent = `${axis}=${this._value[axis]}`;
      }
    }

    const label = o.label || o.ariaLabel;
    if (label) this._box.setAttribute('aria-label', String(label));
    else this._box.setAttribute('aria-label', '向量');
  }

  get value() { return { ...this._value }; }

  set value(v) {
    this.opts.value = v;
    this.update();
  }
}

define('Vector3Field', Vector3Field);
