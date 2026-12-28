/* M7: fs mutation methods require explicit capability declaration, even via raw broker. */
(function () {
  function rep(tag, data) {
    try { host.__test.report(tag, data || {}); } catch (e) {}
  }
  function codeOf(e) { return (e && e.code) ? e.code : String(e); }

  async function run() {
    var r = {};
    try {
      var root = await host.fs.root('data');
      try {
        await root.mkdir('local-dir');
        r.local = 'ok';
      } catch (e) {
        r.local = codeOf(e);
      }
      try {
        await host.__test.rawCall('fs', 'mkdir', [root.id, 'raw-dir']);
        r.raw = 'ok';
      } catch (e2) {
        r.raw = codeOf(e2);
      }
      try {
        await host.__test.rawCall('fs', 'remove', [root.id, 'sample.txt']);
        r.rawRemove = 'ok';
      } catch (e3) {
        r.rawRemove = codeOf(e3);
      }
      var names = (await root.list()).map(function (x) { return x.name; });
      r.hasLocal = names.indexOf('local-dir') !== -1;
      r.hasRaw = names.indexOf('raw-dir') !== -1;
      r.sampleText = await root.readText('sample.txt');
    } catch (e4) {
      r.fatal = codeOf(e4);
    }
    rep('m7-fs-deny', r);
    host.app.quit();
  }
  run();
})();