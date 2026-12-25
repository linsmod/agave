/*!
 * widescreen.js · 横向停靠位 / 整页滑动
 * ------------------------------------------------------------------
 * 只做四件事：停靠位坐标、页面级拖拽、吸附进度、提交闸门。
 * 控件不接收 content，不创建停靠位 DOM，也不要求应用把内容拆成几块。
 * 应用只 append 一整块轨道；控件把这块轨道平移到 axisX 指定的坐标。
 *
 * 数据契约：
 *   axisX = [
 *     { x: number | (ctx) => number, enter(self, target, progress, commit), leave(...) },
 *   ]
 *   - 数组长度 = 可停靠位置数量；x 是应用轨道上的停靠坐标（px）。
 *   - self / target 是停靠位元数据，不是裸 DOM；应用自己用 self.index 找面板。
 *   - progress 是 0..1 的原始过渡进度；commit 表示这次过渡是否已获准提交。
 *
 * 手势提交：
 *   changing(src, tgt, commit) 返回 false 可阻止提交；拖动开始时 commit=false；
 *   松手时只有进度过 commitAt（默认 0.5）才问 commit=true，否则沿同一对回弹。
 *   反向拖动时同一对 progress 下降；越过起点后切换为另一侧相邻停靠位。
 *   甩划：flickVelocity（默认 0.3 px/ms）之外，按 flickProjection（默认 150ms）
 *   把末速度投影到轨道上；正向甩动用 flickCommitAt（默认 0.35）放宽提交门槛。
 *   连甩：提交动画中再次按下会冻结进度继续拖；同向再甩会把 tgt 再推进一站。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { clamp } from '../core/util.js';

const RESERVED = new Set(['index', 'id', 'x', 'rawX', 'el', 'content', 'app']);
const RESERVED_KEYS = RESERVED;

const STYLES = `
:host {
  display: block;
  position: relative;
  overflow: hidden;
  min-width: 0;
  outline: none;
}
:host(:focus-visible) {
  box-shadow: inset 0 0 0 2px var(--wb-focus);
}
.viewport {
  position: absolute;
  inset: 0;
  overflow: hidden;
  cursor: grab;
}
:host(.is-dragging) .viewport { cursor: grabbing; }
.surface {
  position: absolute;
  inset: 0;
  will-change: transform;
}
.surface > slot {
  display: contents;
}
`;

const fmtX = (x) => {
  const n = Number(x);
  if (!Number.isFinite(n)) return '0';
  if (Math.abs(n) >= 100) return `${Math.round(n)}px`;
  return `${Math.round(n * 100) / 100}px`;
};

/**
 * 是否正在输入框里按键。
 * 键事件跨 shadow 边界时 ev.target 会被重定向成控件宿主，
 * 光看 target 会漏掉真正的 <input>，所以必须查 composedPath。
 */
function isTyping(ev) {
  const path = typeof ev.composedPath === 'function' ? ev.composedPath() : [ev.target];
  for (const node of path) {
    if (!(node instanceof Element)) continue;
    const tag = node.tagName;
    if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || node.isContentEditable) return true;
  }
  return false;
}

function isInteractive(ev) {
  const path = typeof ev.composedPath === 'function' ? ev.composedPath() : [ev.target];
  for (const node of path) {
    if (!(node instanceof Element)) continue;
    if (node.matches('button,a,input,textarea,select,[data-ws-no-drag]')) return true;
  }
  return false;
}

function easeOutCubic(t) {
  const p = 1 - clamp(t, 0, 1);
  return 1 - p * p * p;
}

function normalizeSlot(raw, index) {
  const isBare = raw == null || typeof raw === 'number' || typeof raw === 'string' || typeof raw === 'function';
  const app = isBare ? {} : raw;
  const rawX = isBare ? raw : raw.x;

  const slot = {
    index,
    id: app.id == null ? `ws-${index}` : String(app.id),
    rawX,
    x: 0,
    app,
  };

  if (!isBare) {
    for (const [key, value] of Object.entries(app)) {
      if (!RESERVED_KEYS.has(key)) slot[key] = value;
    }
  }
  return slot;
}

export class WideScreen extends Control {
  static styles = [STYLES];

  constructor(opts = {}) {
    const source = Array.isArray(opts.axisX) ? opts.axisX : [];
    if (!source.length) throw new TypeError('[WB] WideScreen 需要非空 axisX');
    super({ ...opts, axisX: source });

    this._slots = this.opts.axisX; // build() 已把它换成停靠位元数据数组
    this.axisX = this._slots;
    this.items = source;
    this.index = 0;
    this._current = null;
    this._drag = null;
    this._pair = null;
    this._anim = 0;
    this._settle = 0;
    this._suppressClick = false;
    this._suppressTimer = 0;
    this._wheelAcc = 0;
    this._wheelTimer = 0;
    this._width = 1;
    this._height = 1;

    this._keyboard = opts.keyboard === 'window' ? 'window' : 'self';
    const threshold = Number(opts.commitAt);
    this._commitAt = Number.isFinite(threshold) ? clamp(threshold, 0.05, 0.95) : 0.5;
    const flick = opts.flickVelocity == null ? 0.3 : Number(opts.flickVelocity);
    this._flickV = Number.isFinite(flick) && flick >= 0 ? flick : 0.3;
    const projection = opts.flickProjection == null ? 150 : Number(opts.flickProjection);
    this._flickMs = Number.isFinite(projection) && projection > 0 ? clamp(projection, 20, 300) : 150;
    const flickCommit = opts.flickCommitAt == null ? 0.35 : Number(opts.flickCommitAt);
    this._flickCommitAt = Number.isFinite(flickCommit) ? clamp(flickCommit, 0.05, 0.95) : 0.35;
    this.el.style.touchAction = opts.touchAction || 'pan-y';
    this.el.tabIndex = 0;

    this._layout();
    this._setStart();
    this._bind();
    this._paint(this._current.x, 0);

    if (typeof ResizeObserver === 'function') {
      this._ro = new ResizeObserver(() => {
        if (this._disposed) return;
        this._layout();
        if (this._drag) this._cancelDrag();
        if (!this._anim) this._paint(this._current.x, 0);
      });
      this._ro.observe(this.el);
    }
  }

  get current() { return this._current; }

  get x() { return this._current ? this._current.x : 0; }

  /* ── 构建 ─────────────────────────────────────────────── */

  build() {
    const root = this.el;
    root.classList.add('ws');

    const viewport = document.createElement('div');
    viewport.className = 'viewport';

    const surface = document.createElement('div');
    surface.className = 'surface';

    // 只有一个出口：应用 append 进来的整块轨道都从这里渲染。
    // 控件不创建任何停靠位壳，也不把应用内容拆成多份。
    const outlet = document.createElement('slot');
    surface.append(outlet);

    const slots = [];
    for (let i = 0; i < this.opts.axisX.length; i += 1) {
      slots.push(normalizeSlot(this.opts.axisX[i], i));
    }

    viewport.append(surface);
    this.shadow.append(viewport);
    this._viewport = viewport;
    this._surface = surface;
    this._outlet = outlet;
    this._slots = slots;
    this.opts.axisX = slots;
  }

  _layout() {
    const width = this.el.clientWidth || this._viewport.clientWidth || window.innerWidth || 1;
    const height = this.el.clientHeight || 1;
    this._width = width;
    this._height = height;

    for (const slot of this._slots) {
      const ctx = {
        index: slot.index,
        slot,
        width,
        height,
        viewport: { width, height },
        screen: this,
      };
      const rawX = typeof slot.rawX === 'function' ? slot.rawX(ctx) : slot.rawX;
      const x = Number(rawX);
      slot.x = Number.isFinite(x) ? x : slot.index * width;
    }
  }

  _setStart() {
    const slots = this._slots;
    let index = null;

    if (Number.isFinite(Number(this.opts.index)) && this.opts.index != null) {
      index = clamp(Math.round(Number(this.opts.index)), 0, slots.length - 1);
    } else if (this.opts.startId != null) {
      index = slots.findIndex((slot) => slot.id === String(this.opts.startId));
    } else if (this.opts.startX != null) {
      index = slots.findIndex((slot) => Number(slot.x) === Number(this.opts.startX));
    }

    if (index == null || index < 0) {
      index = slots.findIndex((slot) => Number(slot.x) === 0);
    }
    if (index < 0) index = Math.floor((slots.length - 1) / 2);

    this.index = index;
    this._current = slots[index];
  }

  /* ── 输入 ─────────────────────────────────────────────── */

  _bind() {
    const sig = this._ac.signal;
    const root = this.el;

    root.addEventListener('pointerdown', (ev) => this._onDown(ev), { signal: sig });
    root.addEventListener('pointermove', (ev) => this._onMove(ev), { signal: sig });
    root.addEventListener('pointerup', (ev) => this._onUp(ev), { signal: sig });
    root.addEventListener('pointercancel', (ev) => this._onCancel(ev), { signal: sig });
    root.addEventListener('wheel', (ev) => this._onWheel(ev), { signal: sig, passive: false });
    root.addEventListener('keydown', (ev) => this._onKey(ev), { signal: sig });
    root.addEventListener('click', (ev) => {
      if (!this._suppressClick) return;
      this._suppressClick = false;
      clearTimeout(this._suppressTimer);
      ev.preventDefault();
      ev.stopPropagation();
    }, { signal: sig, capture: true });

    if (this._keyboard === 'window') {
      window.addEventListener('keydown', (ev) => this._onKey(ev), { signal: sig });
    }
  }

  _onDown(ev) {
    if (this._disposed || this._drag) return;
    if (ev.pointerType === 'mouse' && ev.button !== 0) return;
    if (ev.isPrimary === false) return;
    if (isInteractive(ev)) return;

    // 动画中再次按下：冻结当前进度，允许从视觉位置继续拖/连甩。
    let resume = null;
    if (this._anim) {
      const pair = this._pair;
      if (!pair || !pair.commit) return;
      resume = {
        src: pair.src,
        tgt: pair.tgt,
        p: clamp(Number(pair.p) || 0, 0, 1),
        commit: !!pair.commit,
      };
      this._stopAnim();
    }

    const source = resume ? resume.src : this._current;
    if (!source) return;
    const target = resume ? resume.tgt : null;
    const delta = target ? target.x - source.x : 0;
    const baseP = resume ? resume.p : 0;
    const baseRaw = target ? -delta * baseP : 0;

    this._drag = {
      pointerId: ev.pointerId,
      startX: ev.clientX - baseRaw,
      startY: ev.clientY,
      downX: ev.clientX,
      downY: ev.clientY,
      rawDx: baseRaw,
      baseRawDx: baseRaw,
      dx: 0,
      moved: false,
      edge: false,
      blockedDir: 0,
      dir: target ? (resume ? (delta > 0 ? 1 : -1) : 0) : 0,
      sign: target ? (delta > 0 ? -1 : 1) : 0,
      reversed: false,
      source,
      target,
      progress: baseP,
      resume,
      startAt: performance.now(),
      lastX: ev.clientX,
      lastAt: ev.timeStamp || performance.now(),
      samples: [],
      vx: 0,
      type: ev.pointerType || 'mouse',
    };

    this.el.classList.add('is-dragging');
    this._drag.samples.push({ x: ev.clientX, t: this._drag.lastAt });
    clearTimeout(this._settle);
    this._surface.style.transition = '';
    try { this.el.setPointerCapture(ev.pointerId); } catch { /* 未连接时忽略 */ }
    try { this.el.focus({ preventScroll: true }); } catch { /* 某些环境不支持 */ }
  }

  _onMove(ev) {
    const drag = this._drag;
    if (!drag || ev.pointerId !== drag.pointerId || this._disposed) return;

    const now = ev.timeStamp || performance.now();
    const dt = now - drag.lastAt;
    if (dt >= 8) drag.vx = (ev.clientX - drag.lastX) / dt;
    drag.lastX = ev.clientX;
    drag.lastAt = now;
    drag.samples.push({ x: ev.clientX, t: now });
    const cutoff = now - 140;
    while (drag.samples.length > 12 || (drag.samples.length && drag.samples[0].t < cutoff)) {
      drag.samples.shift();
    }

    const rawDx = ev.clientX - drag.startX;
    const rawDy = ev.clientY - drag.startY;
    const moveX = ev.clientX - drag.downX;
    const moveY = ev.clientY - drag.downY;
    drag.rawDx = rawDx;

    if (!drag.moved) {
      if (Math.abs(moveX) < 7) return;
      if (Math.abs(moveY) > Math.abs(moveX) * 1.2) return;
      drag.moved = true;
    }

    if (this._anim) return;

    const sign = rawDx < 0 ? -1 : rawDx > 0 ? 1 : 0;

    // 换向：拆掉旧的一对，重新决定目标。
    if (drag.target && sign !== drag.sign) {
      this._resetPair(drag.source, drag.target);
      drag.target = null;
      drag.sign = 0;
      drag.dir = 0;
      drag.progress = 0;
      drag.reversed = true;
    }

    // 还没有目标：方向变化时决定一次；每个方向只问一次 changing。
    if (!drag.target && sign !== 0 && sign !== drag.sign) {
      drag.sign = sign;
      drag.dir = sign < 0 ? 1 : -1;
      drag.edge = false;
      drag.blockedDir = 0;

      const next = this._current.index + drag.dir;
      if (next < 0 || next >= this._slots.length) {
        drag.edge = true;
      } else {
        const target = this._slots[next];
        const allowed = this._askChanging(drag.source, target, false);
        if (!allowed) drag.blockedDir = drag.dir;
        else {
          this._beginPair(drag.source, target);
          drag.target = target;
        }
      }
    }

    if (sign === 0) {
      drag.blockedDir = 0;
      drag.edge = false;
      drag.dir = 0;
      drag.sign = 0;
    }

    if (drag.target) {
      const delta = drag.target.x - drag.source.x;
      const p = clamp(-rawDx / delta, 0, 1);
      drag.dx = -delta * p;
      drag.progress = p;
      this._paintPair(drag.source, drag.target, p);
      this._pairApply(drag.source, drag.target, p, false);
    } else if (drag.blockedDir) {
      drag.dx = 0;
      this._paint(this._current.x, 0);
    } else {
      const edge = drag.edge;
      const damp = edge ? 0.28 : 0.08;
      drag.dx = rawDx * damp;
      this._paint(this._current.x, drag.dx);
    }

    if (drag.moved && ev.cancelable) ev.preventDefault();
  }

  _releaseVelocity(drag) {
    if (!drag) return 0;
    if (performance.now() - drag.lastAt > 160) return 0;
    const samples = drag.samples || [];
    if (samples.length < 2) return Number(drag.vx) || 0;
    const last = samples[samples.length - 1];
    let first = samples[0];
    for (const sample of samples) {
      if (last.t - sample.t >= 60) first = sample;
    }
    const dt = last.t - first.t;
    return dt >= 20 ? (last.x - first.x) / dt : Number(drag.vx) || 0;
  }

  _onUp(ev) {
    const drag = this._drag;
    if (!drag || ev.pointerId !== drag.pointerId) return;

    try { this.el.releasePointerCapture(ev.pointerId); } catch { /* 已释放 */ }
    this._drag = null;
    this.el.classList.remove('is-dragging');

    if (!drag.moved) {
      if (drag.resume && drag.target) {
        const progress = clamp(Number(drag.progress) || 0, 0, 1);
        this._animatePair(drag.source, drag.target, progress, 1, true, 'resume');
        return;
      }
      this._settleToCurrent();
      return;
    }

    if (drag.target) {
      const rawDx = Number(drag.rawDx) || 0;
      const delta = drag.target.x - drag.source.x;
      const progress = delta ? clamp(-rawDx / delta, 0, 1) : clamp(Number(drag.progress) || 0, 0, 1);
      const idle = performance.now() - drag.lastAt;
      const vx = this._releaseVelocity(drag);

      // 连甩：动画中再甩一次，且方向和原目标一致，把 tgt 再往前推一站。
      if (this._tryChain(drag, rawDx, vx, idle)) return;

      // 默认看停在哪个半边；甩动时用最近 60—140ms 的平均速度投影终点。
      let commit = progress >= this._commitAt;
      const speed = Math.abs(vx);
      const toward = delta ? Math.sign(vx) === -Math.sign(delta) : false;
      if (this._flickV > 0 && Math.abs(rawDx) >= 24 && speed >= this._flickV && delta) {
        const projected = clamp(-(rawDx + vx * this._flickMs) / delta, 0, 1);
        if (toward) {
          // 越过起点后的反向甩只用实际停留位置，避免轻轻划回也被投影甩到另一侧。
          commit = drag.reversed
            ? progress >= this._commitAt
            : projected >= this._flickCommitAt;
        } else {
          commit = false;
        }
      }

      const allowed = commit ? this._askChanging(drag.source, drag.target, true) : false;
      this._animatePair(drag.source, drag.target, progress, allowed ? 1 : 0, allowed, 'drag');
      return;
    }

    this._settleToCurrent();
  }

  _tryChain(drag, rawDx, vx, idle) {
    if (!drag.resume || !drag.target || !drag.dir || idle > 160) return false;
    if (Math.abs(rawDx - drag.baseRawDx) < 24) return false;
    if (!this._flickV || Math.abs(vx) < this._flickV) return false;

    const delta = drag.target.x - drag.source.x;
    if (!delta || Math.sign(vx) !== -Math.sign(delta)) return false;

    const far = this._slots[drag.target.index + drag.dir];
    if (!far) return false;
    const farDelta = far.x - drag.source.x;
    if (!farDelta) return false;
    const farP = clamp(-rawDx / farDelta, 0, 1);

    if (!this._askChanging(drag.source, far, false)) return false;
    if (!this._askChanging(drag.source, far, true)) return false;

    this._resetPair(drag.source, drag.target);
    this._beginPair(drag.source, far);
    this._animatePair(drag.source, far, farP, 1, true, 'chain');
    return true;
  }

  _onCancel(ev) {
    const drag = this._drag;
    if (!drag || ev.pointerId !== drag.pointerId) return;
    this._resetPair(drag.source, drag.target);
    this._drag = null;
    this.el.classList.remove('is-dragging');
    this._settleToCurrent();
    try { this.el.releasePointerCapture(ev.pointerId); } catch { /* 已释放 */ }
  }

  _askChanging(src, tgt, commit) {
    if (!src || !tgt) return true;
    const fn = this.opts.changing;
    if (typeof fn !== 'function') return true;
    try {
      return fn(src, tgt, !!commit) !== false;
    } catch (err) {
      console.error('[WideScreen] changing 失败', err);
      return true;
    }
  }

  _beginPair(src, tgt) {
    this._pair = { src, tgt, p: 0, commit: false };
    this._pairApply(src, tgt, 0, false);
  }

  _resetPair(src, tgt) {
    if (!src || !tgt) {
      this._pair = null;
      return;
    }
    this._pairApply(src, tgt, 0, false);
    this._pair = null;
  }

  _pairApply(src, tgt, p, commit) {
    if (src && typeof src.leave === 'function') src.leave(src, tgt, p, !!commit);
    if (tgt && typeof tgt.enter === 'function') tgt.enter(tgt, src, p, !!commit);
  }

  _paintPair(src, tgt, p) {
    const delta = tgt.x - src.x;
    this._paint(src.x, -delta * p);
  }

  _paint(anchorX, offset = 0) {
    const shift = -Number(anchorX || 0) + Number(offset || 0);
    this._surface.style.transform = `translate3d(${shift}px, 0, 0)`;
    this.el.dataset.index = String(this.index);
    this.el.dataset.x = String(this.x);
  }

  _settleToCurrent() {
    const targetX = this._current ? this._current.x : 0;
    const matrix = this._surface.style.transform;
    const match = /translate3d\(([-0-9.]+)px/.exec(matrix);
    const currentShift = match ? Number(match[1]) : -targetX;
    if (Math.abs(currentShift + targetX) < 1) {
      this._paint(targetX, 0);
      return;
    }

    this._surface.style.transition = 'transform .32s cubic-bezier(.22,.7,.25,1)';
    this._paint(targetX, 0);
    clearTimeout(this._settle);
    this._settle = window.setTimeout(() => {
      this._surface.style.transition = '';
    }, 360);
  }

  _animatePair(src, tgt, fromP, toP, commit, origin) {
    this._stopAnim();
    const from = clamp(Number(fromP) || 0, 0, 1);
    const to = clamp(Number(toP) || 0, 0, 1);
    const started = performance.now();
    const duration = Math.max(180, 420 - Math.abs(to - from) * 160);
    const pair = { src, tgt, p: from, commit: !!commit };
    this._pair = pair;

    const frame = (now) => {
      const t = easeOutCubic((now - started) / duration);
      const p = from + (to - from) * t;
      pair.p = p;
      this._paintPair(src, tgt, p);
      if (t >= 1) {
        this._anim = 0;
        this._finishPair(src, tgt, !!commit, origin);
        return;
      }
      this._pairApply(src, tgt, p, !!commit);
      this._anim = requestAnimationFrame(frame);
    };
    this._anim = requestAnimationFrame(frame);
  }

  _finishPair(src, tgt, commit, origin) {
    this._pair = null;
    if (commit) {
      const old = this._current;
      this._current = tgt;
      this.index = tgt.index;
      this._pairApply(src, tgt, 1, true);
      this._paint(tgt.x, 0);
      this._emitChanged(old, tgt, origin);
    } else {
      this._pairApply(src, tgt, 0, false);
      this._paint(this._current.x, 0);
    }
  }

  _stopAnim() {
    if (this._anim) cancelAnimationFrame(this._anim);
    this._anim = 0;
    clearTimeout(this._settle);
    this._surface.style.transition = '';
  }

  _cancelDrag() {
    const drag = this._drag;
    if (!drag) return;
    this._resetPair(drag.source, drag.target);
    this._drag = null;
    this.el.classList.remove('is-dragging');
    try { this.el.releasePointerCapture(drag.pointerId); } catch { /* 已释放 */ }
    this._paint(this._current.x, 0);
  }

  _onWheel(ev) {
    if (this._disposed || this._drag || this._anim) return;
    const horizontal = Math.abs(ev.deltaX) > Math.abs(ev.deltaY);
    if (!horizontal && !ev.shiftKey) return;
    if (!ev.deltaX && !ev.deltaY) return;

    const delta = ev.shiftKey && !ev.deltaX ? ev.deltaY : ev.deltaX;
    const unit = ev.deltaMode === 1 ? 16 : ev.deltaMode === 2 ? this._width : 1;
    this._wheelAcc += delta * unit;

    if (Math.abs(this._wheelAcc) < 42) return;
    ev.preventDefault();

    const dir = this._wheelAcc > 0 ? 1 : -1;
    this._wheelAcc = 0;
    clearTimeout(this._wheelTimer);
    this._wheelTimer = window.setTimeout(() => { this._wheelAcc = 0; }, 240);

    if (dir > 0) this.next({ origin: 'wheel' });
    else this.prev({ origin: 'wheel' });
  }

  _onKey(ev) {
    if (ev.altKey || ev.ctrlKey || ev.metaKey || isTyping(ev)) return;
    if (ev.key === 'ArrowLeft') {
      ev.preventDefault();
      this.prev({ origin: 'key' });
    } else if (ev.key === 'ArrowRight') {
      ev.preventDefault();
      this.next({ origin: 'key' });
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      this.goToIndex(0, { origin: 'key' });
    } else if (ev.key === 'End') {
      ev.preventDefault();
      this.goToIndex(this._slots.length - 1, { origin: 'key' });
    }
  }

  /* ── 公共状态 ─────────────────────────────────────────── */

  _emitChanged(old, now, origin) {
    if (!old || !now || old === now) return;
    const detail = { old, new: now, origin: origin || 'api', index: now.index, x: now.x };
    this.emit('change', detail);
    if (typeof this.opts.changed === 'function') {
      try {
        this.opts.changed(old, now);
      } catch (err) {
        console.error('[WideScreen] changed 失败', err);
      }
    }
  }

  _findX(x) {
    return this._slots.findIndex((slot) => Number(slot.x) === Number(x));
  }

  goToIndex(index, { animate = true, origin = 'api' } = {}) {
    const next = clamp(Math.round(Number(index) || 0), 0, this._slots.length - 1);
    const target = this._slots[next];
    if (!target || !this._current || target === this._current) return this;

    this._stopAnim();
    this._cancelDrag();
    const old = this._current;

    if (!animate) {
      this._pairApply(old, target, 1, true);
      this._current = target;
      this.index = target.index;
      this._paint(target.x, 0);
      this._emitChanged(old, target, origin);
      return this;
    }

    this._beginPair(old, target);
    this._animatePair(old, target, 0, 1, true, origin);
    return this;
  }

  goToX(x, opts = {}) {
    const index = this._findX(x);
    if (index >= 0) this.goToIndex(index, opts);
    return this;
  }

  goToId(id, opts = {}) {
    const index = this._slots.findIndex((slot) => slot.id === String(id));
    if (index >= 0) this.goToIndex(index, opts);
    return this;
  }

  next(opts = {}) { return this.goToIndex(this.index + 1, opts); }

  prev(opts = {}) { return this.goToIndex(this.index - 1, opts); }

  /** 重新布局；x 函数在 resize / 容器变化时重新求值。 */
  layout() {
    this._layout();
    if (!this._anim && !this._drag) this._paint(this._current.x, 0);
    return this;
  }

  dispose() {
    if (this._disposed) return;
    this._stopAnim();
    clearTimeout(this._settle);
    clearTimeout(this._suppressTimer);
    clearTimeout(this._wheelTimer);
    if (this._ro) this._ro.disconnect();
    this._ro = null;
    super.dispose();
  }
}

define('WideScreen', WideScreen);
