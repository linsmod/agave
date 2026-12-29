/*!
 * empty-state.js · 空状态
 * ------------------------------------------------------------------
 * 一块"没有内容"时的占位：图标 + 标题 + 说明 + 一个可选动作按钮。
 * 保持无业务词（不写"还没有模型"这类文案），文案全部由调用方给。
 *
 * role="status" + aria-live="polite"：状态出现时屏幕阅读器能读到，
 * 但不会打断当前朗读。动作按钮是原生 <button>，Tab 可达。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';

const STYLES = `
:host { display: block; min-width: 0; }
.es {
  display: flex; flex-direction: column; align-items: center; justify-content: center;
  gap: 6px; padding: 22px 16px; text-align: center;
  color: var(--wb-txt-3);
}
.es-icon {
  display: inline-flex; align-items: center; justify-content: center;
  width: 34px; height: 34px; margin-bottom: 2px;
  border-radius: 50%; background: var(--wb-bg-2); color: var(--wb-txt-4);
}
.es-icon:empty { display: none; }
.es-title {
  color: var(--wb-txt-2); font-size: var(--wb-fs-s); font-weight: 600;
}
.es-title:empty { display: none; }
.es-desc {
  max-width: 420px; color: var(--wb-txt-4);
  font-size: var(--wb-fs-xs); line-height: 1.7;
}
.es-desc:empty { display: none; }
.es-btn {
  margin: 8px 0 0; padding: 0 12px; height: var(--wb-ctl-h);
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2); color: var(--wb-txt);
  font: inherit; font-size: var(--wb-fs-s); cursor: pointer;
}
.es-btn:hover { background: var(--wb-bg-3); border-color: var(--wb-line-2); }
.es-btn[hidden] { display: none; }
`;

export class EmptyState extends Control {
  static styles = [STYLES];

  build() {
    const box = document.createElement('div');
    box.className = 'es';
    box.setAttribute('role', 'status');
    box.setAttribute('aria-live', 'polite');

    const icon = document.createElement('div');
    icon.className = 'es-icon';
    icon.setAttribute('aria-hidden', 'true');

    const title = document.createElement('div');
    title.className = 'es-title';

    const desc = document.createElement('div');
    desc.className = 'es-desc';

    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'es-btn';
    btn.hidden = true;

    box.append(icon, title, desc, btn);
    this.shadow.append(box);

    this._box = box;
    this._icon = icon;
    this._title = title;
    this._desc = desc;
    this._btn = btn;
    this._iconName = null;

    btn.addEventListener('click', () => {
      this.emit('action', {
        action: this.opts.action || 'action',
        text: this.opts.actionText == null ? '' : String(this.opts.actionText),
      });
    }, { signal: this._ac.signal });

    this.update();
  }

  update() {
    const o = this.opts;

    const iconName = o.icon ? String(o.icon) : '';
    if (iconName !== this._iconName) {
      this._iconName = iconName;
      this._icon.innerHTML = iconName ? iconSvg(iconName, 16) : '';
    }

    this._title.textContent = o.title == null ? '' : String(o.title);
    this._desc.textContent = o.description == null ? '' : String(o.description);

    const actionText = o.actionText == null ? '' : String(o.actionText);
    this._btn.textContent = actionText;
    this._btn.hidden = !actionText;
    if (o.actionDisabled) this._btn.disabled = true;
    else this._btn.disabled = false;

    this.el.dataset.tone = o.tone || 'default';
  }
}

define('EmptyState', EmptyState);
