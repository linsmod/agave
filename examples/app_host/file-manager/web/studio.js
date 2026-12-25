/*!
 * studio.js · L6 工作台外壳
 * ------------------------------------------------------------------
 * 只做三件事：搭六区栅格、持有 store/bus、把面板工厂挂进区域并级联释放。
 *
 * 依赖方向：L6 可以 import L0–L5，但这里刻意只碰 registry / emitter / persist，
 * 不 import 任何具体面板或控件；状态栏也走注册表 create('StatusBar')。
 * 面板文件因此可以反向 import 控件，却永远不会 import 本文件。
 *
 * 区域名固定为 top / left / center / right / bottom / status，样式全部来自
 * theme/base.css 的 #wb-app（根节点同时带 data-wb-shell 以便嵌套/临时外壳复用）。
 */

import { create } from './core/registry.js';
import { Emitter } from './core/emitter.js';
import { createPersist } from './core/services/persist.js';
import { LUM, SKIN, DENSITY } from './core/types.js';

const AREAS = ['top', 'left', 'center', 'right', 'bottom', 'status'];
const AREA_ALIAS = { stage: 'center' };

export class Studio {
  /**
   * @param {{
   *   parent?: Element,
   *   title?: string,
   *   id?: string,
   *   lum?: string, skin?: string, density?: string,
   *   persistPrefix?: string, storage?: Storage,
   *   panels?: { top?: Array, left?: Array, right?: Array, bottom?: Array },
   *   status?: { left?: any, center?: any, right?: any },
   * }} opts
   */
  constructor(opts = {}) {
    this.opts = opts;
    this._disposed = false;
    this._panels = [];
    this._areas = {};

    const root = document.createElement('div');
    root.id = opts.id || 'wb-app';
    root.setAttribute('data-wb-shell', '');
    this.root = root;
    this.el = root;

    this.bus = new Emitter();
    this.store = createPersist({
      prefix: opts.persistPrefix || 'wb:',
      storage: opts.storage || null,
    });

    this._buildAreas();
    this._buildTitle();
    this._buildStatus();
    if (opts.status) this.setStatus(opts.status);

    this.setTitle(opts.title || '');
    if (opts.lum !== undefined) this.setLum(opts.lum);
    if (opts.skin !== undefined) this.setSkin(opts.skin);
    if (opts.density !== undefined) this.setDensity(opts.density);

    if (opts.parent) opts.parent.append(root);

    const panels = opts.panels || {};
    // 先挂面板再让调用方 area()；区域元素在 _buildAreas 时已就位
    for (const name of ['top', 'left', 'right', 'bottom']) {
      if (panels[name]) this._mountPanels(name, panels[name]);
    }
  }

  _buildAreas() {
    for (const name of AREAS) {
      const el = document.createElement(name === 'status' ? 'footer' : 'div');
      el.setAttribute('data-wb-area', name);
      this._areas[name] = el;
      this.root.append(el);
    }
  }

  _buildTitle() {
    const title = document.createElement('span');
    title.className = 'st-title';
    title.setAttribute('data-wb-title', '');
    this._titleEl = title;
    this._areas.top.append(title);
  }

  _buildStatus() {
    const area = this._areas.status;
    let bar = null;
    try {
      bar = create('StatusBar', { parent: area });
    } catch {
      // 应用只 import 了 Studio、没注册标准控件时降级为三段普通文本；
      // 不复制 StatusBar 的实现，也不 import 控件。
      bar = null;
    }

    if (bar) {
      this.status = bar;
      return;
    }

    this.status = null;
    const left = document.createElement('span');
    left.className = 'st-status-left';
    const center = document.createElement('span');
    center.className = 'st-status-center';
    const right = document.createElement('span');
    right.className = 'st-status-right';
    this._fallbackStatus = { left, center, right };
    area.append(left, center, right);
  }

  /** 注入给面板工厂的上下文；每次返回新对象，避免面板互相改到同一份引用 */
  _ctx() {
    return {
      app: this,
      create,
      emit: (type, payload) => this.emit(type, payload),
      store: this.store,
    };
  }

  _mountPanels(name, list) {
    const area = this._areas[name];
    const items = Array.isArray(list) ? list : [list];
    for (const item of items) {
      const value = typeof item === 'function' ? item(this._ctx()) : item;
      if (!value) continue;
      const node = value.nodeType ? value : value.el;
      if (!node) continue;
      area.append(node);
      const dispose = typeof value.dispose === 'function'
        ? () => value.dispose()
        : null;
      this._panels.push({ node, dispose });
    }
  }

  /** 区域元素；stage 是 M0–M2 旧名，映射到 center */
  area(name) {
    const key = AREA_ALIAS[name] || name;
    const el = this._areas[key];
    if (!el) throw new Error(`[WB] 未知外壳区域: ${name}`);
    return el;
  }

  setTitle(title) {
    const text = title == null ? '' : String(title);
    this._titleEl.textContent = text;
    this._titleEl.hidden = text === '';
    this.root.setAttribute('aria-label', text);
    if (text) this.root.dataset.title = text;
    else delete this.root.dataset.title;
    return this;
  }

  get title() { return this._titleEl.textContent; }

  setTheme(patch = {}) {
    if ('lum' in patch) this.setLum(patch.lum);
    if ('skin' in patch) this.setSkin(patch.skin);
    if ('density' in patch) this.setDensity(patch.density);
    return this;
  }

  setLum(v) {
    if (LUM.includes(v)) this.root.dataset.lum = v;
    else delete this.root.dataset.lum;
    return this;
  }

  setSkin(v) {
    if (SKIN.includes(v)) this.root.dataset.skin = v;
    else delete this.root.dataset.skin;
    return this;
  }

  setDensity(v) {
    if (DENSITY.includes(v)) this.root.dataset.density = v;
    else delete this.root.dataset.density;
    return this;
  }

  get lum() { return this.root.dataset.lum || null; }
  get skin() { return this.root.dataset.skin || null; }
  get density() { return this.root.dataset.density || null; }

  /** 状态栏三段；可带 fps，其余键透传给 StatusBar */
  setStatus(patch = {}) {
    this._statusOpts = { ...(this._statusOpts || {}), ...patch };
    if (this.status && typeof this.status.set === 'function') {
      this.status.set(this._statusOpts);
      return this;
    }
    const fallback = this._fallbackStatus;
    if (fallback) {
      for (const key of ['left', 'center', 'right']) {
        const value = this._statusOpts[key];
        const text = Array.isArray(value) ? value.join(' · ') : (value == null ? '' : String(value));
        fallback[key].textContent = text;
      }
    }
    return this;
  }

  /** 跨面板事件：面板只拿到注入的 emit，拿到不到别的面板实例 */
  emit(type, detail) {
    this.bus.emit(type, detail);
    return this;
  }

  on(type, fn) {
    return this.bus.on(type, fn);
  }

  dispose() {
    if (this._disposed) return;
    this._disposed = true;

    for (let i = this._panels.length - 1; i >= 0; i -= 1) {
      const entry = this._panels[i];
      if (!entry.dispose) continue;
      try {
        entry.dispose();
      } catch (err) {
        // 单个面板释放失败不能拦住建个外壳退出
        console.error('[WB] 面板 dispose 失败', err);
      }
    }
    this._panels.length = 0;

    if (this.status && typeof this.status.dispose === 'function') this.status.dispose();
    this.status = null;

    this.store.flushAll();
    this.store.dispose();
    this.bus.dispose();
    this.root.remove();
  }
}