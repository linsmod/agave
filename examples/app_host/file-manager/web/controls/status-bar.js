/*!
 * status-bar.js · 状态栏
 * ------------------------------------------------------------------
 * 左 / 中 / 右三段文本 + 一个 fps 槽位。纯展示控件，没有交互，所以不占
 * Tab 序列；中间的 message 用 aria-live="polite"，屏幕阅读器能读到状态变化。
 *
 * left / center / right 接受字符串或字符串数组（数组按顺序排成多个 span）。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';

const STYLES = `
:host { display: block; }
.sb {
  display: flex; align-items: center; gap: 12px;
  min-width: 0; height: 100%;
  color: var(--wb-txt-3); font-size: var(--wb-fs-xs);
}
.sb-sec { display: flex; align-items: center; gap: 10px; min-width: 0; }
.sb-sec.is-left { flex: 0 1 auto; }
.sb-sec.is-center { flex: 1 1 auto; justify-content: center; min-width: 0; }
.sb-sec.is-right { flex: 0 1 auto; justify-content: flex-end; }
.sb-item { white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
.sb-item.is-msg { color: var(--wb-txt-2); }
.sb-fps {
  flex: 0 0 auto; min-width: 52px; text-align: right;
  color: var(--wb-txt-4); font-family: var(--wb-mono); font-size: var(--wb-fs-2xs);
}
.sb-fps[hidden] { display: none; }
`;

export class StatusBar extends Control {
  static styles = [STYLES];

  build() {
    const bar = document.createElement('div');
    bar.className = 'sb';
    bar.setAttribute('role', 'status');

    const left = document.createElement('div');
    left.className = 'sb-sec is-left';
    const center = document.createElement('div');
    center.className = 'sb-sec is-center';
    center.setAttribute('aria-live', 'polite');
    const right = document.createElement('div');
    right.className = 'sb-sec is-right';

    const fps = document.createElement('span');
    fps.className = 'sb-fps';
    fps.hidden = true;

    bar.append(left, center, right, fps);
    this.shadow.append(bar);

    this._left = left;
    this._center = center;
    this._right = right;
    this._fps = fps;

    this.update();
  }

  _fill(node, value, cls) {
    const text = Array.isArray(value) ? value : (value == null ? [] : [value]);
    const key = text.join('\u0001');
    if (node.dataset.sig === key) return;
    node.dataset.sig = key;
    node.textContent = '';
    for (const item of text) {
      const span = document.createElement('span');
      span.className = cls ? `sb-item ${cls}` : 'sb-item';
      span.textContent = String(item);
      node.append(span);
    }
  }

  update() {
    const o = this.opts;
    this._fill(this._left, o.left, '');
    this._fill(this._center, o.center, 'is-msg');
    this._fill(this._right, o.right, '');

    const fps = o.fps;
    const show = fps != null && fps !== false && fps !== '';
    this._fps.hidden = !show;
    if (show) {
      this._fps.textContent = typeof fps === 'number' ? `${Math.round(fps)} fps` : String(fps);
    }
  }
}

define('StatusBar', StatusBar);
