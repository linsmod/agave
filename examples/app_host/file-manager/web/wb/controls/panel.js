/*!
 * panel.js · 面板
 * ------------------------------------------------------------------
 * 折叠头用原生 <button>（Enter/Space 可操作、aria-expanded 有语义），
 * 内容区是宿主 shadow 里的普通容器：应用把子控件 mount 到 panel.body。
 *
 * 口径：折叠是"结构状态"不是"值"，所以发 action: 'toggle'，同时补一个
 * change（value = collapsed）给只想订阅布尔值的消费方。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';
import { uid } from '../core/util.js';

const STYLES = `
:host {
  display: block; overflow: hidden;
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-1);
}
:host([data-flat="true"]) { border: 0; border-radius: 0; background: transparent; }

.pn-head {
  display: flex; align-items: center; gap: 6px; width: 100%;
  height: var(--wb-ctl-h); margin: 0; padding: 0 var(--wb-pad-x);
  border: 0; background: var(--wb-bg-2); color: var(--wb-txt-2);
  font: inherit; font-size: var(--wb-fs-s); text-align: left;
  cursor: pointer; user-select: none;
}
div.pn-head { cursor: default; }
.pn-head:hover { background: var(--wb-bg-3); color: var(--wb-txt); }
.pn-head.is-static:hover { background: var(--wb-bg-2); color: var(--wb-txt-2); }
.pn-head:disabled { opacity: .5; cursor: not-allowed; }

.pn-chevron { display: inline-flex; flex: 0 0 auto; color: var(--wb-txt-3); transition: transform .12s; }
:host([data-collapsed="true"]) .pn-chevron { transform: rotate(-90deg); }

.pn-title {
  flex: 1 1 auto; min-width: 0; overflow: hidden; text-overflow: ellipsis;
  white-space: nowrap; font-size: var(--wb-fs-s); font-weight: 600; color: var(--wb-txt-2);
  letter-spacing: 0;
}

.pn-body { padding: var(--wb-gap) var(--wb-pad-x); border-top: 1px solid var(--wb-line); }
.pn-body[data-pad="none"] { padding: 0; }
.pn-body[hidden] { display: none; }
.pn-body.is-scroll { overflow: auto; max-height: var(--wb-panel-max-h, 320px); }
`;

export class Panel extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;
    const collapsible = o.collapsible !== false;

    const head = document.createElement(collapsible ? 'button' : 'div');
    if (collapsible) head.type = 'button';
    head.className = collapsible ? 'pn-head' : 'pn-head is-static';

    const chev = collapsible ? document.createElement('span') : null;
    if (chev) {
      chev.className = 'pn-chevron';
      chev.innerHTML = iconSvg('chevron', 12);
    }

    const title = document.createElement('span');
    title.className = 'pn-title';

    // 非折叠面板不摆箭头：否则标题会被箭头挤右，和 body 内容左缘对不齐
    if (chev) head.append(chev);
    head.append(title);

    const body = document.createElement('div');
    body.className = 'pn-body';
    body.id = uid('pn-body');
    // 内容自带内边距（PropertyGrid / DetailList 这类复合控件）时关掉 body 的，
    // 否则 8+8 会跟 8px 的标题行错位。
    if (o.padded === false) body.dataset.pad = 'none';

    this.shadow.append(head, body);
    this._head = head;
    this._title = title;
    this._body = body;
    this._collapsed = !!o.collapsed;
    this._collapsible = collapsible;

    if (collapsible) {
      head.setAttribute('aria-controls', body.id);
      head.addEventListener('click', () => this.toggle(), { signal: this._ac.signal });
    }

    if (o.content) this._adoptContent(o.content);
    this.update();
  }

  _adoptContent(content) {
    const el = content && content.el ? content.el : content;
    if (el && el.nodeType === 1) this._body.append(el);
  }

  toggle() {
    if (!this._collapsible || this.opts.disabled) return;
    const prev = this._collapsed;
    const next = !prev;
    this._collapsed = next;
    this.opts.collapsed = next;
    this._paint();
    this.emit('change', {
      value: next, previous: prev, source: 'user', origin: 'click',
    });
    this.emit('action', { action: 'toggle', collapsed: next });
  }

  _paint() {
    this._body.hidden = this._collapsed;
    this.el.dataset.collapsed = this._collapsed ? 'true' : 'false';
    if (this._collapsible) {
      this._head.setAttribute('aria-expanded', this._collapsed ? 'false' : 'true');
    }
  }

  update() {
    const o = this.opts;
    if (o.collapsed !== undefined) this._collapsed = !!o.collapsed;

    const label = o.title == null ? '' : String(o.title);
    if (this._title.textContent !== label) this._title.textContent = label;
    this._head.disabled = !!o.disabled;
    this.el.dataset.flat = o.flat ? 'true' : 'false';

    this._body.classList.toggle('is-scroll', !!o.scrollable);
    if (o.maxHeight != null) {
      this._body.style.setProperty('--wb-panel-max-h', typeof o.maxHeight === 'number'
        ? `${o.maxHeight}px` : String(o.maxHeight));
    }

    this._paint();
  }

  get body() { return this._body; }
  get collapsed() { return this._collapsed; }

  get value() { return this._collapsed; }

  set value(v) {
    this.opts.collapsed = !!v;
    this.update();
  }
}

define('Panel', Panel);
