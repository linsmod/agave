/* App Realm M10 fixture: virtual origin static files are handled by the host;
   dynamic routes are registered here with host.web.route. */
(function () {
  var R = {
    realm: host.realm,
    origin: host.web.origin,
    hasRoute: typeof host.web.route,
    errors: {}
  };
  var shadowHit = 0;

  function codeOf(e) { return (e && e.code) ? e.code : String(e); }

  function jsonResponse(obj, status, headers) {
    var h = { 'Content-Type': 'application/json' };
    if (headers) {
      for (var k in headers) {
        if (Object.prototype.hasOwnProperty.call(headers, k))
          h[k] = headers[k];
      }
    }
    return { status: status || 200, headers: h, body: JSON.stringify(obj) };
  }

  try {
    host.web.route('/index.html', function () {
      shadowHit++;
      return { status: 200, headers: { 'Content-Type': 'text/plain' }, body: 'route-shadow' };
    });
  } catch (e) { R.errors.index = codeOf(e); }

  try {
    host.web.route('/api/*', function (req) {
      var p = req.path;
      if (p === '/api/ready')
        return jsonResponse({ ok: true, origin: host.web.origin });
      if (p === '/api/echo') {
        var isBuf = (typeof Buffer !== 'undefined' && Buffer.isBuffer(req.body)) ||
                    (typeof Uint8Array !== 'undefined' && req.body instanceof Uint8Array);
        var bodyText = '';
        if (req.body && typeof req.body.toString === 'function')
          bodyText = req.body.toString('utf8');
        return jsonResponse({
          method: req.method,
          url: req.url,
          path: req.path,
          query: req.query,
          headers: req.headers,
          bodyIsBuffer: isBuf,
          bodyText: bodyText,
          bodyLen: req.body ? req.body.length : -1
        }, 201, { 'X-Route': 'echo', 'X-Custom': 'm10' });
      }
      if (p === '/api/binary') {
        return {
          status: 200,
          headers: { 'Content-Type': 'application/octet-stream', 'X-Bin': '1' },
          body: new Uint8Array([0, 1, 2, 254, 255])
        };
      }
      if (p === '/api/async') {
        return new Promise(function (resolve) {
          setTimeout(function () {
            resolve(jsonResponse({ delayed: true }));
          }, 150);
        });
      }
      if (p === '/api/sync') {
        return new Promise(function (resolve) {
          setTimeout(function () {
            resolve(jsonResponse({ sync: true }));
          }, 120);
        });
      }
      if (p === '/api/status') {
        return jsonResponse({ shadowHit: shadowHit, origin: host.web.origin });
      }
      if (p === '/api/missing')
        return jsonResponse({ error: 'route-not-found' }, 404);
      if (p === '/api/badstatus')
        return { status: 99, body: 'bad' };
      if (p === '/api/quit') {
        setTimeout(function () { host.app.quit(); }, 150);
        return { status: 200, headers: { 'Content-Type': 'text/plain' }, body: 'bye' };
      }
      return jsonResponse({ error: 'unknown' }, 404);
    });
  } catch (e) { R.errors.api = codeOf(e); }

  try {
    host.web.route('/api/exact', function () {
      return jsonResponse({ route: 'exact' });
    });
  } catch (e) { R.errors.exact = codeOf(e); }

  var unsub = null;
  try {
    unsub = host.web.route('/temp', function () {
      return { status: 200, body: 'temp' };
    });
    unsub();
    unsub();
    R.unsubscribed = true;
  } catch (e) { R.errors.temp = codeOf(e); }

  R.errors.duplicate = (function () {
    try { host.web.route('/api/*', function () {}); return 'resolved'; }
    catch (e) { return codeOf(e); }
  })();
  R.errors.badPattern = (function () {
    try { host.web.route('api/x', function () {}); return 'resolved'; }
    catch (e) { return codeOf(e); }
  })();
  R.errors.badWildcard = (function () {
    try { host.web.route('/api/*/x', function () {}); return 'resolved'; }
    catch (e) { return codeOf(e); }
  })();
  R.errors.badHandler = (function () {
    try { host.web.route('/ok', 123); return 'resolved'; }
    catch (e) { return codeOf(e); }
  })();
  R.errors.badQueryPattern = (function () {
    try { host.web.route('/q?a=1', function () {}); return 'resolved'; }
    catch (e) { return codeOf(e); }
  })();
  R.routeAfterUnsub = (function () {
    try {
      var again = host.web.route('/temp', function () {
        return { status: 200, body: 'temp2' };
      });
      again();
      return 'resolved';
    }
    catch (e) { return codeOf(e); }
  })();

  host.__test.report('m10-web-main', R);
})();
