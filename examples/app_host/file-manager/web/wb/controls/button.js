/*!
 * button.js · 按钮
 * ------------------------------------------------------------------
 * 用原生 <button> 而不是自绘 div：键盘（Enter/Space）、disabled 语义、
 * 焦点顺序、:focus-visible 全都由浏览器给，自绘只会做漏。
 * 颜色全部走 data-variant + --wb-*，换皮肤不需要动这个文件。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; }
.btn {
  display: inline-flex; align-items: center; justify-content: center; gap: 6px;
  height: var(--wb-ctl-h); min-width: var(--wb-ctl-h);
  margin: 0; padding: 0 10px;
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2); color: var(--wb-txt);
  font: inherit; font-size: var(--wb-fs-s); line-height: 1;
  cursor: pointer; user-select: none;
  transition: background .12s, border-color .12s, color .12s;
}
.btn:hover { background: var(--wb-bg-3); border-color: var(--wb-line-2); }
.btn:active { background: var(--wb-bg-4); }
.btn:disabled { opacity: .45; cursor: not-allowed; }

.btn[data-variant="primary"] {
  background: var(--wb-accent-dim); border-color: var(--wb-accent-line); color: var(--wb-accent-hi);
}
.btn[data-variant="primary"]:hover { background: var(--wb-accent-line); color: var(--wb-on-accent); }

.btn[data-variant="ghost"] { background: transparent; border-color: transparent; color: var(--wb-txt-2); }
.btn[data-variant="ghost"]:hover { background: var(--wb-bg-3); color: var(--wb-txt); }

.btn[data-variant="danger"] {
  background: transparent; color: var(--wb-danger);
  border-color: color-mix(in srgb, var(--wb-danger) 45%, transparent);
}
.btn[data-variant="danger"]:hover { background: var(--wb-danger-dim); }

.btn-icon { display: inline-flex; align-items: center; }
.btn-icon:empty { display: none; }
.btn-icon svg { display: block; }

:host([data-size="s"]) .btn { height: var(--wb-ctl-h-s); min-width: var(--wb-ctl-h-s); padding: 0 8px; font-size: var(--wb-fs-xs); }
:host([data-size="l"]) .btn { height: var(--wb-ctl-h-l); min-width: var(--wb-ctl-h-l); padding: 0 14px; font-size: var(--wb-fs-m); }
`;

export class Button extends Control {
  static styles = [STYLES];

  build() {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'btn';

    const icon = document.createElement('span');
    icon.className = 'btn-icon';
    const text = document.createElement('span');
    text.className = 'btn-text';

    btn.append(icon, text);
    this.shadow.append(btn);
    this._btn = btn;
    this._icon = icon;
    this._text = text;
    this._iconName = null;

    // 点在内部 <button> 上的 click 会穿过 shadow 冒泡到宿主，所以在宿主上收
    this.on('click', (ev) => {
      if (this.opts.disabled) return;
      this.emit('action', {
        action: 'click',
        text: this.opts.text == null ? '' : String(this.opts.text),
        variant: this.opts.variant || 'default',
        originalEvent: ev,
      });
    });

    this.update();
  }

  update() {
    const o = this.opts;
    const btn = this._btn;
    btn.disabled = !!o.disabled;
    btn.dataset.variant = o.variant || 'default';
    if (o.title) btn.title = String(o.title);
    else btn.removeAttribute('title');

    const label = o.text == null ? '' : String(o.text);
    if (this._text.textContent !== label) this._text.textContent = label;
    this._text.hidden = !label;

    // 图标只在名字变化时重写，避免每次 update 都重建 SVG
    const iconName = o.icon ? String(o.icon) : '';
    if (iconName !== this._iconName) {
      this._iconName = iconName;
      this._icon.innerHTML = iconName ? iconSvg(iconName, o.iconSize || 14) : '';
    }

    this.el.dataset.size = o.size || 'm';
    this.el.classList.toggle('is-disabled', !!o.disabled);

    // 无障碍名优先用显式 label（纯图标按钮必须给），否则由文本内容提供
    if (o.label) btn.setAttribute('aria-label', String(o.label));
    else btn.removeAttribute('aria-label');
  }
}

define('Button', Button);
