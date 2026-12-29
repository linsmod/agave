/*!
 * persist.js · L1 服务：布局状态记忆（M0 接口版）
 * ------------------------------------------------------------------
 * 记住的东西都是"刷新后还该在"的界面状态：分栏比例、面板折叠、明度、列宽。
 * 三条设计取舍：
 * · 每条 key 带 version，版本变了直接回落到默认值，不做迁移（迁移是业务的事）。
 * · sanitize 只负责把非法值钳回合法范围，**不整份丢弃** —— 整份丢弃会让用户
 *   因为一个坏字段丢掉全部布局。
 * · 写入防抖，拖分栏时不会把 localStorage 写成几百次。
 */

/**
 * @param {{storage?:Storage, prefix?:string, debounce?:number}} cfg
 */
export function createPersist({ storage = null, prefix = 'wb:', debounce = 120 } = {}) {
  const defs = new Map();
  const timers = new Map();
  const memory = new Map();     // storage 不可用（隐私模式/沙箱）时的兜底

  const store = () => {
    if (storage) return storage;
    try {
      return globalThis.localStorage || null;
    } catch {
      return null;
    }
  };

  function rawGet(key) {
    const s = store();
    if (!s) return memory.has(key) ? memory.get(key) : null;
    try {
      return s.getItem(prefix + key);
    } catch {
      return memory.has(key) ? memory.get(key) : null;
    }
  }

  function rawSet(key, text) {
    const s = store();
    if (!s) {
      memory.set(key, text);
      return;
    }
    try {
      s.setItem(prefix + key, text);
    } catch {
      memory.set(key, text);
    }
  }

  function read(key, entry) {
    const text = rawGet(key);
    if (text == null) return entry.def;
    try {
      const box = JSON.parse(text);
      if (!box || typeof box !== 'object') return entry.def;
      if (box.v !== entry.version) return entry.def;
      return entry.sanitize ? entry.sanitize(box.value, entry.def) : box.value;
    } catch {
      return entry.def;
    }
  }

  function flush(key) {
    const entry = defs.get(key);
    if (!entry) return;
    const timer = timers.get(key);
    if (timer) {
      clearTimeout(timer);
      timers.delete(key);
    }
    if (!entry.pending) return;
    rawSet(key, JSON.stringify({ v: entry.version, value: entry.pending }));
    entry.pending = null;
  }

  function define(key, cfg = {}) {
    const entry = {
      version: cfg.version == null ? 1 : cfg.version,
      def: cfg.def === undefined ? null : cfg.def,
      sanitize: typeof cfg.sanitize === 'function' ? cfg.sanitize : null,
      debounce: cfg.debounce == null ? debounce : cfg.debounce,
      pending: null,
    };
    defs.set(key, entry);
    return {
      get: () => read(key, entry),
      set(value) {
        entry.pending = value;
        const old = timers.get(key);
        if (old) clearTimeout(old);
        if (entry.debounce <= 0) {
          flush(key);
          return;
        }
        timers.set(key, setTimeout(() => flush(key), entry.debounce));
      },
      reset() {
        entry.pending = null;
        const old = timers.get(key);
        if (old) clearTimeout(old);
        timers.delete(key);
        const s = store();
        if (s) {
          try { s.removeItem(prefix + key); } catch { /* 忽略 */ }
        }
        memory.delete(key);
      },
    };
  }

  return {
    define,
    get: (key) => {
      const entry = defs.get(key);
      return entry ? read(key, entry) : null;
    },
    set: (key, value) => {
      const entry = defs.get(key);
      if (entry) entry.pending = value;
      rawSet(key, JSON.stringify({ v: entry ? entry.version : 1, value }));
    },
    flush,
    flushAll: () => { for (const key of defs.keys()) flush(key); },
    dispose() {
      for (const timer of timers.values()) clearTimeout(timer);
      timers.clear();
      defs.clear();
      memory.clear();
    },
  };
}
