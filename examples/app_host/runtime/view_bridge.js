/*
 * view_bridge.js - host bridge injected into the page's preload realm.
 *
 * This is the generic half of the host bridge: it exposes window.agavePostMessage
 * as a request/response + event channel and provides the small surface an
 * Electron preload expects from require('electron') (ipcRenderer, contextBridge).
 * The app's own preload.js is appended after this file in the same preload
 * bundle, so it runs unchanged.
 */
(function () {
  'use strict';

  var W = (typeof window !== 'undefined') ? window : globalThis;

  if (W.__agaveHostBridgeInstalled)
    return;
  W.__agaveHostBridgeInstalled = true;

  /* Collect -webkit-app-region drag/no-drag rectangles and report them to the
   * host window so WM_NCHITTEST can use the page's actual CSS regions instead
   * of a hard-coded titlebar strip. Sent as a plain marker string; the host
   * consumes it in onViewMessage without forwarding it to the app realm. */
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

  /* Style recalc through getComputedStyle() is expensive for a whole page.
   * Narrow the scan to selectors that actually declare app-region, plus inline
   * styles, instead of asking for computed style on every element. */
  function collectDragCandidates(doc) {
    var selectors = ['[style*="app-region"]'];
    var sheets = doc.styleSheets || [];

    for (var i = 0; i < sheets.length; ++i) {
      try {
        addDragRuleSelectors(sheets[i].cssRules, selectors, 0);
      } catch (err) {
        /* An inaccessible sheet must not disable drag regions entirely. */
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

  function scanDragRegions() {
    var doc = W.document;

    if (!doc || typeof doc.getElementsByTagName !== 'function' ||
        typeof W.getComputedStyle !== 'function')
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
        var cs = W.getComputedStyle(el);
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

    if (typeof W.agavePostMessage === 'function') {
      try {
        W.agavePostMessage('__agb_drag_rects:' + payload);
      } catch (err3) {
        /* host does not implement drag-region reporting; keep the fallback */
      }
    }
  }

  function scheduleDragScan(delay) {
    if (dragScanTimer)
      return;

    dragScanTimer = setTimeout(function () {
      dragScanTimer = 0;
      scanDragRegions();
    }, delay || 0);
  }

  if (W.document) {
    if (W.document.readyState === 'loading') {
      W.document.addEventListener('DOMContentLoaded', function () {
        scheduleDragScan(0);
        scheduleDragScan(350);
      });
    } else {
      scheduleDragScan(0);
      scheduleDragScan(350);
    }
  }

  if (typeof W.addEventListener === 'function') {
    W.addEventListener('load', function () { scheduleDragScan(0); });
    W.addEventListener('resize', function () { scheduleDragScan(120); });
  }

  var seq = 0;
  var pending = Object.create(null);
  var listeners = Object.create(null);
  var origRequire = W.require;

  function post(msg) {
    var raw = JSON.stringify(msg);

    if (typeof W.agavePostMessage === 'function') {
      W.agavePostMessage(raw);
      return;
    }

    if (typeof origRequire === 'function') {
      /* No host transport available: reject the caller instead of hanging. */
      throw new Error('agave host bridge: window.agavePostMessage is unavailable');
    }
  }

  var ipcRenderer = {
    invoke: function (channel) {
      var args = Array.prototype.slice.call(arguments, 1);
      var id = ++seq;

      return new Promise(function (resolve, reject) {
        pending[id] = { resolve: resolve, reject: reject };

        try {
          post({ __agaveApp: 1, t: 'invoke', id: id, channel: channel, args: args });
        } catch (err) {
          delete pending[id];
          reject(err);
        }
      });
    },

    send: function (channel) {
      var args = Array.prototype.slice.call(arguments, 1);

      try {
        post({ __agaveApp: 1, t: 'send', channel: channel, args: args });
      } catch (err) {
        /* send() has no reply channel */
      }
    },

    on: function (channel, fn) {
      if (!listeners[channel])
        listeners[channel] = [];
      listeners[channel].push(fn);
      return ipcRenderer;
    },

    once: function (channel, fn) {
      function wrapper() {
        ipcRenderer.removeListener(channel, wrapper);
        return fn.apply(this, arguments);
      }
      wrapper.__original = fn;
      return ipcRenderer.on(channel, wrapper);
    },

    removeListener: function (channel, fn) {
      var list = listeners[channel];

      if (!list)
        return ipcRenderer;

      for (var i = list.length - 1; i >= 0; --i) {
        if (list[i] === fn || list[i].__original === fn) {
          list.splice(i, 1);
          break;
        }
      }

      return ipcRenderer;
    },

    removeAllListeners: function (channel) {
      if (channel === undefined)
        listeners = Object.create(null);
      else
        delete listeners[channel];
      return ipcRenderer;
    }
  };

  ipcRenderer.off = ipcRenderer.removeListener;

  function deliver(raw) {
    var msg;

    try {
      msg = JSON.parse(typeof raw === 'string' ? raw : String(raw));
    } catch (err) {
      return;
    }

    if (!msg || msg.__agaveApp !== 1)
      return;

    if (msg.t === 'reply') {
      var p = pending[msg.id];

      if (!p)
        return;

      delete pending[msg.id];

      if (msg.ok)
        p.resolve(msg.result);
      else
        p.reject(new Error(msg.error || 'host call failed'));

      return;
    }

    if (msg.t === 'event') {
      var list = listeners[msg.channel];

      if (!list || !list.length)
        return;

      var args = Array.isArray(msg.args) ? msg.args : [];
      var copy = list.slice(0);
      var event = { sender: null };

      for (var i = 0; i < copy.length; ++i) {
        try {
          copy[i].apply(null, [event].concat(args));
        } catch (err) {
          /* A page listener must not break delivery to the others. */
        }
      }
    }
  }

  /* Host -> page entry point; called through agave_webview_eval. */
  W.__agaveAppDeliver = deliver;

  var contextBridge = {
    exposeInMainWorld: function (key, api) {
      W[key] = api;
    },
    exposeInIsolatedWorld: function (worldId, key, api) {
      W[key] = api;
    }
  };

  var electron = {
    ipcRenderer: ipcRenderer,
    contextBridge: contextBridge
  };

  W.require = function (name) {
    if (name === 'electron')
      return electron;

    if (typeof origRequire === 'function')
      return origRequire.apply(this, arguments);

    throw new Error('Cannot find module: ' + name);
  };
})();