#!/usr/bin/env python3
"""Tiny HTTP fixture for engine_gate_probe.

Serves engine_gate/www and records every requested path (one per line) so the
test can prove a rejected navigation/redirect target never hit the network.
"""
import argparse
import os
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', type=int, required=True)
    ap.add_argument('--root', required=True)
    ap.add_argument('--log', required=True)
    args = ap.parse_args()
    root = os.path.abspath(args.root)
    log_path = os.path.abspath(args.log)

    class Handler(SimpleHTTPRequestHandler):
        def __init__(self, *a, **kw):
            super().__init__(*a, directory=root, **kw)

        def log_message(self, fmt, *a):
            pass

        def record(self):
            with open(log_path, 'a', encoding='utf-8') as f:
                f.write(self.path + '\n')

        def do_GET(self):
            self.record()
            if self.path.split('?', 1)[0] == '/allowed/redirect':
                self.send_response(302)
                self.send_header('Location', '/outside/target.html')
                self.send_header('Content-Length', '0')
                self.end_headers()
                return
            super().do_GET()

    srv = ThreadingHTTPServer(('127.0.0.1', args.port), Handler)
    print('READY', flush=True)
    srv.serve_forever()


if __name__ == '__main__':
    main()