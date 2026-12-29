/*!
 * overlay.js · L1 服务：浮层 / 模态 / Esc 栈
 * ------------------------------------------------------------------
 * 由外壳创建并注入，**不 import 任何控件**：控件把要浮的东西（下拉、菜单、
 * 提示、对话框）交进来，浮层负责定位、翻边、点外关闭、Esc 栈、焦点陷阱与
 * 焦点归还。控件自己不建遮罩、不建单例。
 *
 * 三条与 M0 不同的口径：
 * 1. 用栈而不是单槽：模态里还能开下拉；Esc 只关最上面那层。
 * 2. 同层互斥：非模态浮层同时只留一个（再开一个会把上一个按 replaced 关掉）。
 * 3. 容器可覆盖：控件把浮层 append 到自己的 shadow root，样式才不外泄；
 *    缺省仍回落到 body（服务/应用侧直接调用时）。
 */

import { raf, cancelRaf } from '../util.js';

const GAP = 4;
const MARGIN = 6;

/** 对边：竖直放不下就翻到另一侧，水平同理 */
const OPPOSITE = Object.freeze({ top: 'bottom', bottom: 'top', left: 'right', right: 'left' });

const FOCUSABLE = [
  'a[href]',
  'button:not([disabled])',
  'input:not([disabled])',
  'select:not([disabled])',
  'textarea:not([disabled])',
  '[tabindex]:not([tabindex="-1"])',
].join(',');

function anchorRect(anchor) {
  if (anchor && typeof anchor.getBoundingClientRect === 'function') {
    return anchor.getBoundingClientRect();
  }
  return { left: 0, top: 0, right: 0, bottom: 0, width: 0, height: 0 };
}

function parsePlacement(placement) {
  const [rawSide, rawAlign] = String(placement || 'bottom-start').split('-');
  const side = Object.prototype.hasOwnProperty.call(OPPOSITE, rawSide) ? rawSide : 'bottom';
  const align = rawAlign === 'end' || rawAlign === 'center' ? rawAlign : 'start';
  return { side, align };
}

function coordsFor(side, align, r, w, h) {
  if (side === 'top' || side === 'bottom') {
    const x = align === 'start' ? r.left
      : align === 'end' ? r.right - w
        : r.left + (r.width - w) / 2;
    const y = side === 'bottom' ? r.bottom + GAP : r.top - GAP - h;
    return { x, y };
  }
  const y = align === 'start' ? r.top
    : align === 'end' ? r.bottom - h
      : r.top + (r.height - h) / 2;
  const x = side === 'right' ? r.right + GAP : r.left - GAP - w;
  return { x, y };
}

/**
 * 定位 + 翻边。先按声明的边/对齐找能完整放下的组合，找不到再钳进视口。
 * 返回实际使用的 placement（写进 el.dataset.placement，供调试与测试断言）。
 */
function place(el, anchor, placement, centered) {
  const vw = document.documentElement.clientWidth;
  const vh = document.documentElement.clientHeight;
  el.style.position = 'fixed';
  // 浮层挂在控件的 shadow root 里；若祖先带 transform（如 WideScreen 的
  // surface），position:fixed 会相对该祖先而不是视口定位。先用 (0,0) 量出
  // 实际包含块原点/缩放，再把视口坐标换算回包含块坐标。
  el.style.left = '0px';
  el.style.top = '0px';
  const origin = el.getBoundingClientRect();
  const ox = origin.left;
  const oy = origin.top;
  const sx = el.offsetWidth ? origin.width / el.offsetWidth : 1;
  const sy = el.offsetHeight ? origin.height / el.offsetHeight : 1;
  const apply = (x, y) => {
    el.style.left = `${Math.round((x - ox) / (sx || 1))}px`;
    el.style.top = `${Math.round((y - oy) / (sy || 1))}px`;
  };

  const w = el.offsetWidth;
  const h = el.offsetHeight;

  if (centered) {
    const x = Math.max(MARGIN, Math.round((vw - w) / 2));
    const y = Math.max(MARGIN, Math.round((vh - h) / 2));
    apply(x, y);
    el.dataset.placement = 'center';
    return 'center';
  }

  const r = anchorRect(anchor);
  const { side, align } = parsePlacement(placement);
  const fits = (p) => p.x >= MARGIN && p.y >= MARGIN
    && p.x + w <= vw - MARGIN && p.y + h <= vh - MARGIN;
  const clampX = (x) => Math.max(MARGIN, Math.min(x, Math.max(MARGIN, vw - MARGIN - w)));
  const clampY = (y) => Math.max(MARGIN, Math.min(y, Math.max(MARGIN, vh - MARGIN - h)));

  const aligns = align === 'center'
    ? ['center', 'start', 'end']
    : [align, align === 'start' ? 'end' : 'start'];
  const sides = [side, OPPOSITE[side]];

  let hit = null;
  for (const s of sides) {
    for (const a of aligns) {
      const p = coordsFor(s, a, r, w, h);
      if (fits(p)) {
        hit = { p, s, a };
        break;
      }
    }
    if (hit) break;
  }

  let pos;
  let actual;
  if (hit) {
    pos = hit.p;
    actual = `${hit.s}-${hit.a}`;
  } else {
    const p = coordsFor(side, align, r, w, h);
    pos = { x: clampX(p.x), y: clampY(p.y) };
    actual = `${side}-${align}`;
  }

  apply(pos.x, pos.y);
  el.dataset.placement = actual;
  return actual;
}

/** 可见且可聚焦的元素；getClientRects 能过滤掉 hidden / display:none */
function focusables(root) {
  return [...root.querySelectorAll(FOCUSABLE)].filter((n) => n.getClientRects().length > 0);
}

/** 焦点在 shadow 里时 document.activeElement 是宿主，要问 ShadowRoot 要真身 */
function activeWithin(el) {
  const root = el.getRootNode();
  const inner = root && root.activeElement;
  if (inner && (inner === el || el.contains(inner))) return inner;
  const doc = document.activeElement;
  if (doc && (doc === el || el.contains(doc))) return doc;
  return null;
}

/** 模态焦点陷阱：Tab / Shift+Tab 在 el 内循环，不逃到背后的页面 */
function trapFocus(el, signal) {
  el.addEventListener('keydown', (ev) => {
    if (ev.key !== 'Tab') return;
    const list = focusables(el);
    if (!list.length) {
      ev.preventDefault();
      if (typeof el.focus === 'function') el.focus();
      return;
    }
    const first = list[0];
    const last = list[list.length - 1];
    const cur = activeWithin(el);
    if (!cur || cur === el) {
      ev.preventDefault();
      (ev.shiftKey ? last : first).focus();
      return;
    }
    if (ev.shiftKey && cur === first) {
      ev.preventDefault();
      last.focus();
    } else if (!ev.shiftKey && cur === last) {
      ev.preventDefault();
      first.focus();
    }
  }, { signal });
}

/**
 * @param {{root?:Element|ShadowRoot, zIndex?:number}} cfg
 */
export function createOverlay({ root = null, zIndex = 900 } = {}) {
  /** 打开中的浮层，数组尾部是最上面那层 */
  const stack = [];
  const ac = new AbortController();
  const sig = ac.signal;

  const top = () => (stack.length ? stack[stack.length - 1] : null);

  // Esc 只关最上面一层：模态里的下拉先关，再按一次才关模态
  document.addEventListener('keydown', (ev) => {
    if (ev.key !== 'Escape') return;
    const s = top();
    if (!s || !s.closeOnEsc) return;
    ev.preventDefault();
    ev.stopPropagation();
    s.close('esc');
  }, { signal: sig, capture: true });

  // 点外关闭：composedPath 才能看到 shadow 内部的点击
  document.addEventListener('pointerdown', (ev) => {
    const s = top();
    if (!s) return;
    const path = typeof ev.composedPath === 'function' ? ev.composedPath() : [ev.target];
    if (path.includes(s.el)) return;
    if (s.anchor && path.includes(s.anchor)) return;
    if (s.modal) {
      if (s.closeOnScrim) s.close('scrim');
      return;
    }
    if (s.closeOnOutside) s.close('outside');
  }, { signal: sig, capture: true });

  function open(cfg = {}) {
    const {
      anchor = null,
      el,
      placement = 'bottom-start',
      modal = false,
      centered = false,
      closeOnOutside = true,
      closeOnEsc = true,
      closeOnScrim = true,
      returnFocus = true,
      returnFocusEl = null,
      container = null,
      zIndex: customZ = null,
      onClose = null,
    } = cfg;

    if (!el) throw new TypeError('[WB] overlay.open 需要 el');

    // 记住原位置：控件的弹层元素（下拉列表 / 对话框 / 气泡 / 菜单）本来就在
    // 自己的 shadow 里，关闭时要放回去 —— 直接 remove 会让 aria-controls、
    // aria-describedby 指向不存在的节点，控件下次也拿不到自己的元素。
    // 应用侧临时建的元素（本来就没父节点）关闭后照旧移除。
    const home = el.parentNode;
    const homeNext = el.nextSibling;

    // 同层同时只开一个：新开非模态浮层时，把已在栈里的非模态层全部收掉。
    // 模态不受影响（模态里可以开下拉）。
    for (const s of stack.slice()) {
      if (!s.modal) s.close('replaced', { refocus: false });
    }

    const depth = stack.length;
    const z = customZ != null ? customZ : zIndex + depth * 10;
    const host = container || root || document.body;
    const state = {
      el,
      anchor,
      modal,
      closeOnEsc,
      closeOnOutside,
      closeOnScrim,
      done: false,
      frame: 0,
      ac: new AbortController(),
      scrim: null,
    };
    const ssig = state.ac.signal;

    if (modal) {
      const scrim = document.createElement('div');
      scrim.setAttribute('data-wb-scrim', '');
      // 遮罩归服务所有：控件不许各建一份
      scrim.style.cssText = `position:fixed;inset:0;z-index:${z - 1};`
        + 'background:color-mix(in srgb, var(--wb-bg-0) 62%, transparent);';
      host.append(scrim);
      state.scrim = scrim;
    }

    host.append(el);
    el.style.zIndex = String(z);
    el.style.maxWidth = `calc(100vw - ${MARGIN * 2}px)`;
    // 没有可聚焦子节点时，让容器本身接焦点，焦点陷阱才有落点
    if (!el.hasAttribute('tabindex')) el.tabIndex = -1;
    place(el, anchor, placement, centered);

    stack.push(state);

    if (modal) {
      const first = focusables(el)[0];
      if (typeof (first || el).focus === 'function') (first || el).focus();
      trapFocus(el, ssig);
    }

    const reposition = () => {
      if (!state.done) place(el, anchor, placement, centered);
    };

    const close = (reason = 'api', { refocus = returnFocus } = {}) => {
      if (state.done) return;
      state.done = true;
      const at = stack.indexOf(state);
      if (at >= 0) stack.splice(at, 1);
      cancelRaf(state.frame);
      state.ac.abort();
      if (state.scrim && state.scrim.parentNode) state.scrim.remove();
      if (el.parentNode) el.remove();
      if (typeof onClose === 'function') onClose(reason);
      // 放回原处。不判断"是否还在文档里"：控件可能整体还没 mount（比如提示气泡
      // 先建后挂），放回它自己的 shadow 才不会把 aria 引用的节点弄丢。
      if (home && el.parentNode !== home) {
        const before = homeNext && homeNext.parentNode === home ? homeNext : null;
        home.insertBefore(el, before);
      }
      const back = returnFocusEl || anchor;
      if (refocus && back && back.isConnected !== false && typeof back.focus === 'function') {
        try { back.focus(); } catch { /* 焦点归还失败不影响关闭 */ }
      }
    };
    state.close = close;

    const onMove = () => {
      cancelRaf(state.frame);
      state.frame = raf(reposition);
    };
    window.addEventListener('scroll', onMove, { signal: ssig, capture: true, passive: true });
    window.addEventListener('resize', onMove, { signal: ssig, passive: true });

    return {
      el,
      close,
      reposition,
      get open() { return !state.done; },
      get placement() { return el.dataset.placement || ''; },
    };
  }

  return {
    open,
    get current() { return top() ? top().el : null; },
    get depth() { return stack.length; },
    isOpen: () => stack.length > 0,
    close: (reason = 'api') => { const s = top(); if (s) s.close(reason); },
    dispose() {
      while (stack.length) top().close('dispose', { refocus: false });
      ac.abort();
    },
  };
}

/** 缺省共享实例：控件没拿到注入的 overlay 时用它，保证全库只有一份栈 */
let shared = null;

export function getOverlay() {
  if (!shared) shared = createOverlay();
  return shared;
}
