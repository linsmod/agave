/*!
 * accordion.js · 折叠面板组
 * ------------------------------------------------------------------
 * 多个 Panel 的容器。Panel 通过**注册表** create('Panel', ...) 创建，
 * 不 import controls/panel.js —— L3 之间禁止互相 import（TASK §2.2）。
 * 代价是运行时必须已注册 Panel（editors/standard.js 或应用侧显式 import）。
 *
 * single 模式下同时只展开一个；allowNone 允许全部收起。
 * 子面板的 action 会冒泡到这里，容器据此互斥，再向上发自己的 action。
 */

import { Control } from '../core/control.js';
import { define, create } from '../core/registry.js';

const STYLES = `
:host { display: block; }
.ac {
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  overflow: hidden; background: var(--wb-bg-1);
}
.ac > * + * { border-top: 1px solid var(--wb-line); }
`;

export class Accordion extends Control {
  static styles = [STYLES];

  build() {
    this.el.setAttribute('role', 'group');
    if (this.opts.label != null) this.el.setAttribute('aria-label', String(this.opts.label));

    const box = document.createElement('div');
    box.className = 'ac';
    this.shadow.append(box);
    this._box = box;
    this._panels = [];
    this._sig = '';

    // 监听放在 shadow 内的容器上：事件到宿主时 target 已被重定向成 Accordion，
    // 只有同一 shadow 里的监听才能看到是哪个 Panel 发的。
    this._box.addEventListener('action', (ev) => this._onChildAction(ev), { signal: this._ac.signal });

    this.update();
  }

  _itemsSig(items) {
    return (Array.isArray(items) ? items : [])
      .map((it) => `${it && it.id != null ? it.id : ''}\u0001${it && it.title != null ? it.title : ''}`)
      .join('\u0002');
  }

  _build(items) {
    for (const rec of this._panels) rec.panel.dispose();
    this._panels = [];
    this._box.textContent = '';

    for (const item of items) {
      if (!item) continue;
      const panel = create('Panel', {
        title: item.title == null ? '' : item.title,
        collapsible: true,
        collapsed: item.collapsed !== false,
        content: item.content,
        flat: true,
        parent: this._box,
      });
      this._panels.push({ id: item.id, panel });
    }

    if (this.opts.single) this._enforceSingle(null);
  }

  _find(hostEl) {
    return this._panels.find((rec) => rec.panel.el === hostEl) || null;
  }

  _onChildAction(ev) {
    const d = ev.detail;
    if (!d || d.action !== 'toggle') return;
    const rec = this._find(ev.target);
    if (!rec) return;

    if (this.opts.single && !d.collapsed) this._enforceSingle(rec.id);
    this.emit('action', { action: 'open', id: rec.id, collapsed: d.collapsed });
  }

  /** single 模式：只留 keepId 展开；keepId 为 null 时只留第一个展开的 */
  _enforceSingle(keepId) {
    let kept = false;
    for (const rec of this._panels) {
      const shouldKeep = keepId != null ? rec.id === keepId : (!kept && !rec.panel.collapsed);
      if (shouldKeep) {
        kept = true;
        continue;
      }
      if (!rec.panel.collapsed) rec.panel.set({ collapsed: true });
    }
  }

  update() {
    const items = Array.isArray(this.opts.items) ? this.opts.items : [];
    const sig = this._itemsSig(items);
    if (sig !== this._sig) {
      this._sig = sig;
      this._build(items);
    }
  }

  getPanel(id) {
    const rec = this._panels.find((p) => p.id === id);
    return rec ? rec.panel : null;
  }

  expand(id) {
    const target = this.getPanel(id);
    if (!target) return this;
    if (this.opts.single) this._enforceSingle(id);
    target.set({ collapsed: false });
    return this;
  }

  collapseAll() {
    for (const rec of this._panels) rec.panel.set({ collapsed: true });
    return this;
  }

  dispose() {
    for (const rec of this._panels) rec.panel.dispose();
    this._panels = [];
    super.dispose();
  }
}

define('Accordion', Accordion);
