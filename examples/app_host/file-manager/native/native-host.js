/*
 * native-host.js - app_host native API adapter for the file-manager view.
 *
 * No preload, no Electron shims: the view opens a directory through
 * host.dialog.openFolder and maps every operation onto the returned host.fs
 * directory handle. host.paths supplies the app-private data root used only
 * for diagnostics/last-selection display. host.window drives window controls.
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

function mapError(err) {
  var code = err && err.code ? String(err.code) : '';
  var msg = err && err.message ? String(err.message) : String(err || '');
  if (code === 'E_CAPABILITY') return fail('FORBIDDEN', msg || '路径超出根目录或无权限');
  if (code === 'E_BAD_ARG') return fail('BAD_PATH', msg || '非法路径');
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
    mtime: Math.round(Number(raw && raw.mtimeMs) || 0)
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
  var picked = await host.dialog.openFolder({ title: '选择要打开的文件夹' });
  if (!picked || picked.canceled || !picked.handle)
    return { canceled: true };

  var root = picked.handle;
  var rootName = root.name || baseName(String(root.path || '').replace(/\\/g, '/')) || '根目录';

  var dataRoot = null;
  try {
    await host.paths.data();
    dataRoot = await host.fs.root('data');
    if (dataRoot && typeof dataRoot.write === 'function') {
      dataRoot.write('last-root.txt', String(root.path || '')).catch(function () {});
    }
  } catch (err) {}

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
      mtime: Math.round(Number(st && st.mtimeMs) || 0)
    };
  }

  var hostFs = {
    init: function () {
      return guard(async function () {
        var entries = await root.list('');
        return { ok: true, rootName: rootName, entries: toEntries(entries) };
      });
    },
    list: function (rel) {
      var norm = normRel(rel);
      if (norm == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
      return guard(async function () {
        var entries = await root.list(norm);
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
        var st = await root.mkdir(target);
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
        var exists = false;
        try {
          await root.stat(target);
          exists = true;
        } catch (e) {
          if (!e || e.code !== 'E_IO' || !/not found/i.test(String(e.message || '')))
            throw e;
        }
        if (exists) return fail('CONFLICT', '同名的文件或文件夹已存在');
        await root.write(target, '');
        var st = await root.stat(target);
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
        var st = await root.rename(src, target);
        return { ok: true, entry: entryFromStat(target, st) };
      });
    },
    remove: function (rels) {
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
      return guard(async function () {
        for (var m = 0; m < chosen.length; ++m) await root.remove(chosen[m]);
        return { ok: true, removed: chosen };
      });
    },
    copy: function (rels, targetRel) {
      var target = normRel(targetRel);
      if (target == null) return Promise.resolve(fail('BAD_PATH', '非法目标路径'));
      var list = Array.isArray(rels) ? rels : [rels];
      if (!list.length) return Promise.resolve(fail('NOT_FOUND', '没有要复制的项目'));
      var sources = [];
      for (var i = 0; i < list.length; ++i) {
        var src = normRel(list[i]);
        if (src == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
        if (!src) return Promise.resolve(fail('FORBIDDEN', '根目录不能复制'));
        if (isInsideRel(target, src))
          return Promise.resolve(fail('FORBIDDEN', '不能把文件夹复制进自己的子孙'));
        sources.push({ src: src, dest: joinRel(target, baseName(src)) });
      }
      return guard(async function () {
        var done = [];
        try {
          for (var j = 0; j < sources.length; ++j) {
            var s = sources[j];
            await root.copy(s.src, s.dest);
            done.push(s.dest);
          }
        } catch (err) {
          for (var k = 0; k < done.length; ++k) {
            try { await root.remove(done[k]); } catch (ignore) {}
          }
          throw err;
        }
        var entries = await root.list(target);
        return { ok: true, entries: toEntries(entries) };
      });
    },
    move: function (rels, targetRel) {
      var target = normRel(targetRel);
      if (target == null) return Promise.resolve(fail('BAD_PATH', '非法目标路径'));
      var list = Array.isArray(rels) ? rels : [rels];
      if (!list.length) return Promise.resolve(fail('NOT_FOUND', '没有要移动的项目'));
      var sources = [];
      var skipped = 0;
      for (var i = 0; i < list.length; ++i) {
        var src = normRel(list[i]);
        if (src == null) return Promise.resolve(fail('BAD_PATH', '非法路径'));
        if (!src) return Promise.resolve(fail('FORBIDDEN', '根目录不能移动'));
        if (isInsideRel(target, src))
          return Promise.resolve(fail('FORBIDDEN', '不能把文件夹移动到自己的子孙'));
        if (parentRelOf(src) === target) { skipped += 1; continue; }
        sources.push({ src: src, dest: joinRel(target, baseName(src)) });
      }
      if (!sources.length)
        return Promise.resolve(fail('NOOP', skipped ? '项目已在该文件夹中' : '没有要移动的项目'));
      return guard(async function () {
        for (var j = 0; j < sources.length; ++j) {
          await root.move(sources[j].src, sources[j].dest);
        }
        var entries = await root.list(target);
        return { ok: true, entries: toEntries(entries) };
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

  return { canceled: false, hostFs: hostFs, hostWindow: hostWindow, rootName: rootName };
}