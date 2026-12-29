/*!
 * select.js · 下拉选择
 * ------------------------------------------------------------------
 * 用自绘 listbox 而不是原生 <select>：原生弹层不受 token 控制、也放不进
 * shadow 的样式。弹层本身交给 core/services/overlay.js（定位、翻边、点外、
 * Esc 栈），控件只负责选项与键盘。
 *
 * 取值口径对齐现有 DropdownList.js：
 *   options 支持数组或 (ctx) => 数组（经 resolveDomain 安全求值，抛错当空表）；
 *   当前值不在表内 / 落在 disabled 项上 → 显示回落到第一个可用项，**不回写**。
 *   显示归显示，真值由运行期校验兜底，控件不偷偷改存档。
 *
 * 键盘：↑↓ 打开/移动，Home/End 首尾，Enter/Space 选中，Esc 关闭，Tab 关闭，
 *       可打印字符做首字母跳转。焦点始终留在 combobox 上，用
 *       aria-activedescendant 指向高亮项 —— 比在每个 option 上 roving 更稳。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { resolveDomain } from '../core/behaviors/domain.js';
import { iconSvg } from '../core/icons.js';
import { uid } from '../core/util.js';
import { getOverlay } from '../core/services/overlay.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; min-width: 96px; }
.sel { position: relative; }

.sel-btn {
  display: flex; align-items: center; gap: 6px; width: 100%;
  height: var(--wb-ctl-h); margin: 0; padding: 0 8px;
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2); color: var(--wb-txt);
  font: inherit; font-size: var(--wb-fs-s); text-align: left; cursor: pointer;
  transition: border-color .12s;
}
.sel-btn:hover { border-color: var(--wb-line-2); }
.sel-btn:focus-visible { border-color: var(--wb-accent-line); }
.sel-btn:disabled { opacity: .5; cursor: not-allowed; }
.sel-btn[aria-expanded="true"] { border-color: var(--wb-accent-line); }

.sel-text { flex: 1 1 auto; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.sel-text.is-fallback { color: var(--wb-txt-4); font-style: italic; }
.sel-caret { flex: 0 0 auto; display: inline-flex; color: var(--wb-txt-3); transition: transform .12s; }
.sel-btn[aria-expanded="true"] .sel-caret { transform: rotate(180deg); }

.sel-list {
  min-width: 120px; max-height: 240px; overflow: auto; padding: 4px;
  border: 1px solid var(--wb-line-2); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2);
  box-shadow: 0 10px 28px color-mix(in srgb, var(--wb-bg-0) 60%, transparent);
}
.sel-list[hidden] { display: none; }

.sel-opt {
  display: flex; align-items: center; gap: 6px;
  padding: 5px 8px; border-radius: var(--wb-r-s);
  color: var(--wb-txt); font-size: var(--wb-fs-s); cursor: pointer;
}
.sel-opt .sel-ico {
  flex: 0 0 auto; display: inline-flex; color: var(--wb-txt-3);
}
.sel-opt .sel-ico[data-icon="git"] { color: var(--wb-accent-hi); }
.sel-main { flex: 1 1 auto; min-width: 0; display: flex; flex-direction: column; gap: 1px; }
.sel-name { min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.sel-desc {
  color: var(--wb-txt-4); font-size: var(--wb-fs-2xs); font-family: var(--wb-mono);
  min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap;
}
.sel-hint { flex: 0 0 auto; color: var(--wb-txt-4); font-size: var(--wb-fs-2xs); font-family: var(--wb-mono); }
.sel-opt[data-active="true"] { background: var(--wb-bg-4); }
.sel-opt[aria-selected="true"] { color: var(--wb-accent-hi); }
.sel-opt[aria-selected="true"]::after {
  content: '✓'; margin-left: auto; color: var(--wb-accent); font-size: var(--wb-fs-xs);
}
.sel-opt[aria-disabled="true"] { opacity: .4; cursor: not-allowed; }

.sel-empty { padding: 6px 8px; color: var(--wb-txt-4); font-size: var(--wb-fs-xs); }
`;

export class Select extends Control {
  static styles = [STYLES];

  build() {
    const wrap = document.createElement('div');
    wrap.className = 'sel';

    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'sel-btn';
    btn.setAttribute('role', 'combobox');
    btn.setAttribute('aria-haspopup', 'listbox');
    btn.setAttribute('aria-expanded', 'false');

    const text = document.createElement('span');
    text.className = 'sel-text';
    const caret = document.createElement('span');
    caret.className = 'sel-caret';
    caret.innerHTML = iconSvg('chevron', 12);

    btn.append(text, caret);

    const list = document.createElement('div');
    list.className = 'sel-list';
    list.id = uid('sel-list');
    list.setAttribute('role', 'listbox');
    list.hidden = true;

    btn.setAttribute('aria-controls', list.id);

    wrap.append(btn, list);
    this.shadow.append(wrap);

    this._btn = btn;
    this._text = text;
    this._list = list;
    this._opts = [];
    this._active = -1;
    this._handle = null;
    this._typeBuffer = '';
    this._typeTimer = 0;

    const sig = this._ac.signal;

    btn.addEventListener('click', () => {
      if (this._handle && this._handle.open) this._close('toggle');
      else this._open();
    }, { signal: sig });

    btn.addEventListener('keydown', (ev) => this._onKey(ev), { signal: sig });

    list.addEventListener('pointermove', (ev) => {
      const row = ev.target && ev.target.closest ? ev.target.closest('.sel-opt') : null;
      if (!row) return;
      const i = Number(row.dataset.index);
      if (Number.isInteger(i) && i >= 0) this._setActive(i);
    }, { signal: sig });

    list.addEventListener('click', (ev) => {
      const row = ev.target && ev.target.closest ? ev.target.closest('.sel-opt') : null;
      if (!row) return;
      const i = Number(row.dataset.index);
      if (!Number.isInteger(i) || i < 0) return;
      const opt = this._opts[i];
      if (!opt || opt.disabled) return;
      this._commit(opt.v);
    }, { signal: sig });

    this.update();
  }

  /* ── 选项 ─────────────────────────────────────────────────── */

  _refresh() {
    const d = resolveDomain({ options: this.opts.options }, this.opts.ctx);
    const raw = d.options || [];
    const out = [];
    for (const item of raw) {
      if (item == null) continue;
      if (typeof item === 'object') {
        const v = item.v !== undefined ? item.v : item.value;
        if (v === undefined) continue;
        out.push({
          v,
          t: item.t != null ? String(item.t)
            : item.label != null ? String(item.label) : String(v),
          desc: item.desc != null ? String(item.desc) : '',
          hint: item.hint != null ? String(item.hint) : '',
          icon: item.icon != null ? String(item.icon) : '',
          disabled: !!item.disabled,
          reason: item.reason != null ? String(item.reason)
            : item.title != null ? String(item.title) : '',
        });
      } else {
        out.push({ v: item, t: String(item), desc: '', hint: '', icon: '', disabled: false, reason: '' });
      }
    }
    this._opts = out;
    return out;
  }

  _hitIndex(v) {
    return this._opts.findIndex((o) => o.v === v && !o.disabled);
  }

  _firstEnabled(from = 0, dir = 1) {
    for (let i = from; i >= 0 && i < this._opts.length; i += dir) {
      if (!this._opts[i].disabled) return i;
    }
    return -1;
  }

  /* ── 显示 ─────────────────────────────────────────────────── */

  _display() {
    const v = this.opts.value;
    const hit = this._opts.find((o) => o.v === v && !o.disabled);

    if (hit) {
      this._text.textContent = hit.t;
      if (hit.desc) this._btn.title = `${hit.t} · ${hit.desc}`;
      else this._btn.removeAttribute('title');
      this._text.classList.remove('is-fallback');
      this.el.dataset.fallback = 'false';
      return;
    }

    if (v == null && this.opts.placeholder != null) {
      this._text.textContent = String(this.opts.placeholder);
      this._text.classList.add('is-fallback');
      this.el.dataset.fallback = 'true';
      return;
    }

    // 值不在表内：显示回落，但不回写 opts.value
    const first = this._opts.find((o) => !o.disabled);
    this._text.textContent = first ? first.t : (v == null ? '' : String(v));
    this._text.classList.add('is-fallback');
    this.el.dataset.fallback = 'true';
  }

  /* ── 弹层 ─────────────────────────────────────────────────── */

  _buildList() {
    const list = this._list;
    list.textContent = '';

    if (!this._opts.length) {
      const empty = document.createElement('div');
      empty.className = 'sel-empty';
      empty.textContent = this.opts.emptyText != null ? String(this.opts.emptyText) : '无可选项';
      list.append(empty);
      return;
    }

    for (let i = 0; i < this._opts.length; i += 1) {
      const o = this._opts[i];
      const row = document.createElement('div');
      row.className = 'sel-opt';
      row.setAttribute('role', 'option');
      row.id = `${list.id}-${i}`;
      row.dataset.index = String(i);
      row.setAttribute('aria-selected', o.v === this.opts.value ? 'true' : 'false');
      if (o.disabled) {
        row.setAttribute('aria-disabled', 'true');
        if (o.reason) row.title = o.reason;
      }
      if (o.icon) {
        const ico = document.createElement('span');
        ico.className = 'sel-ico';
        ico.dataset.icon = o.icon;
        ico.innerHTML = iconSvg(o.icon, 13);
        row.append(ico);
      }
      const main = document.createElement('span');
      main.className = 'sel-main';
      const name = document.createElement('span');
      name.className = 'sel-name';
      name.textContent = o.t;
      main.append(name);
      if (o.desc) {
        const desc = document.createElement('span');
        desc.className = 'sel-desc';
        desc.textContent = o.desc;
        desc.title = o.desc;
        main.append(desc);
      }
      row.append(main);
      if (o.hint) {
        const hint = document.createElement('span');
        hint.className = 'sel-hint';
        hint.textContent = o.hint;
        row.append(hint);
      }
      list.append(row);
    }
  }

  _open() {
    if (this.opts.disabled) return;
    this._refresh();
    this._buildList();

    const list = this._list;
    const btn = this._btn;
    list.hidden = false;
    list.style.minWidth = `${Math.round(btn.getBoundingClientRect().width)}px`;
    if (this.opts.label || this.opts.ariaLabel) {
      list.setAttribute('aria-label', String(this.opts.label || this.opts.ariaLabel));
    }

    const overlay = this.opts.overlay || getOverlay();
    this._handle = overlay.open({
      anchor: btn,
      el: list,
      container: this.shadow,
      placement: this.opts.placement || 'bottom-start',
      closeOnOutside: true,
      closeOnEsc: true,
      returnFocus: false,
      onClose: (reason) => {
        list.hidden = true;
        this._handle = null;
        this._setExpanded(false);
        // 点外关闭时焦点已经落到别处，不要再抢回来
        if (reason === 'esc' || reason === 'select' || reason === 'toggle') btn.focus();
      },
    });

    this._setExpanded(true);

    let at = this._hitIndex(this.opts.value);
    if (at < 0) at = this._firstEnabled();
    this._active = at;
    this._paintActive();
    btn.focus();
  }

  _close(reason = 'api') {
    if (this._handle) this._handle.close(reason);
  }

  _setExpanded(flag) {
    this._btn.setAttribute('aria-expanded', flag ? 'true' : 'false');
  }

  _setActive(i) {
    if (i < 0 || i >= this._opts.length) return;
    this._active = i;
    this._paintActive();
  }

  _paintActive() {
    const list = this._list;
    const rows = list.children;
    for (let i = 0; i < rows.length; i += 1) {
      const row = rows[i];
      if (!row.classList || !row.classList.contains('sel-opt')) continue;
      const on = i === this._active;
      row.dataset.active = on ? 'true' : 'false';
      if (on) {
        this._btn.setAttribute('aria-activedescendant', row.id);
        // 只滚列表自身：scrollIntoView 会连带滚动外层 overflow 容器
        // （例如 WideScreen 的横向 viewport），把整页布局带偏。
        const lr = list.getBoundingClientRect();
        const rr = row.getBoundingClientRect();
        if (rr.top < lr.top) list.scrollTop -= lr.top - rr.top;
        else if (rr.bottom > lr.bottom) list.scrollTop += rr.bottom - lr.bottom;
      }
    }
    if (this._active < 0) this._btn.removeAttribute('aria-activedescendant');
  }

  _move(delta) {
    if (!this._opts.length) return;
    let i = this._active;
    for (let n = 0; n < this._opts.length; n += 1) {
      i = (i + delta + this._opts.length) % this._opts.length;
      if (!this._opts[i].disabled) {
        this._setActive(i);
        return;
      }
    }
  }

  _typeahead(ch) {
    clearTimeout(this._typeTimer);
    this._typeBuffer += ch.toLowerCase();
    this._typeTimer = setTimeout(() => { this._typeBuffer = ''; }, 500);

    const buf = this._typeBuffer;
    const at = this._opts.findIndex((o) => !o.disabled && o.t.toLowerCase().startsWith(buf));
    if (at >= 0) this._setActive(at);
  }

  _selectActive() {
    const opt = this._opts[this._active];
    if (!opt || opt.disabled) return;
    this._commit(opt.v);
  }

  _commit(v) {
    const prev = this.opts.value;
    const changed = !Object.is(v, prev);
    this.opts.value = v;
    this._display();
    if (changed) {
      this.emit('change', {
        value: v, previous: prev, source: 'user', origin: 'click',
      });
    }
    this.emit('action', { action: 'select', value: v, previous: prev });
    this._close('select');
  }

  _onKey(ev) {
    const open = !!(this._handle && this._handle.open);
    const k = ev.key;

    if (k === 'ArrowDown' || k === 'ArrowUp') {
      ev.preventDefault();
      if (!open) this._open();
      else this._move(k === 'ArrowDown' ? 1 : -1);
      return;
    }
    if (k === 'Home' || k === 'End') {
      if (!open) return;
      ev.preventDefault();
      this._setActive(k === 'Home' ? this._firstEnabled(0, 1) : this._firstEnabled(this._opts.length - 1, -1));
      return;
    }
    if (k === 'Enter' || k === ' ') {
      ev.preventDefault();
      if (!open) this._open();
      else this._selectActive();
      return;
    }
    if (k === 'Escape') {
      if (open) {
        ev.preventDefault();
        this._close('esc');
      }
      return;
    }
    if (k === 'Tab') {
      if (open) this._close('tab');
      return;
    }
    if (open && k.length === 1 && !ev.ctrlKey && !ev.metaKey && !ev.altKey) {
      this._typeahead(k);
    }
  }

  update() {
    const o = this.opts;
    this._refresh();

    this._btn.disabled = !!o.disabled;
    const label = o.label || o.ariaLabel;
    if (label) this._btn.setAttribute('aria-label', String(label));
    else this._btn.removeAttribute('aria-label');

    if (o.width != null) {
      this.el.style.width = typeof o.width === 'number' ? `${o.width}px` : String(o.width);
    }

    this._display();

    if (this._handle && this._handle.open) {
      this._buildList();
      let at = this._hitIndex(o.value);
      if (at < 0) at = this._firstEnabled();
      this._active = at;
      this._paintActive();
    }
  }

  /** fn options 变化后让应用侧显式刷新（程序化，不发事件） */
  refresh() {
    this.update();
    return this;
  }

  dispose() {
    if (this._handle) this._handle.close('dispose');
    clearTimeout(this._typeTimer);
    super.dispose();
  }
}

define('Select', Select);
