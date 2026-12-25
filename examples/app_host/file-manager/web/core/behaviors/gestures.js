/*!
 * gestures.js · L2 能力：拖动 / 滚轮 / 修饰键 / 中键重置
 * ------------------------------------------------------------------
 * 消费者（≥2）：NumberBox（拖动改值）、ColorPicker（拖动扫色相）、
 * 未来的任何"能拖的数值"控件。Slider 走原生 range，不挂这个能力 ——
 * 原生控件的键盘/无障碍行为比自己实现更可靠。
 *
 * 约定：能力只负责"读数 → 算新值 → 回调"，不碰控件的 opts、不发事件。
 * 事件语义（input / change）由控件在 onInput / onCommit 里决定。
 *
 * 交互口径（对齐 Blender / Unity 的数值框习惯）：
 *   拖动        1 步 = 4px，向上/向右增大
 *   Shift       步长 ×10
 *   Ctrl/Meta   步长 ×0.1
 *   滚轮        每格 ±1 步，停止滚动 260ms 后提交
 *   中键        重置到 resetValue（缺省取 min，再缺省取 0）
 *   ↑ / ↓        ±1 步；PageUp / PageDown ±10 步
 */

import { clamp, isNum } from '../util.js';

const DEFAULTS = {
  el: null,          // 手势目标，缺省用 ctl.el
  get: null,         // () => 当前值
  step: 1,
  min: null,
  max: null,
  shift: 10,         // Shift 倍率
  ctrl: 0.1,         // Ctrl/Meta 倍率
  drag: true,
  wheel: true,
  reset: true,
  resetValue: null,
  keys: 'y',         // 'y' 只认 ↑↓（文本输入里左右是光标）；'both' 也认 ←→
  pxPerStep: 4,
  wheelDelay: 260,
  threshold: 3,      // 位移超过这个像素才算"拖"，否则当点击
  preventDefault: true,
  enabled: null,     // () => boolean，缺省恒真
  onStart: null,     // (value, meta)
  onInput: null,     // (value, meta) —— 连续过程
  onCommit: null,    // (value, meta) —— 松手 / 滚轮停 / 按键
  onEnd: null,       // (meta) —— 拖拽结束（meta.dragged 表示是否真的拖了）
};

export function attach(ctl, opts = {}) {
  const o = { ...DEFAULTS };
  for (const k of Object.keys(opts)) if (opts[k] !== undefined) o[k] = opts[k];

  const el = o.el || (ctl && ctl.el);
  if (!el) throw new TypeError('[WB] Gestures.attach 需要一个元素');

  const ac = new AbortController();
  const sig = ac.signal;

  let seq = null;        // 当前拖拽序列 { value, x, y, moved }
  let lastValue = 0;
  let wheelTimer = 0;
  let wheelPrev = null;

  const enabled = () => (typeof o.enabled === 'function' ? !!o.enabled() : o.enabled !== false);
  // 开关也允许传函数：NumberBox 在"正在输入"时要把滚轮关掉，否则会丢掉半截文本
  const allow = (flag) => (typeof flag === 'function' ? !!flag() : flag !== false);
  const read = () => {
    const v = Number(typeof o.get === 'function' ? o.get() : 0);
    return isFinite(v) ? v : 0;
  };
  // step / min / max 允许传函数：动态边界（跟着数据走）不用重挂手势
  const val = (x) => (typeof x === 'function' ? Number(x()) : Number(x));
  const geom = () => ({
    step: val(o.step),
    min: o.min == null ? null : val(o.min),
    max: o.max == null ? null : val(o.max),
  });
  const factorOf = (ev) => (ev.shiftKey ? o.shift : 1) * ((ev.ctrlKey || ev.metaKey) ? o.ctrl : 1);
  const snap = (v) => {
    const g = geom();
    let n = isNum(v) ? v : 0;
    if (isFinite(g.step) && g.step > 0) {
      const base = g.min != null ? g.min : 0;
      n = base + Math.round((n - base) / g.step) * g.step;
      n = Math.round(n * 1e6) / 1e6;   // 抹掉 0.1+0.2 这类浮点尾巴
    }
    return clamp(n, g.min, g.max);
  };
  const fireInput = (v, origin, ev, previous) => {
    lastValue = v;
    if (typeof o.onInput === 'function') o.onInput(v, { origin, event: ev, previous });
  };
  const fireCommit = (v, origin, ev, previous) => {
    if (typeof o.onCommit === 'function') o.onCommit(v, { origin, event: ev, previous });
  };

  /* ── 拖动 ─────────────────────────────────────────────────── */
  el.addEventListener('pointerdown', (ev) => {
    if (!enabled() || o.drag === false) return;
    clearTimeout(wheelTimer);
    wheelPrev = null;

    if (ev.button === 1) {                    // 中键：重置
      if (!o.reset) return;
      ev.preventDefault();
      const prev = read();
      const rv = typeof o.resetValue === 'function' ? o.resetValue() : o.resetValue;
      const target = snap(rv != null ? rv : (o.min != null ? val(o.min) : 0));
      fireInput(target, 'reset', ev, prev);
      fireCommit(target, 'reset', ev, prev);
      return;
    }
    if (ev.button !== 0) return;

    seq = { value: read(), x: ev.clientX, y: ev.clientY, moved: false };
    lastValue = seq.value;
    try { el.setPointerCapture(ev.pointerId); } catch { /* 未连接时忽略 */ }
    if (o.preventDefault) ev.preventDefault();
  }, { signal: sig });

  // 中键自动滚动是 mousedown 的默认行为，pointerdown 拦不住
  el.addEventListener('mousedown', (ev) => {
    if (ev.button === 1 && o.reset) ev.preventDefault();
  }, { signal: sig });
  el.addEventListener('auxclick', (ev) => {
    if (ev.button === 1) ev.preventDefault();
  }, { signal: sig });

  el.addEventListener('pointermove', (ev) => {
    if (!seq || !enabled()) return;
    const dx = ev.clientX - seq.x;
    const dy = ev.clientY - seq.y;
    if (!seq.moved) {
      if (Math.abs(dx) + Math.abs(dy) < o.threshold) return;
      seq.moved = true;
      if (typeof o.onStart === 'function') o.onStart(seq.value, { origin: 'drag', event: ev });
    }
    const next = snap(seq.value + ((dx - dy) / o.pxPerStep) * geom().step * factorOf(ev));
    if (next !== lastValue) fireInput(next, 'drag', ev, seq.value);
  }, { signal: sig });

  const endDrag = (ev) => {
    if (!seq) return;
    const moved = seq.moved;
    try { el.releasePointerCapture(ev.pointerId); } catch { /* 已释放 */ }
    if (moved) fireCommit(lastValue, 'drag', ev, seq.value);
    seq = null;
    if (typeof o.onEnd === 'function') o.onEnd({ origin: 'drag', event: ev, dragged: moved });
  };
  el.addEventListener('pointerup', endDrag, { signal: sig });
  el.addEventListener('pointercancel', endDrag, { signal: sig });

  /* ── 滚轮：每格一步，停手后提交 ───────────────────────────── */
  el.addEventListener('wheel', (ev) => {
    if (!enabled() || !allow(o.wheel)) return;
    if (!ev.deltaY) return;                  // 横向滚轮（deltaY=0）不动值，也不吞事件
    ev.preventDefault();
    if (wheelPrev == null) wheelPrev = read();
    const dir = ev.deltaY < 0 ? 1 : -1;
    const next = snap(read() + dir * geom().step * factorOf(ev));
    fireInput(next, 'wheel', ev, wheelPrev);
    clearTimeout(wheelTimer);
    wheelTimer = setTimeout(() => {
      fireCommit(lastValue, 'wheel', ev, wheelPrev);
      wheelPrev = null;
    }, o.wheelDelay);
  }, { signal: sig, passive: false });

  // 滚轮提交是延迟的：用户在 260ms 内开始打字，就取消这次提交，别把半截文本盖掉
  el.addEventListener('input', (ev) => {
    // 只认原生 InputEvent：控件自己 emit('input') 的 CustomEvent 也会冒泡到这里，
    // 那是"值变了"的通知，不是"用户开始打字"，不能拿来取消滚轮提交。
    if (ev instanceof CustomEvent) return;
    clearTimeout(wheelTimer);
    wheelPrev = null;
  }, { signal: sig });

  /* ── 键盘：只认上下/翻页，左右留给文本光标 ─────────────────── */
  el.addEventListener('keydown', (ev) => {
    if (!enabled() || ev.isComposing || ev.altKey) return;
    const both = o.keys === 'both';
    const k = ev.key;
    const prev = read();
    const step = geom().step;
    let next = null;
    if (k === 'ArrowUp' || (both && k === 'ArrowRight')) next = prev + step * factorOf(ev);
    else if (k === 'ArrowDown' || (both && k === 'ArrowLeft')) next = prev - step * factorOf(ev);
    else if (k === 'PageUp') next = prev + step * 10 * factorOf(ev);
    else if (k === 'PageDown') next = prev - step * 10 * factorOf(ev);
    if (next == null) return;

    ev.preventDefault();
    const v = snap(next);
    fireInput(v, 'key', ev, prev);
    fireCommit(v, 'key', ev, prev);
  }, { signal: sig });

  return () => {
    clearTimeout(wheelTimer);
    ac.abort();
  };
}

export const Gestures = { attach };
