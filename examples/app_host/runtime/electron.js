/*
 * electron.js - Electron main-process compatibility layer for agave_app.
 *
 * The app's main.js runs unchanged against this module. Everything that
 * crosses into native host code goes through globalThis.__agaveAppNative.call
 * (a synchronous string-in/string-out bridge, so JSON is the payload format).
 */
'use strict';

var native = globalThis.__agaveAppNative;
var config = JSON.parse(globalThis.__agaveAppConfig || '{}');

function hostCall(op, arg) {
  var payload;

  if (op === 'view.send')
    payload = String(arg);
  else
    payload = JSON.stringify(arg === undefined ? null : arg);

  var raw = native.call(op, payload);

  if (typeof raw !== 'string' || !raw)
    return {};

  try {
    return JSON.parse(raw);
  } catch (err) {
    return {};
  }
}

function errorText(err) {
  if (!err)
    return 'unknown error';
  if (typeof err === 'string')
    return err;
  return String(err.message || err);
}

/* ---------- tiny EventEmitter (the app only needs on/once/emit/off) ---------- */

function Emitter() {
  this._events = Object.create(null);
}

Emitter.prototype.on = function (event, fn) {
  if (!this._events[event])
    this._events[event] = [];
  this._events[event].push(fn);
  return this;
};

Emitter.prototype.addListener = Emitter.prototype.on;

Emitter.prototype.once = function (event, fn) {
  var self = this;

  function wrapper() {
    self.removeListener(event, wrapper);
    return fn.apply(self, arguments);
  }

  wrapper.__original = fn;
  return this.on(event, wrapper);
};

Emitter.prototype.removeListener = function (event, fn) {
  var list = this._events[event];

  if (!list)
    return this;

  for (var i = list.length - 1; i >= 0; --i) {
    if (list[i] === fn || list[i].__original === fn) {
      list.splice(i, 1);
      break;
    }
  }

  return this;
};

Emitter.prototype.off = Emitter.prototype.removeListener;

Emitter.prototype.removeAllListeners = function (event) {
  if (event === undefined)
    this._events = Object.create(null);
  else
    delete this._events[event];
  return this;
};

Emitter.prototype.listenerCount = function (event) {
  var list = this._events[event];
  return list ? list.length : 0;
};

Emitter.prototype.listeners = function (event) {
  return (this._events[event] || []).slice(0);
};

Emitter.prototype.emit = function (event) {
  var list = this._events[event];

  if (!list || !list.length)
    return false;

  var args = Array.prototype.slice.call(arguments, 1);
  var copy = list.slice(0);

  for (var i = 0; i < copy.length; ++i) {
    try {
      copy[i].apply(this, args);
    } catch (err) {
      g_log('listener for "' + event + '" threw: ' + errorText(err));
    }
  }

  return true;
};

function g_log(text) {
  try {
    native.call('log', JSON.stringify({ text: String(text) }));
  } catch (err) {
    /* logging must never throw */
  }
}

/* ---------- windows ---------- */

var nextWindowSerial = 0;
var byId = Object.create(null);
var windows = [];

function makeWebContents(win) {
  var wc = new Emitter();

  wc.send = function (channel) {
    var args = Array.prototype.slice.call(arguments, 1);
    var envelope = { __agaveApp: 1, t: 'event', channel: channel, args: args };

    try {
      hostCall('view.send', JSON.stringify(envelope));
    } catch (err) {
      g_log('webContents.send failed: ' + errorText(err));
    }
  };

  wc.setWindowOpenHandler = function (handler) {
    win._windowOpenHandler = handler;
    return function () {};
  };

  wc.openDevTools = function () {};
  wc.closeDevTools = function () {};
  wc.reload = function () { hostCall('window.reload', { id: win.id }); };
  wc.isDestroyed = function () { return win._destroyed; };
  wc.setAudioMuted = function () {};
  wc.setVisualZoomLevelLimits = function () { return Promise.resolve(); };
  wc.getZoomFactor = function () { return 1; };
  wc.setZoomFactor = function () {};
  wc.executeJavaScript = function () { return Promise.resolve(undefined); };

  return wc;
}

function BrowserWindow(options) {
  Emitter.call(this);

  options = options || {};

  var req = {
    width: options.width || 800,
    height: options.height || 600,
    minWidth: options.minWidth || 0,
    minHeight: options.minHeight || 0,
    title: options.title || '',
    icon: options.icon || '',
    backgroundColor: options.backgroundColor || '',
    show: options.show !== false,
    frame: options.frame !== false,
    resizable: options.resizable !== false,
    preload: (options.webPreferences && options.webPreferences.preload) || ''
  };

  var res = hostCall('window.create', req);

  this.id = res.id || (++nextWindowSerial);
  this._destroyed = false;
  this._maximized = false;
  this._options = options;
  this._windowOpenHandler = null;
  this.webContents = makeWebContents(this);

  byId[this.id] = this;
  windows.push(this);

  if (req.show) {
    /* native window.create already showed it */
    this._maximized = !!hostCall('window.isMaximized', { id: this.id }).maximized;
  }
}

BrowserWindow.prototype = Object.create(Emitter.prototype);
BrowserWindow.prototype.constructor = BrowserWindow;

BrowserWindow.prototype.loadFile = function (filePath) {
  hostCall('window.loadFile', { id: this.id, path: String(filePath) });
  return Promise.resolve();
};

BrowserWindow.prototype.loadURL = function (url) {
  hostCall('window.loadURL', { id: this.id, url: String(url) });
  return Promise.resolve();
};

BrowserWindow.prototype.show = function () {
  hostCall('window.show', { id: this.id });
};

BrowserWindow.prototype.showInactive = BrowserWindow.prototype.show;

BrowserWindow.prototype.hide = function () {
  hostCall('window.hide', { id: this.id });
};

BrowserWindow.prototype.minimize = function () {
  hostCall('window.minimize', { id: this.id });
};

BrowserWindow.prototype.maximize = function () {
  hostCall('window.maximize', { id: this.id });
  this._maximized = true;
};

BrowserWindow.prototype.unmaximize = function () {
  hostCall('window.unmaximize', { id: this.id });
  this._maximized = false;
};

BrowserWindow.prototype.isMaximized = function () {
  var r = hostCall('window.isMaximized', { id: this.id });
  this._maximized = !!r.maximized;
  return this._maximized;
};

BrowserWindow.prototype.isMinimized = function () {
  return false;
};

BrowserWindow.prototype.isFullScreen = function () {
  return false;
};

BrowserWindow.prototype.isDestroyed = function () {
  return this._destroyed;
};

BrowserWindow.prototype.close = function () {
  if (this._destroyed)
    return;
  hostCall('window.close', { id: this.id });
};

BrowserWindow.prototype.destroy = function () {
  this._destroyed = true;
  hostCall('window.destroy', { id: this.id });
};

BrowserWindow.prototype.focus = function () {
  hostCall('window.show', { id: this.id, focusOnly: true });
};

BrowserWindow.prototype.center = function () {};

BrowserWindow.prototype.setTitle = function (title) {
  hostCall('window.setTitle', { id: this.id, title: String(title == null ? '' : title) });
};

BrowserWindow.prototype.getTitle = function () {
  return this._title || '';
};

BrowserWindow.prototype.setBounds = function (bounds) {
  hostCall('window.setBounds', { id: this.id, bounds: bounds || {} });
};

BrowserWindow.prototype.getBounds = function () {
  var r = hostCall('window.getBounds', { id: this.id });
  return { x: r.x || 0, y: r.y || 0, width: r.width || 0, height: r.height || 0 };
};

BrowserWindow.getAllWindows = function () {
  return windows.filter(function (w) { return !w._destroyed; });
};

BrowserWindow.getFocusedWindow = function () {
  return windows.length ? windows[windows.length - 1] : null;
};

/* ---------- ipcMain ---------- */

var ipcHandlers = Object.create(null);
var ipcListeners = Object.create(null);

function sendReply(id, ok, result, error) {
  var env = { __agaveApp: 1, t: 'reply', id: id, ok: !!ok };

  if (ok)
    env.result = result === undefined ? null : result;
  else
    env.error = error || 'error';

  try {
    hostCall('view.send', JSON.stringify(env));
  } catch (err) {
    g_log('sendReply failed: ' + errorText(err));
  }
}

var ipcMain = new Emitter();

ipcMain.handle = function (channel, fn) {
  ipcHandlers[channel] = fn;
};

ipcMain.handleOnce = function (channel, fn) {
  ipcHandlers[channel] = function () {
    delete ipcHandlers[channel];
    return fn.apply(this, arguments);
  };
};

ipcMain.removeHandler = function (channel) {
  delete ipcHandlers[channel];
};

ipcMain.on = function (channel, fn) {
  if (!ipcListeners[channel])
    ipcListeners[channel] = [];
  ipcListeners[channel].push(fn);
  return ipcMain;
};

ipcMain.once = function (channel, fn) {
  function wrapper() {
    var list = ipcListeners[channel] || [];

    for (var i = list.length - 1; i >= 0; --i) {
      if (list[i] === wrapper)
        list.splice(i, 1);
    }

    return fn.apply(this, arguments);
  }

  wrapper.__original = fn;
  return ipcMain.on(channel, wrapper);
};

ipcMain.removeListener = function (channel, fn) {
  var list = ipcListeners[channel];

  if (!list)
    return ipcMain;

  for (var i = list.length - 1; i >= 0; --i) {
    if (list[i] === fn || list[i].__original === fn) {
      list.splice(i, 1);
      break;
    }
  }

  return ipcMain;
};

ipcMain.removeAllListeners = function (channel) {
  if (channel === undefined)
    ipcListeners = Object.create(null);
  else
    delete ipcListeners[channel];
  return ipcMain;
};

/* ---------- app ---------- */

var app = new Emitter();
var quitting = false;

app.whenReady = function () {
  return Promise.resolve(app);
};

app.setAppUserModelId = function (id) {
  try {
    hostCall('app.setAppUserModelId', { id: String(id) });
  } catch (err) {}
};

app.getVersion = function () {
  try {
    var r = hostCall('app.getVersion', {});
    return r.version || config.version || '0.0.0';
  } catch (err) {
    return config.version || '0.0.0';
  }
};

app.getName = function () {
  return config.name || 'app';
};

app.getAppPath = function () {
  return config.appDir;
};

app.getPath = function (name) {
  var r = hostCall('app.getPath', { name: String(name) });
  return r.path || '';
};

app.getFileIcon = function (filePath, options) {
  return new Promise(function (resolve) {
    var r = {};
    var url = '';

    try {
      r = hostCall('app.getFileIcon', { path: String(filePath) });
      url = (r && r.url) ? r.url : '';
    } catch (err) {
      url = '';
    }

    resolve({
      isEmpty: function () { return !url; },
      toDataURL: function () { return url; },
      getSize: function () { return { width: url ? 32 : 0, height: url ? 32 : 0 }; }
    });
  });
};

app.quit = function () {
  if (quitting)
    return;

  quitting = true;

  try {
    app.emit('before-quit', { preventDefault: function () {} });
    app.emit('will-quit', { preventDefault: function () {} });
    hostCall('app.quit', {});
    app.emit('quit', {});
  } catch (err) {
    g_log('app.quit failed: ' + errorText(err));
  }
};

app.exit = function (code) {
  try {
    hostCall('app.quit', { code: code || 0 });
  } catch (err) {}
};

app.relaunch = function () {};
app.disableHardwareAcceleration = function () {};
app.commandLine = { appendSwitch: function () {}, appendArgument: function () {} };

/* ---------- clipboard / shell ---------- */

var clipboard = {
  writeText: function (text) {
    hostCall('clipboard.writeText', { text: String(text == null ? '' : text) });
  },
  readText: function () {
    var r = hostCall('clipboard.readText', {});
    return r.text || '';
  }
};

var shell = {
  showItemInFolder: function (fullPath) {
    hostCall('shell.showItemInFolder', { path: String(fullPath == null ? '' : fullPath) });
  },
  openExternal: function (url) {
    var r = hostCall('shell.openExternal', { url: String(url == null ? '' : url) });
    return Promise.resolve(!!r.ok);
  },
  openPath: function (p) {
    return Promise.resolve('Not supported: ' + p);
  },
  trashItem: function () {
    return Promise.resolve();
  }
};

/* ---------- safeStorage (DPAPI, current Windows user) ---------- */

var safeStorage = {
  isEncryptionAvailable: function () {
    var r = {};
    try {
      r = hostCall('safeStorage.isAvailable', {});
    } catch (err) {}
    return !!(r && r.available);
  },
  encryptString: function (plainText) {
    var r = hostCall('safeStorage.encrypt', { text: String(plainText == null ? '' : plainText) });
    if (!r || !r.ok)
      throw new Error((r && r.error) || 'safeStorage.encryptString failed');
    return r.data;
  },
  decryptString: function (encrypted) {
    var data = typeof encrypted === 'string' ? encrypted : String(encrypted == null ? '' : encrypted);
    var r = hostCall('safeStorage.decrypt', { data: data });
    if (!r || !r.ok)
      throw new Error((r && r.error) || 'safeStorage.decryptString failed');
    return r.text;
  }
};

/* ---------- host -> app dispatch ---------- */

function handleViewMessage(raw) {
  var msg;

  try {
    msg = JSON.parse(typeof raw === 'string' ? raw : String(raw));
  } catch (err) {
    g_log('view message is not JSON');
    return;
  }

  if (!msg || msg.__agaveApp !== 1)
    return;

  if (msg.t === 'invoke') {
    var handler = ipcHandlers[msg.channel];

    if (!handler) {
      sendReply(msg.id, false, undefined, 'No handler registered for ' + msg.channel);
      return;
    }

    var args = Array.isArray(msg.args) ? msg.args : [];
    var event = { sender: null };
    var p;

    try {
      p = Promise.resolve(handler.apply(null, [event].concat(args)));
    } catch (err) {
      sendReply(msg.id, false, undefined, errorText(err));
      return;
    }

    p.then(function (result) {
      sendReply(msg.id, true, result);
    }, function (err) {
      sendReply(msg.id, false, undefined, errorText(err));
    });

    return;
  }

  if (msg.t === 'send') {
    var list = (ipcListeners[msg.channel] || []).slice(0);
    var args2 = Array.isArray(msg.args) ? msg.args : [];
    var event2 = { sender: null };

    for (var i = 0; i < list.length; ++i) {
      try {
        list[i].apply(null, [event2].concat(args2));
      } catch (err) {
        g_log('ipcMain listener threw: ' + errorText(err));
      }
    }
  }
}

function handleWindowEvent(raw) {
  var ev;

  try {
    ev = JSON.parse(typeof raw === 'string' ? raw : String(raw));
  } catch (err) {
    return;
  }

  var win = ev ? byId[ev.id] : null;

  if (!win)
    return;

  if (ev.type === 'maximize') {
    win._maximized = true;
    win.emit('maximize', {});
  } else if (ev.type === 'unmaximize') {
    win._maximized = false;
    win.emit('unmaximize', {});
  } else if (ev.type === 'ready-to-show') {
    win.emit('ready-to-show', {});
  } else if (ev.type === 'closed') {
    if (win._destroyed)
      return;

    win._destroyed = true;
    delete byId[win.id];

    for (var i = windows.length - 1; i >= 0; --i) {
      if (windows[i] === win)
        windows.splice(i, 1);
    }

    win.emit('closed', {});

    if (windows.length === 0) {
      app.emit('window-all-closed', {});
      if (app.listenerCount('window-all-closed') === 0)
        app.quit();
    }
  }
}

module.exports = {
  app: app,
  BrowserWindow: BrowserWindow,
  ipcMain: ipcMain,
  clipboard: clipboard,
  safeStorage: safeStorage,
  shell: shell,
  __handleViewMessage: handleViewMessage,
  __handleWindowEvent: handleWindowEvent
};