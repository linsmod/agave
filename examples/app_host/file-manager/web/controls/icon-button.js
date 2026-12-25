/*!
 * icon-button.js · 图标按钮
 * ------------------------------------------------------------------
 * 与 Button 的区别只在"没有文本"：正方形、无内边距、必须有可访问名。
 * 用原生 <button> 拿键盘与 disabled 语义；图标走 core/icons.js 的 16 网格。
 *
 * 提示：这里只把 title 写到原生属性上（浏览器自带 hover 提示）。需要
 * 富样式提示时，在应用侧把 Tooltip 挂到这个控件的宿主元素上 —— 控件之间
 * 不互相 import（TASK §2.2 L3 规则）。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; }
.ib {
  display: inline-flex; align-items: center; justify-content: center;
  width: var(--wb-ctl-h); height: var(--wb-ctl-h);
  margin: 0; padding: 0;
  border: 1px solid transparent; border-radius: var(--wb-r-m);
  background: transparent; color: var(--wb-txt-2);
  line-height: 1; cursor: pointer;
  transition: background .12s, color .12s, border-color .12s;
}
.ib:hover { background: var(--wb-bg-3); color: var(--wb-txt); }
.ib:active { background: var(--wb-bg-4); }
.ib:disabled { opacity: .4; cursor: not-allowed; }
.ib[data-variant="primary"] { color: var(--wb-accent-hi); }
.ib[data-variant="primary"]:hover { background: var(--wb-accent-dim); }
.ib[data-variant="danger"] { color: var(--wb-txt-2); }
.ib[data-variant="danger"]:hover { background: var(--wb-danger-dim); color: var(--wb-danger); }
.ib[data-pressed="true"] { background: var(--wb-accent-dim); color: var(--wb-accent-hi); }
.ib svg { display: block; pointer-events: none; }

:host([data-size="s"]) .ib { width: var(--wb-ctl-h-s); height: var(--wb-ctl-h-s); }
:host([data-size="l"]) .ib { width: var(--wb-ctl-h-l); height: var(--wb-ctl-h-l); }
`;

export class IconButton extends Control {
  static styles = [STYLES];

  build() {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'ib';
    this.shadow.append(btn);
    this._btn = btn;
    this._icon = null;

    // 内部 <button> 的 click 会穿过 shadow 冒泡到宿主，所以在宿主上收
    this.on('click', (ev) => {
      if (this.opts.disabled) return;
      this.emit('action', { action: 'click', icon: this.opts.icon || '', originalEvent: ev });
    });

    this.update();
  }

  update() {
    const o = this.opts;
    const btn = this._btn;

    btn.disabled = !!o.disabled;
    btn.dataset.variant = o.variant || 'default';
    btn.dataset.pressed = o.pressed ? 'true' : 'false';
    if (o.pressed) btn.setAttribute('aria-pressed', 'true');
    else btn.removeAttribute('aria-pressed');

    const name = o.icon ? String(o.icon) : '';
    if (name !== this._icon) {
      this._icon = name;
      const size = o.size === 's' ? 12 : o.size === 'l' ? 16 : 14;
      btn.innerHTML = iconSvg(name, o.iconSize || size);
    }

    const label = o.label || o.title || o.icon || '按钮';
    btn.setAttribute('aria-label', String(label));
    if (o.title) btn.title = String(o.title);
    else btn.removeAttribute('title');

    this.el.dataset.size = o.size || 'm';
  }
}

define('IconButton', IconButton);
