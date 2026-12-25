self.onmessage = function (e) {
  postMessage({ echo: e.data, href: self.location.href, origin: self.origin, name: self.name });
};
