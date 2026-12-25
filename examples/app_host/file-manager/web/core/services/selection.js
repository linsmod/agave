/*!
 * selection.js · L1 服务：选中集合
 * ------------------------------------------------------------------
 * 为什么是服务而不是控件内部状态：Tabs / Segmented / TreeView / ListView /
 * AssetGrid 都要"选中"，而选中经常要跨面板（左边选样本、右边跟着换属性表）。
 * 让每个控件各存一份，跨面板同步就只能靠回调地狱。
 *
 * range 选中需要一个"可见顺序"：TreeView 的展开态、AssetGrid 的换行都会改变
 * 视觉顺序，所以顺序由使用方通过 order / setOrder 提供（可以是数组或函数）。
 * 没有顺序表时 range 退化为 additive —— 宁可按追加处理，也不静默算错区间。
 */

/**
 * @param {{multi?:boolean, initial?:Array, order?:Array|(()=>Array)}} cfg
 */
export function createSelection({ multi = false, initial = null, order = null } = {}) {
  const ids = new Set(Array.isArray(initial) ? initial : []);
  const subs = new Set();

  /** 顺序表：数组或函数；函数每次都重新求值（展开态会变） */
  let orderSrc = order;

  /** 上一次"非区间"选中的 id，区间选中以它为锚点 */
  let anchor = null;

  const snapshot = () => [...ids];

  const orderIds = () => {
    const raw = typeof orderSrc === 'function' ? orderSrc() : orderSrc;
    if (!Array.isArray(raw)) return null;
    return raw;
  };

  /** 区间 [start, id] 在顺序表里的 id 列表；算不出来返回 null */
  function rangeIds(start, id) {
    const list = orderIds();
    if (!list || start == null) return null;
    const a = list.indexOf(start);
    const b = list.indexOf(id);
    if (a < 0 || b < 0) return null;
    const [lo, hi] = a <= b ? [a, b] : [b, a];
    return list.slice(lo, hi + 1);
  }

  function emit(source) {
    const value = snapshot();
    for (const fn of [...subs]) {
      try {
        fn(value, { source, anchor });
      } catch (err) {
        // 订阅方出错不能连带别的订阅方，也不能把状态改到一半
        console.error('[WB] selection 订阅回调出错', err);
      }
    }
  }

  return {
    get ids() { return snapshot(); },
    get anchor() { return anchor; },

    has: (id) => ids.has(id),

    /**
     * @param {*|Array} list
     * @param {{additive?:boolean, range?:boolean, anchor?:*, source?:string}} o
     */
    select(list, {
      additive = false, range = false, anchor: explicitAnchor, source = 'api',
    } = {}) {
      const next = list == null ? [] : (Array.isArray(list) ? list : [list]);
      const target = next.length ? next[next.length - 1] : null;

      if (range && target != null) {
        const start = explicitAnchor !== undefined ? explicitAnchor : anchor;
        if (start != null && start !== target) {
          const span = rangeIds(start, target);
          if (span && span.length) {
            if (!multi) {
              ids.clear();
              ids.add(target);
            } else {
              if (!additive) ids.clear();
              for (const id of span) ids.add(id);
            }
            // 锚点不跟着挪：连续 Shift 点选要始终从同一个起点扩展
            if (explicitAnchor !== undefined) anchor = explicitAnchor;
            else if (anchor == null) anchor = start;
            emit(source);
            return snapshot();
          }
        }
        if (explicitAnchor !== undefined) anchor = explicitAnchor;
        // 没有顺序表 / 没有锚点：无法算区间。宁可按旧口径当 additive，
        // 也不要静默清空用户已选中的内容。
        additive = true;
      }

      if (!multi) {
        ids.clear();
        if (next.length) ids.add(target);
      } else if (additive) {
        for (const id of next) ids.add(id);
      } else {
        ids.clear();
        for (const id of next) ids.add(id);
      }

      // 非区间选择才移动锚点
      if (!range) anchor = target;
      else if (anchor == null) anchor = target;
      emit(source);
      return snapshot();
    },

    toggle(id, { source = 'api' } = {}) {
      if (!multi) {
        ids.clear();
        ids.add(id);
      } else if (ids.has(id)) {
        ids.delete(id);
      } else {
        ids.add(id);
      }
      anchor = id;
      emit(source);
      return snapshot();
    },

    clear({ source = 'api' } = {}) {
      ids.clear();
      anchor = null;
      emit(source);
      return snapshot();
    },

    /** 设置可见顺序（数组或函数）；TreeView / AssetGrid 在展开或换行后调用 */
    setOrder(next) {
      orderSrc = next;
    },

    subscribe(fn) {
      subs.add(fn);
      return () => subs.delete(fn);
    },

    dispose() {
      ids.clear();
      subs.clear();
      anchor = null;
    },
  };
}
