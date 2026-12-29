/*!
 * tooltip.js · 提示气泡
 * ------------------------------------------------------------------
 * 只做 hover / focus 延迟显示，**不 portal 到 body**：气泡 append 在自己的
 * shadow root 里（overlay 的 container 覆盖），样式不外泄，也不污染页面。
 *
 * 定位、翻边、关闭由 core/services/overlay.js 统一负责；本控件只决定
 * "什么时候显示"和"气泡里写什么"。
 *
 * 用法：new Tooltip({ target, text, placement: 'top' })
 * target 可以是元素，也可以是另一个控件（自动取 .el）。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { uid } from '../core/util.js';
import { getOverlay } from '../core/services/overlay.js';

const STYLES = `
:host { display: inline-block; width: 0; height: 0; }
.tip {
  max-width: 240px; padding: 5px 8px;
  border: 1px solid var(--wb-line-2); border-radius: var(--wb-r-m);
  background: var(--wb-bg-3); color: var(--wb-txt);
  font: 400 var(--wb-fs-xs)/1.5 var(--wb-font);
  white-space: normal; word-break: break-word;
  box-shadow: 0 8px 22px color-mix(in srgb, var(--wb-bg-0) 62%, transparent);
  pointer-events: none;
}
.tip[hidden] { display: none; }
`;

export class Tooltip extends Control {
  static styles = [STYLES];

  build() {
    const tip = document.createElement('div');
    tip.className = 'tip';
    tip.id = uid('tip');
    tip.setAttribute('role', 'tooltip');
    tip.hidden = true;
    this.shadow.append(tip);

    this._tip = tip;
    this._handle = null;
    this._timer = 0;
    this._target = this.opts.target && this.opts.target.el ? this.opts.target.el : this.opts.target;
    if (!this._target) this._target = this.el;

    const sig = this._ac.signal;
    const t = this._target;

    t.addEventListener('pointerenter', () => this._schedule(), { signal: sig });
    t.addEventListener('pointerleave', () => this._hide(), { signal: sig });
    t.addEventListener('focusin', () => this._schedule(), { signal: sig });
    t.addEventListener('focusout', () => this._hide(), { signal: sig });
    // 点击通常意味着"我要操作它了"，提示先撤
    t.addEventListener('pointerdown', () => this._hide(), { signal: sig });

    this.update();
  }

  _schedule() {
    clearTimeout(this._timer);
    const delay = this.opts.delay == null ? 420 : Math.max(0, Number(this.opts.delay) || 0);
    this._timer = setTimeout(() => this._show(), delay);
  }

  _show() {
    const text = this.opts.text;
    if (text == null || this.opts.disabled || this._handle) return;
    if (!this._target || this._target.isConnected === false) return;

    this._tip.textContent = String(text);
    this._tip.hidden = false;

    const overlay = this.opts.overlay || getOverlay();
    this._handle = overlay.open({
      anchor: this._target,
      el: this._tip,
      container: this.shadow,
      placement: this.opts.placement || 'top',
      closeOnOutside: false,
      closeOnEsc: false,
      returnFocus: false,
      onClose: () => {
        this._tip.hidden = true;
        this._handle = null;
      },
    });
  }

  _hide() {
    clearTimeout(this._timer);
    if (this._handle) this._handle.close('hide');
  }

  update() {
    const o = this.opts;
    const text = o.text == null ? '' : String(o.text);
    this._tip.textContent = text;

    if (this._target && typeof this._target.setAttribute === 'function') {
      if (text) this._target.setAttribute('aria-describedby', this._tip.id);
      else this._target.removeAttribute('aria-describedby');
    }

    if (o.disabled) this._hide();
  }

  dispose() {
    clearTimeout(this._timer);
    if (this._handle) this._handle.close('dispose');
    super.dispose();
  }
}

define('Tooltip', Tooltip);
