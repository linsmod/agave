/* M9.1: App Realm reads the package root via host.paths.app() and copies the
 * bundled database into the private data dir with Node fs, verifying bytes. */
(function () {
  function rep(tag, data) {
    try { host.__test.report(tag, data || {}); } catch (e) {}
  }
  function codeOf(e) { return (e && e.code) ? e.code : String(e); }

  function bytesEqual(a, b) {
    if (!a || !b || a.length !== b.length) return false;
    for (var i = 0; i < a.length; i++) {
      if (a[i] !== b[i]) return false;
    }
    return true;
  }

  async function run() {
    var r = {};
    try {
      var appRoot = await host.paths.app();
      r.appPath = appRoot;

      var dataDir = await host.paths.data();
      r.dataDir = dataDir;

      var fs = process.getBuiltinModule('fs');
      var path = process.getBuiltinModule('path');
      var src = path.join(appRoot, 'assets', 'db', 'tvboxo.db');
      var dst = path.join(dataDir, 'tvboxo.db');

      var srcBuf = fs.readFileSync(src);
      fs.writeFileSync(dst, srcBuf);
      var dstBuf = fs.readFileSync(dst);

      r.srcSize = srcBuf.length;
      r.dstSize = dstBuf.length;
      r.sizeMatch = srcBuf.length === dstBuf.length;
      r.byteMatch = bytesEqual(srcBuf, dstBuf);

      r.resources = await host.paths.resources();
    } catch (e) {
      r.fatal = codeOf(e);
    }
    rep('m9-app-resource-main', r);
  }

  run();
})();
