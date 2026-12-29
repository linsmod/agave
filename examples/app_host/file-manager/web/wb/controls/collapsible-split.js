/*!
 * collapsible-split.js · 可折叠分栏
 * ------------------------------------------------------------------
 * 两个 Pane 的上下/左右分栏：每个 Pane 都能独立折叠，展开时中间有拖拽手柄。
 * 内容以命名 slot 投影回宿主 light DOM（不会落进 shadow），所以应用自己的
 * CSS 仍然能命中内容区。
 *
 * 与 SplitPane 的口径保持一致：拖动过程 input，松手 change；键盘一次按键 =
 * input + change（一次提交）。折叠属于结构状态，发 action:
 *   { action: 'toggle', id, collapsed }
 *
 * 选项：
 *   direction  'vertical'（上下，默认）| 'horizontal'（左右）
 *   ratio      第一块占比 0..1，默认 0.5
 *   minRatio / maxRatio / step
 *   panes      [{ id, title, content, collapsed }] 恰好取前两项
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';
import { clamp, round } from '../core/util.js';

const STYLES = `
:host { display: block; min-width: 0; min-height: 0; }
.cs {
  display: flex; flex-direction: column;
  width: 100%; height: 100%; min-width: 0; min-height: 0;
}
:host([data-dir="horizontal"]) .cs { flex-direction: row; }

.cs-pane {
  display: flex; flex-direction: column;
  min-width: 0; min-height: 0; overflow: hidden;
}
.cs-a { flex: 0 0 calc((100% - 6px) * var(--cs-ratio, 0.5)); }
.cs-b { flex: 1 1 auto; }

.cs-head {
  flex: 0 0 auto;
  display: flex; align-items: center; gap: 6px;
  width: 100%; height: var(--wb-ctl-h);
  margin: 0; padding: 0 var(--wb-pad-x);
  border: 0; background: var(--wb-bg-2); color: var(--wb-txt-2);
  font: inherit; font-size: var(--wb-fs-s); font-weight: 600;
  text-align: left; cursor: pointer; user-select: none;
}
.cs-head:hover { background: var(--wb-bg-3); color: var(--wb-txt); }
.cs-chev {
  display: inline-flex; flex: 0 0 auto;
  color: var(--wb-txt-3); transition: transform .12s;
}
.cs-title {
  flex: 1 1 auto; min-width: 0;
  overflow: hidden; text-overflow: ellipsis; white-space: nowrap;
}
.cs-content {
  flex: 1 1 auto; min-width: 0; min-height: 0;
  display: flex; flex-direction: column;
  border-top: 1px solid var(--wb-line);
  overflow: hidden;
}
.cs-content[hidden] { display: none; }
slot.cs-slot {
  flex: 1 1 auto; min-width: 0; min-height: 0;
  display: flex; flex-direction: column;
}
slot.cs-slot::slotted(*) {
  flex: 1 1 auto; min-width: 0; min-height: 0;
}

.cs-bar {
  position: relative; flex: 0 0 auto;
  border: 0; background: var(--wb-bg-1);
  touch-action: none;
}
:host([data-dir="vertical"]) .cs-bar {
  height: 6px; cursor: row-resize;
  border-top: 1px solid var(--wb-line); border-bottom: 1px solid var(--wb-line);
}
:host([data-dir="horizontal"]) .cs-bar {
  width: 6px; cursor: col-resize;
  border-left: 1px solid var(--wb-line); border-right: 1px solid var(--wb-line);
}
.cs-bar:hover, .cs-bar:focus-visible { background: var(--wb-accent-dim); }

:host([data-a-collapsed="true"]) .cs-a { flex: 0 0 auto; }
:host([data-b-collapsed="true"]) .cs-b { flex: 0 0 auto; }
:host([data-a-collapsed="true"]) .cs-bar,
:host([data-b-collapsed="true"]) .cs-bar { display: none; }
:host([data-a-collapsed="false"][data-b-collapsed="true"]) .cs-a { flex: 1 1 auto; }
:host([data-a-collapsed="true"]) .cs-a .cs-chev,
:host([data-b-collapsed="true"]) .cs-b .cs-chev { transform: rotate(-90deg); }

:host(.is-drag) { user-select: none; }
:host(.is-drag) .cs-bar { background: var(--wb-accent-line); }
`;

export class CollapsibleSplit extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;
    const dir = o.direction === 'horizontal' ? 'horizontal' : 'vertical';

    const box = document.createElement('div');
    box.className = 'cs';
    this.shadow.append(box);

    this._box = box;
    this._dir = dir;
    this._drag = null;
    this._panes = [];

    const ratio = o.ratio != null ? o.ratio : o.hratio;
    this._ratio = this._clamp(ratio == null ? 0.5 : ratio);
    this._committed = this._ratio;
    this.opts.ratio = this._ratio;
    this.el.dataset.dir = dir;

    const specs = Array.isArray(o.panes) ? o.panes : [];
    const recA = this._makePane(specs[0] || {}, 'a');
    const bar = this._makeBar();
    const recB = this._makePane(specs[1] || {}, 'b');
    this._panes = [recA, recB];
    box.append(recA.wrap, bar, recB.wrap);

    const sig = this._ac.signal;

    bar.addEventListener('pointerdown', (ev) => {
      if (this.opts.disabled || ev.button !== 0) return;
      ev.preventDefault();
      // 分栏手柄自己处理指针捕获，阻止祖先（如 WideScreen）把拖动当成翻页/滑动
      ev.stopPropagation();
      this._drag = { prev: this._committed };
      this.el.classList.add('is-drag');
      try { bar.setPointerCapture(ev.pointerId); } catch { /* 未连接时忽略 */ }
      bar.focus();
    }, { signal: sig });

    bar.addEventListener('pointermove', (ev) => {
      if (!this._drag) return;
      const r = box.getBoundingClientRect();
      const raw = this._dir === 'horizontal'
        ? (ev.clientX - r.left) / (r.width || 1)
        : (ev.clientY - r.top) / (r.height || 1);
      this._apply(raw, { input: true, origin: 'drag' });
    }, { signal: sig });

    const end = (ev) => {
      if (!this._drag) return;
      this._drag = null;
      this.el.classList.remove('is-drag');
      try { bar.releasePointerCapture(ev.pointerId); } catch { /* 已释放 */ }
      this._apply(this._ratio, { change: true, origin: 'drag' });
    };
    bar.addEventListener('pointerup', end, { signal: sig });
    bar.addEventListener('pointercancel', end, { signal: sig });

    bar.addEventListener('keydown', (ev) => {
      if (this.opts.disabled || ev.isComposing) return;
      const horiz = this._dir === 'horizontal';
      const step = this._step();
      let next = null;
      if ((!horiz && ev.key === 'ArrowDown') || (horiz && ev.key === 'ArrowRight')) next = this._ratio + step;
      else if ((!horiz && ev.key === 'ArrowUp') || (horiz && ev.key === 'ArrowLeft')) next = this._ratio - step;
      else if (ev.key === 'Home') next = this._min();
      else if (ev.key === 'End') next = this._max();
      if (next == null) return;
      ev.preventDefault();
      this._apply(next, { input: true, change: true, origin: 'key' });
    }, { signal: sig });

    this.update();
  }

  _makePane(spec, side) {
    const id = spec.id == null ? side : String(spec.id);
    const wrap = document.createElement('div');
    wrap.className = `cs-pane cs-${side}`;

    const head = document.createElement('button');
    head.type = 'button';
    head.className = 'cs-head';
    const chev = document.createElement('span');
    chev.className = 'cs-chev';
    chev.innerHTML = iconSvg('chevron', 12);
    const title = document.createElement('span');
    title.className = 'cs-title';
    title.textContent = spec.title == null ? '' : String(spec.title);
    head.append(chev, title);

    const content = document.createElement('div');
    content.className = 'cs-content';
    const slot = document.createElement('slot');
    slot.className = 'cs-slot';
    slot.name = `cs-${side}`;
    content.append(slot);
    wrap.append(head, content);

    const contentEl = spec.content && spec.content.el ? spec.content.el : spec.content;
    if (contentEl && contentEl.nodeType === 1) {
      contentEl.slot = `cs-${side}`;
      this.el.append(contentEl);
    }

    const rec = { id, side, wrap, head, title, content, contentEl, collapsed: !!spec.collapsed };
    head.addEventListener('click', () => this._toggle(rec), { signal: this._ac.signal });
    return rec;
  }

  _makeBar() {
    const bar = document.createElement('div');
    bar.className = 'cs-bar';
    bar.tabIndex = 0;
    bar.dataset.wsNoDrag = '';
    bar.setAttribute('role', 'separator');
    bar.setAttribute('aria-orientation', this._dir === 'horizontal' ? 'vertical' : 'horizontal');
    bar.setAttribute('aria-label', '拖动或方向键调整分栏比例');
    this._bar = bar;
    return bar;
  }

  _rec(id) {
    return this._panes.find((p) => p.id === id) || null;
  }

  _toggle(rec) {
    if (!rec) return;
    rec.collapsed = !rec.collapsed;
    this._paintCollapse();
    this.emit('action', { action: 'toggle', id: rec.id, collapsed: rec.collapsed });
  }

  _min() {
    return this.opts.minRatio != null ? Number(this.opts.minRatio) : 0.05;
  }

  _max() {
    return this.opts.maxRatio != null ? Number(this.opts.maxRatio) : 0.95;
  }

  _step() {
    const s = this.opts.step != null ? Number(this.opts.step) : 0.02;
    return isFinite(s) && s > 0 ? s : 0.02;
  }

  _clamp(v) {
    return round(clamp(Number(v), this._min(), this._max()), 4);
  }

  _paintRatio() {
    this._box.style.setProperty('--cs-ratio', String(this._ratio));
    this.opts.ratio = this._ratio;
    this._bar.setAttribute('aria-valuemin', String(this._min()));
    this._bar.setAttribute('aria-valuemax', String(this._max()));
    this._bar.setAttribute('aria-valuenow', String(this._ratio));
    this._bar.setAttribute('aria-valuetext', `${Math.round(this._ratio * 100)}%`);
  }

  _paintCollapse() {
    const [a, b] = this._panes;
    if (!a || !b) return;
    for (const rec of this._panes) {
      rec.content.hidden = rec.collapsed;
      rec.head.setAttribute('aria-expanded', rec.collapsed ? 'false' : 'true');
    }
    this.el.dataset.aCollapsed = a.collapsed ? 'true' : 'false';
    this.el.dataset.bCollapsed = b.collapsed ? 'true' : 'false';
  }

  _apply(raw, { input = false, change = false, origin = 'drag' } = {}) {
    const prev = this._committed;
    const next = this._clamp(raw);
    this._ratio = next;
    this._paintRatio();
    if (input) this._emitInput(next, prev, origin);
    if (change) {
      this._committed = next;
      this._emitChange(next, prev, origin);
    }
  }

  update() {
    const o = this.opts;
    const specs = Array.isArray(o.panes) ? o.panes : [];
    this._panes.forEach((rec, idx) => {
      const spec = specs[idx];
      if (!spec) return;
      if (spec.title != null) rec.title.textContent = String(spec.title);
      if (spec.collapsed !== undefined) rec.collapsed = !!spec.collapsed;
    });
    if (o.ratio != null) this._ratio = this._clamp(o.ratio);
    this._paintRatio();
    this._paintCollapse();
  }

  getPane(id) {
    return this._rec(id);
  }

  setTitle(id, title) {
    const rec = this._rec(id);
    if (rec) rec.title.textContent = title == null ? '' : String(title);
    return this;
  }

  setCollapsed(id, collapsed) {
    const rec = this._rec(id);
    if (!rec) return this;
    rec.collapsed = !!collapsed;
    this._paintCollapse();
    return this;
  }

  isCollapsed(id) {
    const rec = this._rec(id);
    return !!(rec && rec.collapsed);
  }

  get ratio() { return this._ratio; }

  set ratio(v) {
    this._ratio = this._clamp(v);
    this._committed = this._ratio;
    this.opts.ratio = this._ratio;
    this._paintRatio();
  }
}

define('CollapsibleSplit', CollapsibleSplit);