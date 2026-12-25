'use strict';

/* app_host 本地文件管理器示例：宿主侧（App Realm），只暴露单根目录沙箱文件系统。 */

var electron = require('electron');
var app = electron.app;
var BrowserWindow = electron.BrowserWindow;
var ipcMain = electron.ipcMain;

var fs = require('fs');
var path = require('path');
var os = require('os');

var mainWindow = null;
var rootAbs = '';
var rootName = '';

function hostLog(text) {
  try {
    if (globalThis.__agaveAppNative) {
      globalThis.__agaveAppNative.call('log', JSON.stringify({ text: '[fm] ' + String(text == null ? '' : text) }));
    }
  } catch (err) {}
}

function diag(text) {
  var line = String(text == null ? '' : text);
  hostLog(line);
  var file = process.env.AGAVE_FM_DIAG;
  if (!file) return;
  try {
    var prev = fs.existsSync(file) ? fs.readFileSync(file, 'utf8') : '';
    fs.writeFileSync(file, prev + line + '\n');
  } catch (err) {
    hostLog('diag write failed (' + file + '): ' + ((err && err.message) || err));
  }
}

function fail(code, message) {
  return { ok: false, code: code, message: message };
}

function mapError(err) {
  var code = err && (err.code || err.errno);
  if (code === 'ENOENT') return fail('NOT_FOUND', '文件或文件夹不存在');
  if (code === 'EACCES' || code === 'EPERM') return fail('PERMISSION', '没有访问权限');
  if (code === 'EEXIST') return fail('CONFLICT', '目标已存在');
  if (code === 'ENOTEMPTY') return fail('CONFLICT', '目录不是空的');
  if (code === 'ENOTDIR') return fail('NOT_A_FOLDER', '目标不是文件夹');
  if (code === 'EBUSY') return fail('BUSY', '文件正被其他程序占用');
  return fail('IO_ERROR', (err && err.message) || String(err));
}

function handle(channel, fn) {
  ipcMain.handle(channel, function (event) {
    var args = Array.prototype.slice.call(arguments, 1);
    try {
      return Promise.resolve(fn.apply(null, args)).then(function (result) {
        return result;
      }, function (err) {
        diag(channel + ' failed: ' + ((err && err.stack) || err));
        return mapError(err);
      });
    } catch (err) {
      diag(channel + ' threw: ' + ((err && err.stack) || err));
      return Promise.resolve(mapError(err));
    }
  });
}

/* ── 路径与名称校验 ─────────────────────────────────────────── */

function normRel(input) {
  if (input == null) input = '';
  if (typeof input !== 'string') return null;
  if (input.indexOf('\0') >= 0) return null;
  var s = input.replace(/\\/g, '/');
  if (/^[A-Za-z]:/.test(s) || s.charAt(0) === '/') return null;
  var parts = s.split('/');
  var out = [];
  for (var i = 0; i < parts.length; i++) {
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

function isInside(root, target) {
  var rel = path.relative(root, target);
  if (rel === '') return true;
  if (rel === '..') return false;
  if (rel.indexOf('..' + path.sep) === 0) return false;
  if (path.isAbsolute(rel)) return false;
  return true;
}

function absForNorm(norm) {
  if (!norm) return rootAbs;
  var parts = norm.split('/');
  var out = rootAbs;
  for (var i = 0; i < parts.length; i++) out = path.join(out, parts[i]);
  return out;
}

function resolveExisting(rel) {
  var norm = normRel(rel);
  if (norm == null) return fail('BAD_PATH', '非法路径');
  var abs = absForNorm(norm);
  if (!fs.existsSync(abs)) return fail('NOT_FOUND', '目标不存在');
  var real = fs.realpathSync(abs);
  if (!isInside(rootAbs, real)) return fail('FORBIDDEN', '路径超出根目录');
  return { ok: true, norm: norm, abs: real };
}

function resolveDir(rel) {
  var res = resolveExisting(rel);
  if (!res.ok) return res;
  var st = fs.lstatSync(res.abs);
  if (!st.isDirectory()) return fail('NOT_A_FOLDER', '目标不是文件夹');
  return res;
}

/* 异步直读路径：readdir/lstat/realpath 走宿主 libuv 异步 fs，不阻塞 App Realm。 */
async function resolveExistingAsync(rel) {
  var norm = normRel(rel);
  if (norm == null) return fail('BAD_PATH', '非法路径');
  var abs = absForNorm(norm);
  var real;
  try {
    real = await fs.promises.realpath(abs);
  } catch (err) {
    return mapError(err);
  }
  if (!isInside(rootAbs, real)) return fail('FORBIDDEN', '路径超出根目录');
  return { ok: true, norm: norm, abs: real };
}

async function resolveDirAsync(rel) {
  var res = await resolveExistingAsync(rel);
  if (!res.ok) return res;
  // 不再单独 lstat 判断目录：readdir 遇到文件会返回 ENOTDIR，由 mapError 统一映射。
  return res;
}

function mtimeOf(st) {
  if (st && typeof st.mtimeMs === 'number') return Math.round(st.mtimeMs);
  if (st && st.mtime && typeof st.mtime.getTime === 'function') return st.mtime.getTime();
  return 0;
}

function describe(abs, norm) {
  var st = fs.lstatSync(abs);
  var isDir = st.isDirectory();
  return {
    name: path.basename(abs),
    rel: norm,
    kind: isDir ? 'folder' : 'file',
    size: isDir ? 0 : Math.max(0, Number(st.size) || 0),
    mtime: mtimeOf(st),
  };
}

function relOf(parentNorm, name) {
  return parentNorm ? parentNorm + '/' + name : name;
}

async function listEntries(normDir, absDir) {
  var list = await fs.promises.readdir(absDir, { withFileTypes: true });
  var results = new Array(list.length);
  var next = 0;
  // 大目录限制并发 lstat 数量，避免一次压满线程池/堆内存；readdir 本身已异步。
  var CONCURRENCY = 32;
  async function worker() {
    while (true) {
      var idx = next++;
      if (idx >= list.length) return;
      var d = list[idx];
      var name = d && d.name != null ? String(d.name) : '';
      if (!name) continue;
      if (d && typeof d.isSymbolicLink === 'function' && d.isSymbolicLink()) continue;
      var childAbs = path.join(absDir, name);
      var st;
      try {
        st = await fs.promises.lstat(childAbs);
      } catch (err) {
        continue;
      }
      if (!st || (st.isSymbolicLink && st.isSymbolicLink())) continue;
      var isDir = st.isDirectory();
      var isFile = st.isFile();
      if (!isDir && !isFile) continue;
      results[idx] = {
        name: name,
        rel: relOf(normDir, name),
        kind: isDir ? 'folder' : 'file',
        size: isDir ? 0 : Math.max(0, Number(st.size) || 0),
        mtime: mtimeOf(st),
      };
    }
  }
  var workers = [];
  var count = Math.min(CONCURRENCY, list.length);
  for (var w = 0; w < count; w++) workers.push(worker());
  await Promise.all(workers);
  var out = [];
  for (var j = 0; j < results.length; j++) {
    if (results[j]) out.push(results[j]);
  }
  return out;
}

function copyPath(src, dst) {
  var st = fs.lstatSync(src);
  if (st.isSymbolicLink && st.isSymbolicLink()) return;
  if (st.isDirectory()) {
    fs.mkdirSync(dst);
    var entries = fs.readdirSync(src, { withFileTypes: true });
    for (var i = 0; i < entries.length; i++) {
      var name = entries[i].name;
      var s = path.join(src, name);
      var sst = fs.lstatSync(s);
      if (sst.isSymbolicLink && sst.isSymbolicLink()) continue;
      copyPath(s, path.join(dst, name));
    }
    return;
  }
  if (st.isFile()) {
    fs.copyFileSync(src, dst);
    return;
  }
  throw new Error('不支持的文件类型：' + path.basename(src));
}

function removePath(abs) {
  var st = fs.lstatSync(abs);
  if (st.isDirectory()) fs.rmSync(abs, { recursive: true, force: false });
  else fs.unlinkSync(abs);
}

/* ── 根目录初始化 ───────────────────────────────────────────── */

function initRoot() {
  var selftest = process.env.AGAVE_FM_SELFTEST === '1';
  var configured = process.env.AGAVE_FM_ROOT || '';
  var base = configured || (selftest ? path.join(os.tmpdir(), 'agave-fm-selftest-root') : os.homedir());
  var resolved = path.resolve(base);
  if (!fs.existsSync(resolved)) throw new Error('根目录不存在：' + resolved);
  var st = fs.statSync(resolved);
  if (!st.isDirectory()) throw new Error('根路径不是目录：' + resolved);
  rootAbs = fs.realpathSync(resolved);
  rootName = path.basename(rootAbs) || rootAbs;
  diag('root=' + rootAbs + (process.env.AGAVE_FM_SELFTEST === '1' ? ' selftest=1' : ''));
}

/* ── IPC 注册 ───────────────────────────────────────────────── */

function registerHandlers() {
  handle('fm:init', async function () {
    try {
      var entries = await listEntries('', rootAbs);
      return { ok: true, rootName: rootName, entries: entries };
    } catch (err) {
      return mapError(err);
    }
  });

  handle('fm:list', async function (rel) {
    var dir = await resolveDirAsync(rel);
    if (!dir.ok) return dir;
    try {
      return { ok: true, entries: await listEntries(dir.norm, dir.abs) };
    } catch (err) {
      return mapError(err);
    }
  });

  handle('fm:mkdir', function (relDir, name) {
    var dir = resolveDir(relDir);
    if (!dir.ok) return dir;
    var safe = safeName(name);
    if (!safe) return fail('BAD_NAME', '文件夹名称不合法');
    var target = path.join(dir.abs, safe);
    if (fs.existsSync(target)) return fail('CONFLICT', '同名的文件或文件夹已存在');
    fs.mkdirSync(target);
    return { ok: true, entry: describe(target, relOf(dir.norm, safe)) };
  });

  handle('fm:createFile', function (relDir, name) {
    var dir = resolveDir(relDir);
    if (!dir.ok) return dir;
    var safe = safeName(name);
    if (!safe) return fail('BAD_NAME', '文件名称不合法');
    var target = path.join(dir.abs, safe);
    if (fs.existsSync(target)) return fail('CONFLICT', '同名的文件或文件夹已存在');
    fs.writeFileSync(target, '');
    return { ok: true, entry: describe(target, relOf(dir.norm, safe)) };
  });

  handle('fm:rename', function (rel, newName) {
    var src = resolveExisting(rel);
    if (!src.ok) return src;
    if (!src.norm) return fail('FORBIDDEN', '根目录不能重命名');
    var safe = safeName(newName);
    if (!safe) return fail('BAD_NAME', '名称不合法');
    if (safe === path.basename(src.abs)) return fail('NOOP', '名称未改变');
    var target = path.join(path.dirname(src.abs), safe);
    if (fs.existsSync(target)) return fail('CONFLICT', '同名的文件或文件夹已存在');
    fs.renameSync(src.abs, target);
    var slash = src.norm.lastIndexOf('/');
    var parentNorm = slash < 0 ? '' : src.norm.slice(0, slash);
    return { ok: true, entry: describe(target, relOf(parentNorm, safe)) };
  });

  handle('fm:remove', function (rels) {
    var list = Array.isArray(rels) ? rels : [rels];
    if (!list.length) return fail('NOT_FOUND', '没有要删除的项目');
    var resolved = [];
    for (var i = 0; i < list.length; i++) {
      var res = resolveExisting(list[i]);
      if (!res.ok) return res;
      if (!res.norm) return fail('FORBIDDEN', '根目录不能删除');
      resolved.push(res);
    }
    resolved.sort(function (a, b) { return a.norm.length - b.norm.length; });
    var chosen = [];
    for (var j = 0; j < resolved.length; j++) {
      var item = resolved[j];
      var covered = false;
      for (var k = 0; k < chosen.length; k++) {
        var parent = chosen[k].norm;
        if (item.norm === parent || item.norm.indexOf(parent + '/') === 0) {
          covered = true;
          break;
        }
      }
      if (!covered) chosen.push(item);
    }
    for (var m = 0; m < chosen.length; m++) removePath(chosen[m].abs);
    return { ok: true, removed: chosen.map(function (c) { return c.norm; }) };
  });

  handle('fm:copy', function (rels, targetRel) {
    var target = resolveDir(targetRel);
    if (!target.ok) return target;
    var list = Array.isArray(rels) ? rels : [rels];
    if (!list.length) return fail('NOT_FOUND', '没有要复制的项目');
    var sources = [];
    for (var i = 0; i < list.length; i++) {
      var src = resolveExisting(list[i]);
      if (!src.ok) return src;
      if (!src.norm) return fail('FORBIDDEN', '根目录不能复制');
      var st = fs.lstatSync(src.abs);
      if (st.isDirectory()) {
        if (target.abs === src.abs || isInside(src.abs, target.abs)) {
          return fail('FORBIDDEN', '不能把文件夹复制进自己的子孙');
        }
      }
      var dest = path.join(target.abs, path.basename(src.abs));
      if (fs.existsSync(dest)) return fail('CONFLICT', '目标文件夹里已有同名项目');
      sources.push({ src: src, dest: dest, kind: st.isDirectory() ? 'folder' : 'file' });
    }
    var done = [];
    try {
      for (var j = 0; j < sources.length; j++) {
        var s = sources[j];
        if (fs.existsSync(s.dest)) return fail('CONFLICT', '目标文件夹里已有同名项目');
        copyPath(s.src.abs, s.dest);
        done.push(s.dest);
      }
    } catch (err) {
      for (var k = 0; k < done.length; k++) {
        try { removePath(done[k]); } catch (ignore) {}
      }
      throw err;
    }
    return listEntries(target.norm, target.abs).then(function (entries) {
      return { ok: true, entries: entries };
    });
  });

  handle('fm:move', function (rels, targetRel) {
    var target = resolveDir(targetRel);
    if (!target.ok) return target;
    var list = Array.isArray(rels) ? rels : [rels];
    if (!list.length) return fail('NOT_FOUND', '没有要移动的项目');
    var sources = [];
    for (var i = 0; i < list.length; i++) {
      var src = resolveExisting(list[i]);
      if (!src.ok) return src;
      if (!src.norm) return fail('FORBIDDEN', '根目录不能移动');
      var st = fs.lstatSync(src.abs);
      if (st.isDirectory()) {
        if (target.abs === src.abs || isInside(src.abs, target.abs)) {
          return fail('FORBIDDEN', '不能把文件夹移动到自己的子孙');
        }
      }
      var dest = path.join(target.abs, path.basename(src.abs));
      if (dest === src.abs) continue;
      if (fs.existsSync(dest)) return fail('CONFLICT', '目标文件夹里已有同名项目');
      sources.push({ src: src, dest: dest, kind: st.isDirectory() ? 'folder' : 'file' });
    }
    if (!sources.length) return fail('NOOP', '项目已在该文件夹中');
    for (var j = 0; j < sources.length; j++) {
      var s = sources[j];
      if (fs.existsSync(s.dest)) return fail('CONFLICT', '目标文件夹里已有同名项目');
      try {
        fs.renameSync(s.src.abs, s.dest);
      } catch (err) {
        if (err && err.code === 'EXDEV') {
          copyPath(s.src.abs, s.dest);
          removePath(s.src.abs);
        } else {
          throw err;
        }
      }
    }
    return listEntries(target.norm, target.abs).then(function (entries) {
      return { ok: true, entries: entries };
    });
  });

  handle('fm:window', function (action) {
    if (!mainWindow) return { ok: false, code: 'NO_WINDOW', message: '窗口不存在' };
    if (action === 'minimize') {
      mainWindow.minimize();
    } else if (action === 'toggleMaximize') {
      if (mainWindow.isMaximized()) mainWindow.unmaximize();
      else mainWindow.maximize();
    } else if (action === 'maximize') {
      mainWindow.maximize();
    } else if (action === 'unmaximize') {
      mainWindow.unmaximize();
    } else if (action === 'close') {
      mainWindow.close();
    } else if (action !== 'state') {
      return fail('BAD_ACTION', '未知窗口操作');
    }
    return { ok: true, maximized: !!mainWindow.isMaximized() };
  });

  handle('fm:report', function (data) {
    var file = process.env.AGAVE_FM_REPORT;
    if (!file) return { ok: true, skipped: true };
    fs.writeFileSync(file, JSON.stringify(data == null ? null : data, null, 2));
    return { ok: true };
  });

  handle('fm:diag', function (text) {
    var file = process.env.AGAVE_FM_DIAG;
    if (!file) return { ok: true, skipped: true };
    fs.appendFileSync(file, String(text == null ? '' : text) + '\n');
    return { ok: true };
  });
}

/* ── 应用启动 ───────────────────────────────────────────────── */

try {
  initRoot();
  registerHandlers();

  app.whenReady().then(function () {
    mainWindow = new BrowserWindow({
      width: 1120,
      height: 720,
      minWidth: 720,
      minHeight: 480,
      frame: false,
      show: true,
      title: '文件管理器',
      backgroundColor: '#ffffff',
      webPreferences: {
        preload: __dirname + '/preload.js',
      },
    });

    var pagePath = __dirname + '/web/apps/file-manager/index.html';
    var bootQuery = '';
    if (process.env.AGAVE_FM_SELFTEST === '1') bootQuery = '?hostselftest=1&fast=1';
    else if (process.env.AGAVE_FM_BOOTPROBE === '1') bootQuery = '?bootprobe=1&fast=1';
        if (bootQuery) {
      var fileUrl = 'file:///' + String(pagePath).replace(/\\/g, '/');
      mainWindow.loadURL(encodeURI(fileUrl).replace(/#/g, '%23').replace(/\?/g, '%3F') + bootQuery);
    } else {
      mainWindow.loadFile(pagePath);
    }

    mainWindow.on('closed', function () {
      mainWindow = null;
    });
  }).then(null, function (err) {
    diag('app start failed: ' + ((err && err.stack) || err));
  });
} catch (err) {
  diag('init failed: ' + ((err && err.stack) || err));
}