/**
 * The read-only listener PC2 talks to. It is a separate server on its own port (bound to 0.0.0.0), not part of
 * the Strata host, whose controls stay on 127.0.0.1. It knows exactly three routes and nothing else:
 *
 *   GET /            the page (page.mjs)
 *   GET /files.json  the list: name, size, mtime, sha256, state   (never the path of the folder on PC1)
 *   GET /d/<name>    one file (serve.mjs: Range, resume)
 *
 * Every other path is 404, every method but GET and HEAD is 405 (there is no upload), and no CORS header is
 * sent, so a web page from another origin cannot read the list in a visitor's browser.
 */
import http from 'node:http';
import { PAGE } from './page.mjs';

const BASE = { 'x-content-type-options': 'nosniff', 'referrer-policy': 'no-referrer' };

export function createListener({ catalog, downloads, host = '0.0.0.0' }) {
  let server = null, port = 0;

  async function handle(req, res) {
    if ((req.url ?? '').length > 4096) { res.writeHead(414, BASE); res.end(); return; }
    const method = req.method ?? 'GET';
    if (method !== 'GET' && method !== 'HEAD') { res.writeHead(405, { ...BASE, allow: 'GET, HEAD' }); res.end(); return; }
    const path = (req.url ?? '/').split('?')[0];
    if (path === '/') {
      res.writeHead(200, { ...BASE, 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store',
        'content-security-policy': "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'" });
      res.end(method === 'HEAD' ? undefined : PAGE); return;
    }
    if (path === '/files.json') {
      const body = JSON.stringify(await catalog.list());
      res.writeHead(200, { ...BASE, 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' });
      res.end(method === 'HEAD' ? undefined : body); return;
    }
    if (path.startsWith('/d/')) {
      let name;
      try { name = path.slice(3).split('/').map(decodeURIComponent).join('/'); }
      catch { res.writeHead(400, BASE); res.end(); return; }
      Object.entries(BASE).forEach(([k, v]) => res.setHeader(k, v));
      return downloads.handle(req, res, name);
    }
    res.writeHead(404, { ...BASE, 'content-type': 'text/plain; charset=utf-8' }); res.end('not found');
  }

  return {
    /** Listens on `wanted` (0: any free port) and resolves with the port. */
    start(wanted) {
      if (server) return Promise.resolve(port);
      return new Promise((resolve, reject) => {
        const s = http.createServer((req, res) => { handle(req, res).catch(() => { if (!res.headersSent) res.writeHead(500, BASE); res.end(); }); });
        s.requestTimeout = 30_000; s.headersTimeout = 15_000; s.keepAliveTimeout = 5_000;
        s.on('clientError', (_e, sock) => sock.destroy());
        s.once('error', reject);
        s.listen(wanted, host, () => { s.off('error', reject); server = s; port = s.address().port; resolve(port); });
      });
    },
    stop() {
      const s = server; server = null; port = 0;
      return new Promise(resolve => { if (!s) return resolve(); s.close(() => resolve()); s.closeAllConnections(); });
    },
    get listening() { return !!server; },
    get port() { return port; },
    host,
  };
}
