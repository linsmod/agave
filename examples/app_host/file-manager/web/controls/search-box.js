/*!
 * search-box.js · 搜索框
 * ------------------------------------------------------------------
 * 文本输入走**注册表** create('TextInput')，不 import controls/text-input.js
 * （L3 之间禁止互相 import）。代价是运行期必须已注册 TextInput。
 *
 * 事件口径：
 *   input   —— TextInput 自己发的中间值，原样冒泡出去；
 *   search  —— 停手 240ms 后发一次，detail { value, query }；
 *   change  —— Enter / 失焦提交时立刻发一次 search（不等防抖）。
 * 清除按钮是普通按钮（不引入 IconButton，少一层注册表依赖）。
 */

import { Control } from '../core/control.js';
import { define, create, has } from '../core/registry.js';
import { iconSvg } from '../core/icons.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; width: 220px; }
.sb2 {
  display: flex; align-items: center; gap: 4px;
  position: relative; width: 100%;
}

.sb2-clear {
  flex: 0 0 auto; display: inline-flex; align-items: center; justify-content: center;
  width: 20px; height: 20px; margin: 0; padding: 0;
  border: 0; border-radius: var(--wb-r-s); background: transparent;
  color: var(--wb-txt-3); cursor: pointer;
}
.sb2-clear:hover { background: var(--wb-bg-3); color: var(--wb-txt); }
.sb2-clear[hidden] { display: none; }

.sb2-fallback {
  flex: 1 1 auto; min-width: 0; padding: 0 8px;
  height: var(--wb-ctl-h); line-height: var(--wb-ctl-h);
  border: 1px dashed var(--wb-line-2); border-radius: var(--wb-r-m);
  color: var(--wb-txt-4); font-size: var(--wb-fs-xs);
  white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
}
`;

export class SearchBox extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;

    const wrap = document.createElement('div');
    wrap.className = 'sb2';
    wrap.setAttribute('role', 'search');

    const clear = document.createElement('button');
    clear.type = 'button';
    clear.className = 'sb2-clear';
    clear.setAttribute('aria-label', '清除搜索');
    clear.innerHTML = iconSvg('close', 11);
    clear.hidden = true;

    wrap.append(clear);
    this.shadow.append(wrap);
    this._wrap = wrap;
    this._clear = clear;
    this._field = null;
    this._timer = 0;
    this._committed = o.value == null ? '' : String(o.value);

    if (!has('TextInput')) {
      const fallback = document.createElement('div');
      fallback.className = 'sb2-fallback';
      fallback.textContent = '搜索框不可用：未注册 TextInput';
      wrap.prepend(fallback);
    } else {
      const field = create('TextInput', {
        parent: wrap,
        value: this._committed,
        placeholder: o.placeholder == null ? '搜索…' : String(o.placeholder),
        label: o.label || o.ariaLabel || '搜索',
        disabled: !!o.disabled,
      });
      // TextInput 的宽度选项是像素语义，这里要占满容器，直接改宿主布局
      field.el.style.width = 'auto';
      field.el.style.flex = '1 1 auto';
      field.el.style.minWidth = '0';
      // 插到清除按钮前面
      wrap.insertBefore(field.el, clear);
      this._field = field;

      field.on('input', (ev) => {
        this._committed = ev.detail && ev.detail.value != null ? String(ev.detail.value) : '';
        this._paintClear();
        this._schedule();
      });

      // Enter / 失焦：立刻搜索，不再等防抖
      field.on('change', (ev) => {
        this._committed = ev.detail && ev.detail.value != null ? String(ev.detail.value) : '';
        this._paintClear();
        this._flush('submit');
      });
    }

    clear.addEventListener('click', () => {
      this.clear('button');
    }, { signal: this._ac.signal });

    // Esc 不在这里拦：TextInput 自己用 Esc 还原到上次提交值，语义更接近输入框。
    this.update();
  }

  _delay() {
    const d = this.opts.delay == null ? 240 : Number(this.opts.delay);
    return isFinite(d) && d >= 0 ? d : 240;
  }

  _schedule() {
    clearTimeout(this._timer);
    this._timer = setTimeout(() => this._flush('debounce'), this._delay());
  }

  _flush(reason) {
    clearTimeout(this._timer);
    this._timer = 0;
    const value = this._committed;
    this.opts.value = value;
    this.emit('search', { value, query: value, reason });
  }

  _paintClear() {
    this._clear.hidden = !this._committed;
  }

  /** 程序化清空（按钮 / Esc 走这里）：不发 input，只发 search */
  clear(reason = 'api') {
    this._committed = '';
    this.opts.value = '';
    if (this._field) this._field.value = '';
    this._paintClear();
    clearTimeout(this._timer);
    this._timer = 0;
    this.emit('action', { action: 'clear', reason });
    this.emit('search', { value: '', query: '', reason: `clear-${reason}` });
    return this;
  }

  /** 把焦点送进搜索框（全局快捷键 "/" 用；不让调用方摸 shadow 内部） */
  focusInput() {
    if (this._field) this._field.focusInput();
    return this;
  }

  update() {
    const o = this.opts;
    if (o.value != null) this._committed = String(o.value);

    if (this._field) {
      if (o.value != null) this._field.value = this._committed;
      this._field.set({ disabled: !!o.disabled });
      if (o.placeholder !== undefined) this._field.set({ placeholder: String(o.placeholder) });
    } else {
      this._committed = o.value == null ? '' : String(o.value);
    }

    this._paintClear();
    if (o.width != null) {
      this.el.style.width = typeof o.width === 'number' ? `${o.width}px` : String(o.width);
    }
  }

  get value() { return this._committed; }

  set value(v) {
    this.opts.value = v == null ? '' : String(v);
    this.update();
  }

  dispose() {
    clearTimeout(this._timer);
    if (this._field) this._field.dispose();
    this._field = null;
    super.dispose();
  }
}

define('SearchBox', SearchBox);
