/* M6b host.native: whitelist/path checks, App Realm load, callback. */
(function () {
  function rep(tag, data) {
    try { host.__test.report(tag, data || {}); } catch (e) {}
  }

  async function run() {
    var r = {};
    try {
      await host.native.load('evil.node');
      r.unlisted = 'loaded';
    } catch (e) {
      r.unlisted = (e && e.code) ? e.code : String(e);
    }
    try {
      await host.native.load('../outside.node');
      r.traversal = 'loaded';
    } catch (e2) {
      r.traversal = (e2 && e2.code) ? e2.code : String(e2);
    }
    try {
      await host.native.load('m6b_test.txt');
      r.badExt = 'loaded';
    } catch (e3) {
      r.badExt = (e3 && e3.code) ? e3.code : String(e3);
    }
    try {
      var addon = await host.native.load('m6b_test.node');
      r.loaded = true;
      r.value = addon && addon.value;
      r.ping = (addon && typeof addon.ping === 'function') ? addon.ping() : 'no-ping';
    } catch (e4) {
      r.loaded = false;
      r.loadError = ((e4 && e4.code) ? e4.code : 'ERR') + ':' +
        ((e4 && e4.message) ? e4.message : String(e4));
    }
    r.hasNative = typeof host.native === 'object';
    r.hasTasks = typeof host.tasks === 'object';
    rep('m6b-native-result', r);
    setTimeout(function () { host.app.quit(); }, 500);
  }

  run();
})();