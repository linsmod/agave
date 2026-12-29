(function () {
  var origin = window.location.origin || (window.location.protocol + '//' + window.location.host);
  var R = {
    realm: host.realm,
    host: window.location.host,
    protocol: window.location.protocol,
    origin: origin,
    href: window.location.href,
    hostWebOrigin: host.web.origin,
    staticSub: window.__m10StaticSub || null,
    tests: {}
  };

  function codeOf(e) { return (e && e.code) ? e.code : String(e); }
  function errorText(e) { return codeOf(e) + ': ' + (e && e.message ? e.message : String(e)); }

  function headerOf(resp, name) {
    try { return resp.headers.get(name); } catch (e) { return null; }
  }

  function readText(resp) {
    return resp.text().then(function (t) {
      return {
        status: resp.status,
        text: t,
        contentType: headerOf(resp, 'Content-Type'),
        contentLength: headerOf(resp, 'Content-Length'),
        cacheControl: headerOf(resp, 'Cache-Control'),
        xRoute: headerOf(resp, 'X-Route'),
        xCustom: headerOf(resp, 'X-Custom'),
        xBin: headerOf(resp, 'X-Bin')
      };
    });
  }

  function fetchText(path, opts) {
    return fetch(path, opts).then(readText);
  }

  function fetchJson(path, opts) {
    return fetchText(path, opts).then(function (r) {
      var parsed = null;
      try { parsed = JSON.parse(r.text); } catch (e) {}
      return { status: r.status, json: parsed, text: r.text, xRoute: r.xRoute, xCustom: r.xCustom };
    });
  }

  var chain = Promise.resolve();
  function step(name, fn) {
    chain = chain.then(function () {
      return Promise.resolve().then(fn).then(function (value) {
        R.tests[name] = value;
      }, function (e) {
        R.tests[name] = { error: errorText(e) };
      });
    });
    return chain;
  }

  step('viewRouteDenied', function () {
    var res = { realm: host.realm, origin: host.web.origin, routeCode: null };
    try { host.web.route('/x', function () {}); res.routeCode = 'resolved'; }
    catch (e) { res.routeCode = codeOf(e); }
    return res;
  });

  step('location', function () {
    return {
      origin: origin,
      host: window.location.host,
      protocol: window.location.protocol,
      href: window.location.href,
      scriptMarker: window.__m10StaticSub || null,
      h1: document.getElementById('marker') ? document.getElementById('marker').textContent : null
    };
  });

  var indexGet = null;
  step('staticIndex', function () {
    return fetchText('/index.html').then(function (r) {
      indexGet = r;
      return r;
    });
  });

  step('staticHead', function () {
    return fetchText('/index.html', { method: 'HEAD' }).then(function (r) {
      return {
        status: r.status,
        text: r.text,
        contentType: r.contentType,
        contentLength: r.contentLength,
        cacheControl: r.cacheControl,
        getLength: indexGet ? indexGet.text.length : -1
      };
    });
  });

  step('staticSubDir', function () {
    return fetchText('/sub/');
  });

  step('staticMissing', function () {
    return fetchText('/missing.txt');
  });

  step('staticForbiddenBackslash', function () {
    return fetchText('/%5Csecret.txt');
  });

  step('staticTooLarge', function () {
    return fetchText('/big.bin');
  });

  step('staticReparse', function () {
    return fetchText('/linkout/secret.txt');
  });

  step('staticForbiddenColon', function () {
    return fetchText('/%3Asecret.txt');
  });

  step('exactPrecedence', function () {
    return fetchJson('/api/exact');
  });

  step('echoPost', function () {
    return fetchJson('/api/echo?x=1&x=2&k=v', {
      method: 'POST',
      headers: { 'X-Test': 'AbC' },
      body: 'hello-body'
    });
  });

  step('queryDecode', function () {
    return fetchJson('/api/echo?q=a+b&enc=%E7%88%B1');
  });

  step('binary', function () {
    return fetch('/api/binary').then(function (resp) {
      var headers = {
        status: resp.status,
        contentType: headerOf(resp, 'Content-Type'),
        xBin: headerOf(resp, 'X-Bin')
      };
      return resp.arrayBuffer().then(function (buf) {
        var bytes = Array.prototype.slice.call(new Uint8Array(buf));
        headers.bytes = bytes;
        return headers;
      });
    });
  });

  step('asyncDelay', function () {
    var t0 = Date.now();
    return fetchJson('/api/async').then(function (r) {
      r.delta = Date.now() - t0;
      return r;
    });
  });

  step('syncXhr', function () {
    var xhr = new XMLHttpRequest();
    xhr.open('GET', '/api/sync', false);
    xhr.send(null);
    return { status: xhr.status, text: xhr.responseText };
  });

  step('route404', function () {
    return fetchText('/api/missing').then(function (a) {
      return fetchText('/temp').then(function (b) {
        return { apiMissing: a, unsubscribed: b };
      });
    });
  });

  step('badStatus', function () {
    return fetchText('/api/badstatus');
  });

  step('requestTooLarge', function () {
    var big = new Uint8Array(1048577);
    return fetchText('/api/echo', { method: 'POST', body: big });
  });

  step('status', function () {
    return fetchJson('/api/status');
  });

  chain.then(function () {
    return host.__test.report('m10-web-view', R);
  }).then(function () {
    return fetch('/api/quit', { method: 'POST' }).catch(function () {});
  }, function () {
    return fetch('/api/quit', { method: 'POST' }).catch(function () {});
  });
})();
