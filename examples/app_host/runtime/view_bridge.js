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