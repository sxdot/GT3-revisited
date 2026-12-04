#!/usr/bin/env python3
"""Local server for the GT3R web build.

Serves the page and build output with the cross-origin isolation headers that threads need, and
the disc image at /disc.iso with HTTP Range support (the game reads it on demand).

  python3 web/serve.py --iso "/path/to/Gran Turismo 3.iso" [--build build-web] [--port 8080]
"""
import argparse, http.server, os, re, shutil

ap = argparse.ArgumentParser()
ap.add_argument('--iso', required=True)
ap.add_argument('--build', default='build-web')
ap.add_argument('--port', type=int, default=8080)
args = ap.parse_args()
WEB = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.abspath(args.build)
ISO = os.path.abspath(args.iso)
FILES = {'/': (WEB, 'index.html'), '/index.html': (WEB, 'index.html'),
         '/gt3r.js': (BUILD, 'gt3r.js'), '/gt3r.wasm': (BUILD, 'gt3r.wasm')}
TYPES = {'.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm', '.iso': 'application/octet-stream'}


class H(http.server.BaseHTTPRequestHandler):
    def headers_common(self, path):
        self.send_header('Cross-Origin-Opener-Policy', 'same-origin')
        self.send_header('Cross-Origin-Embedder-Policy', 'require-corp')
        self.send_header('Cache-Control', 'no-store')
        self.send_header('Accept-Ranges', 'bytes')
        self.send_header('Content-Type', TYPES.get(os.path.splitext(path)[1], 'application/octet-stream'))

    def resolve(self):
        p = self.path.split('?')[0]
        if p == '/disc.iso':
            return ISO
        if p in FILES:
            d, f = FILES[p]
            return os.path.join(d, f)
        return None

    def do_HEAD(self):
        self.serve(body=False)

    def do_GET(self):
        self.serve(body=True)

    def serve(self, body):
        path = self.resolve()
        if not path or not os.path.isfile(path):
            self.send_error(404)
            return
        size = os.path.getsize(path)
        start, end = 0, size - 1
        m = re.match(r'bytes=(\d+)-(\d*)', self.headers.get('Range', ''))
        if m:
            start = int(m.group(1))
            end = min(int(m.group(2)) if m.group(2) else size - 1, size - 1)
            self.send_response(206)
            self.send_header('Content-Range', f'bytes {start}-{end}/{size}')
        else:
            self.send_response(200)
        self.headers_common(path)
        self.send_header('Content-Length', str(end - start + 1))
        self.end_headers()
        if body:
            with open(path, 'rb') as f:
                f.seek(start)
                left = end - start + 1
                while left > 0:
                    chunk = f.read(min(left, 1 << 20))
                    if not chunk:
                        break
                    self.wfile.write(chunk)
                    left -= len(chunk)

    def log_message(self, fmt, *a):
        if 'disc.iso' not in self.path:
            super().log_message(fmt, *a)


print(f'GT3R web: http://localhost:{args.port}/  (disc: {ISO})')
http.server.ThreadingHTTPServer(('127.0.0.1', args.port), H).serve_forever()
