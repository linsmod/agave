/*!
 * modal.js · 模态对话框
 * ------------------------------------------------------------------
 * 打开/关闭、遮罩、焦点陷阱、Esc、焦点归还全部交给
 * core/services/overlay.js（modal: true, centered: true）——
 * 控件只画标题 / 正文 / 按钮，不自己建遮罩。
 *
 * 按钮可以带 onClick：返回 Promise 时进入"提交中"状态（全部按钮禁用、
 * aria-busy），成功则关闭，失败留在窗内显示错误（Esc 仍可取消）；
 * 返回 false 表示校验没过、留在窗内。没有 onClick 的按钮保持老口径：
 * 发 action 后按 closeOnAction 决定是否关闭。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';
import { uid } from '../core/util.js';
import { getOverlay } from '../core/services/overlay.js';

const STYLES = `
:host { display: contents; }
.md {
  display: flex; flex-direction: column;
  width: min(440px, calc(100vw - 24px)); max-height: min(78vh, 640px);
  border: 1px solid var(--wb-line-2); border-radius: var(--wb-r-l);
  background: var(--wb-bg-1); color: var(--wb-txt);
  box-shadow: 0 24px 64px color-mix(in srgb, var(--wb-bg-0) 68%, transparent);
  overflow: hidden;
}
.md[hidden] { display: none; }

.md-head {
  display: flex; align-items: center; gap: 8px;
  padding: 9px 12px; border-bottom: 1px solid var(--wb-line);
  background: var(--wb-bg-2);
}
.md-title { flex: 1 1 auto; min-width: 0; font-size: var(--wb-fs-m); font-weight: 600; }
.md-x {
  flex: 0 0 auto; display: inline-flex; align-items: center; justify-content: center;
  width: 22px; height: 22px; margin: 0 -4px 0 0; padding: 0;
  border: 0; border-radius: var(--wb-r-s); background: transparent;
  color: var(--wb-txt-3); cursor: pointer;
}
.md-x:hover { background: var(--wb-bg-4); color: var(--wb-txt); }

.md-body {
  flex: 1 1 auto; min-height: 0; overflow: auto;
  padding: 12px; font-size: var(--wb-fs-s); line-height: 1.6;
}

.md-err {
  margin: 0; padding: 8px 12px 0;
  color: var(--wb-danger); font-size: var(--wb-fs-xs); line-height: 1.6;
  white-space: pre-wrap;
}
.md-err[hidden] { display: none; }

.md-foot {
  display: flex; justify-content: flex-end; gap: 8px;
  padding: 10px 12px; border-top: 1px solid var(--wb-line);
}
.md-foot[hidden] { display: none; }

.md-btn {
  height: var(--wb-ctl-h); margin: 0; padding: 0 12px;
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2); color: var(--wb-txt);
  font: inherit; font-size: var(--wb-fs-s); cursor: pointer;
}
.md-btn:hover { background: var(--wb-bg-3); }
.md-btn[data-variant="primary"] {
  background: var(--wb-accent-dim); border-color: var(--wb-accent-line); color: var(--wb-accent-hi);
}
.md-btn[data-variant="danger"] {
  background: transparent; color: var(--wb-danger);
  border-color: color-mix(in srgb, var(--wb-danger) 45%, transparent);
}
.md-btn:disabled { opacity: .45; cursor: not-allowed; }
`;

const DEFAULT_BUTTONS = [
  { text: '取消', action: 'cancel' },
  { text: '确定', action: 'confirm', variant: 'primary' },
];

export class Modal extends Control {
  static styles = [STYLES];

  build() {
    const dlg = document.createElement('div');
    dlg.className = 'md';
    dlg.setAttribute('role', 'dialog');
    dlg.setAttribute('aria-modal', 'true');
    dlg.hidden = true;

    const head = document.createElement('div');
    head.className = 'md-head';
    const title = document.createElement('div');
    title.className = 'md-title';
    title.id = uid('md-title');
    const x = document.createElement('button');
    x.type = 'button';
    x.className = 'md-x';
    x.setAttribute('aria-label', '关闭');
    x.innerHTML = iconSvg('close', 12);
    head.append(title, x);

    const body = document.createElement('div');
    body.className = 'md-body';

    const err = document.createElement('div');
    err.className = 'md-err';
    err.setAttribute('role', 'alert');
    err.hidden = true;

    const foot = document.createElement('div');
    foot.className = 'md-foot';

    dlg.append(head, body, err, foot);
    this.shadow.append(dlg);
    dlg.setAttribute('aria-labelledby', title.id);

    this._dlg = dlg;
    this._title = title;
    this._body = body;
    this._err = err;
    this._foot = foot;
    this._handle = null;
    this._open = false;
    this._returnFocus = null;
    this._buttonsSig = '';
    this._primary = null;
    this._btnEls = [];
    this._pending = null;

    x.addEventListener('click', () => this.close('close'), { signal: this._ac.signal });

    if (this.opts.content) {
      const el = this.opts.content.el ? this.opts.content.el : this.opts.content;
      if (el && el.nodeType === 1) body.append(el);
    }

    this.update();
  }

  _buttons() {
    return Array.isArray(this.opts.buttons) && this.opts.buttons.length
      ? this.opts.buttons : DEFAULT_BUTTONS;
  }

  _renderButtons() {
    const buttons = this._buttons();
    const sig = buttons.map((b) => `${b.action}\u0001${b.text}\u0001${b.variant || ''}\u0001${b.disabled ? 1 : 0}`).join('\u0002');
    if (sig === this._buttonsSig) return;
    this._buttonsSig = sig;

    this._foot.textContent = '';
    this._primary = null;
    this._btnEls = [];

    for (const cfg of buttons) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'md-btn';
      btn.dataset.variant = cfg.variant || 'default';
      btn.dataset.action = String(cfg.action);
      btn.textContent = cfg.text == null ? String(cfg.action) : String(cfg.text);
      btn.disabled = !!cfg.disabled;
      btn.addEventListener('click', () => this._act(cfg.action), { signal: this._ac.signal });
      this._foot.append(btn);
      this._btnEls.push(btn);
      if (cfg.variant === 'primary' && !this._primary) this._primary = btn;
    }
    this._applyPending();
  }

  _btnCfg(action) {
    return this._buttons().find((b) => String(b.action) === String(action)) || null;
  }

  /** 提交中：全部按钮禁用并标 aria-busy，Esc / 遮罩仍然可以取消 */
  _applyPending() {
    this._dlg.setAttribute('aria-busy', this._pending ? 'true' : 'false');
    for (const btn of this._btnEls) {
      const cfg = this._btnCfg(btn.dataset.action);
      btn.disabled = !!this._pending || !!(cfg && cfg.disabled);
      btn.dataset.busy = this._pending && btn.dataset.action === this._pending ? 'true' : 'false';
    }
  }

  _setPending(action) {
    this._pending = action;
    this._applyPending();
  }

  showError(error) {
    const message = error && error.message ? error.message : String(error || '提交失败');
    this._err.textContent = message;
    this._err.hidden = false;
    this.emit('action', { action: 'error', message, modal: this });
    return message;
  }

  _act(action) {
    if (this._pending) return;
    const cfg = this._btnCfg(action);
    this.emit('action', { action, modal: this });

    // 有 onClick 就走提交流程；否则保持老口径，按 closeOnAction 关闭
    if (cfg && typeof cfg.onClick === 'function') {
      this._run(cfg);
      return;
    }
    if (this.opts.closeOnAction !== false) this.close(action);
  }

  _run(cfg) {
    let result;
    try {
      result = cfg.onClick({ modal: this, action: cfg.action, close: (r) => this.close(r) });
    } catch (error) {
      this.showError(error);
      return;
    }

    if (!result || typeof result.then !== 'function') {
      // 同步返回：false = 留在窗内（校验没过），其余正常关闭
      if (result === false) return;
      if (this.opts.closeOnAction !== false) this.close(cfg.action);
      return;
    }

    this._setPending(String(cfg.action));
    result.then(
      (value) => {
        if (!this._open) return;
        this._setPending(null);
        if (value === false) return;
        this.close(cfg.action);
      },
      (error) => {
        // 失败留在窗内：错误写在正文下方，按钮重新可点，用户可以改完再提交
        if (!this._open) return;
        this._setPending(null);
        this.showError(error);
      },
    );
  }

  open() {
    if (this._open) return this;
    this._pending = null;
    this._err.hidden = true;
    this._err.textContent = '';
    this._renderButtons();

    const o = this.opts;
    if (o.title != null) this._title.textContent = String(o.title);
    if (o.text != null && !this._body.firstChild) {
      this._body.textContent = String(o.text);
    }
    if (o.width != null) {
      this._dlg.style.width = typeof o.width === 'number' ? `${o.width}px` : String(o.width);
    }

    this._returnFocus = o.returnFocusEl || document.activeElement;
    this._dlg.hidden = false;

    const overlay = o.overlay || getOverlay();
    this._handle = overlay.open({
      el: this._dlg,
      container: this.shadow,
      modal: true,
      centered: true,
      closeOnOutside: false,
      closeOnEsc: o.closeOnEsc !== false,
      closeOnScrim: o.closeOnScrim !== false,
      returnFocus: true,
      returnFocusEl: this._returnFocus,
      onClose: (reason) => {
        this._dlg.hidden = true;
        this._handle = null;
        this._open = false;
        // 关掉时一定解除"提交中"：否则下次打开按钮还是禁用状态
        this._setPending(null);
        if (reason === 'esc' || reason === 'scrim' || reason === 'close') {
          this.emit('action', { action: 'cancel', reason, modal: this });
        }
        this.emit('action', { action: 'close', reason, modal: this });
      },
    });

    this._open = true;
    if (o.initialFocus !== 'first' && this._primary && typeof this._primary.focus === 'function') {
      this._primary.focus();
    }
    this.emit('action', { action: 'open', modal: this });
    return this;
  }

  close(reason = 'api') {
    if (this._handle) this._handle.close(reason);
    return this;
  }

  update() {
    const o = this.opts;
    this._renderButtons();
    if (o.title != null) this._title.textContent = String(o.title);
    this._foot.hidden = this._buttons().length === 0;
  }

  get isOpen() { return this._open; }

  dispose() {
    if (this._handle) this._handle.close('dispose');
    super.dispose();
  }
}

define('Modal', Modal);
