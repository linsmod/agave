/*!
 * host-model.js · app_host 本地文件系统直读模型
 * ------------------------------------------------------------------
 * 不再维护目录树缓存：
 * - 目录内容只保留“当前视图快照”（当前目录 entries）和正在展开的树分支；
 * - 导航/刷新/展开/写操作之后都用宿主异步桥重新向 OS 读取；
 * - 页面读接口仍是同步的，但只读当前快照，不跨目录缓存；
 * - 节点 id 直接编码相对路径：根为 root，其余为 r:<rel>，改名/移动后 id 自然变化；
 * - 没有后台预扫、没有整树枚举、没有子树 rebase。
 */

const ROOT_ID = 'root';
const REL_PREFIX = 'r:';

export function idOfRel(rel) {
  const norm = normalizeRel(rel);
  if (norm == null) return null;
  return norm ? REL_PREFIX + norm : ROOT_ID;
}

export function relOfId(id) {
  if (id === ROOT_ID) return '';
  if (typeof id !== 'string' || !id.startsWith(REL_PREFIX)) return null;
  return normalizeRel(id.slice(REL_PREFIX.length));
}

function fail(code, message) {
  return { ok: false, code, message };
}

function normalizeRel(rel) {
  let s = rel == null ? '' : String(rel);
  s = s.replace(/\\/g, '/');
  if (s === '.' || s === '/') return '';
  while (s.startsWith('/')) s = s.slice(1);
  if (!s) return '';
  const parts = s.split('/');
  if (parts.some((p) => p === '' || p === '.' || p === '..')) return null;
  return parts.join('/');
}

function baseName(rel) {
  const i = rel.lastIndexOf('/');
  return i < 0 ? rel : rel.slice(i + 1);
}

function parentRelOf(rel) {
  const i = rel.lastIndexOf('/');
  return i < 0 ? '' : rel.slice(0, i);
}

function isInsideRel(child, parent) {
  if (!parent) return true;
  return child === parent || child.startsWith(parent + '/');
}

function normalizeEntry(raw, parentRel) {
  if (!raw || (raw.kind !== 'folder' && raw.kind !== 'file')) return null;
  const name = raw.name == null ? '' : String(raw.name);
  if (!name) return null;
  const rel = normalizeRel(raw.rel != null ? raw.rel : (parentRel ? parentRel + '/' + name : name));
  if (rel == null || !rel) return null;
  const node = {
    id: REL_PREFIX + rel,
    rel,
    name,
    kind: raw.kind,
    size: raw.kind === 'folder' ? 0 : Math.max(0, Number(raw.size) || 0),
    mtime: Number(raw.mtime) || 0,
    createdMs: Number(raw.createdMs) || 0,
    readonly: !!raw.readonly,
    hidden: !!raw.hidden,
    system: !!raw.system,
    reparse: !!raw.reparse,
  };
  return node;
}

function normalizeEntries(list, parentRel) {
  const out = [];
  const seen = new Set();
  for (const raw of Array.isArray(list) ? list : []) {
    const node = normalizeEntry(raw, parentRel);
    if (!node || seen.has(node.rel)) continue;
    seen.add(node.rel);
    out.push(node);
  }
  return out;
}

function foldersOf(entries) {
  return (entries || []).filter((n) => n && n.kind === 'folder');
}

function compareItems(a, b, sortKey, dir) {
  const fa = a.kind === 'folder' ? 0 : 1;
  const fb = b.kind === 'folder' ? 0 : 1;
  if (fa !== fb) return fa - fb;
  const cmpName = (x, y) => String(x.name).localeCompare(String(y.name), 'zh-Hans-CN');
  let v = 0;
  if (sortKey === 'size') v = (Number(a.size) || 0) - (Number(b.size) || 0);
  else if (sortKey === 'mtime') v = (Number(a.mtime) || 0) - (Number(b.mtime) || 0);
  else if (sortKey === 'kind') v = String(a.kind).localeCompare(String(b.kind)) || cmpName(a, b);
  else v = cmpName(a, b);
  if (v) return v * dir;
  const tie = cmpName(a, b);
  if (tie) return tie * dir;
  return String(a.id).localeCompare(String(b.id));
}

export class HostFileModel {
  constructor(host, { rootName = '', entries = [], loading = false } = {}) {
    this._host = host;
    this._rootPath = '';
    this._rootName = rootName || '根目录';
    this._rootNode = {
      id: ROOT_ID,
      rel: '',
      name: this._rootName,
      kind: 'folder',
      size: 0,
      mtime: 0,
    };

    // 当前视图：只保存最近一次 openDir 的目录内容和加载状态。
    this._currentId = ROOT_ID;
    this._entries = normalizeEntries(entries, '');
    this._loading = !!loading;
    this._error = '';

    // 树视图：只保存当前显示出来的已展开分支（folder 级），不是跨目录缓存。
    this._treeFolders = new Map();
    this._treeFolders.set(ROOT_ID, foldersOf(this._entries));

    this._reqSeq = 0;
    this._expandedProvider = null;
    this._subs = new Set();
    this._disposed = false;
  }

  static async create(host) {
    const model = new HostFileModel(host, { loading: true });
    const res = await model.init();
    if (!res || !res.ok) {
      throw new Error((res && res.message) || '无法读取本地根目录');
    }
    return model;
  }

  /**
   * 异步初始化根目录。调用方可以先创建页面（loading 态立即出 UI），
   * 等首帧之后再调用 init()，避免大根目录导致窗口迟迟没有界面。
   */
  async init() {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const seq = ++this._reqSeq;
    this._loading = true;
    this._error = '';
    const res = await this._call('init', []);
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    if (seq !== this._reqSeq) {
      // 初始化期间用户已经发起了导航/刷新，由后者主导视图；这里只同步根名称。
      if (res && res.ok && res.rootName) {
        this._rootName = res.rootName;
        this._rootNode.name = this._rootName;
      }
      if (res && res.ok && res.rootPath) this._rootPath = res.rootPath;
      return { ok: true, stale: true };
    }
    this._loading = false;
    if (!res || !res.ok) {
      this._error = (res && res.message) || '无法读取本地根目录';
      this._notify({ type: 'init-error' });
      return res || fail('IO_ERROR', this._error);
    }
    this._rootName = res.rootName || '根目录';
    this._rootNode.name = this._rootName;
    this._rootPath = res.rootPath || this._rootPath;
    if (this._currentId === ROOT_ID) {
      this._entries = normalizeEntries(res.entries || [], '');
      this._treeFolders.set(ROOT_ID, foldersOf(this._entries));
    }
    this._error = '';
    this._notify({ type: 'init' });
    return { ok: true, rootName: this._rootName, entries: this._entries.slice() };
  }

  _adoptRoot(res) {
    if (!res || !res.ok) return res || fail('IO_ERROR', '无法切换位置');
    this._reqSeq += 1;
    this._rootPath = res.rootPath || res.path || '';
    this._rootName = res.rootName || res.name || '根目录';
    this._rootNode.name = this._rootName;
    this._currentId = ROOT_ID;
    this._entries = [];
    this._loading = true;
    this._error = '';
    this._treeFolders.clear();
    this._treeFolders.set(ROOT_ID, []);
    this._notify({ type: 'root' });
    return { ok: true, rootName: this._rootName, rootPath: this._rootPath };
  }

  async switchRoot(path) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const res = await this._call('openLocation', [String(path || '')]);
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    return this._adoptRoot(res);
  }

  async openFolderDialog() {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const res = await this._call('openFolderDialog', []);
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    return this._adoptRoot(res);
  }

  async locations() {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    return this._call('locations', []);
  }

  /* ── 元信息与基础读接口（同步，只读当前快照/树视图） ───────── */

  get rootId() { return ROOT_ID; }
  get rootName() { return this._rootName; }
  get rootPath() { return this._rootPath; }
  get currentId() { return this._currentId; }
  get loading() { return this._loading; }
  get error() { return this._error; }
  get canUndo() { return false; }
  get canRedo() { return false; }
  get historyLabel() { return ''; }
  get redoLabel() { return ''; }
  get historyDepth() { return 0; }

  idOf(rel) { return idOfRel(rel); }
  relOf(id) { return relOfId(id); }

  currentEntries() {
    return this._entries.slice();
  }

  treeFolders(id) {
    return this._treeFolders.has(id) ? this._treeFolders.get(id).slice() : null;
  }

  treeLoaded(id) {
    return this._treeFolders.has(id);
  }

  setExpandedProvider(fn) {
    this._expandedProvider = typeof fn === 'function' ? fn : null;
  }

  subscribe(fn) {
    if (typeof fn !== 'function') return () => {};
    this._subs.add(fn);
    return () => this._subs.delete(fn);
  }

  _notify(event) {
    for (const fn of [...this._subs]) {
      try { fn(event); } catch (err) { console.error('[FM-host] 订阅回调出错', err); }
    }
  }

  dispose() {
    this._disposed = true;
    this._subs.clear();
    this._treeFolders.clear();
  }

  /* ── 直接读宿主：每次真实访问 OS ─────────────────────────── */

  async openDir(id) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const rel = relOfId(id);
    if (rel == null) return fail('BAD_PATH', '非法路径');
    const seq = ++this._reqSeq;
    this._loading = true;
    this._error = '';
    const res = await this._call('list', [rel]);
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    if (seq !== this._reqSeq) return { ok: false, code: 'STALE', stale: true, message: '已被更新的读取取代' };
    this._loading = false;
    this._currentId = id;
    if (!res || !res.ok) {
      this._entries = [];
      this._treeFolders.delete(id);
      this._error = (res && res.message) || '读取目录失败';
      return res || fail('IO_ERROR', this._error);
    }
    this._error = '';
    this._entries = normalizeEntries(res.entries || [], rel);
    // 当前目录刚读完，树视图里当前分支的 folder 列表直接复用这次结果。
    this._treeFolders.set(id, foldersOf(this._entries));
    return { ok: true, entries: this._entries.slice() };
  }

  async _loadTreeFresh(id) {
    if (this._disposed) return false;
    const rel = relOfId(id);
    if (rel == null) return false;
    const res = await this._call('list', [rel]);
    if (this._disposed) return false;
    if (!res || !res.ok) {
      this._treeFolders.delete(id);
      return false;
    }
    const entries = normalizeEntries(res.entries || [], rel);
    this._treeFolders.set(id, foldersOf(entries));
    return true;
  }

  /** 展开/刷新一个树分支：每次直接向 OS 重新读取。 */
  async loadTree(id) {
    return this._loadTreeFresh(id);
  }

  /** 折叠分支后丢弃该分支的视图数据，下次展开重新读 OS。 */
  dropTree(id) {
    const rel = relOfId(id);
    if (rel == null || rel === '') return;
    const prefix = rel + '/';
    for (const key of [...this._treeFolders.keys()]) {
      if (key === id) {
        this._treeFolders.delete(key);
        continue;
      }
      const krel = relOfId(key);
      if (krel && krel.startsWith(prefix)) this._treeFolders.delete(key);
    }
  }

  /** 导航后加载当前路径的祖先分支，保证树能显示到当前文件夹。 */
  async ensureTreePath(id) {
    if (this._disposed) return false;
    const rel = relOfId(id);
    if (rel == null) return false;
    let ok = await this._loadTreeFresh(ROOT_ID);
    if (!rel) return ok;
    const parts = rel.split('/');
    for (let i = 0; i < parts.length - 1; i++) {
      const anc = REL_PREFIX + parts.slice(0, i + 1).join('/');
      if (!(await this._loadTreeFresh(anc))) ok = false;
    }
    return ok;
  }

  /**
   * 写操作后重载树视图：只重读根、当前路径、以及 app 记录的展开分支。
   * 当前目录内容由调用方在重载树之前用 openDir 刷新。
   */
  async reloadTree(expandedIds, currentId) {
    if (this._disposed) return;
    this._treeFolders.clear();
    await this._loadTreeFresh(ROOT_ID);
    const list = Array.isArray(expandedIds) ? expandedIds.slice() : [];
    for (const id of list) {
      const rel = relOfId(id);
      if (rel == null || rel === '') continue;
      if (id === currentId) continue;
      if (id === this._currentId) continue;
      const parts = rel.split('/');
      for (let i = 0; i < parts.length - 1; i++) {
        const anc = REL_PREFIX + parts.slice(0, i + 1).join('/');
        if (!this._treeFolders.has(anc)) await this._loadTreeFresh(anc);
      }
      if (!this._treeFolders.has(id)) await this._loadTreeFresh(id);
    }
    if (currentId != null && currentId === this._currentId) {
      const crel = relOfId(currentId);
      if (crel) {
        const parts = crel.split('/');
        for (let i = 0; i < parts.length - 1; i++) {
          const anc = REL_PREFIX + parts.slice(0, i + 1).join('/');
          if (!this._treeFolders.has(anc)) await this._loadTreeFresh(anc);
        }
      }
      // 当前目录的 listing 刚由 openDir 更新，树里的 folder 级快照与它同源。
      this._treeFolders.set(currentId, foldersOf(this._entries));
    }
  }

  _call(op, args) {
    if (this._disposed) return Promise.resolve(fail('DISPOSED', '模型已释放'));
    const host = this._host;
    if (!host || typeof host[op] !== 'function') {
      return Promise.resolve(fail('IO_ERROR', `宿主缺少接口：${op}`));
    }
    return Promise.resolve().then(() => host[op].apply(host, args)).then(
      (res) => (res && typeof res === 'object') ? res : fail('IO_ERROR', '宿主返回异常'),
      (err) => fail('IO_ERROR', (err && err.message) || String(err)),
    );
  }

  /* ── 同步读接口：只从当前快照/树视图取数 ─────────────────── */

  node(id) {
    if (id === ROOT_ID) return this._rootNode;
    for (const n of this._entries) {
      if (n.id === id) return n;
    }
    for (const list of this._treeFolders.values()) {
      for (const n of list) {
        if (n.id === id) return n;
      }
    }
    if (id === this._currentId) {
      const rel = relOfId(id);
      if (rel) {
        return { id, rel, name: baseName(rel), kind: 'folder', size: 0, mtime: 0 };
      }
    }
    return null;
  }

  children(id) {
    if (id === this._currentId) return this._entries.slice();
    return this._treeFolders.has(id) ? this._treeFolders.get(id).slice() : [];
  }

  parentOf(id) {
    const rel = relOfId(id);
    if (rel == null || rel === '') return null;
    const parentRel = parentRelOf(rel);
    if (!parentRel) return this.node(ROOT_ID);
    const parentId = REL_PREFIX + parentRel;
    return this.node(parentId) || {
      id: parentId,
      rel: parentRel,
      name: baseName(parentRel),
      kind: 'folder',
      size: 0,
      mtime: 0,
    };
  }

  path(id) {
    const rel = relOfId(id);
    if (rel == null || rel === '') return [];
    const parts = rel.split('/');
    const out = [];
    let acc = '';
    for (const part of parts) {
      acc = acc ? acc + '/' + part : part;
      out.push({ id: REL_PREFIX + acc, name: part });
    }
    return out;
  }

  pathText(id) {
    const rel = relOfId(id);
    if (rel == null || rel === '') return '';
    return rel.split('/').join(' / ');
  }

  allNodes() {
    const seen = new Set();
    const out = [];
    const add = (n) => {
      if (!n || seen.has(n.id)) return;
      seen.add(n.id);
      out.push(n);
    };
    add(this._rootNode);
    for (const n of this._entries) add(n);
    for (const list of this._treeFolders.values()) {
      for (const n of list) add(n);
    }
    return out;
  }

  sizeOf(id) {
    const node = this.node(id);
    if (!node || node.kind === 'folder') return 0;
    return Math.max(0, Number(node.size) || 0);
  }

  stats(folderId) {
    const out = { folders: 0, files: 0, bytes: 0 };
    if (folderId !== this._currentId) return out;
    for (const n of this._entries) {
      if (n.kind === 'folder') out.folders += 1;
      else {
        out.files += 1;
        out.bytes += Math.max(0, Number(n.size) || 0);
      }
    }
    return out;
  }

  list(folderId, { sortKey = 'name', sortDir = 'asc', query = '', recursive = false } = {}) {
    if (folderId !== this._currentId) return [];
    const q = query == null ? '' : String(query).trim().toLowerCase();
    let items = this._entries.slice();
    if (q) {
      items = items
        .filter((n) => String(n.name).toLowerCase().includes(q))
        .map((n) => ({
          id: n.id,
          rel: n.rel,
          name: n.name,
          kind: n.kind,
          size: n.size,
          mtime: n.mtime,
          pathText: this.pathText(this._currentId) || '根目录',
        }));
    }
    const dir = sortDir === 'desc' ? -1 : 1;
    items.sort((a, b) => compareItems(a, b, sortKey, dir));
    return items;
  }

  /* ── 写操作：直接调用宿主，完成后重新读当前视图与树 ───────── */

  async _afterChange() {
    if (this._disposed) return;
    const cur = this._currentId;
    const res = await this.openDir(cur);
    if (!res.ok && cur !== ROOT_ID) {
      await this.openDir(ROOT_ID);
    }
    const expanded = this._expandedProvider ? this._expandedProvider() : [];
    await this.reloadTree(expanded, this._currentId);
    this._notify({ type: 'change' });
  }

  async createFolder(folderId, name) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const rel = relOfId(folderId);
    if (rel == null) return fail('BAD_PATH', '非法目标路径');
    const res = await this._call('mkdir', [rel, name]);
    if (!res || !res.ok) return res;
    await this._afterChange();
    return { ok: true, label: `新建文件夹「${name}」` };
  }

  async createFile(folderId, name) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const rel = relOfId(folderId);
    if (rel == null) return fail('BAD_PATH', '非法目标路径');
    const res = await this._call('createFile', [rel, name]);
    if (!res || !res.ok) return res;
    await this._afterChange();
    return { ok: true, label: `新建文件「${name}」` };
  }

  async rename(id, newName) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const rel = relOfId(id);
    if (rel == null) return fail('BAD_PATH', '非法路径');
    if (!rel) return fail('FORBIDDEN', '根目录不能重命名');
    const oldName = baseName(rel);
    const res = await this._call('rename', [rel, newName]);
    if (!res || !res.ok) return res;
    await this._afterChange();
    return { ok: true, label: `重命名「${oldName}」→「${newName}」` };
  }

  async remove(ids, opts) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const list = [...new Set((Array.isArray(ids) ? ids : [ids]).filter((id) => id != null))];
    if (!list.length) return fail('NOT_FOUND', '没有选中要删除的项目');
    const rels = [];
    const labels = [];
    for (const id of list) {
      if (id === ROOT_ID) return fail('FORBIDDEN', '根目录不能删除');
      const rel = relOfId(id);
      if (rel == null) return fail('BAD_PATH', '非法路径');
      if (!rel) return fail('FORBIDDEN', '根目录不能删除');
      rels.push(rel);
      labels.push(baseName(rel));
    }
    const res = await this._call('remove', [rels, opts || null]);
    if (!res || !res.ok) return res;
    await this._afterChange();
    const label = labels.length === 1 ? `删除「${labels[0]}」` : `删除 ${labels.length} 项`;
    return { ok: true, label };
  }

  async open(id) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const rel = relOfId(id);
    if (rel == null) return fail('BAD_PATH', '非法路径');
    const res = await this._call('openPath', [rel]);
    if (!res || !res.ok) return res;
    return { ok: true, label: `已用默认程序打开「${baseName(rel)}」` };
  }

  async reveal(id) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const rel = relOfId(id);
    if (rel == null) return fail('BAD_PATH', '非法路径');
    const res = await this._call('reveal', [rel]);
    if (!res || !res.ok) return res;
    return { ok: true, label: rel ? `已在资源管理器中显示「${baseName(rel)}」` : '已在资源管理器中显示根目录' };
  }

  async copy(ids, targetId, opts) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const list = [...new Set((Array.isArray(ids) ? ids : [ids]).filter((id) => id != null))];
    if (!list.length) return fail('NOT_FOUND', '没有选中要复制的项目');
    const targetRel = relOfId(targetId);
    if (targetRel == null) return fail('BAD_PATH', '非法目标路径');
    const sourceRoot = opts && opts.sourceRoot ? String(opts.sourceRoot) : this._rootPath;
    const sameRoot = !sourceRoot || !this._rootPath || sourceRoot === this._rootPath;
    const rels = [];
    for (const id of list) {
      if (id === ROOT_ID) return fail('FORBIDDEN', '根目录不能复制');
      const rel = relOfId(id);
      if (rel == null) return fail('BAD_PATH', '非法路径');
      if (!rel) return fail('FORBIDDEN', '根目录不能复制');
      if (sameRoot && isInsideRel(targetRel, rel)) return fail('FORBIDDEN', '不能把文件夹复制进自己的子孙');
      rels.push(rel);
    }
    const sendOpts = opts ? { ...opts } : {};
    if (!sameRoot) sendOpts.sourceRoot = sourceRoot;
    const res = await this._call('copy', [rels, targetRel, sendOpts]);
    if (!res || !res.ok) return res;
    await this._afterChange();
    const targetName = targetRel ? baseName(targetRel) : this._rootName;
    const skipped = Number(res.skipped) || 0;
    const suffix = skipped > 0 ? `（跳过 ${skipped} 项冲突）` : '';
    const label = rels.length === 1
      ? `复制「${baseName(rels[0])}」到「${targetName}」${suffix}`
      : `复制 ${rels.length} 项到「${targetName}」${suffix}`;
    return { ok: true, label };
  }

  async move(ids, targetId, opts) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const list = [...new Set((Array.isArray(ids) ? ids : [ids]).filter((id) => id != null))];
    if (!list.length) return fail('NOT_FOUND', '没有选中要移动的项目');
    const targetRel = relOfId(targetId);
    if (targetRel == null) return fail('BAD_PATH', '非法目标路径');
    const sourceRoot = opts && opts.sourceRoot ? String(opts.sourceRoot) : this._rootPath;
    const sameRoot = !sourceRoot || !this._rootPath || sourceRoot === this._rootPath;
    if (sameRoot && targetId === ROOT_ID && list.length && list.every((id) => {
      const rel = relOfId(id);
      return rel != null && !rel.includes('/');
    })) {
      return fail('NOOP', '项目已在根目录中');
    }
    const rels = [];
    for (const id of list) {
      if (id === ROOT_ID) return fail('FORBIDDEN', '根目录不能移动');
      const rel = relOfId(id);
      if (rel == null) return fail('BAD_PATH', '非法路径');
      if (!rel) return fail('FORBIDDEN', '根目录不能移动');
      if (sameRoot && isInsideRel(targetRel, rel)) return fail('FORBIDDEN', '不能把文件夹移动到自己的子孙');
      rels.push(rel);
    }
    const sendOpts = opts ? { ...opts } : {};
    if (!sameRoot) sendOpts.sourceRoot = sourceRoot;
    const res = await this._call('move', [rels, targetRel, sendOpts]);
    if (!res || !res.ok) return res;
    await this._afterChange();
    const targetName = targetRel ? baseName(targetRel) : this._rootName;
    const skipped = Number(res.skipped) || 0;
    const suffix = skipped > 0 ? `（跳过 ${skipped} 项冲突）` : '';
    const label = rels.length === 1
      ? `移动「${baseName(rels[0])}」到「${targetName}」${suffix}`
      : `移动 ${rels.length} 项到「${targetName}」${suffix}`;
    return { ok: true, label };
  }

  async conflicts(ids, targetId, mode, sourceRoot) {
    if (this._disposed) return fail('DISPOSED', '模型已释放');
    const list = [...new Set((Array.isArray(ids) ? ids : [ids]).filter((id) => id != null))];
    if (!list.length) return { ok: true, conflicts: [] };
    const targetRel = relOfId(targetId);
    if (targetRel == null) return fail('BAD_PATH', '非法目标路径');
    const srcRoot = sourceRoot ? String(sourceRoot) : this._rootPath;
    const sameRoot = !srcRoot || !this._rootPath || srcRoot === this._rootPath;
    const rels = [];
    for (const id of list) {
      if (id === ROOT_ID) return fail('FORBIDDEN', '根目录不能操作');
      const rel = relOfId(id);
      if (rel == null) return fail('BAD_PATH', '非法路径');
      if (!rel) return fail('FORBIDDEN', '根目录不能操作');
      if (sameRoot && isInsideRel(targetRel, rel)) return fail('FORBIDDEN', '不能把文件夹复制或移动到自己的子孙');
      if (sameRoot && mode === 'move' && parentRelOf(rel) === targetRel) continue;
      rels.push(rel);
    }
    if (!rels.length) return { ok: true, conflicts: [] };
    if (!this._host || typeof this._host.checkConflicts !== 'function')
      return { ok: true, conflicts: [] };
    return this._call('checkConflicts', [rels, targetRel]);
  }
}