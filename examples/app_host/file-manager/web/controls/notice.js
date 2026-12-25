/*!
 * notice.js · 轻提示
 * ------------------------------------------------------------------
 * 一条会自己消失的提示条。tone 只影响左侧色条与图标，不改变布局。
 *
 * 摆放归应用：把 Notice mount 到一个 fixed 定位的堆叠容器里（opts.parent），
 * 控件自己不做全局单例、不抢 body —— 多个提示的顺序由容器决定。
 * 自动消失用 setTimeout，dispose() 会清掉；hover 时暂停计时。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';

const STYLES = `
:host { display: block; }
.nt {
  display: flex; align-items: flex-start; gap: 8px;
  min-width: 200px; max-width: 360px; padding: 8px 10px;
  border: 1px solid var(--wb-line-2); border-left-width: 3px;
  border-radius: var(--wb-r-m);
  background: var(--wb-bg-2); color: var(--wb-txt);
  box-shadow: 0 10px 26px color-mix(in srgb, var(--wb-bg-0) 55%, transparent);
  font-size: var(--wb-fs-s); line-height: 1.5;
}
:host([data-tone="info"]) .nt { border-left-color: var(--wb-info); }
:host([data-tone="ok"]) .nt { border-left-color: var(--wb-ok); }
:host([data-tone="warn"]) .nt { border-left-color: var(--wb-accent); }
:host([data-tone="danger"]) .nt { border-left-color: var(--wb-danger); }

.nt-msg { flex: 1 1 auto; min-width: 0; word-break: break-word; }

.nt-close {
  flex: 0 0 auto; display: inline-flex; align-items: center; justify-content: center;
  width: 18px; height: 18px; margin: -2px -4px 0 0; padding: 0;
  border: 0; border-radius: var(--wb-r-s); background: transparent;
  color: var(--wb-txt-3); cursor: pointer;
}
.nt-close:hover { background: var(--wb-bg-4); color: var(--wb-txt); }
.nt-close[hidden] { display: none; }
`;

export class Notice extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;

    const box = document.createElement('div');
    box.className = 'nt';

    const msg = document.createElement('span');
    msg.className = 'nt-msg';

    const close = document.createElement('button');
    close.type = 'button';
    close.className = 'nt-close';
    close.setAttribute('aria-label', '关闭提示');
    close.innerHTML = iconSvg('close', 11);
    close.addEventListener('click', () => this.close('close'), { signal: this._ac.signal });

    box.append(msg, close);
    this.shadow.append(box);

    this._box = box;
    this._msg = msg;
    this._closeBtn = close;
    this._timer = 0;
    this._closed = false;

    // hover 暂停自动消失，移开重新计时
    this.el.addEventListener('pointerenter', () => clearTimeout(this._timer), { signal: this._ac.signal });
    this.el.addEventListener('pointerleave', () => this._schedule(), { signal: this._ac.signal });

    this.update();
    this._schedule();
  }

  _schedule() {
    clearTimeout(this._timer);
    const d = this.opts.duration;
    const ms = d == null ? 3200 : Number(d);
    if (!isFinite(ms) || ms <= 0 || this._closed) return;
    this._timer = setTimeout(() => this.close('timeout'), ms);
  }

  /** 关闭并发出 action；reason: timeout | close | api */
  close(reason = 'api') {
    if (this._closed) return;
    this._closed = true;
    clearTimeout(this._timer);
    this.emit('action', { action: 'dismiss', reason });
    this.dispose();
  }

  update() {
    const o = this.opts;
    const tone = ['info', 'ok', 'warn', 'danger'].includes(o.tone) ? o.tone : 'info';
    this.el.dataset.tone = tone;

    const text = o.text == null ? '' : String(o.text);
    if (this._msg.textContent !== text) this._msg.textContent = text;

    // danger 用 alert 抢读；其余用 status 不打断当前朗读
    this.el.setAttribute('role', tone === 'danger' ? 'alert' : 'status');
    this.el.setAttribute('aria-live', tone === 'danger' ? 'assertive' : 'polite');

    this._closeBtn.hidden = o.closable === false;
  }

  dispose() {
    clearTimeout(this._timer);
    super.dispose();
  }
}

define('Notice', Notice);
