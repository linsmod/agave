/*!
 * tabs.js · 标签页
 * ------------------------------------------------------------------
 * 结构用 ARIA tabs 模式：tablist > tab（aria-selected）。键盘走
 * core/behaviors/roving-focus.js —— 整个 tablist 只有一个 tabindex=0，
 * ←→/Home/End 移动并激活，Tab 键只进出一次。
 *
 * 只做"标签条"本身；内容区由应用订阅 change / action 自己切换，
 * 控件不猜面板长什么样。页签可关闭、可带 tooltip 与色点，溢出时
 * 横向滚动；关闭只发 action:'close'，删不删由应用决定。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { RovingFocus } from '../core/behaviors/roving-focus.js';
import { iconSvg } from '../core/icons.js';

const STYLES = `
:host { display: block; min-width: 0; }
.tabs {
  display: flex; align-items: stretch; gap: 2px;
  min-width: 0; overflow-x: auto; overflow-y: hidden;
  border-bottom: 1px solid var(--wb-line);
  scrollbar-width: none; overscroll-behavior-x: contain;
}
.tabs::-webkit-scrollbar { display: none; }

.tab {
  position: relative; flex: 0 0 auto; display: flex; align-items: center; gap: 6px;
  max-width: var(--wb-tab-max-w, 230px); margin: 0 0 -1px; padding: 0 8px;
  height: var(--wb-ctl-h);
  border: 0; border-bottom: 2px solid transparent; background: transparent;
  color: var(--wb-txt-3); font: inherit; font-size: var(--wb-fs-s);
  cursor: pointer; white-space: nowrap; user-select: none;
  transition: color .12s, border-color .12s, background .12s;
}
.tab:hover { color: var(--wb-txt); background: var(--wb-bg-2); }
.tab[aria-selected="true"] { color: var(--wb-accent-hi); border-bottom-color: var(--wb-accent); }
.tab:disabled { opacity: .4; cursor: not-allowed; }

.tab-dot {
  flex: 0 0 auto; width: 6px; height: 6px; border-radius: 50%;
  background: var(--wb-tab-tone, var(--wb-accent));
}
.tab-label {
  min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap;
}
.tab-close {
  flex: 0 0 auto; display: inline-flex; align-items: center; justify-content: center;
  width: 16px; height: 16px; margin-right: -3px; border-radius: 3px;
  color: var(--wb-txt-4); opacity: .55;
  transition: color .12s, background .12s, opacity .12s;
}
.tab:hover .tab-close, .tab[aria-selected="true"] .tab-close { opacity: 1; }
.tab-close:hover { color: var(--wb-txt); background: var(--wb-bg-3); }
.tab-close svg { width: 10px; height: 10px; }

:host([data-size="l"]) .tab { height: 32px; padding: 0 10px; }
`;

export class Tabs extends Control {
  static styles = [STYLES];

  build() {
    const bar = document.createElement('div');
    bar.className = 'tabs';
    bar.setAttribute('role', 'tablist');
    this.shadow.append(bar);

    this._bar = bar;
    this._tabs = [];
    this._sig = '';
    this._activeId = this.opts.active;
    this.el.dataset.size = this.opts.size === 'l' ? 'l' : 'm';

    this._roving = RovingFocus.attach(this, {
      container: bar,
      getItems: () => this._tabs,
      orientation: 'horizontal',
      wrap: true,
      onChange: (index, el) => {
        if (!el) return;
        this._activate(el.dataset.id, 'key');
      },
    });

    // 页签条溢出时，普通鼠标滚轮也能横向滚，不用必须按住 Shift
    bar.addEventListener('wheel', (ev) => {
      if (bar.scrollWidth <= bar.clientWidth) return;
      if (Math.abs(ev.deltaY) <= Math.abs(ev.deltaX)) return;
      bar.scrollLeft += ev.deltaY;
      ev.preventDefault();
    }, { passive: false, signal: this._ac.signal });

    this.update();
  }

  _items() {
    return Array.isArray(this.opts.items) ? this.opts.items : [];
  }

  _sigOf(items) {
    return items.map((it) => {
      const id = it && it.id != null ? it.id : '';
      const label = it && it.label != null ? it.label : '';
      return [
        id, label,
        it && it.tooltip != null ? it.tooltip : '',
        it && it.closable ? 1 : 0,
        it && it.disabled ? 1 : 0,
        it && it.tone ? it.tone : '',
        it && it.controls ? it.controls : '',
      ].join('\u0001');
    }).join('\u0002');
  }

  _render(items) {
    this._bar.textContent = '';
    this._tabs = [];

    for (const item of items) {
      if (!item || item.id == null) continue;
      const tab = document.createElement('button');
      tab.type = 'button';
      tab.className = 'tab';
      tab.setAttribute('role', 'tab');
      tab.dataset.id = String(item.id);
      tab._wbId = item.id;
      tab.title = String(item.tooltip == null
        ? (item.label == null ? item.id : item.label)
        : item.tooltip);
      if (item.controls) tab.setAttribute('aria-controls', String(item.controls));
      if (item.disabled) tab.disabled = true;

      if (item.tone) {
        const dot = document.createElement('span');
        dot.className = 'tab-dot';
        dot.style.setProperty('--wb-tab-tone', String(item.tone));
        tab.append(dot);
      }

      const label = document.createElement('span');
      label.className = 'tab-label';
      label.textContent = item.label == null ? String(item.id) : String(item.label);
      tab.append(label);

      if (item.closable) {
        const close = document.createElement('span');
        close.className = 'tab-close';
        close.setAttribute('role', 'button');
        close.setAttribute('tabindex', '-1');
        close.setAttribute('aria-label', `关闭 ${label.textContent}`);
        close.innerHTML = iconSvg('close', 10);
        close.addEventListener('click', (ev) => {
          ev.preventDefault();
          ev.stopPropagation();
          this.emit('action', { action: 'close', id: item.id });
        }, { signal: this._ac.signal });
        tab.append(close);
      }

      tab.addEventListener('click', () => this._activate(item.id, 'click'), { signal: this._ac.signal });
      tab.addEventListener('auxclick', (ev) => {
        if (ev.button !== 1 || !item.closable) return;
        ev.preventDefault();
        this.emit('action', { action: 'close', id: item.id });
      }, { signal: this._ac.signal });
      tab.addEventListener('contextmenu', (ev) => {
        ev.preventDefault();
        this.emit('action', {
          action: 'context',
          id: item.id,
          x: ev.clientX,
          y: ev.clientY,
        });
      }, { signal: this._ac.signal });

      this._bar.append(tab);
      this._tabs.push(tab);
    }
  }

  _enabled() {
    return this._tabs.filter((t) => !t.disabled);
  }

  _activate(id, origin) {
    if (id == null) return;
    const prev = this._activeId;
    if (Object.is(prev, id)) {
      this._paint();
      return;
    }
    const tab = this._tabs.find((t) => String(t._wbId) === String(id));
    if (!tab || tab.disabled) return;

    this._activeId = id;
    this.opts.active = id;
    this._paint();
    this.emit('change', {
      value: id, previous: prev, source: 'user', origin,
    });
    this.emit('action', { action: 'tab', id, previous: prev });
  }

  /** 把某个页签滚进可视区；只滚页签条，不带动整页 */
  ensureVisible(id, { behavior = 'smooth' } = {}) {
    const tab = this._tabs.find((t) => String(t._wbId) === String(id));
    if (!tab) return;
    const bar = this._bar;
    const left = tab.offsetLeft;
    const right = left + tab.offsetWidth;
    if (left < bar.scrollLeft) {
      bar.scrollTo({ left, behavior });
    } else if (right > bar.scrollLeft + bar.clientWidth) {
      bar.scrollTo({ left: right - bar.clientWidth, behavior });
    }
  }

  _paint() {
    for (const tab of this._tabs) {
      const on = String(tab._wbId) === String(this._activeId);
      tab.setAttribute('aria-selected', on ? 'true' : 'false');
    }
    const at = this._enabled().findIndex((t) => String(t._wbId) === String(this._activeId));
    if (at >= 0) {
      this._roving.index = at;
      this._roving.sync();
      this.ensureVisible(this._activeId);
    }
  }

  update() {
    const items = this._items();
    const sig = this._sigOf(items);
    if (sig !== this._sig) {
      this._sig = sig;
      this._render(items);
    }

    const o = this.opts;
    if (o.active !== undefined) this._activeId = o.active;

    // 没有匹配项时回落到第一个可用 tab（这是显示归一，不发事件）
    const has = this._tabs.some((t) => String(t._wbId) === String(this._activeId) && !t.disabled);
    if (!has) {
      const first = this._enabled()[0];
      this._activeId = first ? first._wbId : null;
      this.opts.active = this._activeId;
    }

    this._paint();
  }

  get value() { return this._activeId; }

  set value(v) {
    this.opts.active = v;
    this.update();
  }
}

define('Tabs', Tabs);
