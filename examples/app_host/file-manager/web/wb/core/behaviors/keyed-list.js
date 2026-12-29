/*!
 * keyed-list.js · L2 能力：带结构签名的就地更新列表
 * ------------------------------------------------------------------
 * 消费者（≥2）：PropertyGrid（M2）、ListView、TreeView。三者的共同问题是
 * "同一批数据反复刷新"，而每次重建 DOM 会丢焦点、丢选区、丢滚动位置。
 *
 * 两条更新策略：
 * · 结构签名（signature）没变 → 只调 patchRow 改文本/属性，DOM 不动；
 * · 结构签名变了（行类型从数值换成下拉）→ 只换这一行，其余行不动。
 *
 * 容器请用"只装行"的专用节点：本能力按尾对齐做排序，会 append / insertBefore。
 */

export class KeyedList {
  constructor({ container, key = 'id', renderRow, patchRow = null, signature = null } = {}) {
    if (!container) throw new TypeError('[WB] KeyedList 需要 container');
    if (typeof renderRow !== 'function') throw new TypeError('[WB] KeyedList 需要 renderRow');

    this.container = container;
    this._key = key;
    this._render = renderRow;
    this._patch = patchRow;
    this._sig = typeof signature === 'function' ? signature : null;
    this._map = new Map();
    this._disposed = false;
  }

  _keyOf(item) {
    if (typeof this._key === 'function') return this._key(item);
    if (item && typeof item === 'object' && this._key in item) return item[this._key];
    return item;
  }

  _sigOf(item) {
    return this._sig ? String(this._sig(item)) : '';
  }

  get size() { return this._map.size; }

  get(key) {
    const rec = this._map.get(key);
    return rec ? rec.el : null;
  }

  rows() { return [...this._map.values()].map((rec) => rec.el); }

  /**
   * @param {Array} items
   * @returns {{created:number,patched:number,rebuilt:number,removed:number,moved:number}}
   */
  update(items) {
    const stats = { created: 0, patched: 0, rebuilt: 0, removed: 0, moved: 0 };
    if (this._disposed) return stats;

    const list = Array.isArray(items) ? items : [];
    const order = [];
    const seen = new Set();

    for (const item of list) {
      const k = this._keyOf(item);
      if (k == null || seen.has(k)) continue;
      seen.add(k);
      order.push(k);

      const sig = this._sigOf(item);
      const rec = this._map.get(k);

      if (!rec) {
        const el = this._render(item, k);
        if (!el) continue;
        this._map.set(k, { el, item, sig });
        stats.created += 1;
      } else if (rec.sig !== sig) {
        const el = this._render(item, k);
        if (el && el !== rec.el) {
          if (rec.el.parentNode) rec.el.parentNode.replaceChild(el, rec.el);
          rec.el = el;
        }
        rec.item = item;
        rec.sig = sig;
        stats.rebuilt += 1;
      } else {
        if (this._patch) this._patch(rec.el, item, rec.item);
        rec.item = item;
        stats.patched += 1;
      }
    }

    for (const [k, rec] of [...this._map]) {
      if (seen.has(k)) continue;
      if (rec.el.parentNode) rec.el.remove();
      this._map.delete(k);
      stats.removed += 1;
    }

    // 排序：从尾往前放。已经在位的节点不碰，MutationObserver 就看不到无谓变更。
    let cursor = null;
    for (let i = order.length - 1; i >= 0; i -= 1) {
      const rec = this._map.get(order[i]);
      if (!rec) continue;
      const el = rec.el;
      if (cursor) {
        if (el.nextElementSibling !== cursor) {
          this.container.insertBefore(el, cursor);
          stats.moved += 1;
        }
      } else if (this.container.lastElementChild !== el) {
        this.container.appendChild(el);
        stats.moved += 1;
      }
      cursor = el;
    }

    return stats;
  }

  dispose() {
    this._disposed = true;
    for (const rec of this._map.values()) {
      if (rec.el.parentNode) rec.el.remove();
    }
    this._map.clear();
  }
}

/** 挂到控件上：dispose() 时自动清空（行节点可能由调用方托管） */
export function attach(ctl, opts) {
  const kl = new KeyedList(opts);
  if (ctl && ctl._ac) {
    ctl._ac.signal.addEventListener('abort', () => kl.dispose(), { once: true });
  }
  return kl;
}
