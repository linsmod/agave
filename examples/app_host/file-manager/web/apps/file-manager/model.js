/*!
 * model.js · 虚拟文件系统模型
 * ------------------------------------------------------------------
 * 无 DOM、无控件、无服务依赖：可以直接在 Node 里跑，也可以被自检单独实例化。
 *
 * 三条实现选择：
 * 1. 读 API 同步、写 API 异步（Promise 解析 `{ ok, ... }`）。latency = 0 时只多一层
 *    微任务，不做真实等待，`?fast=1` 的自检因此可以是确定性的。
 * 2. 每次成功变更都整树深拷贝后再落盘。种子规模只有 45 个节点，深拷贝比"记录增量
 *    再回滚"更不容易出现半改状态；撤销/重做也直接复用整树快照。
 * 3. 持久化优先用注入的 store（Studio 的 createPersist）；没有 store 时用注入的
 *    storage 走一个最小的同版本信封实现，保证模型本身不 import services。
 */

import { createSeed, SEED_BASE_TIME } from './seed.js';

const NAME_MAX = 64;
const MAX_HISTORY = 30;
const FORBIDDEN_CHARS = /[/\\:*?"<>|]/;

function fail(code, message) {
  return { ok: false, code, message };
}

const cloneTree = (tree) => JSON.parse(JSON.stringify(tree));

/**
 * 名称校验。siblingNames 可以是一组字符串，也可以是节点对象（带 id 时用 selfId
 * 把自己排除在重名检查之外 —— 重命名时同级里当然有它自己）。
 * @returns {{ok:true,name:string}|{ok:false,code:string,message:string}}
 */
export function validateName(name, siblingNames = [], selfId = null) {
  const raw = name == null ? '' : String(name);
  const trimmed = raw.trim();

  if (!trimmed) return fail('INVALID_NAME', '名称不能为空');
  if (trimmed.length > NAME_MAX) {
    return fail('INVALID_NAME', `名称不能超过 ${NAME_MAX} 个字符`);
  }
  if (trimmed === '.' || trimmed === '..') {
    return fail('INVALID_NAME', '名称不能是 . 或 ..');
  }
  if (FORBIDDEN_CHARS.test(trimmed)) {
    return fail('INVALID_NAME', '名称不能包含 / \\ : * ? " < > |');
  }

  const target = trimmed.toLowerCase();
  for (const item of Array.isArray(siblingNames) ? siblingNames : []) {
    const nameOf = item && typeof item === 'object' ? item.name : item;
    const idOf = item && typeof item === 'object' ? item.id : undefined;
    if (selfId != null && idOf != null && String(idOf) === String(selfId)) continue;
    if (nameOf == null) continue;
    if (String(nameOf).trim().toLowerCase() === target) {
      return fail('CONFLICT', '同级已存在同名项目');
    }
  }

  return { ok: true, name: trimmed };
}

/** 文件夹大小 = 递归求和；文件就是 size。供列表排序与详情共用 */
export function nodeSize(node) {
  if (!node || node.kind !== 'folder') return Math.max(0, Number(node && node.size) || 0);
  let total = 0;
  for (const child of node.children || []) total += nodeSize(child);
  return total;
}

export class FileModel {
  /**
   * @param {{
   *   store?: { define(key:string, cfg:object):{get:Function,set:Function} },
   *   storage?: Storage,
   *   seed?: object,
   *   now?: () => number,
   *   latency?: number,
   *   prefix?: string,
   * }} opts
   */
  constructor({
    store = null,
    storage = null,
    seed = null,
    now = null,
    latency = 0,
    prefix = 'wb-fm:',
  } = {}) {
    this._now = typeof now === 'function' ? now : () => Date.now();
    this._latency = Math.max(0, Number(latency) || 0);
    this._seq = 0;
    this._tmpSeq = 0;
    this._subs = new Set();
    this._undo = [];
    this._redo = [];
    this._timers = new Map();
    this._disposed = false;

    this._seedTree = seed ? cloneTree(seed) : createSeed();
    this._seedTree.id = 'root';
    this._seedTree.name = '';
    this._seedTree.kind = 'folder';
    if (!Array.isArray(this._seedTree.children)) this._seedTree.children = [];

    this._facade = store && typeof store.define === 'function'
      ? store
      : this._memoryFacade(storage, prefix);

    this._fs = this._facade.define('fs', {
      version: 1,
      def: cloneTree(this._seedTree),
      sanitize: (saved, def) => this._sanitize(saved, def),
    });

    const loaded = this._fs.get();
    this._tree = cloneTree(loaded && typeof loaded === 'object' ? loaded : this._seedTree);
    this._tree.id = 'root';
    this._tree.name = '';
    this._tree.kind = 'folder';
    if (!Array.isArray(this._tree.children) || this._tree.children.length === 0) {
      this._tree = cloneTree(this._seedTree);
    }
    this._reindex();
  }

  /* ── 无 store 时的最小持久化信封（同 version/sanitize 口径） ───── */

  _memoryFacade(storage, prefix) {
    const memory = new Map();
    const readRaw = (key) => {
      try {
        if (storage) return storage.getItem(prefix + key);
        return memory.has(prefix + key) ? memory.get(prefix + key) : null;
      } catch {
        return memory.has(prefix + key) ? memory.get(prefix + key) : null;
      }
    };
    const writeRaw = (key, text) => {
      try {
        if (storage) storage.setItem(prefix + key, text);
        else memory.set(prefix + key, text);
      } catch {
        memory.set(prefix + key, text);
      }
    };
    return {
      define(key, cfg = {}) {
        const version = cfg.version == null ? 1 : cfg.version;
        const def = cfg.def;
        const sanitize = typeof cfg.sanitize === 'function' ? cfg.sanitize : null;
        return {
          get() {
            const text = readRaw(key);
            if (text == null) return def;
            try {
              const box = JSON.parse(text);
              if (!box || typeof box !== 'object' || box.v !== version) return def;
              return sanitize ? sanitize(box.value, def) : box.value;
            } catch {
              return def;
            }
          },
          set(value) {
            writeRaw(key, JSON.stringify({ v: version, value }));
          },
          reset() {
            try {
              if (storage) storage.removeItem(prefix + key);
              else memory.delete(prefix + key);
            } catch { /* 隐私模式：忽略 */ }
          },
        };
      },
    };
  }

  /* ── 索引 ─────────────────────────────────────────────────── */

  _reindex() {
    this._byId = new Map();
    this._parent = new Map();
    const walk = (node, parent) => {
      this._byId.set(node.id, node);
      this._parent.set(node.id, parent);
      if (node.kind !== 'folder') return;
      for (const child of node.children) walk(child, node);
    };
    walk(this._tree, null);
  }

  _findIn(tree, id) {
    if (!tree) return null;
    if (tree.id === id) return tree;
    for (const child of tree.children || []) {
      const hit = this._findIn(child, id);
      if (hit) return hit;
    }
    return null;
  }

  _newId(tree) {
    let id;
    do {
      this._seq += 1;
      id = `n${this._seq}`;
    } while (tree && this._findIn(tree, id));
    return id;
  }

  /* ── 读 ───────────────────────────────────────────────────── */

  get rootId() { return 'root'; }

  node(id) {
    return this._byId.get(id) || null;
  }

  children(id) {
    const node = this._byId.get(id);
    return node && node.kind === 'folder' ? node.children.slice() : [];
  }

  parentOf(id) {
    return this._parent.get(id) || null;
  }

  path(id) {
    const node = this._byId.get(id);
    if (!node || id === 'root') return [];
    const out = [];
    let cur = node;
    while (cur && cur.id !== 'root') {
      out.push({ id: cur.id, name: cur.name });
      cur = this._parent.get(cur.id);
    }
    return out.reverse();
  }

  pathText(id) {
    return this.path(id).map((p) => p.name).join(' / ');
  }

  allNodes() {
    return [...this._byId.values()];
  }

  sizeOf(id) {
    const node = this._byId.get(id);
    return node ? nodeSize(node) : 0;
  }

  stats(folderId) {
    const out = { folders: 0, files: 0, bytes: 0 };
    const start = this._byId.get(folderId);
    if (!start || start.kind !== 'folder') return out;
    const walk = (node) => {
      for (const child of node.children) {
        if (child.kind === 'folder') {
          out.folders += 1;
          walk(child);
        } else {
          out.files += 1;
          out.bytes += Math.max(0, Number(child.size) || 0);
        }
      }
    };
    walk(start);
    return out;
  }

  _rowSize(row) {
    if (!row) return 0;
    if (row.kind === 'folder') {
      const live = this._byId.get(row.id);
      return live ? nodeSize(live) : Math.max(0, Number(row.size) || 0);
    }
    return Math.max(0, Number(row.size) || 0);
  }

  /**
   * 文件夹优先，再按 sortKey 排序；同名用 id 收尾，保证排序稳定。
   * @returns {Array} 新数组，不改入参
   */
  sortItems(items, { sortKey = 'name', sortDir = 'asc' } = {}) {
    const list = Array.isArray(items) ? items.slice() : [];
    const dir = sortDir === 'desc' ? -1 : 1;
    const cmpName = (a, b) => String(a.name).localeCompare(String(b.name), 'zh-Hans-CN');
    list.sort((a, b) => {
      const fa = a.kind === 'folder' ? 0 : 1;
      const fb = b.kind === 'folder' ? 0 : 1;
      if (fa !== fb) return fa - fb;

      let v = 0;
      if (sortKey === 'size') v = this._rowSize(a) - this._rowSize(b);
      else if (sortKey === 'mtime') v = (Number(a.mtime) || 0) - (Number(b.mtime) || 0);
      else if (sortKey === 'kind') v = String(a.kind).localeCompare(String(b.kind)) || cmpName(a, b);
      else v = cmpName(a, b);

      if (v) return v * dir;
      const tie = cmpName(a, b);
      if (tie) return tie * dir;
      return String(a.id).localeCompare(String(b.id));
    });
    return list;
  }

  list(folderId, { sortKey = 'name', sortDir = 'asc', query = '', recursive = true } = {}) {
    const node = this._byId.get(folderId);
    if (!node || node.kind !== 'folder') return [];
    const q = query == null ? '' : String(query).trim();
    if (q) return this.sortItems(this.search(folderId, q, { recursive }), { sortKey, sortDir });
    return this.sortItems(node.children.map((child) => child), { sortKey, sortDir });
  }

  /**
   * 扁平搜索结果。pathText 是"所在位置"（父目录路径），列表搜索的第二行直接用它。
   */
  search(folderId, query, { recursive = true } = {}) {
    const start = this._byId.get(folderId);
    const q = query == null ? '' : String(query).trim().toLowerCase();
    if (!start || start.kind !== 'folder' || !q) return [];

    const out = [];
    const visit = (node, parent) => {
      for (const child of node.children) {
        if (String(child.name).toLowerCase().includes(q)) {
          out.push({
            id: child.id,
            name: child.name,
            kind: child.kind,
            size: this._rowSize(child),
            mtime: child.mtime,
            pathText: parent ? this.pathText(parent.id) : '',
          });
        }
        if (recursive && child.kind === 'folder') visit(child, child);
      }
    };
    visit(start, start);
    return out;
  }

  /* ── 写：公共入口都走这里 ─────────────────────────────────── */

  _run(fn) {
    if (this._disposed) return Promise.resolve(fail('DISPOSED', '模型已释放'));
    const task = () => {
      if (this._disposed) return fail('DISPOSED', '模型已释放');
      return fn();
    };
    if (this._latency <= 0) return Promise.resolve().then(task);

    return new Promise((resolve) => {
      const timer = setTimeout(() => {
        this._timers.delete(timer);
        resolve(task());
      }, this._latency);
      this._timers.set(timer, resolve);
    });
  }

  _persist() {
    this._fs.set(cloneTree(this._tree));
  }

  _notify(event) {
    for (const fn of [...this._subs]) {
      try {
        fn(event);
      } catch (err) {
        // 单个订阅方出错不能影响模型状态与其它订阅方
        console.error('[FM] model 订阅回调出错', err);
      }
    }
  }

  _commit(next, label, type) {
    const before = this._tree;
    this._tree = next;
    this._reindex();
    this._undo.push({ tree: before, label });
    if (this._undo.length > MAX_HISTORY) this._undo.shift();
    this._redo.length = 0;
    this._persist();
    this._notify({ type, label });
    return { ok: true, label };
  }

  _validateInFolder(parent, name, selfId = null) {
    return validateName(name, parent.children, selfId);
  }

  _defaultSize(name) {
    let sum = 0;
    for (const ch of String(name)) sum = (sum * 31 + ch.charCodeAt(0)) % 100000;
    return (sum % 900 + 100) * 128;
  }

  /* ── 写：具体操作 ─────────────────────────────────────────── */

  createFolder(parentId, name) {
    return this._run(() => {
      const parent = this._byId.get(parentId);
      if (!parent) return fail('NOT_FOUND', '目标文件夹不存在');
      if (parent.kind !== 'folder') return fail('NOT_A_FOLDER', '目标不是文件夹');

      const checked = this._validateInFolder(parent, name);
      if (!checked.ok) return checked;

      const next = cloneTree(this._tree);
      const target = this._findIn(next, parentId);
      const node = {
        id: this._newId(next),
        name: checked.name,
        kind: 'folder',
        children: [],
        mtime: this._now(),
      };
      target.children.push(node);
      return this._commit(next, `新建文件夹「${checked.name}」`, 'createFolder');
    });
  }

  createFile(parentId, name, { size = null, ext = '' } = {}) {
    return this._run(() => {
      const parent = this._byId.get(parentId);
      if (!parent) return fail('NOT_FOUND', '目标文件夹不存在');
      if (parent.kind !== 'folder') return fail('NOT_A_FOLDER', '目标不是文件夹');

      const checked = this._validateInFolder(parent, name);
      if (!checked.ok) return checked;

      let finalName = checked.name;
      const extension = ext == null ? '' : String(ext).replace(/^\.+/, '').trim();
      if (extension && !/\.[^./\\]+$/.test(finalName)) {
        finalName = `${finalName}.${extension}`;
        if (finalName.length > NAME_MAX) {
          return fail('INVALID_NAME', `名称不能超过 ${NAME_MAX} 个字符`);
        }
        const again = this._validateInFolder(parent, finalName);
        if (!again.ok) return again;
      }

      const bytes = size == null
        ? this._defaultSize(finalName)
        : Math.max(0, Math.round(Number(size) || 0));

      const next = cloneTree(this._tree);
      const target = this._findIn(next, parentId);
      const node = {
        id: this._newId(next),
        name: finalName,
        kind: 'file',
        size: bytes,
        mtime: this._now(),
      };
      target.children.push(node);
      return this._commit(next, `新建文件「${finalName}」`, 'createFile');
    });
  }

  rename(id, name) {
    return this._run(() => {
      const node = this._byId.get(id);
      if (!node) return fail('NOT_FOUND', '项目不存在');
      if (id === 'root') return fail('FORBIDDEN', '根目录不能重命名');
      const parent = this._parent.get(id);
      if (!parent) return fail('FORBIDDEN', '根目录不能重命名');

      const checked = validateName(name, parent.children, id);
      if (!checked.ok) return checked;
      if (checked.name === node.name) return fail('NOOP', '名称未改变');

      const next = cloneTree(this._tree);
      const target = this._findIn(next, id);
      const oldName = target.name;
      target.name = checked.name;
      target.mtime = this._now();
      return this._commit(
        next,
        `重命名「${oldName}」→「${checked.name}」`,
        'rename',
      );
    });
  }

  remove(ids) {
    return this._run(() => {
      const list = [...new Set((Array.isArray(ids) ? ids : [ids]).filter((id) => id != null))];
      if (!list.length) return fail('NOT_FOUND', '没有选中要删除的项目');

      const top = [];
      for (const id of list) {
        const node = this._byId.get(id);
        if (!node) return fail('NOT_FOUND', `项目不存在：${id}`);
        if (id === 'root') return fail('FORBIDDEN', '根目录不能删除');
        if (node.kind === 'folder' && this._parent.get(id) === this._tree) {
          return fail('FORBIDDEN', '顶层文件夹不能删除');
        }
        top.push(node);
      }

      // 同时选父与子时只删父，避免重复遍历已移除的子树
      const chosen = top.filter((node) => !top.some((other) => (
        other !== node && this._isAncestor(other.id, node.id)
      )));

      const removed = chosen.map((node) => ({
        id: node.id,
        name: node.name,
        kind: node.kind,
        parentId: (this._parent.get(node.id) || {}).id || null,
        snapshot: cloneTree(node),
      }));

      const next = cloneTree(this._tree);
      for (const node of chosen) {
        const parent = this._findIn(next, (this._parent.get(node.id) || {}).id);
        if (!parent) continue;
        parent.children = parent.children.filter((child) => child.id !== node.id);
      }

      const label = chosen.length === 1
        ? `删除「${chosen[0].name}」`
        : `删除 ${chosen.length} 项`;
      const result = this._commit(next, label, 'remove');
      return { ...result, removed };
    });
  }

  move(ids, targetId) {
    return this._run(() => {
      const list = [...new Set((Array.isArray(ids) ? ids : [ids]).filter((id) => id != null))];
      if (!list.length) return fail('NOT_FOUND', '没有选中要移动的项目');
      if (targetId === 'root') return fail('FORBIDDEN', '不能移动到根目录');

      const target = this._byId.get(targetId);
      if (!target) return fail('NOT_FOUND', '目标文件夹不存在');
      if (target.kind !== 'folder') return fail('NOT_A_FOLDER', '目标不是文件夹');

      const sources = [];
      let noop = 0;
      for (const id of list) {
        const node = this._byId.get(id);
        if (!node) return fail('NOT_FOUND', `项目不存在：${id}`);
        if (id === 'root') return fail('FORBIDDEN', '根目录不能移动');
        if (id === targetId || this._isAncestor(id, targetId)) {
          return fail('FORBIDDEN', '不能把文件夹放进自己的子孙');
        }
        const parent = this._parent.get(id);
        if (!parent) return fail('FORBIDDEN', '根目录不能移动');
        if (parent.id === targetId) {
          noop += 1;
          continue;
        }
        const conflict = validateName(node.name, target.children);
        if (!conflict.ok) return fail('CONFLICT', `目标文件夹里已有「${node.name}」`);
        sources.push(node);
      }

      if (!sources.length) return fail('NOOP', '项目已在该文件夹中');

      const next = cloneTree(this._tree);
      const nextTarget = this._findIn(next, targetId);
      for (const node of sources) {
        const parent = this._findIn(next, (this._parent.get(node.id) || {}).id);
        const moving = this._findIn(next, node.id);
        if (!parent || !moving) continue;
        parent.children = parent.children.filter((child) => child.id !== node.id);
        moving.mtime = this._now();
        nextTarget.children.push(moving);
      }
      nextTarget.mtime = this._now();

      const label = sources.length === 1
        ? `移动「${sources[0].name}」到「${target.name}」`
        : `移动 ${sources.length} 项到「${target.name}」`;
      return this._commit(next, label, 'move');
    });
  }

  copy(ids, targetId) {
    return this._run(() => {
      const list = [...new Set((Array.isArray(ids) ? ids : [ids]).filter((id) => id != null))];
      if (!list.length) return fail('NOT_FOUND', '没有选中要复制的项目');
      if (targetId === 'root') return fail('FORBIDDEN', '不能复制到根目录');

      const target = this._byId.get(targetId);
      if (!target) return fail('NOT_FOUND', '目标文件夹不存在');
      if (target.kind !== 'folder') return fail('NOT_A_FOLDER', '目标不是文件夹');

      const sources = [];
      for (const id of list) {
        const node = this._byId.get(id);
        if (!node) return fail('NOT_FOUND', `项目不存在：${id}`);
        if (id === 'root') return fail('FORBIDDEN', '根目录不能复制');
        if (this._isAncestor(id, targetId)) {
          return fail('FORBIDDEN', '不能把文件夹复制进自己的子孙');
        }
        const conflict = validateName(node.name, target.children);
        if (!conflict.ok) return fail('CONFLICT', `目标文件夹里已有「${node.name}」`);
        sources.push(node);
      }

      const next = cloneTree(this._tree);
      const nextTarget = this._findIn(next, targetId);
      for (const node of sources) {
        const original = this._findIn(next, node.id);
        const cloned = this._cloneSubtree(original, next);
        nextTarget.children.push(cloned);
      }
      nextTarget.mtime = this._now();

      const label = sources.length === 1
        ? `复制「${sources[0].name}」到「${target.name}」`
        : `复制 ${sources.length} 项到「${target.name}」`;
      return this._commit(next, label, 'copy');
    });
  }

  /** 深拷贝一棵子树，并给每个节点重新分配 id */
  _cloneSubtree(node, treeRoot) {
    const copyNode = (src) => {
      const out = {
        id: this._newId(treeRoot),
        name: src.name,
        kind: src.kind,
        mtime: this._now(),
      };
      if (src.kind === 'folder') out.children = (src.children || []).map(copyNode);
      else out.size = Math.max(0, Number(src.size) || 0);
      return out;
    };
    return copyNode(node);
  }

  _isAncestor(ancestorId, id) {
    let cur = this._byId.get(id);
    while (cur) {
      if (cur.id === ancestorId) return true;
      cur = this._parent.get(cur.id);
    }
    return false;
  }

  /* ── 历史 ─────────────────────────────────────────────────── */

  get canUndo() { return this._undo.length > 0; }
  get canRedo() { return this._redo.length > 0; }
  get historyLabel() {
    return this._undo.length ? this._undo[this._undo.length - 1].label : '';
  }
  get redoLabel() {
    return this._redo.length ? this._redo[this._redo.length - 1].label : '';
  }
  get historyDepth() { return this._undo.length; }

  undo() {
    return this._run(() => {
      if (!this._undo.length) return fail('NOOP', '没有可撤销的操作');
      const entry = this._undo.pop();
      this._redo.push({ tree: this._tree, label: entry.label });
      this._tree = cloneTree(entry.tree);
      this._reindex();
      this._persist();
      this._notify({ type: 'undo', label: entry.label });
      return { ok: true, label: entry.label };
    });
  }

  redo() {
    return this._run(() => {
      if (!this._redo.length) return fail('NOOP', '没有可重做的操作');
      const entry = this._redo.pop();
      this._undo.push({ tree: this._tree, label: entry.label });
      this._tree = cloneTree(entry.tree);
      this._reindex();
      this._persist();
      this._notify({ type: 'redo', label: entry.label });
      return { ok: true, label: entry.label };
    });
  }

  reset() {
    return this._run(() => {
      this._tree = cloneTree(this._seedTree);
      this._reindex();
      this._undo.length = 0;
      this._redo.length = 0;
      this._persist();
      this._notify({ type: 'reset', label: '重置演示数据' });
      return { ok: true, label: '重置演示数据' };
    });
  }

  /* ── 订阅 / 释放 ─────────────────────────────────────────── */

  subscribe(fn) {
    if (typeof fn !== 'function') throw new TypeError('[FM] subscribe(fn)');
    this._subs.add(fn);
    return () => this._subs.delete(fn);
  }

  dispose() {
    this._disposed = true;
    for (const [timer, resolve] of this._timers) {
      clearTimeout(timer);
      resolve(fail('DISPOSED', '模型已释放'));
    }
    this._timers.clear();
    this._subs.clear();
    this._undo.length = 0;
    this._redo.length = 0;
  }

  /* ── 存档清洗：钳回而不是整份丢弃 ─────────────────────────── */

  _cleanName(name, usedNames) {
    let text = typeof name === 'string' ? name.trim() : '';
    if (!text || text === '.' || text === '..' || FORBIDDEN_CHARS.test(text) || text.length > NAME_MAX) {
      text = '未命名';
    }
    let candidate = text;
    let n = 2;
    while (usedNames.has(candidate.toLowerCase())) {
      candidate = `${text} (${n})`;
      n += 1;
    }
    usedNames.add(candidate.toLowerCase());
    return candidate;
  }

  _sanitize(saved, def) {
    const fallback = () => cloneTree(def || this._seedTree);
    if (!saved || typeof saved !== 'object' || Array.isArray(saved)) return fallback();

    const usedIds = new Set(['root']);
    const cleanList = (list) => {
      if (!Array.isArray(list)) return [];
      const usedNames = new Set();
      const out = [];
      for (const raw of list) {
        if (!raw || typeof raw !== 'object' || Array.isArray(raw)) continue;

        if (raw.id != null && usedIds.has(String(raw.id))) continue;   // 重复 id：丢弃后一个
        let id = raw.id == null ? '' : String(raw.id).trim();
        if (!id) {
          do {
            this._tmpSeq += 1;
            id = `s${this._tmpSeq}`;
          } while (usedIds.has(id));
        }
        usedIds.add(id);

        const kind = raw.kind === 'folder' || raw.kind === 'file'
          ? raw.kind
          : (Array.isArray(raw.children) ? 'folder' : 'file');
        const mtime = Number(raw.mtime);
        const node = {
          id,
          name: this._cleanName(raw.name, usedNames),
          kind,
          mtime: Number.isFinite(mtime) ? mtime : SEED_BASE_TIME,
        };

        if (kind === 'folder') {
          node.children = cleanList(raw.children);
        } else {
          const size = Number(raw.size);
          node.size = Number.isFinite(size) && size >= 0 ? Math.round(size) : 0;
        }
        out.push(node);
      }
      return out;
    };

    const root = {
      id: 'root',
      name: '',
      kind: 'folder',
      mtime: SEED_BASE_TIME,
      children: cleanList(saved.children),
    };
    if (!root.children.length) return fallback();
    return root;
  }
}