/* App Realm M10 deny fixture: web.root is served, but web.route was not
   declared so both the local API and raw broker calls must fail closed. */
(function () {
  var R = { realm: host.realm, origin: host.web.origin, routeType: typeof host.web.route };
  function codeOf(e) { return (e && e.code) ? e.code : String(e); }
  try { host.web.route('/x', function () {}); R.localCode = 'resolved'; }
  catch (e) { R.localCode = codeOf(e); }
  try { host.web.route; } catch (e) {}
  host.__test.rawCall('web', 'route', ['/x', null]).then(function () {
    R.rawCode = 'resolved';
    return host.__test.report('m10-web-deny', R);
  }, function (e) {
    R.rawCode = codeOf(e);
    return host.__test.report('m10-web-deny', R);
  });
})();
