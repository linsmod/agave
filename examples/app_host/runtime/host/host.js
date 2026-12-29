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
  /* Collect -webkit-app-region drag/no-drag rectangles for new-style View
   * documents and report them to the host window so custom-frame
   * WM_NCHITTEST follows the page's actual CSS regions. Legacy apps get the
   * same scan from view_bridge.js; new-style Apps only inject host.js. */
  var dragScanTimer = 0;
  var lastDragPayload = '';

  function addDragRuleSelectors(rules, out, depth) {
    if (!rules || depth > 6)
      return;

    for (var i = 0; i < rules.length; ++i) {
      var rule = rules[i];

      if (!rule)
        continue;

      if (rule.selectorText && rule.style) {
        var value = '';

        try {
          value = String(rule.style.getPropertyValue('-webkit-app-region') ||
                          rule.style.webkitAppRegion || rule.style.appRegion || '');
        } catch (err) {}

        if (value !== '')
          out.push(rule.selectorText);
      }

      if (rule.cssRules)
        addDragRuleSelectors(rule.cssRules, out, depth + 1);
    }
  }

  function collectDragCandidates(doc) {
    var selectors = ['[style*="app-region"]'];
    var sheets = doc.styleSheets || [];

    for (var i = 0; i < sheets.length; ++i) {
      try {
        addDragRuleSelectors(sheets[i].cssRules, selectors, 0);
      } catch (err) {
        return doc.getElementsByTagName('*');
      }
    }

    if (selectors.length === 1)
      return [];

    var seen = [];
    var out = [];

    for (var s = 0; s < selectors.length; ++s) {
      var found;

      try {
        found = doc.querySelectorAll(selectors[s]);
      } catch (err2) {
        continue;
      }

      for (var j = 0; j < found.length; ++j) {
        var node = found[j];

        if (seen.indexOf(node) === -1) {
          seen.push(node);
          out.push(node);
        }
      }
    }

    return out;
  }

  function postDragRegions(payload) {
    var message = '__agb_drag_rects:' + payload;

    if (typeof G.agavePostMessage === 'function') {
      try {
        G.agavePostMessage(message);
        return;
      } catch (err) {}
    }

    var native = G.__agaveAppNative;
    if (native && typeof native.call === 'function') {
      try { native.call('host.broker', message); } catch (err2) {}
    }
  }

  function scanDragRegions() {
    var doc = G.document;

    if (!doc || typeof doc.getElementsByTagName !== 'function' ||
        typeof G.getComputedStyle !== 'function')
      return;

    var els = collectDragCandidates(doc);
    var drag = [];
    var noDrag = [];

    for (var i = 0; i < els.length; ++i) {
      var el = els[i];

      if (!el || typeof el.getBoundingClientRect !== 'function')
        continue;

      var region = '';

      try {
        var cs = G.getComputedStyle(el);
        region = cs ? String(cs.webkitAppRegion || '') : '';
        if (!region && cs && typeof cs.getPropertyValue === 'function')
          region = String(cs.getPropertyValue('-webkit-app-region') || '');
      } catch (err) {
        continue;
      }

      if (region !== 'drag' && region !== 'no-drag')
        continue;

      var r;

      try {
        r = el.getBoundingClientRect();
      } catch (err2) {
        continue;
      }

      if (!r || !(r.width > 0) || !(r.height > 0))
        continue;

      var rect = Math.round(r.left) + ',' + Math.round(r.top) + ',' +
                 Math.round(r.right) + ',' + Math.round(r.bottom);

      if (region === 'drag')
        drag.push(rect);
      else
        noDrag.push(rect);
    }

    var payload = 'drag=' + drag.join(';') + '|nodrag=' + noDrag.join(';');

    if (payload === lastDragPayload)
      return;

    lastDragPayload = payload;
    postDragRegions(payload);
  }

  function scheduleDragScan(delay) {
    if (dragScanTimer)
      return;

    dragScanTimer = setTimeout(function () {
      dragScanTimer = 0;
      scanDragRegions();
    }, delay || 0);
  }

  if (G.document) {
    var scheduleInitialDragScans = function () {
      scheduleDragScan(0);
      setTimeout(scanDragRegions, 350);
    };

    if (G.document.readyState === 'loading') {
      G.document.addEventListener('DOMContentLoaded', scheduleInitialDragScans);
    } else {
      scheduleInitialDragScans();
    }
  }

  if (typeof G.addEventListener === 'function') {
    G.addEventListener('load', function () { scheduleDragScan(0); });
    G.addEventListener('resize', function () { scheduleDragScan(120); });
  }

  var capabilities = (CFG.capabilities && typeof CFG.capabilities === 'object')
    ? CFG.capabilities : {};
  var nextId = 0;
  var pending = Object.create(null);
  var serviceRegistry = Object.create(null);
  var pendingServiceCalls = Object.create(null);
  var webRoutes = [];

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

  function capabilityDeclared(moduleName, methodName) {
    if (!Object.prototype.hasOwnProperty.call(capabilities, moduleName))
      return false;
    var v = capabilities[moduleName];
    if (v === true)
      return true;
    if (Array.isArray(v))
      return v.indexOf(methodName) !== -1;
    return false;
  }

  function capabilityAllows(moduleName, methodName) {
    if (moduleName === 'native' && methodName === 'load')
      return true; /* host enforces the manifest native file whitelist */
    if (capabilityDeclared(moduleName, methodName))
      return true;
    if (moduleName === 'fs' && methodName === 'unwatch')
      return capabilityDeclared('fs', 'watch');
    /* Cross-root handle methods reuse the copy/move capability names. */
    if (moduleName === 'fs' && methodName === 'copyTo')
      return capabilityDeclared('fs', 'copy');
    if (moduleName === 'fs' && methodName === 'moveTo')
      return capabilityDeclared('fs', 'move');
    if (moduleName === 'fs' && methodName === 'close') {
      return capabilityDeclared('fs', 'readText') || capabilityDeclared('fs', 'readBytes') ||
        capabilityDeclared('fs', 'write') || capabilityDeclared('fs', 'append') ||
        capabilityDeclared('fs', 'list') || capabilityDeclared('fs', 'stat') ||
        capabilityDeclared('fs', 'watch') || capabilityDeclared('fs', 'root') ||
        capabilityDeclared('fs', 'openRoot') || capabilityDeclared('fs', 'volumes') ||
        capabilityDeclared('fs', 'knownRoots') || capabilityDeclared('fs', 'trash') ||
        capabilityDeclared('fs', 'mkdir') || capabilityDeclared('fs', 'remove') ||
        capabilityDeclared('fs', 'rename') || capabilityDeclared('fs', 'move') ||
        capabilityDeclared('fs', 'copy');
    }
    return false;
  }

  function serviceCapabilityAllows(serviceName, methodOrEvent) {
    var v = capabilities.services;
    if (v === true)
      return true;
    if (!Array.isArray(v))
      return false;
    if (v.indexOf('*') !== -1 || v.indexOf(serviceName) !== -1)
      return true;
    return v.indexOf(serviceName + '.' + methodOrEvent) !== -1;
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
    if (entry.offProgress) {
      try { entry.offProgress(); } catch (e2) {}
      entry.offProgress = null;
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
    var timeoutMs = null;
    if (opts.timeoutMs !== undefined && opts.timeoutMs !== null) {
      timeoutMs = Number(opts.timeoutMs);
      if (!isFinite(timeoutMs) || timeoutMs <= 0 || timeoutMs > 300000) {
        return Promise.reject(new HostError(
          'E_BAD_ARG', 'timeoutMs must be a number in 1..300000'));
      }
    }

    if (signal && signal.aborted)
      return Promise.reject(new HostError('E_CANCELLED', 'request already aborted'));

    return new Promise(function (resolve, reject) {
      var entry = { resolve: resolve, reject: reject, signal: signal, onAbort: null,
                    offProgress: null };
      pending[id] = entry;

      if (typeof opts.onProgress === 'function') {
        entry.offProgress = addListener('fs.progress', function (payload) {
          if (!payload || payload.id !== id)
            return;
          var ev = {
            op: payload.op,
            phase: payload.phase,
            done: payload.done,
            total: payload.total,
            bytesDone: payload.bytesDone,
            bytesTotal: payload.bytesTotal,
            current: payload.current
          };
          try { opts.onProgress(ev); } catch (e) {}
        });
      }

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
        var env = {
          id: id,
          kind: 'req',
          module: moduleName,
          method: methodName,
          args: Array.isArray(args) ? args : []
        };
        if (timeoutMs !== null)
          env.timeoutMs = timeoutMs;
        sendEnvelope(env);
      } catch (err) {
        cleanupPending(id);
        reject(makeError(err));
      }
    });
  }

  var eventListeners = Object.create(null);

  function addListener(name, fn) {
    var list = eventListeners[name] || (eventListeners[name] = []);
    list.push(fn);
    return function () {
      var idx = list.indexOf(fn);
      if (idx !== -1) list.splice(idx, 1);
    };
  }

  function dispatchEvent(name, payload) {
    var list = eventListeners[name];
    if (!list || !list.length)
      return;
    var copy = list.slice(0);
    for (var i = 0; i < copy.length; ++i) {
      try { copy[i](payload); } catch (e) {}
    }
  }

  var currentWindow = null;

  function normalizeWindowFrame(value) {
    return value === 'system' ? 'system' : 'custom';
  }

  function normalizeWindowState(s) {
    s = s || {};
    return {
      minimized: s.minimized === true,
      maximized: s.maximized === true,
      fullscreen: s.fullscreen === true,
      focused: s.focused === true,
      visible: s.visible === true,
      closed: s.closed === true
    };
  }

  function applyWindowEvent(name, payload) {
    if (!currentWindow || !payload || payload.windowId !== currentWindow.id)
      return;
    var st = currentWindow.state;
    if (name === 'window.maximize') st.maximized = true;
    else if (name === 'window.unmaximize') st.maximized = false;
    else if (name === 'window.minimize') st.minimized = true;
    else if (name === 'window.restore') st.minimized = false;
    else if (name === 'window.enter-fullscreen') st.fullscreen = true;
    else if (name === 'window.leave-fullscreen') st.fullscreen = false;
    else if (name === 'window.focus') st.focused = true;
    else if (name === 'window.blur') st.focused = false;
    else if (name === 'window.resize') {
      if (typeof payload.width === 'number') st.width = payload.width;
      if (typeof payload.height === 'number') st.height = payload.height;
    } else if (name === 'window.title') {
      if (typeof payload.title === 'string') currentWindow.title = payload.title;
    } else if (name === 'window.closed') {
      st.closed = true;
    }
  }

  function handleClosing(payload) {
    var ev = {
      type: 'closing',
      windowId: payload.windowId,
      requestId: payload.requestId,
      defaultPrevented: false,
      preventDefault: function () { this.defaultPrevented = true; }
    };
    var list = eventListeners['window.closing'];
    var promises = [];
    if (list) {
      var copy = list.slice(0);
      for (var i = 0; i < copy.length; ++i) {
        try {
          var r = copy[i](ev);
          if (r && typeof r.then === 'function')
            promises.push(r);
        } catch (e) {}
      }
    }
    function done() {
      try {
        sendEnvelope({ kind: 'closeResp', id: payload.requestId, allow: !ev.defaultPrevented });
      } catch (e2) {}
    }
    if (!promises.length) {
      done();
      return;
    }
    var wrapped = [];
    for (var k = 0; k < promises.length; ++k) {
      wrapped.push(Promise.resolve(promises[k]).then(function () { return null; },
                                                     function () { return null; }));
    }
    Promise.all(wrapped).then(done, done);
  }

  function handleBeforeQuit(payload) {
    var ctx = {
      type: 'before-quit',
      reason: (payload && typeof payload.reason === 'string') ? payload.reason : '',
      requestId: payload ? payload.requestId : 0,
      defaultPrevented: false,
      waits: [],
      preventDefault: function () { this.defaultPrevented = true; },
      wait: function (promise) {
        if (promise && typeof promise.then === 'function')
          this.waits.push(promise);
      }
    };
    var list = eventListeners['lifecycle.before-quit'];
    var returned = [];
    if (list) {
      var copy = list.slice(0);
      for (var i = 0; i < copy.length; ++i) {
        try {
          var r = copy[i](ctx);
          if (r && typeof r.then === 'function')
            returned.push(r);
        } catch (e) {}
      }
    }
    function wrap(p) {
      return Promise.resolve(p).then(function () { return null; },
                                     function () { return null; });
    }
    function drainWaits(seen) {
      if (ctx.waits.length <= seen)
        return Promise.resolve();
      var next = ctx.waits.slice(seen);
      return Promise.all(next.map(wrap)).then(function () {
        return drainWaits(seen + next.length);
      });
    }
    function finish() {
      try {
        sendEnvelope({
          kind: 'lifecycleResp',
          id: ctx.requestId,
          allow: !ctx.defaultPrevented
        });
      } catch (e2) {}
    }
    Promise.all(returned.map(wrap)).then(function () {
      return drainWaits(0);
    }).then(finish, finish);
  }

  var WEB_MAX_REQUEST_BYTES = 1048576;
  var WEB_MAX_RESPONSE_BYTES = 8 * 1024 * 1024;

  function webLog(message) {
    try {
      if (!capabilityAllows('log', 'warn'))
        return;
      var p = req('log', 'warn', [String(message)]);
      if (p && typeof p.catch === 'function') p.catch(function () {});
    } catch (e) {}
  }

  function webDecodeComponent(text) {
    var s = String(text).replace(/\+/g, ' ');
    try { return decodeURIComponent(s); } catch (e) { return s; }
  }

  function parseWebQuery(queryText) {
    var out = {};
    var q = String(queryText || '');
    if (!q)
      return out;
    var parts = q.split('&');
    for (var i = 0; i < parts.length; ++i) {
      if (!parts[i])
        continue;
      var eq = parts[i].indexOf('=');
      var rawKey = eq === -1 ? parts[i] : parts[i].slice(0, eq);
      var rawVal = eq === -1 ? '' : parts[i].slice(eq + 1);
      out[webDecodeComponent(rawKey)] = webDecodeComponent(rawVal);
    }
    return out;
  }

  function matchWebRoute(path) {
    var i;
    for (i = 0; i < webRoutes.length; ++i) {
      var r = webRoutes[i];
      if (r.active && r.kind === 'exact' && path === r.exact)
        return r;
    }
    var best = null;
    for (i = 0; i < webRoutes.length; ++i) {
      var p = webRoutes[i];
      if (!p.active || p.kind !== 'prefix')
        continue;
      if (path.indexOf(p.prefix) === 0 && (!best || p.prefix.length > best.prefix.length))
        best = p;
    }
    return best;
  }

  function normalizeWebResponse(result) {
    if (!result || typeof result !== 'object' || Array.isArray(result))
      throw new HostError('E_BAD_ARG', 'route handler must resolve to a response object');
    var status = result.status === undefined ? 200 : result.status;
    if (typeof status !== 'number' || !isFinite(status) ||
        Math.floor(status) !== status || status < 100 || status > 599)
      throw new HostError('E_BAD_ARG', 'route response status must be an integer in 100..599');
    var headers = {};
    if (result.headers !== undefined && result.headers !== null) {
      if (typeof result.headers !== 'object' || Array.isArray(result.headers))
        throw new HostError('E_BAD_ARG', 'route response headers must be an object');
      var keys = Object.keys(result.headers);
      for (var i = 0; i < keys.length; ++i) {
        var v = result.headers[keys[i]];
        if (typeof v === 'string') headers[keys[i]] = v;
        else if (typeof v === 'number' && isFinite(v)) headers[keys[i]] = String(v);
        else throw new HostError('E_BAD_ARG', 'route response header values must be strings or numbers');
      }
    }
    var out = { status: status, headers: headers };
    if (result.statusText !== undefined && result.statusText !== null) {
      if (typeof result.statusText !== 'string')
        throw new HostError('E_BAD_ARG', 'route response statusText must be a string');
      out.statusText = result.statusText;
    }
    var body = result.body;
    if (body === undefined || body === null) {
      out.body = '';
      out.bodyEncoding = 'utf8';
      return out;
    }
    if (typeof body === 'string') {
      out.body = body;
      out.bodyEncoding = 'utf8';
      return out;
    }
    var bytes = null;
    if (typeof Buffer !== 'undefined' && Buffer.isBuffer && Buffer.isBuffer(body)) {
      bytes = new Uint8Array(body.buffer, body.byteOffset || 0, body.byteLength);
    } else if (body instanceof Uint8Array) {
      bytes = body;
    } else if (typeof ArrayBuffer !== 'undefined' && body instanceof ArrayBuffer) {
      bytes = new Uint8Array(body);
    } else if (typeof ArrayBuffer !== 'undefined' && ArrayBuffer.isView && ArrayBuffer.isView(body)) {
      bytes = new Uint8Array(body.buffer, body.byteOffset || 0, body.byteLength);
    }
    if (!bytes)
      throw new HostError('E_BAD_ARG', 'route response body must be a string, Buffer or Uint8Array');
    if (bytes.length > WEB_MAX_RESPONSE_BYTES)
      throw new HostError('E_TOO_LARGE', 'route response exceeds 8 MiB limit');
    out.body = bytesToBase64(bytes);
    out.bodyEncoding = 'base64';
    return out;
  }

  function handleWebRequest(msg) {
    var id = msg.id;
    var payload = msg.request || {};
    function respond(resp) {
      try {
        sendEnvelope({ kind: 'webResp', id: id, response: resp });
      } catch (e) {
        webLog('web route response send failed: ' + (e && e.message ? e.message : e));
      }
    }
    function fail500(why) {
      webLog('web route handler failed: ' + why);
      respond({
        status: 500,
        headers: { 'Content-Type': 'text/plain; charset=utf-8' },
        body: 'Internal Server Error'
      });
    }
    var rawBody;
    try {
      rawBody = base64ToBytes(String(payload.body || ''));
    } catch (e) {
      respond({ status: 400, headers: { 'Content-Type': 'text/plain; charset=utf-8' }, body: 'Bad Request' });
      return;
    }
    if (rawBody.length > WEB_MAX_REQUEST_BYTES) {
      respond({ status: 413, headers: { 'Content-Type': 'text/plain; charset=utf-8' }, body: 'Payload Too Large' });
      return;
    }
    var body;
    try {
      body = (typeof Buffer !== 'undefined' && typeof Buffer.from === 'function')
        ? Buffer.from(rawBody) : rawBody;
    } catch (e) {
      body = rawBody;
    }
    var headers = {};
    var rawHeaders = (payload.headers && typeof payload.headers === 'object') ? payload.headers : {};
    var hkeys = Object.keys(rawHeaders);
    for (var i = 0; i < hkeys.length; ++i)
      headers[String(hkeys[i]).toLowerCase()] = String(rawHeaders[hkeys[i]]);
    var reqObj = {
      method: String(payload.method || 'GET'),
      url: String(payload.url || ''),
      path: String(payload.path || '/'),
      query: parseWebQuery(payload.query),
      headers: headers,
      body: body
    };
    var route = matchWebRoute(reqObj.path);
    if (!route) {
      respond({ status: 404, headers: { 'Content-Type': 'text/plain; charset=utf-8' }, body: 'Not Found' });
      return;
    }
    var result;
    try {
      result = route.handler(reqObj);
    } catch (e) {
      fail500(e && e.stack ? e.stack : String(e));
      return;
    }
    Promise.resolve(result).then(function (value) {
      var resp;
      try {
        resp = normalizeWebResponse(value);
      } catch (e) {
        fail500(e && e.message ? e.message : String(e));
        return;
      }
      respond(resp);
    }, function (err) {
      fail500(err && err.stack ? err.stack : String(err));
    });
  }

  function deliver(raw) {
    var msg;

    try {
      msg = JSON.parse(typeof raw === 'string' ? raw : String(raw));
    } catch (e) {
      return;
    }

    if (!msg || typeof msg !== 'object')
      return;

    if (msg.kind === 'webReq') {
      handleWebRequest(msg);
      return;
    }

    if (msg.kind === 'serviceCall') {
      handleIncomingServiceCall(msg);
      return;
    }

    if (msg.kind === 'serviceCancel') {
      handleIncomingServiceCancel(msg);
      return;
    }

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
      var payload = msg.payload;
      applyWindowEvent(msg.name, payload);
      if (msg.name === 'window.closing' && currentWindow) {
        handleClosing(payload || {});
        return;
      }
      if (msg.name === 'lifecycle.before-quit') {
        handleBeforeQuit(payload || {});
        return;
      }
      if (msg.name === 'lifecycle.tasks-cancel') {
        cancelAllTasks((payload && payload.reason) ? String(payload.reason) : 'quit');
        return;
      }
      dispatchEvent(msg.name, payload);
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
    quit: function () { return req('app', 'quit', []); },
    singleInstance: !!(CFG.app && CFG.app.singleInstance),
    args: (CFG.app && Array.isArray(CFG.app.args)) ? CFG.app.args.slice(0) : [],
    on: function (name, fn) {
      if (String(name) === 'second-instance' &&
          !capabilityAllows('lifecycle', 'second-instance')) {
        throw new HostError('E_CAPABILITY',
          'capability not declared: lifecycle.second-instance');
      }
      return addListener('app.' + String(name), fn);
    }
  };

  function applyWindowState(handle, st) {
    if (!st || typeof st !== 'object') return;
    if (typeof st.title === 'string') handle.title = st.title;
    if (typeof st.width === 'number') handle.state.width = st.width;
    if (typeof st.height === 'number') handle.state.height = st.height;
    handle.state.minimized = st.minimized === true;
    handle.state.maximized = st.maximized === true;
    handle.state.fullscreen = st.fullscreen === true;
    handle.state.focused = st.focused === true;
    handle.state.visible = st.visible === true;
    handle.state.closed = st.closed === true;
  }

  function makeWindowHandle(info) {
    info = info || {};
    var handleId = typeof info.id === 'number' ? info.id
      : (typeof info.windowId === 'number' ? info.windowId : 0);
    var closed = false;
    var offs = [];
    var handle = {
      id: handleId,
      windowId: handleId,
      title: typeof info.title === 'string' ? info.title : '',
      state: normalizeWindowState(info.state)
    };
    Object.defineProperty(handle, 'frame', {
      value: normalizeWindowFrame(info.frame),
      enumerable: true
    });
    if (typeof info.state === 'object' && info.state) {
      if (typeof info.state.width === 'number') handle.state.width = info.state.width;
      if (typeof info.state.height === 'number') handle.state.height = info.state.height;
    }
    if (handle.state.closed)
      closed = true;

    function guard() {
      if (closed)
        return Promise.reject(new HostError('E_HANDLE_CLOSED', 'window handle is closed'));
      return null;
    }
    function call(method, args) {
      var g = guard();
      if (g) return g;
      /* App Realm controls target windows by id; the View realm can only reach
         its own current window, so the broker there reads the method arg from
         arg0 and must not see a leading windowId. */
      var full = (host.realm === 'app') ? [handleId].concat(args || []) : (args || []);
      return req('window', method, full);
    }

    handle.on = function (name, fn) {
      var off = addListener('window.' + String(name), function (payload) {
        if (payload && typeof payload.windowId === 'number' && payload.windowId !== handleId)
          return undefined;
        return fn(payload);
      });
      offs.push(off);
      return off;
    };

    /* The handle becomes closed only when the host confirms the window is
       destroyed; a close that the closing listener prevents must not mark it. */
    addListener('window.closed', function (payload) {
      if (payload && payload.windowId === handleId) {
        closed = true;
        handle.state.closed = true;
      }
    });

    handle.getState = function () {
      return call('state').then(function (s) {
        applyWindowState(handle, s);
        return s;
      });
    };
    handle.close = function () {
      var g = guard();
      if (g) return g;
      return call('close').then(function () { return true; });
    };
    handle.minimize = function () { return call('minimize'); };
    handle.maximize = function () { return call('maximize'); };
    handle.restore = function () { return call('restore'); };
    handle.focus = function () { return call('focus'); };
    handle.setTitle = function (title) {
      title = String(title);
      return call('setTitle', [title]).then(function () {
        handle.title = title;
        return true;
      });
    };
    handle.setFullscreen = function (enabled) { return call('setFullscreen', [!!enabled]); };
    return handle;
  }

  host.window = {
    open: function (options) {
      return req('window', 'open', [options || {}]).then(makeWindowHandle);
    },
    get: function (id) {
      return req('window', 'get', [id]).then(makeWindowHandle);
    },
    list: function () {
      return req('window', 'list', []).then(function (arr) {
        return (Array.isArray(arr) ? arr : []).map(makeWindowHandle);
      });
    },
    on: function (name, fn) { return addListener('window.' + String(name), fn); }
  };

  if (CFG.window && typeof CFG.window === 'object' && typeof CFG.window.id === 'number') {
    currentWindow = makeWindowHandle(CFG.window);
    if (typeof CFG.window.width === 'number') currentWindow.state.width = CFG.window.width;
    if (typeof CFG.window.height === 'number') currentWindow.state.height = CFG.window.height;
    host.window.current = currentWindow;
  } else {
    host.window.current = null;
  }

  host.paths = {
    data: function () { return req('paths', 'data', []); },
    cache: function () { return req('paths', 'cache', []); },
    logs: function () { return req('paths', 'logs', []); },
    temp: function () { return req('paths', 'temp', []); },
    resources: function () { return req('paths', 'resources', []); },
    app: function () { return req('paths', 'app', []); }
  };

  host.secrets = {
    get: function (key) { return req('secrets', 'get', [String(key)]); },
    set: function (key, value) { return req('secrets', 'set', [String(key), String(value)]); },
    delete: function (key) { return req('secrets', 'delete', [String(key)]); },
    has: function (key) { return req('secrets', 'has', [String(key)]); },
    clear: function () { return req('secrets', 'clear', []); }
  };

  host.dialog = {
    openFile: function (opts) {
      return req('dialog', 'openFile', [opts || {}]).then(wrapDialogResult);
    },
    openFolder: function (opts) {
      return req('dialog', 'openFolder', [opts || {}]).then(wrapDialogResult);
    },
    saveFile: function (opts) {
      return req('dialog', 'saveFile', [opts || {}]).then(wrapDialogResult);
    }
  };

  var B64_CHARS = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';

  function bytesToBase64(bytes) {
    var out = '';
    for (var i = 0; i < bytes.length; i += 3) {
      var b0 = bytes[i];
      var b1 = i + 1 < bytes.length ? bytes[i + 1] : 0;
      var b2 = i + 2 < bytes.length ? bytes[i + 2] : 0;
      out += B64_CHARS[(b0 >> 2) & 63];
      out += B64_CHARS[((b0 & 3) << 4) | ((b1 >> 4) & 15)];
      out += i + 1 < bytes.length ? B64_CHARS[((b1 & 15) << 2) | ((b2 >> 6) & 3)] : '=';
      out += i + 2 < bytes.length ? B64_CHARS[b2 & 63] : '=';
    }
    return out;
  }

  function base64ToBytes(text) {
    var clean = String(text || '').replace(/[^A-Za-z0-9+/]/g, '');
    var out = [];
    for (var i = 0; i < clean.length; i += 4) {
      var c0 = B64_CHARS.indexOf(clean[i]);
      var c1 = i + 1 < clean.length ? B64_CHARS.indexOf(clean[i + 1]) : 0;
      var c2 = i + 2 < clean.length ? B64_CHARS.indexOf(clean[i + 2]) : 0;
      var c3 = i + 3 < clean.length ? B64_CHARS.indexOf(clean[i + 3]) : 0;
      if (c0 < 0 || c1 < 0 || c2 < 0 || c3 < 0)
        throw new HostError('E_IO', 'invalid base64 data from host');
      out.push((c0 << 2) | (c1 >> 4));
      if (i + 2 < clean.length) out.push(((c1 & 15) << 4) | (c2 >> 2));
      if (i + 3 < clean.length) out.push(((c2 & 3) << 6) | c3);
    }
    return new Uint8Array(out);
  }

  function encodeWriteData(data) {
    if (typeof data === 'string')
      return { value: data, encoding: 'utf8' };
    var bytes = null;
    if (data instanceof Uint8Array)
      bytes = data;
    else if (typeof ArrayBuffer !== 'undefined' && data instanceof ArrayBuffer)
      bytes = new Uint8Array(data);
    else if (typeof ArrayBuffer !== 'undefined' && ArrayBuffer.isView && ArrayBuffer.isView(data))
      bytes = new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
    if (!bytes)
      throw new HostError('E_BAD_ARG', 'fs write data must be a string or binary');
    return { value: bytesToBase64(bytes), encoding: 'base64' };
  }

  function makeFsHandle(info) {
    info = info || {};
    var handleId = info.id;
    var kind = info.kind || 'file';
    var readOnly = !!info.readOnly;
    var closed = false;
    var watchListeners = [];
    var serverWatching = false;

    function fsCall(method, args, opts) {
      if (closed)
        return Promise.reject(new HostError('E_HANDLE_CLOSED', 'handle is closed'));
      opts = opts || {};
      return req('fs', method, args, {
        signal: opts.signal || null,
        onProgress: opts.onProgress || null
      });
    }
    function mutateBlocked() {
      if (readOnly)
        return Promise.reject(new HostError('E_CAPABILITY', 'application package root is read-only'));
      return null;
    }
    function relArg(relPath) {
      return (relPath === undefined || relPath === null) ? null : String(relPath);
    }
    function closeHandle() {
      if (closed)
        return Promise.reject(new HostError('E_HANDLE_CLOSED', 'handle is closed'));
      return fsCall('close', [handleId]).then(function () {
        closed = true;
        watchListeners.length = 0;
        serverWatching = false;
        return true;
      });
    }

    var handle = {};
    Object.defineProperty(handle, 'id', { value: handleId, enumerable: true });
    Object.defineProperty(handle, 'kind', { value: kind, enumerable: true });
    Object.defineProperty(handle, 'path', {
      value: typeof info.path === 'string' ? info.path : '',
      enumerable: true
    });
    Object.defineProperty(handle, 'name', {
      value: typeof info.name === 'string' ? info.name : '',
      enumerable: true
    });
    Object.defineProperty(handle, 'readOnly', {
      value: readOnly,
      enumerable: true
    });
    handle.close = closeHandle;

    if (kind === 'file') {
      handle.readText = function (opts) {
        return fsCall('readText', [handleId, null], opts);
      };
      handle.readBytes = function (opts) {
        return fsCall('readBytes', [handleId, null], opts).then(base64ToBytes);
      };
      handle.write = function (data, opts) {
        var encoded;
        try { encoded = encodeWriteData(data); } catch (e) { return Promise.reject(makeError(e)); }
        return fsCall('write', [handleId, null, encoded], opts);
      };
      handle.append = function (data, opts) {
        var encoded;
        try { encoded = encodeWriteData(data); } catch (e) { return Promise.reject(makeError(e)); }
        return fsCall('append', [handleId, null, encoded], opts);
      };
      handle.stat = function () {
        return fsCall('stat', [handleId, null]);
      };
    } else {
      handle.list = function (relPath) {
        return fsCall('list', [handleId, relArg(relPath)]);
      };
      handle.stat = function (relPath) {
        return fsCall('stat', [handleId, relArg(relPath)]);
      };
      handle.readText = function (relPath, opts) {
        if (typeof relPath !== 'string' || !relPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle readText expects a relative path'));
        return fsCall('readText', [handleId, relPath], opts);
      };
      handle.readBytes = function (relPath, opts) {
        if (typeof relPath !== 'string' || !relPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle readBytes expects a relative path'));
        return fsCall('readBytes', [handleId, relPath], opts).then(base64ToBytes);
      };
      handle.write = function (relPath, data, opts) {
        var blocked = mutateBlocked();
        if (blocked) return blocked;
        var encoded;
        if (typeof relPath !== 'string' || !relPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle write expects a relative path'));
        try { encoded = encodeWriteData(data); } catch (e) { return Promise.reject(makeError(e)); }
        return fsCall('write', [handleId, relPath, encoded], opts);
      };
      handle.append = function (relPath, data, opts) {
        var blocked = mutateBlocked();
        if (blocked) return blocked;
        var encoded;
        if (typeof relPath !== 'string' || !relPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle append expects a relative path'));
        try { encoded = encodeWriteData(data); } catch (e) { return Promise.reject(makeError(e)); }
        return fsCall('append', [handleId, relPath, encoded], opts);
      };
      handle.mkdir = function (relPath, opts) {
        var blocked = mutateBlocked();
        if (blocked) return blocked;
        if (typeof relPath !== 'string' || !relPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle mkdir expects a relative path'));
        return fsCall('mkdir', [handleId, relPath], opts);
      };
      handle.remove = function (relPath, opts) {
        var blocked = mutateBlocked();
        if (blocked) return blocked;
        if (typeof relPath !== 'string' || !relPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle remove expects a relative path'));
        return fsCall('remove', [handleId, relPath], opts);
      };
      handle.trash = function (relPath, opts) {
        var blocked = mutateBlocked();
        if (blocked) return blocked;
        if (typeof relPath !== 'string' || !relPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle trash expects a relative path'));
        return fsCall('trash', [handleId, relPath], opts);
      };
      handle.rename = function (relPath, newRelPath, opts) {
        var blocked = mutateBlocked();
        if (blocked) return blocked;
        if (typeof relPath !== 'string' || !relPath ||
            typeof newRelPath !== 'string' || !newRelPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle rename expects two relative paths'));
        return fsCall('rename', [handleId, relPath, newRelPath], opts);
      };
      handle.move = function (relPath, newRelPath, opts) {
        var blocked = mutateBlocked();
        if (blocked) return blocked;
        if (typeof relPath !== 'string' || !relPath ||
            typeof newRelPath !== 'string' || !newRelPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle move expects two relative paths'));
        return fsCall('move', [handleId, relPath, newRelPath], opts);
      };
      handle.copy = function (relPath, newRelPath, opts) {
        var blocked = mutateBlocked();
        if (blocked) return blocked;
        if (typeof relPath !== 'string' || !relPath ||
            typeof newRelPath !== 'string' || !newRelPath)
          return Promise.reject(new HostError('E_BAD_ARG', 'directory handle copy expects two relative paths'));
        return fsCall('copy', [handleId, relPath, newRelPath], opts);
      };
      function crossRootArgs(dstHandle, relPath, newRelPath, op) {
        var blocked = mutateBlocked();
        if (blocked) return { error: blocked };
        if (!dstHandle || dstHandle.kind !== 'directory' || typeof dstHandle.id !== 'number')
          return { error: Promise.reject(new HostError('E_BAD_ARG', op + ' expects a directory destination handle')) };
        if (typeof relPath !== 'string' || !relPath ||
            typeof newRelPath !== 'string' || !newRelPath)
          return { error: Promise.reject(new HostError('E_BAD_ARG', op + ' expects two relative paths')) };
        return { args: [handleId, dstHandle.id, relPath, newRelPath] };
      }
      handle.copyTo = function (dstHandle, relPath, newRelPath, opts) {
        var a = crossRootArgs(dstHandle, relPath, newRelPath, 'copyTo');
        if (a.error) return a.error;
        return fsCall('copyTo', a.args, opts);
      };
      handle.moveTo = function (dstHandle, relPath, newRelPath, opts) {
        var a = crossRootArgs(dstHandle, relPath, newRelPath, 'moveTo');
        if (a.error) return a.error;
        return fsCall('moveTo', a.args, opts);
      };
      handle.watch = function (cb, opts) {
        if (typeof cb !== 'function')
          return Promise.reject(new HostError('E_BAD_ARG', 'fs.watch expects a callback'));
        if (closed)
          return Promise.reject(new HostError('E_HANDLE_CLOSED', 'handle is closed'));
        var listener = function (payload) {
          if (!payload || payload.handleId !== handleId)
            return;
          try { cb(payload); } catch (e) {}
        };
        var offEvt = addListener('fs.change', listener);
        watchListeners.push(offEvt);
        var start = serverWatching
          ? Promise.resolve(true)
          : fsCall('watch', [handleId], opts).then(function () {
              serverWatching = true;
              return true;
            });
        return start.then(function () {
          var removed = false;
          return function () {
            if (removed)
              return;
            removed = true;
            try { offEvt(); } catch (e) {}
            var idx = watchListeners.indexOf(offEvt);
            if (idx !== -1) watchListeners.splice(idx, 1);
            if (!closed && watchListeners.length === 0 && serverWatching) {
              serverWatching = false;
              try { req('fs', 'unwatch', [handleId]).catch(function () {}); } catch (e2) {}
            }
          };
        }, function (e) {
          try { offEvt(); } catch (e2) {}
          var idx = watchListeners.indexOf(offEvt);
          if (idx !== -1) watchListeners.splice(idx, 1);
          throw e;
        });
      };
    }
    return handle;
  }

  function wrapDialogResult(res) {
    if (!res || typeof res !== 'object')
      return res;
    if (res.canceled)
      return { canceled: true };
    if (res.handle)
      return { canceled: false, handle: makeFsHandle(res.handle) };
    return res;
  }

  host.fs = {
    root: function (name) {
      return req('fs', 'root', [String(name)]).then(makeFsHandle);
    },
    openRoot: function (path) {
      if (typeof path !== 'string' || !path)
        return Promise.reject(new HostError('E_BAD_ARG', 'fs.openRoot expects a directory path'));
      return req('fs', 'openRoot', [path]).then(makeFsHandle);
    },
    volumes: function () {
      return req('fs', 'volumes', []);
    },
    knownRoots: function () {
      return req('fs', 'knownRoots', []);
    }
  };

  function sendServiceFailure(callId, e) {
    var code = (e && typeof e.code === 'string' && e.code) ? e.code : 'E_SERVICE';
    var message = (e && e.message !== undefined && e.message !== null)
      ? String(e.message)
      : String(e === undefined ? 'service handler failed' : e);
    var error = { code: code, message: message };
    if (e && typeof e === 'object' && e.detail !== undefined)
      error.detail = e.detail;
    var msg = { kind: 'serviceResp', callId: callId, ok: false, error: error };
    try { sendEnvelope(msg); } catch (e2) {}
  }

  function sendServiceError(callId, code, message) {
    var msg = {
      kind: 'serviceResp', callId: callId, ok: false,
      error: { code: code, message: message }
    };
    try { sendEnvelope(msg); } catch (e) {}
  }

  function handleIncomingServiceCall(msg) {
    if (CFG.realm !== 'app')
      return;
    var callId = Number(msg.callId);
    if (!isFinite(callId))
      return;
    var serviceName = String(msg.service || '');
    var methodName = String(msg.method || '');
    var def = serviceRegistry[serviceName];
    if (!def || typeof def.methods[methodName] !== 'function') {
      sendServiceError(callId, 'E_SERVICE_NOT_FOUND',
                       'service or method not found: ' + serviceName + '.' + methodName);
      return;
    }
    var ac = new AbortController();
    pendingServiceCalls[callId] = { ac: ac, service: serviceName };
    var p;
    try {
      p = def.methods[methodName](msg.args === undefined ? null : msg.args, { signal: ac.signal });
    } catch (e) {
      delete pendingServiceCalls[callId];
      sendServiceFailure(callId, e);
      return;
    }
    Promise.resolve(p).then(function (result) {
      if (!pendingServiceCalls[callId])
        return;
      delete pendingServiceCalls[callId];
      try {
        sendEnvelope({
          kind: 'serviceResp',
          callId: callId,
          ok: true,
          result: result === undefined ? null : result
        });
      } catch (e) {
        sendServiceError(callId, 'E_SERVICE', 'service result is not JSON-serializable');
      }
    }, function (e) {
      if (!pendingServiceCalls[callId])
        return;
      delete pendingServiceCalls[callId];
      sendServiceFailure(callId, e);
    });
  }

  function handleIncomingServiceCancel(msg) {
    if (CFG.realm !== 'app')
      return;
    var callId = Number(msg.callId);
    if (!isFinite(callId))
      return;
    var entry = pendingServiceCalls[callId];
    if (!entry)
      return;
    delete pendingServiceCalls[callId];
    try { entry.ac.abort(); } catch (e) {}
  }

  function provideService(name, impl) {
    if (CFG.realm !== 'app')
      throw new HostError('E_CAPABILITY', 'host.services.provide is only available in the App Realm');
    if (typeof name !== 'string' || !/^[A-Za-z_][A-Za-z0-9_-]*$/.test(name))
      throw new HostError('E_BAD_ARG', 'invalid service name');
    if (serviceRegistry[name])
      throw new HostError('E_SERVICE_EXISTS', 'service already provided: ' + name);
    if (!impl || typeof impl !== 'object')
      throw new HostError('E_BAD_ARG', 'service implementation must be an object');

    var methods = Object.create(null);
    var events = Object.create(null);
    for (var key in impl) {
      if (!Object.prototype.hasOwnProperty.call(impl, key))
        continue;
      if (key === 'events') {
        if (!Array.isArray(impl.events))
          throw new HostError('E_BAD_ARG', 'service events must be an array of names');
        for (var i = 0; i < impl.events.length; ++i) {
          var ev = impl.events[i];
          if (typeof ev !== 'string' || !ev)
            throw new HostError('E_BAD_ARG', 'service event names must be non-empty strings');
          events[ev] = true;
        }
        continue;
      }
      if (!/^[A-Za-z_$][A-Za-z0-9_$]*$/.test(key))
        throw new HostError('E_BAD_ARG', 'invalid service method name: ' + key);
      if (typeof impl[key] !== 'function')
        throw new HostError('E_BAD_ARG', 'service method must be a function: ' + key);
      methods[key] = impl[key];
    }
    if (Object.keys(methods).length === 0 && Object.keys(events).length === 0)
      throw new HostError('E_BAD_ARG', 'service must define at least one method or event');

    serviceRegistry[name] = { name: name, methods: methods, events: events };
    var disposed = false;
    return {
      emit: function (event, payload) {
        if (disposed)
          throw new HostError('E_SERVICE_NOT_FOUND', 'service is disposed: ' + name);
        if (typeof event !== 'string' || !events[event])
          throw new HostError('E_BAD_ARG', 'service event is not declared: ' + event);
        try {
          sendEnvelope({
            kind: 'serviceEvent',
            service: name,
            event: event,
            payload: payload === undefined ? null : payload
          });
        } catch (e) {
          throw new HostError('E_BAD_ARG', 'service event payload is not JSON-serializable');
        }
      },
      dispose: function () {
        if (disposed)
          return;
        disposed = true;
        delete serviceRegistry[name];
        var callIds = Object.keys(pendingServiceCalls);
        for (var i = 0; i < callIds.length; ++i) {
          var cid = callIds[i];
          var pendingCall = pendingServiceCalls[cid];
          if (pendingCall && pendingCall.service === name) {
            delete pendingServiceCalls[cid];
            try { pendingCall.ac.abort(); } catch (e) {}
          }
        }
        try { sendEnvelope({ kind: 'serviceDispose', service: name }); } catch (e2) {}
      }
    };
  }

  function makeServicesViewProxy() {
    if (typeof Proxy !== 'function') {
      return {
        provide: function () {
          return Promise.reject(new HostError(
            'E_CAPABILITY', 'host.services is unavailable: Proxy is not supported'));
        }
      };
    }
    var cache = Object.create(null);
    function serviceProxy(serviceName) {
      return new Proxy({}, {
        get: function (target, prop) {
          if (typeof prop !== 'string')
            return undefined;
          if (prop === 'then' || prop === 'toJSON' || prop === 'constructor' ||
              prop === '__proto__')
            return undefined;
          if (prop === 'provide') {
            return function () {
              return Promise.reject(new HostError(
                'E_CAPABILITY', 'host.services.provide is only available in the App Realm'));
            };
          }
          if (prop === 'on') {
            return function (event, fn) {
              if (typeof event !== 'string' || !event)
                throw new HostError('E_BAD_ARG', 'services.on expects an event name');
              if (typeof fn !== 'function')
                throw new HostError('E_BAD_ARG', 'services.on expects a callback');
              if (!serviceCapabilityAllows(serviceName, event))
                throw new HostError('E_CAPABILITY',
                  'capability not declared: services.' + serviceName + '.' + event);
              return addListener('service.' + serviceName + '.' + event, function (payload) {
                try { fn(payload); } catch (e) {}
              });
            };
          }
          if (!/^[A-Za-z_$][A-Za-z0-9_$]*$/.test(prop))
            return undefined;
          var methodName = prop;
          return function (arg, opts) {
            if (!serviceCapabilityAllows(serviceName, methodName)) {
              return Promise.reject(new HostError(
                'E_CAPABILITY',
                'capability not declared: services.' + serviceName + '.' + methodName));
            }
            opts = opts || {};
            return invoke('services', methodName,
                          [serviceName, arg === undefined ? null : arg],
                          { skipLocalCapability: true, signal: opts.signal || null,
                            timeoutMs: opts.timeoutMs });
          };
        }
      });
    }
    return new Proxy({}, {
      get: function (target, prop) {
        if (typeof prop !== 'string')
          return undefined;
        if (prop === 'then' || prop === 'toJSON' || prop === 'constructor' ||
            prop === '__proto__')
          return undefined;
        if (prop === 'provide') {
          return function () {
            return Promise.reject(new HostError(
              'E_CAPABILITY', 'host.services.provide is only available in the App Realm'));
          };
        }
        if (!cache[prop])
          cache[prop] = serviceProxy(prop);
        return cache[prop];
      }
    });
  }

  host.log = {
    info: function (msg) { return req('log', 'info', [String(msg)]); },
    warn: function (msg) { return req('log', 'warn', [String(msg)]); },
    error: function (msg) { return req('log', 'error', [String(msg)]); }
  };

  var isAppRealm = (CFG.realm === 'app');

  if (isAppRealm) {
    host.native = {
      load: function (name) {
        return req('native', 'load', [String(name)]).then(function (res) {
          var p = (res && typeof res.path === 'string') ? res.path : '';
          if (!p)
            throw new HostError('E_NATIVE_LOAD', 'native module path unavailable');
          var appCfg = G.__agaveAppConfig;
          if (typeof appCfg === 'string') {
            try { appCfg = JSON.parse(appCfg); } catch (e) { appCfg = null; }
          }
          if (!appCfg || !appCfg.mainPath)
            throw new HostError('E_NATIVE_LOAD', 'App Realm main path unavailable');
          var Module = process.getBuiltinModule('module');
          var anchor = String(appCfg.mainPath).replace(/\\/g, '/');
          var localRequire = Module.createRequire(anchor);
          try {
            return localRequire(p);
          } catch (err) {
            throw new HostError('E_NATIVE_LOAD',
              (err && err.message) ? String(err.message) : String(err));
          }
        });
      }
    };
  }

  /* ----------------------------------------------------------------------- */
  /* host.tasks (App Realm only)                                            */
  /* ----------------------------------------------------------------------- */

  function tasksCapabilityDeclared() {
    if (!Object.prototype.hasOwnProperty.call(capabilities, 'tasks'))
      return false;
    var v = capabilities.tasks;
    return v === true || (Array.isArray(v) && v.length > 0);
  }

  function requireTasksCapability() {
    if (!tasksCapabilityDeclared())
      throw new HostError('E_CAPABILITY', 'capability not declared: tasks');
  }

  var taskRecords = [];
  var taskById = Object.create(null);
  var taskSeq = 1;

  function flushTaskProgress(t) {
    t.flushScheduled = false;
    if (!t || !t.dirty)
      return;
    t.dirty = false;
    dispatchEvent('tasks.progress', {
      id: t.id,
      name: t.name,
      progress: t.progress
    });
  }

  function setTaskProgress(t, value) {
    if (!t || t.status !== 'running')
      return;
    t.progress = value;
    t.hasProgress = true;
    t.dirty = true;
    if (!t.flushScheduled) {
      t.flushScheduled = true;
      Promise.resolve().then(function () { flushTaskProgress(t); });
    }
  }

  function cleanupTaskExternalSignal(t) {
    if (t.externalSignal && t.onExternalAbort) {
      try { t.externalSignal.removeEventListener('abort', t.onExternalAbort); } catch (e) {}
    }
    t.externalSignal = null;
    t.onExternalAbort = null;
  }

  function finishTask(t, status, value, error) {
    if (!t || t.finished)
      return;
    if (t.dirty)
      flushTaskProgress(t);
    t.finished = true;
    t.status = status;
    if (t.handle)
      t.handle.status = status;
    cleanupTaskExternalSignal(t);
    if (status === 'done') {
      t.resolve(value);
    } else if (status === 'cancelled') {
      t.reject(error instanceof Error ? error
        : new HostError('E_CANCELLED', 'task cancelled: ' + t.name));
    } else {
      t.reject(error instanceof Error ? error
        : new HostError('E_TASK', 'task failed: ' + t.name, error));
    }
    try {
      invoke('tasks', 'end', [t.id, status], { skipLocalCapability: true }).catch(function () {});
    } catch (e) {}
  }

  function cancelTask(t, reason) {
    if (!t || t.status !== 'running')
      return false;
    t.cancelReason = reason ? String(reason) : 'cancelled';
    try { t.controller.abort(); } catch (e) {}
    /* Manual tasks have no handler promise observing the signal; settle them
     * immediately. run() tasks settle when their handler observes abort. */
    if (t.manual)
      finishTask(t, 'cancelled', undefined,
        new HostError('E_CANCELLED', 'task cancelled: ' + t.name));
    return true;
  }

  function cancelAllTasks(reason) {
    for (var i = 0; i < taskRecords.length; ++i) {
      if (taskRecords[i].status === 'running')
        cancelTask(taskRecords[i], reason);
    }
  }

  function resolveTaskTarget(target) {
    if (!target)
      return null;
    if (target._task)
      return target._task;
    if (typeof target === 'string') {
      if (taskById[target])
        return taskById[target];
      var byName = null;
      for (var i = 0; i < taskRecords.length; ++i) {
        if (taskRecords[i].name === target) {
          if (!byName || taskRecords[i].status === 'running')
            byName = taskRecords[i];
        }
      }
      return byName;
    }
    return null;
  }

  function newTrackedTask(name, manual, opts) {
    requireTasksCapability();
    if (typeof name !== 'string' || !name)
      throw new HostError('E_BAD_ARG', 'task name must be a non-empty string');
    opts = opts || {};
    var id = 't' + (taskSeq++);
    var ac = new AbortController();
    var t = {
      id: id,
      name: name,
      status: 'running',
      progress: undefined,
      hasProgress: false,
      dirty: false,
      flushScheduled: false,
      manual: !!manual,
      finished: false,
      controller: ac,
      resolve: null,
      reject: null,
      externalSignal: null,
      onExternalAbort: null,
      handle: null
    };
    var p = new Promise(function (resolve, reject) {
      t.resolve = resolve;
      t.reject = reject;
    });
    p.catch(function () {});
    t.promise = p;

    var handle = {
      id: id,
      name: name,
      status: 'running',
      signal: ac.signal,
      _task: t,
      wait: function () { return t.promise; },
      cancel: function (reason) { return cancelTask(t, reason); },
      progress: function (value) { setTaskProgress(t, value); return handle; }
    };
    if (manual) {
      handle.complete = function (value) { finishTask(t, 'done', value); return handle; };
      handle.fail = function (err) { finishTask(t, 'failed', undefined, err); return handle; };
    }
    t.handle = handle;
    taskRecords.push(t);
    taskById[id] = t;

    try {
      invoke('tasks', 'register', [id, name], { skipLocalCapability: true }).catch(function () {});
    } catch (e) {}

    if (opts.signal) {
      t.externalSignal = opts.signal;
      if (opts.signal.aborted) {
        cancelTask(t, 'external-abort');
      } else {
        t.onExternalAbort = function () { cancelTask(t, 'external-abort'); };
        try { opts.signal.addEventListener('abort', t.onExternalAbort); } catch (e2) {}
      }
    }
    return t;
  }

  if (isAppRealm) {
    host.tasks = {
      run: function (name, fn, opts) {
        if (typeof fn !== 'function')
          throw new HostError('E_BAD_ARG', 'host.tasks.run expects a handler function');
        var t = newTrackedTask(String(name), false, opts || {});
        Promise.resolve().then(function () {
          return fn({
            signal: t.handle.signal,
            progress: t.handle.progress,
            task: t.handle
          });
        }).then(function (value) {
          if (t.status === 'running')
            finishTask(t, t.controller.signal.aborted ? 'cancelled' : 'done', value);
        }, function (err) {
          if (t.status === 'running') {
            finishTask(t, t.controller.signal.aborted ? 'cancelled' : 'failed',
                       undefined, err);
          }
        });
        return t.handle;
      },
      register: function (name, opts) {
        var t = newTrackedTask(String(name), true, opts || {});
        return t.handle;
      },
      list: function () {
        requireTasksCapability();
        var out = [];
        for (var i = 0; i < taskRecords.length; ++i) {
          var t = taskRecords[i];
          out.push({
            id: t.id,
            name: t.name,
            status: t.status,
            progress: t.hasProgress ? t.progress : null
          });
        }
        return out;
      },
      cancel: function (target, reason) {
        requireTasksCapability();
        var t = resolveTaskTarget(target);
        if (!t)
          return false;
        return cancelTask(t, reason ? String(reason) : 'cancelled');
      },
      wait: function (target) {
        try { requireTasksCapability(); } catch (e) { return Promise.reject(e); }
        if (target === undefined || target === null) {
          var active = [];
          for (var i = 0; i < taskRecords.length; ++i) {
            if (taskRecords[i].status === 'running')
              active.push(taskRecords[i].promise);
          }
          if (!active.length)
            return Promise.resolve([]);
          return Promise.all(active);
        }
        var t = resolveTaskTarget(target);
        if (!t)
          return Promise.reject(new HostError('E_BAD_ARG',
            'unknown task: ' + String(target)));
        return t.promise;
      },
      on: function (name, fn) {
        requireTasksCapability();
        if (String(name) !== 'progress')
          throw new HostError('E_BAD_ARG', 'host.tasks.on supports only "progress"');
        return addListener('tasks.progress', fn);
      }
    };
  }

  host.clipboard = {
    writeText: function (text, opts) {
      if (typeof text !== 'string')
        return Promise.reject(new HostError('E_BAD_ARG',
          'clipboard.writeText expects a string'));
      return req('clipboard', 'writeText', [text], opts || {});
    },
    readText: function (opts) {
      return req('clipboard', 'readText', [], opts || {});
    },
    writeFiles: function (paths, opts) {
      if (!Array.isArray(paths) || !paths.length ||
          paths.some(function (p) { return typeof p !== 'string' || !p; }))
        return Promise.reject(new HostError('E_BAD_ARG',
          'clipboard.writeFiles expects a non-empty path array'));
      return req('clipboard', 'writeFiles', [paths], opts || {});
    },
    readFiles: function (opts) {
      return req('clipboard', 'readFiles', [], opts || {});
    }
  };

  host.shell = {
    openExternal: function (url, opts) {
      return req('shell', 'openExternal', [String(url)], opts || {});
    },
    openPath: function (path, opts) {
      if (typeof path !== 'string' || !path)
        return Promise.reject(new HostError('E_BAD_ARG', 'shell.openPath expects a path string'));
      return req('shell', 'openPath', [path], opts || {});
    },
    reveal: function (path, opts) {
      if (typeof path !== 'string')
        return Promise.reject(new HostError('E_BAD_ARG',
          'shell.reveal expects a path string'));
      return req('shell', 'reveal', [path], opts || {});
    },
    getFileIcon: function (path, opts) {
      if (typeof path !== 'string')
        return Promise.reject(new HostError('E_BAD_ARG',
          'shell.getFileIcon expects a path string'));
      if (opts !== undefined && opts !== null && typeof opts !== 'object')
        return Promise.reject(new HostError('E_BAD_ARG',
          'shell.getFileIcon options must be an object'));
      opts = opts || {};
      var arg = {};
      if (opts.size !== undefined)
        arg.size = opts.size;
      return req('shell', 'getFileIcon', [path, arg], opts);
    }
  };

  host.lifecycle = {
    on: function (name, fn) {
      var nm = String(name);
      if (!capabilityAllows('lifecycle', nm)) {
        throw new HostError('E_CAPABILITY',
          'capability not declared: lifecycle.' + nm);
      }
      var key = nm === 'second-instance' ? 'app.second-instance'
                                         : 'lifecycle.' + nm;
      return addListener(key, fn);
    }
  };

  host.web = {};
  Object.defineProperty(host.web, 'origin', {
    value: (CFG.web && typeof CFG.web.origin === 'string') ? CFG.web.origin : null,
    enumerable: true,
    configurable: false,
    writable: false
  });
  host.web.route = function (pattern, handler) {
    if (CFG.realm !== 'app') {
      throw new HostError('E_CAPABILITY',
        'host.web.route is only available in the App Realm');
    }
    if (!capabilityAllows('web', 'route')) {
      throw new HostError('E_CAPABILITY',
        'capability not declared: web.route');
    }
    if (typeof pattern !== 'string' || pattern.length === 0 || pattern[0] !== '/' ||
        pattern.indexOf('?') !== -1 || pattern.indexOf('#') !== -1 ||
        pattern.indexOf('\0') !== -1) {
      throw new HostError('E_BAD_ARG',
        'route pattern must be a path starting with /');
    }
    if (typeof handler !== 'function')
      throw new HostError('E_BAD_ARG', 'host.web.route expects a handler function');
    var kind = 'exact';
    var exact = pattern;
    var prefix = null;
    if (pattern === '/*') {
      kind = 'prefix';
      prefix = '/';
      exact = null;
    } else if (pattern.length > 2 && pattern.slice(-2) === '/*') {
      kind = 'prefix';
      prefix = pattern.slice(0, -1);
      exact = null;
    } else if (pattern.indexOf('*') !== -1) {
      throw new HostError('E_BAD_ARG',
        'route pattern supports only exact paths or a trailing /* prefix');
    }
    for (var i = 0; i < webRoutes.length; ++i) {
      if (webRoutes[i].active && webRoutes[i].pattern === pattern) {
        throw new HostError('E_BUSY', 'route already registered: ' + pattern);
      }
    }
    var route = {
      pattern: pattern,
      kind: kind,
      exact: exact,
      prefix: prefix,
      handler: handler,
      active: true
    };
    webRoutes.push(route);
    return function unsubscribe() {
      if (!route.active)
        return;
      route.active = false;
      var idx = webRoutes.indexOf(route);
      if (idx !== -1)
        webRoutes.splice(idx, 1);
    };
  };

  host.services = (CFG.realm === 'app')
    ? { provide: provideService }
    : makeServicesViewProxy();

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

  try { sendEnvelope({ kind: 'hostReady', realm: host.realm }); } catch (e) {}
})();