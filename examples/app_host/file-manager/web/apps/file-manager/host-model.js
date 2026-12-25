/*!
 * host-model.js · app_host 本地文件系统模型
 * ------------------------------------------------------------------
 * 给 WBKit file-manager 的 FileModel 接口做一层本地文件系统实现：
 * - 读 API 保持同步（页面渲染热路径），数据来自按目录懒加载的内存缓存；
 * - 写 API 返回 Promise，落到 preload 注入的 window.hostFs 异步桥；
 * - 节点 id 只在本次会话内稳定，真实路径永远通过 id 映射，不直接拼进页面；
 * - 所有 host 调用只带“根目录内的相对路径”（root 为空串），越界检查在宿主侧。
 *
 * 与 FileModel 的差异：
 * - 没有撤销/重做历史（真实磁盘操作不做整树快照）；
 * - 目录大小只统计已加载的子项，未加载目录按 0 处理；
 * - 搜索只覆盖已加载的目录树。
 */

import { validateName } from './model.js';

const MAX_SCAN_DEPTH = 2;
const MAX_SCAN_DIRS = 60;
const SCAN_NOTIFY_MS = 250;

function fail(code, message) {
  return { ok: false, code, message };
}

function joinRel(dir, name) {
  return dir ? `${dir}/${name}` : name;
}

function parentRel(rel) {
  const i = rel.lastIndexOf('/');
  return i < 0 ? '' : rel.slice(0, i);
}

function baseName(rel) {
  const i = rel.lastIndexOf('/');
  return i < 0 ? rel : rel.slice(i + 1);
}

function normalizeRel(rel) {
  let s = rel == null ? '' : String(rel);
  s = s.replace(/\\/g, '/');
  if (s === '.' || s === '/') return '';
  while (s.startsWith('/')) s = s.slice(1);
  if (!s || s.split('/').some((p) => p === '..' || p === '.' || p === '')) return null;
  return s;
}

/** 文件夹大小 = 已加载子树求和；文件就是 size。 */
function nodeSize(node) {
  if (!node || node.kind !== 'folder') return Math.max(0, Number(node && node.size) || 0);
  let total = 0;
  for (const child of node.children || []) total += nodeSize(child);
  return total;
}

export class HostFileModel {
  constructor(host, { rootName = '', entries = [] } = {}) {
    this._host = host;
    this._seq = 0;
    this._subs = new Set();
    this._byId = new Map();
    this._parent = new Map();
    this._idToRel = new Map();
    this._relToId = new Map();
    this._loading = new Map();
    this._disposed = false;
    this._scanning = false;

    this._tree = {
      id: 'root',
      name: rootName || '根目录',
      kind: 'folder',
      children: [],
      mtime: Date.now(),
      _rel: '',
      _loaded: true,
    };
    this._byId.set('root', this._tree);
    this._idToRel.set('root', '');
    this._relToId.set('', 'root');
    this._applyEntries('root', entries || []);
  }

  static async create(host) {
    const res = await host.init();
    if (!res || !res.ok) {
      throw new Error((res && res.message) || '无法读取本地根目录');
    }
    const model = new HostFileModel(host, {
      rootName: res.rootName || '',
      entries: res.entries || [],
    });
    model.startBackgroundScan();
    return model;
  }

  get rootId() { return 'root'; }
  get canUndo() { return false; }
  get canRedo() { return false; }
  get historyLabel() { return ''; }
  get redoLabel() { return ''; }
  get historyDepth() { return 0; }

  /* ── 缓存维护 ─────────────────────────────────────────────── */

  _idForRel(rel) {
    let id = this._relToId.get(rel);
    if (!id) {
      this._seq += 1;
      id = `h${this._seq}`;
      this._relToId.set(rel, id);
      this._idToRel.set(id, rel);
    }
    return id;
  }

  _applyEntries(parentId, entries) {
    const parent = this._byId.get(parentId);
    if (!parent || parent.kind !== 'folder') return;
    const parentPath = this._idToRel.get(parentId) || '';
    const children = [];
    const seen = new Set();

    for (const raw of entries || []) {
      if (!raw || raw.kind !== 'folder' && raw.kind !== 'file') continue;
      const name = raw.name == null ? '' : String(raw.name);
      if (!name) continue;
      const rel = normalizeRel(raw.rel != null ? raw.rel : joinRel(parentPath, name));
      if (rel == null || !rel) continue;
      if (!seen.has(rel)) seen.add(rel);

      const id = this._idForRel(rel);
      let node = this._byId.get(id);
      const kind = raw.kind;

      if (!node) {
        node = {
          id,
          name,
          kind,
          mtime: Number(raw.mtime) || 0,
          _rel: rel,
          _loaded: kind !== 'folder',
          children: kind === 'folder' ? [] : undefined,
        };
        if (kind !== 'folder') node.size = Math.max(0, Number(raw.size) || 0);
        this._byId.set(id, node);
      } else {
        node.name = name;
        node.kind = kind;
        node.mtime = Number(raw.mtime) || 0;
        node._rel = rel;
        if (kind === 'folder') {
          if (!Array.isArray(node.children)) {
            node.children = [];
            node._loaded = false;
            delete node.size;
          }
        } else {
          node.size = Math.max(0, Number(raw.size) || 0);
          delete node.children;
          node._loaded = true;
        }
      }
      this._parent.set(id, parent);
      children.push(node);
    }

    for (const old of parent.children || []) {
      if (!seen.has(old._rel) && old.id !== parentId) this._dropSubtree(old.id);
    }
    parent.children = children;
    parent._loaded = true;
  }

  _dropSubtree(id) {
    const node = this._byId.get(id);
    if (!node || id === 'root') return;
    if (Array.isArray(node.children)) {
      for (const child of node.children.slice()) this._dropSubtree(child.id);
    }
    const rel = this._idToRel.get(id);
    if (rel != null && this._relToId.get(rel) === id) this._relToId.delete(rel);
    this._idToRel.delete(id);
    this._parent.delete(id);
    this._byId.delete(id);
  }

  /** 节点改名/移动后，整棵已缓存子树的相对路径一起重定位，id 保持不变。 */
  _rebaseNode(id, oldRel, newRel) {
    if (oldRel === newRel) return;
    const prefix = oldRel + '/';
    const ids = [];
    for (const [nodeId, rel] of this._idToRel) {
      if (rel === oldRel || rel.startsWith(prefix)) ids.push([nodeId, rel]);
    }
    for (const [nodeId, rel] of ids) {
      if (this._relToId.get(rel) === nodeId) this._relToId.delete(rel);
    }
    for (const [nodeId, rel] of ids) {
      const next = rel === oldRel ? newRel : newRel + rel.slice(oldRel.length);
      this._idToRel.set(nodeId, next);
      this._relToId.set(next, nodeId);
      const node = this._byId.get(nodeId);
      if (node) node._rel = next;
    }
  }

  _notify(event) {
    for (const fn of [...this._subs]) {
      try {
        fn(event);
      } catch (err) {
        console.error('[FM-host] model 订阅回调出错', err);
      }
    }
  }

  _call(op, args) {
    if (this._disposed) return Promise.resolve(fail('DISPOSED', '模型已释放'));
    return Promise.resolve().then(() => this._host[op].apply(this._host, args)).then(
      (res) => (res && typeof res === 'object') ? res : fail('IO_ERROR', '宿主返回异常'),
      (err) => fail('IO_ERROR', (err && err.message) || String(err)),
    );
  }

  /* ── 懒加载 / 后台预扫 ───────────────────────────────────── */

  isLoaded(id) {
    const node = this._byId.get(id);
    return !!node && (node.kind !== 'folder' || node._loaded === true);
  }

  loadFolder(id, { force = false, silent = false } = {}) {
    const node = this._byId.get(id);
    if (!node || node.kind !== 'folder' || this._disposed) return Promise.resolve(false);
    if (!force && node._loaded) return Promise.resolve(true);
    if (!force && this._loading.has(id)) return this._loading.get(id);

    const rel = this._idToRel.get(id) || '';
    const p = this._call('list', [rel]).then((res) => {
      if (this._disposed) return false;
      if (!res || !res.ok) {
        node._loadError = (res && res.message) || '读取目录失败';
        node._loaded = true;
        node.children = [];
        if (!silent) this._notify({ type: 'error', label: node._loadError });
        return false;
      }
      node._loadError = null;
      this._applyEntries(id, res.entries || []);
      if (!silent) this._notify({ type: 'load', label: `已加载「${node.name}」` });
      return true;
    }).then((ok) => {
      this._loading.delete(id);
      return ok;
    }, (err) => {
      this._loading.delete(id);
      node._loadError = (err && err.message) || '读取目录失败';
      node._loaded = true;
      node.children = [];
      if (!silent) this._notify({ type: 'error', label: node._loadError });
      return false;
    });
    this._loading.set(id, p);
    return p;
  }

  startBackgroundScan() {
    if (this._scanning || this._disposed) return;
    this._scanning = true;
    const queue = [];
    for (const child of this._tree.children || []) {
      if (child.kind === 'folder') queue.push({ id: child.id, depth: 1 });
    }
    let scanned = 0;
    let lastNotify = 0;

    const step = () => {
      if (this._disposed || !queue.length || scanned >= MAX_SCAN_DIRS) {
        this._scanning = false;
        if (!this._disposed) this._notify({ type: 'scan', label: '目录扫描完成' });
        return;
      }
      const item = queue.shift();
      const node = this._byId.get(item.id);
      if (!node || node.kind !== 'folder') return step();
      const run = node._loaded ? Promise.resolve(true) : this.loadFolder(item.id, { silent: true });
      run.then((ok) => {
        if (this._disposed) return;
        if (ok) {
          scanned += 1;
          if (item.depth < MAX_SCAN_DEPTH) {
            for (const child of node.children || []) {
              if (child.kind === 'folder') queue.push({ id: child.id, depth: item.depth + 1 });
            }
          }
          const now = Date.now();
          if (now - lastNotify >= SCAN_NOTIFY_MS) {
            lastNotify = now;
            this._notify({ type: 'scan', label: '正在扫描目录' });
          }
        }
        setTimeout(step, 0);
      });
    };
    step();
  }

  /* ── 读 API（同步，全部走缓存） ───────────────────────────── */

  node(id) {
    return this._byId.get(id) || null;
  }

  children(id) {
    const node = this._byId.get(id);
    return node && node.kind === 'folder' ? (node.children || []).slice() : [];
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
      for (const child of node.children || []) {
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

  search(folderId, query, { recursive = true } = {}) {
    const start = this._byId.get(folderId);
    const q = query == null ? '' : String(query).trim().toLowerCase();
    if (!start || start.kind !== 'folder' || !q) return [];

    const out = [];
    const visit = (node, parent) => {
      for (const child of node.children || []) {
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
        if (recursive && child.kind === 'folder' && child._loaded) visit(child, child);
      }
    };
    visit(start, start);
    return out;
  }

  list(folderId, { sortKey = 'name', sortDir = 'asc', query = '', recursive = true } = {}) {
    const node = this._byId.get(folderId);
    if (!node || node.kind !== 'folder') return [];
    const q = query == null ? '' : String(query).trim();
    if (q) return this.sortItems(this.search(folderId, q, { recursive }), { sortKey, sortDir });
    return this.sortItems((node.children || []).map((child) => child), { sortKey, sortDir });
  }

  /* ── 写 API（异步，落到 hostFs） ──────────────────────────── */

  _run(fn) {
    if (this._disposed) return Promise.resolve(fail('DISPOSED', '模型已释放'));
    return Promise.resolve().then(() => {
      if (this._disposed) return fail('DISPOSED', '模型已释放');
      return fn();
    });
  }

  _validateInFolder(parent, name, selfId = null) {
    return validateName(name, parent.children || [], selfId);
  }

  _isAncestor(ancestorId, id) {
    let cur = this._byId.get(id);
    while (cur) {
      if (cur.id === ancestorId) return true;
      cur = this._parent.get(cur.id);
    }
    return false;
  }

  createFolder(parentId, name) {
    return this._run(async () => {
      const parent = this._byId.get(parentId);
      if (!parent) return fail('NOT_FOUND', '目标文件夹不存在');
      if (parent.kind !== 'folder') return fail('NOT_A_FOLDER', '目标不是文件夹');
      const checked = this._validateInFolder(parent, name);
      if (!checked.ok) return checked;

      const rel = this._idToRel.get(parentId) || '';
      const res = await this._call('mkdir', [rel, checked.name]);
      if (!res.ok) return res;
      await this.loadFolder(parentId, { force: true, silent: true });
      this._notify({ type: 'createFolder', label: `新建文件夹「${checked.name}」` });
      return { ok: true, label: `新建文件夹「${checked.name}」` };
    });
  }

  createFile(parentId, name, { size = null, ext = '' } = {}) {
    return this._run(async () => {
      const parent = this._byId.get(parentId);
      if (!parent) return fail('NOT_FOUND', '目标文件夹不存在');
      if (parent.kind !== 'folder') return fail('NOT_A_FOLDER', '目标不是文件夹');
      const checked = this._validateInFolder(parent, name);
      if (!checked.ok) return checked;

      let finalName = checked.name;
      const extension = ext == null ? '' : String(ext).replace(/^\.+/, '').trim();
      if (extension && !/\.[^./\\]+$/.test(finalName)) {
        finalName = `${finalName}.${extension}`;
        const again = this._validateInFolder(parent, finalName);
        if (!again.ok) return again;
      }

      const rel = this._idToRel.get(parentId) || '';
      const res = await this._call('createFile', [rel, finalName]);
      if (!res.ok) return res;
      await this.loadFolder(parentId, { force: true, silent: true });
      this._notify({ type: 'createFile', label: `新建文件「${finalName}」` });
      return { ok: true, label: `新建文件「${finalName}」` };
    });
  }

  rename(id, name) {
    return this._run(async () => {
      const node = this._byId.get(id);
      if (!node) return fail('NOT_FOUND', '项目不存在');
      if (id === 'root') return fail('FORBIDDEN', '根目录不能重命名');
      const parent = this._parent.get(id);
      if (!parent) return fail('FORBIDDEN', '根目录不能重命名');
      const checked = validateName(name, parent.children || [], id);
      if (!checked.ok) return checked;
      if (checked.name === node.name) return fail('NOOP', '名称未改变');

      const oldRel = this._idToRel.get(id) || '';
      const res = await this._call('rename', [oldRel, checked.name]);
      if (!res.ok) return res;
      const entry = res.entry || {};
      const newRel = normalizeRel(entry.rel != null ? entry.rel : joinRel(parentRel(oldRel), entry.name || checked.name));
      if (newRel == null) return fail('IO_ERROR', '宿主返回了非法路径');
      const oldName = node.name;
      this._rebaseNode(id, oldRel, newRel);
      node.name = entry.name || baseName(newRel);
      node.mtime = Number(entry.mtime) || Date.now();
      const label = `重命名「${oldName}」→「${node.name}」`;
      this._notify({ type: 'rename', label });
      return { ok: true, label };
    });
  }

  remove(ids) {
    return this._run(async () => {
      const list = [...new Set((Array.isArray(ids) ? ids : [ids]).filter((id) => id != null))];
      if (!list.length) return fail('NOT_FOUND', '没有选中要删除的项目');
      const top = [];
      for (const id of list) {
        const node = this._byId.get(id);
        if (!node) return fail('NOT_FOUND', `项目不存在：${id}`);
        if (id === 'root') return fail('FORBIDDEN', '根目录不能删除');
        top.push(node);
      }
      const chosen = top.filter((node) => !top.some((other) => (
        other !== node && this._isAncestor(other.id, node.id)
      )));
      const rels = chosen.map((node) => this._idToRel.get(node.id) || '').filter(Boolean);
      if (!rels.length) return fail('FORBIDDEN', '根目录不能删除');
      const res = await this._call('remove', [rels]);
      if (!res.ok) return res;

      for (const node of chosen) {
        const parent = this._parent.get(node.id);
        if (parent && Array.isArray(parent.children)) {
          parent.children = parent.children.filter((child) => child.id !== node.id);
        }
        this._dropSubtree(node.id);
      }
      const label = chosen.length === 1
        ? `删除「${chosen[0].name}」`
        : `删除 ${chosen.length} 项`;
      this._notify({ type: 'remove', label });
      return { ok: true, label };
    });
  }

  move(ids, targetId) {
    return this._run(async () => {
      const list = [...new Set((Array.isArray(ids) ? ids : [ids]).filter((id) => id != null))];
      if (!list.length) return fail('NOT_FOUND', '没有选中要移动的项目');
      const target = this._byId.get(targetId);
      if (!target) return fail('NOT_FOUND', '目标文件夹不存在');
      if (target.kind !== 'folder') return fail('NOT_A_FOLDER', '目标不是文件夹');

      const sources = [];
      for (const id of list) {
        const node = this._byId.get(id);
        if (!node) return fail('NOT_FOUND', `项目不存在：${id}`);
        if (id === 'root') return fail('FORBIDDEN', '根目录不能移动');
        if (id === targetId || this._isAncestor(id, targetId)) {
          return fail('FORBIDDEN', '不能把文件夹放进自己的子孙');
        }
        const parent = this._parent.get(id);
        if (!parent) return fail('FORBIDDEN', '根目录不能移动');
        if (parent.id === targetId) continue;
        const conflict = validateName(node.name, target.children || []);
        if (!conflict.ok) return fail('CONFLICT', `目标文件夹里已有「${node.name}」`);
        sources.push(node);
      }
      if (!sources.length) return fail('NOOP', '项目已在该文件夹中');

      const rels = sources.map((node) => this._idToRel.get(node.id) || '').filter(Boolean);
      const targetRel = this._idToRel.get(targetId) || '';
      const res = await this._call('move', [rels, targetRel]);
      if (!res.ok) return res;

      for (const node of sources) {
        const oldParent = this._parent.get(node.id);
        if (oldParent && Array.isArray(oldParent.children)) {
          oldParent.children = oldParent.children.filter((child) => child.id !== node.id);
        }
        const oldRel = this._idToRel.get(node.id) || '';
        const newRel = joinRel(targetRel, node.name);
        this._rebaseNode(node.id, oldRel, newRel);
        this._parent.set(node.id, target);
        if (Array.isArray(target.children)) target.children.push(node);
        node.mtime = Date.now();
      }
      target.mtime = Date.now();
      const label = sources.length === 1
        ? `移动「${sources[0].name}」到「${target.name}」`
        : `移动 ${sources.length} 项到「${target.name}」`;
      this._notify({ type: 'move', label });
      return { ok: true, label };
    });
  }

  copy(ids, targetId) {
    return this._run(async () => {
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
        const conflict = validateName(node.name, target.children || []);
        if (!conflict.ok) return fail('CONFLICT', `目标文件夹里已有「${node.name}」`);
        sources.push(node);
      }

      const rels = sources.map((node) => this._idToRel.get(node.id) || '').filter(Boolean);
      const targetRel = this._idToRel.get(targetId) || '';
      const res = await this._call('copy', [rels, targetRel]);
      if (!res.ok) return res;

      await this.loadFolder(targetId, { force: true, silent: true });
      const label = sources.length === 1
        ? `复制「${sources[0].name}」到「${target.name}」`
        : `复制 ${sources.length} 项到「${target.name}」`;
      this._notify({ type: 'copy', label });
      return { ok: true, label };
    });
  }

  undo() {
    return Promise.resolve(fail('NOOP', '本地文件模式不支持撤销'));
  }

  redo() {
    return Promise.resolve(fail('NOOP', '本地文件模式不支持重做'));
  }

  reset() {
    return this._run(async () => {
      await this.loadFolder('root', { force: true, silent: true });
      this._notify({ type: 'reset', label: '已刷新目录' });
      return { ok: true, label: '已刷新目录' };
    });
  }

  subscribe(fn) {
    if (typeof fn !== 'function') throw new TypeError('[FM-host] subscribe(fn)');
    this._subs.add(fn);
    return () => this._subs.delete(fn);
  }

  dispose() {
    this._disposed = true;
    this._subs.clear();
    this._loading.clear();
  }
}