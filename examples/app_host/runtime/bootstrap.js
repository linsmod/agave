/*
 * bootstrap.js - App Realm entry point.
 *
 * Runs inside a DOM-less Ant engine. Registers a CommonJS resolve hook so the
 * app's require('electron') lands on our Electron compatibility module, then
 * evaluates the app's main entry unchanged.
 */
(function () {
  'use strict';

  var g = globalThis;
  var config = JSON.parse(g.__agaveAppConfig);

  if (config.newStyle) {
    /* Native app_host API path: the host has already evaluated host/host.js
     * (global host) before bootstrap; no Electron module shim is installed. */
    g.__agaveAppOnViewMessage = function () {};
    g.__agaveAppOnWindowEvent = function () {};
    if (!config.mainPath)
      return;
    var MainModule = process.getBuiltinModule('module');
    var mainRequire = MainModule.createRequire(String(config.mainPath).replace(/\\/g, '/'));
    mainRequire(String(config.mainPath).replace(/\\/g, '/'));
    return;
  }

  /* A bare Ant engine has the Node builtin modules installed but no global
   * require(); create one anchored at the app's main file so relative imports
   * inside main.js keep their normal __dirname resolution. */
  var Module = process.getBuiltinModule('module');
  var req = Module.createRequire(String(config.mainPath).replace(/\\/g, '/'));

  function toFileUrl(p) {
    var s = String(p).replace(/\\/g, '/');

    if (s.charAt(0) !== '/')
      s = '/' + s;

    return 'file://' + encodeURI(s).replace(/#/g, '%23').replace(/\?/g, '%3F');
  }

  var electronUrl = toFileUrl(config.runtimeDir + '/electron.js');

  Module.registerHooks({
    resolve: function (specifier, context, nextResolve) {
      if (specifier === 'electron')
        return { url: electronUrl, shortCircuit: true };

      return nextResolve(specifier, context);
    }
  });

  var electron = req('electron');

  g.__agaveAppOnViewMessage = function (raw) {
    electron.__handleViewMessage(raw);
  };

  g.__agaveAppOnWindowEvent = function (raw) {
    electron.__handleWindowEvent(raw);
  };

  req(String(config.mainPath).replace(/\\/g, '/'));
})();