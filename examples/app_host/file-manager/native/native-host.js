/*
 * native-host.js - app_host native API adapter for the file-manager view.
 *
 * No preload, no Electron shims: every location is opened through
 * host.fs.openRoot and kept as an independent directory handle; the app-level
 * "locations" list (quick access, drives, recent) switches the active handle.
 * host.paths supplies the app-private data root used for last/recent locations
 * and diagnostics; host.window drives window controls.
 */

function fail(code, message) {
  return { ok: false, code: code, message: message };
}

function normRel(input) {
  if (input == null) return '';
  if (typeof input !== 'string') return null;
  if (input.indexOf('\0') >= 0) return null;
  var s = input.replace(/\\/g, '/');
  if (/^[A-Za-z]:/.test(s) || s.charAt(0) === '/') return null;
  var parts = s.split('/');
  var out = [];
  for (var i = 0; i < parts.length; ++i) {
    var seg = parts[i];
    if (!seg) continue;
    if (seg === '.' || seg === '..') return null;
    out.push(seg);
  }
  return out.join('/');
}

function safeName(name) {
  if (typeof name !== 'string') return null;
  if (!name || name === '.' || name === '..') return null;
  if (name.length > 255) return null;
  if (/[\/\\\0<>:"|?*\x00-\x1f]/.test(name)) return null;
  if (/[. ]$/.test(name)) return null;
  if (/^(con|prn|aux|nul|com[1-9]|lpt[1-9])(\..*)?$/i.test(name)) return null;
  return name;
}

function baseName(rel) {
  var i = rel.lastIndexOf('/');
  return i < 0 ? rel : rel.slice(i + 1);
}

function parentRelOf(rel) {
  var i = rel.lastIndexOf('/');
  return i < 0 ? '' : rel.slice(0, i);
}

function joinRel(parent, name) {
  return parent ? parent + '/' + name : name;
}

function isInsideRel(child, parent) {
  if (!parent) return true;
  return child === parent || child.startsWith(parent + '/');
}

function rootKey(path) {
  var s = String(path || '').replace(/\//g, '\\').replace(/\\+$/, '');
  if (/^[A-Za-z]:$/.test(s)) s += '\\';
  return s.toLowerCase();
}

function normalizeLocationPath(path) {
  var s = String(path || '').trim();
  if (!s || s.indexOf('\0') >= 0) return '';
  s = s.replace(/\//g, '\\');
  return s;
}

function samePhysicalPath(a, b) {
  function clean(p) {
    return String(p || '').replace(/\//g, '\\').replace(/\\+$/, '').toLowerCase();
  }
  var na = clean(a);
  return !!na && na === clean(b);
}

function mapError(err) {
  var code = err && err.code ? String(err.code) : '';
  var msg = err && err.message ? String(err.message) : String(err || '');
  if (code === 'E_CAPABILITY') return fail('FORBIDDEN', msg || '路径超出根目录或无权限');
  if (code === 'E_BAD_ARG') return fail('BAD_PATH', msg || '非法路径');
  if (code === 'E_NOT_FOUND') return fail('NOT_FOUND', msg || '目标不存在');
  if (code === 'E_CONFLICT') return fail('CONFLICT', '同名的文件或文件夹已存在');
  if (code === 'E_ACCESS_DENIED') return fail('PERMISSION', msg || '没有访问权限');
  if (code === 'E_IN_USE') return fail('IN_USE', '文件正在被其他程序使用');
  if (code === 'E_READ_ONLY') return fail('READ_ONLY', '目标为只读或磁盘写保护');
  if (code === 'E_NO_SPACE') return fail('NO_SPACE', '磁盘空间不足');
  if (code === 'E_INVALID_NAME') return fail('BAD_NAME', '文件或文件夹名称不合法');
  if (code === 'E_PATH_TOO_LONG') return fail('BAD_PATH', '路径过长');
  if (code === 'E_CANCELLED') return fail('CANCELLED', '操作已取消');
  if (code === 'E_IO') {
    if (/already exists/i.test(msg)) return fail('CONFLICT', '同名的文件或文件夹已存在');
    if (/not found/i.test(msg)) return fail('NOT_FOUND', '目标不存在');
    if (/reparse/i.test(msg)) return fail('FORBIDDEN', '不支持符号链接或重解析点');
    if (/into itself/i.test(msg)) return fail('FORBIDDEN', '不能把文件夹复制或移动到自己的子孙');
    if (/escapes authorized root/i.test(msg)) return fail('FORBIDDEN', '路径超出根目录');
    if (/access denied/i.test(msg)) return fail('PERMISSION', '没有访问权限');
    return fail('IO_ERROR', msg || 'IO 错误');
  }
  return fail('IO_ERROR', msg || 'IO 错误');
}

async function guard(fn) {
  try {
    return await fn();
  } catch (err) {
    return mapError(err);
  }
}

function toEntry(raw) {
  var rel = normRel(raw && raw.path != null ? String(raw.path) : '');
  if (rel == null || !rel) return null;
  var isDir = raw && raw.kind === 'directory';
  return {
    name: raw && raw.name != null ? String(raw.name) : baseName(rel),
    rel: rel,
    kind: isDir ? 'folder' : 'file',
    size: isDir ? 0 : Math.max(0, Number(raw && raw.size) || 0),
    mtime: Math.round(Number(raw && raw.mtimeMs) || 0),
    createdMs: Math.round(Number(raw && raw.createdMs) || 0),
    readonly: !!(raw && raw.readonly),
    hidden: !!(raw && raw.hidden),
    system: !!(raw && raw.system),
    reparse: !!(raw && raw.reparse)
  };
}

function toEntries(list) {
  var out = [];
  for (var i = 0; i < (list || []).length; ++i) {
    var e = toEntry(list[i]);
    if (e) out.push(e);
  }
  return out;
}

export async function createNativeHost() {
  var dataRoot = null;
  var roots = new Map();
  var activeRoot = null;
  var recent = [];
  try {
    await host.paths.data();
    dataRoot = await host.fs.root('data');
  } catch (err) {}

  if (dataRoot) {
    try {
      var savedRecent = JSON.parse(String(await dataRoot.readText('recent.json') || '[]'));
      if (Array.isArray(savedRecent)) {
        for (var ri = 0; ri < savedRecent.length && recent.length < 10; ++ri) {
          var rp = normalizeLocationPath(savedRecent[ri]);
          if (rp) recent.push(rp);
        }
      }
    } catch (err) {}
  }

  function rootDisplayName(handle, path) {
    return (handle && handle.name) ||
      baseName(String(path || '').replace(/[\\/]+$/, '').replace(/\\/g, '/')) ||
      String(path || '根目录');
  }

  async function getOrOpenRoot(path) {
    var clean = normalizeLocationPath(path);
    if (!clean) throw { code: 'E_BAD_ARG', message: '无效的位置路径' };
    var key = rootKey(clean);
    if (roots.has(key)) return roots.get(key);
    var handle = await host.fs.openRoot(clean);
    var actualPath = String((handle && handle.path) || clean);
    var entry = {
      key: key,
      handle: handle,
      path: actualPath,
      name: rootDisplayName(handle, actualPath)
    };
    roots.set(key, entry);
    return entry;
  }

  function persistRecent() {
    if (!dataRoot || typeof dataRoot.write !== 'function') return;
    try {
      var p = dataRoot.write('recent.json', JSON.stringify(recent.slice(0, 10)));
      if (p && typeof p.catch === 'function') p.catch(function () {});
    } catch (err) {}
  }

  async function activateRoot(path) {
    var rec = await getOrOpenRoot(path);
    activeRoot = rec;
    if (dataRoot && typeof dataRoot.write === 'function') {
      try {
        var p = dataRoot.write('last-root.txt', rec.path);
        if (p && typeof p.catch === 'function') p.catch(function () {});
      } catch (err) {}
    }
    var key = rootKey(rec.path);
    recent = [rec.path].concat(recent.filter(function (p) {
      return rootKey(p) !== key;
    })).slice(0, 10);
    persistRecent();
    return rec;
  }

  /* Startup: restore last location; otherwise in normal runs fall back to
     known folders / the first ready drive; only ask with a dialog when all
     fallbacks fail. In host test mode the dialog fixture is the deterministic
     root source, so skip the machine-dependent fallbacks. */
  var testMode = typeof host.__test !== 'undefined' && host.__test;
  if (dataRoot) {
    try {
      var last = normalizeLocationPath(String(await dataRoot.readText('last-root.txt') || ''));
      if (last && typeof host.fs.openRoot === 'function') {
        try { await activateRoot(last); } catch (err) { activeRoot = null; }
      }
    } catch (err) {}
  }
  if (!activeRoot && !testMode && typeof host.fs.knownRoots === 'function') {
    try {
      var known0 = await host.fs.knownRoots();
      var order = ['home', 'documents', 'desktop', 'downloads'];
      var candidates = [];
      for (var oi = 0; oi < order.length; ++oi) {
        for (var ki = 0; ki < (known0 || []).length; ++ki) {
          if (known0[ki] && known0[ki].id === order[oi] && known0[ki].path)
            candidates.push(known0[ki].path);
        }
      }
      for (var ci = 0; ci < candidates.length && !activeRoot; ++ci) {
        try { await activateRoot(candidates[ci]); } catch (err) { activeRoot = null; }
      }
    } catch (err) {}
  }
  if (!activeRoot && !testMode && typeof host.fs.volumes === 'function') {
    try {
      var vols0 = await host.fs.volumes();
      for (var vi = 0; vi < (vols0 || []).length && !activeRoot; ++vi) {
        if (!vols0[vi] || !vols0[vi].ready || !vols0[vi].path) continue;
        try { await activateRoot(vols0[vi].path); } catch (err) { activeRoot = null; }
      }
    } catch (err) {}
  }
  if (!activeRoot) {
    var picked = await host.dialog.openFolder({ title: '选择要打开的位置' });
    if (!picked || picked.canceled || !picked.handle)
      return { canceled: true };
    try {
      await activateRoot(String(picked.handle.path || ''));
    } catch (err) {
      activeRoot = null;
    }
    if (!activeRoot) {
      /* Dialog handle is already an authorized root; adopt it directly. */
      var hp = String(picked.handle.path || '');
      var he = {
        key: rootKey(hp),
        handle: picked.handle,
        path: hp,
        name: rootDisplayName(picked.handle, hp)
      };
      roots.set(he.key, he);
      activeRoot = he;
      recent = [he.path].concat(recent.filter(function (p) {
        return rootKey(p) !== he.key;
      })).slice(0, 10);
      persistRecent();
    }
  }

  function currentRoot() {
    if (!activeRoot) throw { code: 'E_HANDLE_CLOSED', message: '没有活动位置' };
    return activeRoot;
  }

  async function rootForPath(path) {
    if (!path) return currentRoot();
    var key = rootKey(path);
    if (roots.has(key)) return roots.get(key);
    return getOrOpenRoot(path);
  }

  function absoluteOf(rec, rel) {
    if (!rec || typeof rec.path !== 'string' || !rec.path) return null;
    var base = rec.path;
    if (!/[\\\/]$/.test(base)) base += '\\';
    if (!rel) return base;
    return base + rel.replace(/\//g, '\\');
  }

  function diag(text) {
    if (dataRoot && typeof dataRoot.append === 'function') {
      dataRoot.append('diag.log', String(text == null ? '' : text) + '\n').catch(function () {});
    }
  }

  function entryFromStat(rel, st) {
    var isDir = st && st.kind === 'directory';
    return {
      name: baseName(rel),
      rel: rel,
      kind: isDir ? 'folder' : 'file',
      size: isDir ? 0 : Math.max(0, Number(st && st.size) || 0),
      mtime: Math.round(Number(st && st.mtimeMs) || 0),
      createdMs: Math.round(Number(st && st.createdMs) || 0),
      readonly: !!(st && st.readonly),
      hidden: !!(st && st.hidden),
      system: !!(st && st.system),
      reparse: !!(st && st.reparse)
    };
  }

  async function relExistsIn(rec, rel) {
    try {
      await rec.handle.stat(rel);
      return true;
    } catch (err) {
      if (err && err.code === 'E_NOT_FOUND') return false;
      if (err && err.code === 'E_IO' && /not found/i.test(String(err.message || ''))) return false;
      throw err;
    }
  }

  async function uniqueDestRelIn(rec, rel) {
    var parent = parentRelOf(rel);
    var name = baseName(rel);
    var dot = name.lastIndexOf('.');
    var stem = dot > 0 ? name.slice(0, dot) : name;
    var ext = dot > 0 ? name.slice(dot) : '';
    for (var n = 2; n < 1000; ++n) {
      var cand = joinRel(parent, stem + ' (' + n + ')' + ext);
      if (!(await relExistsIn(rec, cand))) return cand;
    }
    return joinRel(parent, stem + ' (' + Date.now() + ')' + ext);
  }

  async function resolveConflictDestIn(rec, dest, strategy) {
    var exists = await relExistsIn(rec, dest);
    if (!exists) return { dest: dest, skip: false };
    if (strategy === 'skip') return { dest: dest, skip: true };
    if (strategy === 'rename') return { dest: await uniqueDestRelIn(rec, dest), skip: false };
    if (strategy === 'overwrite') {
      await rec.handle.remove(dest);
      return { dest: dest, skip: false };
    }
    return { dest: dest, skip: false };
  }

  /* Resolve the source root for transfer methods: opts.sourceRoot lets the
     clipboard keep items from another location; default is the active root. */
  async function transferRoots(opts) {
    var dst = currentRoot();
    var srcPath = opts && opts.sourceRoot ? String(opts.sourceRoot) : '';
    var src = await rootForPath(srcPath);
    return { src: src, dst: dst, sameRoot: rootKey(src.path) === rootKey(dst.path) };
  }

  var hostFs = {
    init: function () {
      return guard(async function () {
        var rec = currentRoot();
        var entries = await rec.handle.list('');
        return { ok: true, rootName: rec.name, rootPath: rec.path, entries: toEntries(entries) };
      });
    },
    locations: function () {
      return guard(async function () {
        var vols = [];
        var known = [];
        if (typeof host.fs.volumes === 'function') {
          try { vols = await host.fs.volumes(); } catch (err) { vols = []; }
        }
        if (typeof host.fs.knownRoots === 'function') {
          try { known = await host.fs.knownRoots(); } catch (err) { known = []; }
        }
        var rec = currentRoot();
        return {
          ok: true,
          active: { path: rec.path, name: rec.name },
          known: (known || []).map(function (k) {
            return { id: String(k.id || ''), name: String(k.name || ''), path: String(k.path || '') };
          }),
          volumes: (vols || []).map(function (v) {
            return {
              id: String(v.id || ''),
              name: String(v.name || ''),
              path: String(v.path || ''),
              kind: String(v.kind || ''),
              ready: !!v.ready,
              totalBytes: Number(v.totalBytes) || 0,
              freeBytes: Number(v.freeBytes) || 0
            };
          }),
          recent: recent.slice()
        };
      });
    },
    openLocation: function (path) {
      var clean = normalizeLocationPath(path);
      if (!clean) return Promise.resolve(fail('BAD_PATH', '无效的位置路径'));
      return guard(async function () {
        var rec = await activateRoot(clean);
        return { ok: true, path: rec.path, name: rec.name, rootName: rec.name, rootPath: rec.path };
      });
    },
    openFolderDialog: function () {
      return guard(async function () {
        var picked = await host.dialog.openFolder({ title: '打开文件夹' });
        if (!picked || picked.canceled || !picked.handle)
          return fail('CANCELLED', '已取消');
        var p = String(picked.handle.path || '');
        if (!p) return fail('BAD_PATH', '无法确定所选文件夹路径');
        var rec = null;
        try {
          rec = await activateRoot(p);
        } catch (err) {
          var he = {
            key: rootKey(p),
            handle: picked.handle,
            path: p,
            name: rootDisplayName(picked.handle, p)
          };
          roots.set(he.key, he);
          activeRoot = he;
          recent = [he.path].concat(recent.filter(function (x) {
            return rootKey(x) !== he.key;
          })).slice(0, 10);
          persistRecent();
          rec = he;
        }
        return { ok: true, path: rec.path, name: rec.name, rootName: rec.name, rootPath: rec.path };
      });
    },
    list: function (rel) {
      var norm = normRel(rel);
      if (norm == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
      return guard(async function () {
        var rec = currentRoot();
        var entries = await rec.handle.list(norm);
        return { ok: true, entries: toEntries(entries) };
      });
    },
    mkdir: function (relDir, name) {
      var parent = normRel(relDir);
      if (parent == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
      var safe = safeName(name);
      if (!safe) return Promise.resolve(fail('BAD_NAME', '文件夹名称不合法'));
      var target = joinRel(parent, safe);
      return guard(async function () {
        var rec = currentRoot();
        var st = await rec.handle.mkdir(target);
        return { ok: true, entry: entryFromStat(target, st) };
      });
    },
    createFile: function (relDir, name) {
      var parent = normRel(relDir);
      if (parent == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
      var safe = safeName(name);
      if (!safe) return Promise.resolve(fail('BAD_NAME', '文件名称不合法'));
      var target = joinRel(parent, safe);
      return guard(async function () {
        var rec = currentRoot();
        var exists = false;
        try {
          await rec.handle.stat(target);
          exists = true;
        } catch (e) {
          if (!e || (e.code !== 'E_NOT_FOUND' && !(e.code === 'E_IO' && /not found/i.test(String(e.message || '')))))
            throw e;
        }
        if (exists) return fail('CONFLICT', '同名的文件或文件夹已存在');
        await rec.handle.write(target, '');
        var st = await rec.handle.stat(target);
        return { ok: true, entry: entryFromStat(target, st) };
      });
    },
    rename: function (rel, newName) {
      var src = normRel(rel);
      if (src == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
      if (!src) return Promise.resolve(fail('FORBIDDEN', '根目录不能重命名'));
      var safe = safeName(newName);
      if (!safe) return Promise.resolve(fail('BAD_NAME', '名称不合法'));
      if (safe === baseName(src)) return Promise.resolve(fail('NOOP', '名称未改变'));
      var parent = parentRelOf(src);
      var target = joinRel(parent, safe);
      return guard(async function () {
        var rec = currentRoot();
        var st = await rec.handle.rename(src, target);
        return { ok: true, entry: entryFromStat(target, st) };
      });
    },
    remove: function (rels, opts) {
      opts = opts || {};
      var list = Array.isArray(rels) ? rels : [rels];
      if (!list.length) return Promise.resolve(fail('NOT_FOUND', '没有要删除的项目'));
      var resolved = [];
      for (var i = 0; i < list.length; ++i) {
        var norm = normRel(list[i]);
        if (norm == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
        if (!norm) return Promise.resolve(fail('FORBIDDEN', '根目录不能删除'));
        resolved.push(norm);
      }
      resolved.sort(function (a, b) { return a.length - b.length; });
      var chosen = [];
      for (var j = 0; j < resolved.length; ++j) {
        var item = resolved[j];
        if (item === '') return Promise.resolve(fail('FORBIDDEN', '根目录不能删除'));
        var covered = false;
        for (var k = 0; k < chosen.length; ++k) {
          if (item === chosen[k] || item.indexOf(chosen[k] + '/') === 0) { covered = true; break; }
        }
        if (!covered) chosen.push(item);
      }
      var useTrash = !(typeof host.__test !== 'undefined' && host.__test);
      return guard(async function () {
        var rec = currentRoot();
        for (var m = 0; m < chosen.length; ++m) {
          var io = {
            signal: opts.signal || null,
            onProgress: opts.onProgress || null
          };
          if (useTrash && typeof rec.handle.trash === 'function') await rec.handle.trash(chosen[m], io);
          else await rec.handle.remove(chosen[m], io);
        }
        return { ok: true, removed: chosen, trashed: useTrash };
      });
    },
    openPath: function (rel) {
      var norm = normRel(rel);
      if (norm == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
      return guard(async function () {
        var rec = currentRoot();
        var abs = absoluteOf(rec, norm);
        if (!abs) return fail('BAD_PATH', '无法确定目标路径');
        var ok = await host.shell.openPath(abs);
        if (!ok) return fail('NOT_FOUND', '目标不存在或无法打开');
        return { ok: true, label: '已用默认程序打开' };
      });
    },
    reveal: function (rel) {
      var norm = normRel(rel);
      if (norm == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
      return guard(async function () {
        var rec = currentRoot();
        var abs = absoluteOf(rec, norm);
        if (!abs) return fail('BAD_PATH', '无法确定目标路径');
        var ok = await host.shell.reveal(abs);
        if (!ok) return fail('NOT_FOUND', '目标不存在或无法定位');
        return { ok: true, label: '已在资源管理器中显示' };
      });
    },
    copy: function (rels, targetRel, opts) {
      opts = opts || {};
      var target = normRel(targetRel);
      if (target == null) return Promise.resolve(fail('BAD_PATH', '非法目标路径'));
      var list = Array.isArray(rels) ? rels : [rels];
      if (!list.length) return Promise.resolve(fail('NOT_FOUND', '没有要复制的项目'));
      return guard(async function () {
        var rootsPair = await transferRoots(opts);
        var srcRec = rootsPair.src;
        var dstRec = rootsPair.dst;
        var sources = [];
        for (var i = 0; i < list.length; ++i) {
          var src = normRel(list[i]);
          if (src == null) return fail('BAD_PATH', '非法路径');
          if (!src) return fail('FORBIDDEN', '根目录不能复制');
          if (rootsPair.sameRoot && isInsideRel(target, src))
            return fail('FORBIDDEN', '不能把文件夹复制进自己的子孙');
          if (rootsPair.sameRoot && src === joinRel(target, baseName(src)))
            return fail('FORBIDDEN', '不能把文件夹复制进自己的子孙');
          sources.push({ src: src, dest: joinRel(target, baseName(src)) });
        }
        var done = [];
        var skipped = 0;
        try {
          for (var j = 0; j < sources.length; ++j) {
            var s = sources[j];
            if (samePhysicalPath(absoluteOf(srcRec, s.src), absoluteOf(dstRec, s.dest))) {
              skipped += 1;
              continue;
            }
            var plan = await resolveConflictDestIn(dstRec, s.dest, opts.conflict || '');
            if (plan.skip) { skipped += 1; continue; }
            if (rootsPair.sameRoot && plan.dest === s.src) { skipped += 1; continue; }
            var io = {
              signal: opts.signal || null,
              onProgress: opts.onProgress || null
            };
            if (rootsPair.sameRoot)
              await dstRec.handle.copy(s.src, plan.dest, io);
            else
              await srcRec.handle.copyTo(dstRec.handle, s.src, plan.dest, io);
            done.push(plan.dest);
          }
        } catch (err) {
          for (var k = 0; k < done.length; ++k) {
            try { await dstRec.handle.remove(done[k]); } catch (ignore) {}
          }
          throw err;
        }
        var entries = await dstRec.handle.list(target);
        return { ok: true, entries: toEntries(entries), skipped: skipped };
      });
    },
    move: function (rels, targetRel, opts) {
      opts = opts || {};
      var target = normRel(targetRel);
      if (target == null) return Promise.resolve(fail('BAD_PATH', '非法目标路径'));
      var list = Array.isArray(rels) ? rels : [rels];
      if (!list.length) return Promise.resolve(fail('NOT_FOUND', '没有要移动的项目'));
      return guard(async function () {
        var rootsPair = await transferRoots(opts);
        var srcRec = rootsPair.src;
        var dstRec = rootsPair.dst;
        var sources = [];
        var skipped = 0;
        for (var i = 0; i < list.length; ++i) {
          var src = normRel(list[i]);
          if (src == null) return fail('BAD_PATH', '非法路径');
          if (!src) return fail('FORBIDDEN', '根目录不能移动');
          if (rootsPair.sameRoot && isInsideRel(target, src))
            return fail('FORBIDDEN', '不能把文件夹移动到自己的子孙');
          if (rootsPair.sameRoot && parentRelOf(src) === target) { skipped += 1; continue; }
          sources.push({ src: src, dest: joinRel(target, baseName(src)) });
        }
        if (!sources.length)
          return fail('NOOP', skipped ? '项目已在该文件夹中' : '没有要移动的项目');
        var skippedConflict = 0;
        for (var j = 0; j < sources.length; ++j) {
          var s = sources[j];
          if (samePhysicalPath(absoluteOf(srcRec, s.src), absoluteOf(dstRec, s.dest))) {
            skippedConflict += 1;
            continue;
          }
          var plan = await resolveConflictDestIn(dstRec, s.dest, opts.conflict || '');
          if (plan.skip) { skippedConflict += 1; continue; }
          if (rootsPair.sameRoot && plan.dest === s.src) { skippedConflict += 1; continue; }
          var io = {
            signal: opts.signal || null,
            onProgress: opts.onProgress || null
          };
          if (rootsPair.sameRoot)
            await dstRec.handle.move(s.src, plan.dest, io);
          else
            await srcRec.handle.moveTo(dstRec.handle, s.src, plan.dest, io);
        }
        var entries = await dstRec.handle.list(target);
        return { ok: true, entries: toEntries(entries), skipped: skippedConflict };
      });
    },
    checkConflicts: function (rels, targetRel) {
      var target = normRel(targetRel);
      if (target == null) return Promise.resolve(fail('BAD_PATH', '非法目标路径'));
      var list = Array.isArray(rels) ? rels : [rels];
      return guard(async function () {
        var dstRec = currentRoot();
        var conflicts = [];
        for (var i = 0; i < list.length; ++i) {
          var src = normRel(list[i]);
          if (src == null) return fail('BAD_PATH', '非法路径');
          if (!src) return fail('FORBIDDEN', '根目录不能操作');
          var dest = joinRel(target, baseName(src));
          if (await relExistsIn(dstRec, dest)) {
            conflicts.push({ source: src, dest: dest, name: baseName(src) });
          }
        }
        return { ok: true, conflicts: conflicts, target: target };
      });
    },
    report: function (data) {
      try {
        if (host.__test && typeof host.__test.report === 'function')
          return Promise.resolve(host.__test.report('file-manager-native', data));
      } catch (err) {}
      return Promise.resolve({ ok: true, skipped: true });
    },
    diag: function (text) { diag(text); return Promise.resolve({ ok: true }); }
  };

  var win = host.window.current;
  var hostWindow = {
    minimize: function () { return win.minimize().then(function () { return { ok: true }; }); },
    toggleMaximize: function () {
      return win.getState().then(function (st) {
        return st && st.maximized ? win.restore() : win.maximize();
      }).then(function () { return win.getState(); }).then(function (st) {
        return { ok: true, maximized: !!(st && st.maximized) };
      });
    },
    close: function () { return win.close(); },
    state: function () {
      return win.getState().then(function (st) {
        return { ok: true, maximized: !!(st && st.maximized), minimized: !!(st && st.minimized) };
      });
    }
  };

  return {
    canceled: false,
    hostFs: hostFs,
    hostWindow: hostWindow,
    rootName: activeRoot ? activeRoot.name : ''
  };
}