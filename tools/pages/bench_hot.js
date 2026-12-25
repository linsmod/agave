// Hot-path benchmark for the QIMEI-style workloads (R60/R64).
// Runs through the probe or the bare engine harness; prints ms per bench.
var N = 2000000;

var arr = new Array(1024);
for (var i = 0; i < 1024; i++) arr[i] = i;

var obj = { a: 1, b: 2, c: 3, d: 4 };
var keys = ['a', 'b', 'c', 'd'];

var G = new Array(4096);
var T = new Array(4096);
for (var i = 0; i < 4096; i++) { G[i] = (i * 37) & 1023; T[i] = (i * 1103515245 + 12345) >> 7; }

var sink = 0;

function bench(name, fn) {
  var t0 = Date.now();
  var r = fn();
  var t1 = Date.now();
  console.log(name + '=' + (t1 - t0) + 'ms (' + ((t1 - t0) * 1e6 / N).toFixed(1) + ' ns/iter) sum=' + r);
}

bench('empty', function () {
  var s = 0;
  for (var j = 0; j < N; j++) s++;
  return s;
});

bench('dense-read', function () {
  var s = 0;
  for (var j = 0; j < N; j++) s += arr[j & 1023];
  return s;
});

bench('dense-write', function () {
  for (var j = 0; j < N; j++) arr[j & 1023] = j;
  return arr[7];
});

// The SDK shape: G[T[++P]] with a moving program counter.
bench('vm-dispatch', function () {
  var s = 0, P = 0;
  for (var j = 0; j < N; j++) {
    P = (P + 1) & 4095;
    s += G[T[P] & 4095];
  }
  return s;
});

bench('static-key', function () {
  var s = 0;
  for (var j = 0; j < N; j++) s += obj.a + obj.b;
  return s;
});

bench('dyn-string-key', function () {
  var s = 0, k = 'a';
  for (var j = 0; j < N; j++) { s += obj[k]; if ((j & 1023) === 0) k = keys[(j >> 10) & 3]; }
  return s;
});

bench('interned-key', function () {
  var s = 0;
  for (var j = 0; j < N; j++) s += obj[keys[j & 3]];
  return s;
});

probeExit('hot bench done sink=' + sink);
