/*!
 * emitter.js · L1 轻量事件总线
 * ------------------------------------------------------------------
 * 外壳与面板之间只通过事件通信（面板之间零 import）。这里只做最小语义：
 * · on() 返回 off，调用方可把 off 交给 AbortController 收口；
 * · once() 只触发一次；
 * · emit() 先复制监听快照，监听里再增删不会影响本轮派发；
 * · clear() 一次清空，Studio.dispose() 用它收口。
 *
 * 不依赖 DOM / window，也不认识任何控件；需要跨控件通信时由 Studio 注入。
 */

export class Emitter {
  constructor() {
    /** type -> Set<fn> */
    this._map = new Map();
    this._closed = false;
  }

  on(type, fn) {
    if (typeof fn !== 'function') throw new TypeError('[WB] Emitter.on(type, fn)');
    if (this._closed) return () => {};
    let set = this._map.get(type);
    if (!set) {
      set = new Set();
      this._map.set(type, set);
    }
    set.add(fn);
    return () => this.off(type, fn);
  }

  once(type, fn) {
    if (typeof fn !== 'function') throw new TypeError('[WB] Emitter.once(type, fn)');
    let off = null;
    const wrapped = (payload) => {
      if (off) off();
      fn(payload);
    };
    off = this.on(type, wrapped);
    return off;
  }

  off(type, fn) {
    const set = this._map.get(type);
    if (!set) return this;
    set.delete(fn);
    if (set.size === 0) this._map.delete(type);
    return this;
  }

  /** 派发：监听快照保证本轮不会被 emit 过程中的增删打乱 */
  emit(type, payload) {
    const set = this._map.get(type);
    if (!set || set.size === 0) return this;
    for (const fn of [...set]) fn(payload);
    return this;
  }

  count(type) {
    const set = type == null ? null : this._map.get(type);
    if (type != null) return set ? set.size : 0;
    let total = 0;
    for (const set of this._map.values()) total += set.size;
    return total;
  }

  clear() {
    this._map.clear();
    return this;
  }

  /** 清空并拒绝后续订阅：dispose 后不再接新监听 */
  dispose() {
    this.clear();
    this._closed = true;
  }
}

export function createEmitter() {
  return new Emitter();
}