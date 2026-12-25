/*!
 * control.js · L2 控件基类
 * ------------------------------------------------------------------
 * 三条硬约束在这里落地：
 * 1. 不继承 HTMLElement —— 自定义元素只能由浏览器升级，`new` 会抛
 *    Illegal constructor。基类自己建宿主 div，`new` 才成立。
 * 2. 每实例一个 open shadow root + delegatesFocus：样式自包含，
 *    点宿主空白处也能把焦点交给内部第一个可聚焦元素。
 * 3. 构造函数只做"建宿主 / 建 shadow / 套样式 / build()"；
 *    数据同步一律走 update()，且 update() 不许重建结构。
 *
 * 子类约定：build() 里只能读 this.opts，不能读子类自己的实例字段 ——
 * build() 是在基类构造函数里调的，派生类字段此时还没初始化。
 */

import { sheetFor, shorten } from './sheet.js';
import { BRAND, EVENTS, SOURCE } from './types.js';

const CSS_CACHE = new WeakMap();

/**
 * 基类样式：focusRing 统一在这里，子类不得各自实现。
 * 用 :focus-visible 而不是 :focus —— 鼠标点击不出环，键盘 Tab 才有。
 */
const BASE_CSS = `
:host { display: block; color: var(--wb-txt); font: 400 var(--wb-fs-m)/1.5 var(--wb-font); }
:host([hidden]) { display: none !important; }
:host(:focus-visible), :focus-visible {
  outline: none;
  box-shadow: 0 0 0 1px var(--wb-focus), 0 0 0 3px var(--wb-focus-dim);
}
*, *::before, *::after { box-sizing: border-box; }
`;

export class Control {
  /** 子类只写自己那一段；父类样式由 css() 沿原型链合并 */
  static styles = [];
  /** 宿主额外 class（皮肤钩子用，不要放颜色） */
  static skin = '';

  constructor(opts = {}) {
    this.opts = { ...opts };
    this.el = document.createElement('div');
    this.el.className = `wb-c ${this.constructor.skin || ''}`.trim();
    this.el.setAttribute('data-wb', this.constructor.name);
    this.el[BRAND] = true;
    this.shadow = this.el.attachShadow({ mode: 'open', delegatesFocus: true });
    this._ac = new AbortController();
    this._disposed = false;
    this._applyStyles();
    this.build();
    if (opts.parent) this.mount(opts.parent);
  }

  /** 继承链合并后的 CSS 文本（按类缓存） */
  static css(C = this) {
    if (CSS_CACHE.has(C)) return CSS_CACHE.get(C);
    const parts = [];
    for (let p = C; p && p !== Control; p = Object.getPrototypeOf(p)) {
      if (Object.prototype.hasOwnProperty.call(p, 'styles')) {
        parts.unshift(...[].concat(p.styles));
      }
    }
    const css = shorten(`${BASE_CSS}\n${parts.join('\n')}`);
    CSS_CACHE.set(C, css);
    return css;
  }

  _applyStyles() {
    const css = this.constructor.css();
    const sheet = sheetFor(css);
    if (sheet) {
      this.shadow.adoptedStyleSheets = [sheet];
    } else {
      const st = document.createElement('style');
      st.textContent = css;
      this.shadow.append(st);
    }
  }

  /**
   * 监听一律挂 AbortController：dispose() 时一次性全解，没有裸 addEventListener。
   * 注意这里监听的是宿主 el；shadow 内部的元素请用 el.addEventListener + 同一个 signal。
   */
  on(type, fn, opts = {}) {
    this.el.addEventListener(type, fn, { signal: this._ac.signal, ...opts });
    return this;
  }

  emit(type, detail) {
    this.el.dispatchEvent(new CustomEvent(type, { detail, bubbles: true, composed: true }));
    return this;
  }

  mount(parent, before = null) {
    parent.insertBefore(this.el, before);
    return this;
  }

  /** 挂一个可组合能力（core/behaviors/*）：attach 返回的 off 交给 abort 收口 */
  use(B, opts) {
    if (!B || typeof B.attach !== 'function') throw new TypeError('[WB] use(Behavior, opts)');
    const off = B.attach(this, opts);
    if (typeof off === 'function') {
      this._ac.signal.addEventListener('abort', off, { once: true });
    }
    return this;
  }

  /** 用户交互产生的中间值：同步内部状态 + 发 input */
  _emitInput(value, previous, origin) {
    return this.emit(EVENTS.INPUT, {
      value, previous, source: SOURCE.USER, origin,
    });
  }

  /** 用户交互产生的最终值：同步内部状态 + 发 change */
  _emitChange(value, previous, origin) {
    return this.emit(EVENTS.CHANGE, {
      value, previous, source: SOURCE.USER, origin,
    });
  }

  build() {}

  update() {}

  /** 程序化赋值：只同步，不发事件 */
  set(patch = {}) {
    Object.assign(this.opts, patch);
    this.update();
    return this;
  }

  get value() { return this.opts.value; }

  set value(v) {
    this.opts.value = v;
    this.update();
  }

  get disabled() { return !!this.opts.disabled; }

  set disabled(v) {
    this.opts.disabled = !!v;
    this.update();
  }

  focus() { this.el.focus(); }

  dispose() {
    if (this._disposed) return;
    this._disposed = true;
    this._ac.abort();
    this.el.remove();
  }
}

/** 跨模块判断控件：不用 instanceof（模块被重复求值时会失效） */
export const isControl = (x) => !!(x && x[BRAND]);
