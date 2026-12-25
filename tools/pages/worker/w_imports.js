importScripts('w_dep.js');
self.onmessage = function (e) {
  postMessage('dep=' + self.AGB_DEP + ' echo=' + e.data + ' href=' + self.location.href);
};
