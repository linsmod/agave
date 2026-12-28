/*
 * host.js - native app_host API for new-style applications.
 *
 * Injected into a top-level View document at document_start (never into
 * iframes/Workers) and evaluated into the App Realm (main.js). Both realms get
 * the same global `host` object. All platform calls are asynchronous broker
 * envelopes; the host is the authority for capabilities and source identity.
 */
(function () {
  'use strict';

  var G = globalThis;

  if (G.host && G.host.__agaveHost)
    return;

  var CFG = G.__agaveHostConfig || {};
  if (typeof CFG === 'string') {
    try { CFG = JSON.parse(CFG); } catch (e) { CFG = {}; }
  }
  if (!CFG || typeof CFG !== 'object')
    CFG = {};
  var capabilities = (CFG.capabilities && typeof CFG.capabilities === 'object')
    ? CFG.capabilities : {};
  var nextId = 0;
  var pending = Object.create(null);

  function HostError(code, message, detail) {
    this.name = 'HostError';
    this.code = code || 'E_SERVICE';
    this.message = message || this.code;
    if (detail !== undefined)
      this.detail = detail;
    if (Error.captureStackTrace)
      Error.captureStackTrace(this, HostError);
    else {
      var err = Error(this.message);
      this.stack = err.stack;
    }
  }
  HostError.prototype = Object.create(Error.prototype);
  HostError.prototype.constructor = HostError;

  function makeError(e) {
    if (e instanceof HostError)
      return e;
    e = e || {};
    return new HostError(e.code || 'E_SERVICE', e.message || 'host call failed', e.detail);
  }

  function capabilityAllows(moduleName, methodName) {
    if (!Object.prototype.hasOwnProperty.call(capabilities, moduleName))
      return false;
    var v = capabilities[moduleName];
    if (v === true)
      return true;
    if (Array.isArray(v))
      return v.indexOf(methodName) !== -1;
    return false;
  }

  function sendEnvelope(env) {
    var raw = JSON.stringify(env);

    if (typeof G.agavePostMessage === 'function') {
      G.agavePostMessage(raw);
      return;
    }

    var native = G.__agaveAppNative;
    if (native && typeof native.call === 'function') {
      native.call('host.broker', raw);
      return;
    }

    throw new HostError('E_SERVICE', 'host broker transport unavailable');
  }

  function cleanupPending(id) {
    var entry = pending[id];
    if (!entry)
      return null;
    delete pending[id];
    if (entry.signal && entry.onAbort) {
      try { entry.signal.removeEventListener('abort', entry.onAbort); } catch (e) {}
    }
    return entry;
  }

  function invoke(moduleName, methodName, args, opts) {
    opts = opts || {};

    if (!opts.skipLocalCapability &&
        !(moduleName === 'app' && methodName === 'info') &&
        !capabilityAllows(moduleName, methodName)) {
      return Promise.reject(new HostError(
        'E_CAPABILITY',
        'capability not declared: ' + moduleName + '.' + methodName));
    }

    var id = ++nextId;
    var signal = opts.signal || null;

    if (signal && signal.aborted)
      return Promise.reject(new HostError('E_CANCELLED', 'request already aborted'));

    return new Promise(function (resolve, reject) {
      var entry = { resolve: resolve, reject: reject, signal: signal, onAbort: null };
      pending[id] = entry;

      if (signal) {
        entry.onAbort = function () {
          if (!pending[id])
            return;
          try {
            sendEnvelope({ id: id, kind: 'cancel', reason: 'user-abort' });
          } catch (e) {}
          /* Host answers the cancelled request with E_CANCELLED. */
        };
        try { signal.addEventListener('abort', entry.onAbort); } catch (e2) {}
      }

      try {
        sendEnvelope({
          id: id,
          kind: 'req',
          module: moduleName,
          method: methodName,
          args: Array.isArray(args) ? args : []
        });
      } catch (err) {
        cleanupPending(id);
        reject(makeError(err));
      }
    });
  }

  var eventListeners = Object.create(null);

  function deliver(raw) {
    var msg;

    try {
      msg = JSON.parse(typeof raw === 'string' ? raw : String(raw));
    } catch (e) {
      return;
    }

    if (!msg || typeof msg !== 'object')
      return;

    if (msg.kind === 'resp') {
      var entry = cleanupPending(msg.id);
      if (!entry)
        return;
      if (msg.ok)
        entry.resolve(msg.result);
      else
        entry.reject(makeError(msg.error));
      return;
    }

    if (msg.kind === 'event') {
      var list = eventListeners[msg.name];
      if (!list || !list.length)
        return;
      var payload = msg.payload;
      var copy = list.slice(0);
      for (var i = 0; i < copy.length; ++i) {
        try { copy[i](payload); } catch (e2) {}
      }
    }
  }

  G.__agaveHostDeliver = deliver;

  function req(moduleName, methodName, args, opts) {
    return invoke(moduleName, methodName, args || [], opts || {});
  }

  var host = {};

  host.HostError = HostError;

  host.app = {
    info: function () { return req('app', 'info', []); },
    quit: function () { return req('app', 'quit', []); }
  };

  host.window = {
    open: function (options) { return req('window', 'open', [options || {}]); }
  };

  host.paths = {
    data: function () { return req('paths', 'data', []); },
    cache: function () { return req('paths', 'cache', []); },
    logs: function () { return req('paths', 'logs', []); },
    temp: function () { return req('paths', 'temp', []); },
    resources: function () { return req('paths', 'resources', []); }
  };

  host.secrets = {
    get: function (key) { return req('secrets', 'get', [String(key)]); },
    set: function (key, value) { return req('secrets', 'set', [String(key), String(value)]); },
    delete: function (key) { return req('secrets', 'delete', [String(key)]); },
    has: function (key) { return req('secrets', 'has', [String(key)]); },
    clear: function () { return req('secrets', 'clear', []); }
  };

  host.dialog = {
    openFile: function (opts) { return req('dialog', 'openFile', [opts || {}]); },
    openFolder: function (opts) { return req('dialog', 'openFolder', [opts || {}]); },
    saveFile: function (opts) { return req('dialog', 'saveFile', [opts || {}]); }
  };

  host.log = {
    info: function (msg) { return req('log', 'info', [String(msg)]); },
    warn: function (msg) { return req('log', 'warn', [String(msg)]); },
    error: function (msg) { return req('log', 'error', [String(msg)]); }
  };

  host.native = {
    load: function (name) { return req('native', 'load', [String(name)]); }
  };

  host.shell = {
    openExternal: function (url, opts) {
      return req('shell', 'openExternal', [String(url)], opts || {});
    }
  };

  host.lifecycle = {
    on: function (name, fn) {
      var list = eventListeners['lifecycle.' + String(name)] ||
                 (eventListeners['lifecycle.' + String(name)] = []);
      list.push(fn);
      return function () {
        var idx = list.indexOf(fn);
        if (idx !== -1) list.splice(idx, 1);
      };
    }
  };

  host.services = {
    provide: function () {
      return Promise.reject(new HostError('E_CAPABILITY', 'host.services is not available in this build'));
    }
  };

  if (CFG.testApi) {
    host.__test = {
      report: function (tag, data) {
        return invoke('__test', 'report', [String(tag), data === undefined ? null : data],
                      { skipLocalCapability: true });
      },
      delay: function (ms, opts) {
        opts = opts || {};
        return invoke('__test', 'delay', [Number(ms) || 0],
                      { signal: opts.signal || null, skipLocalCapability: true });
      },
      rawCall: function (moduleName, methodName, args) {
        return invoke(String(moduleName), String(methodName), Array.isArray(args) ? args : [],
                      { skipLocalCapability: true });
      }
    };
  }

  host.__agaveHost = true;
  host.realm = CFG.realm || 'view';

  G.host = host;
})();