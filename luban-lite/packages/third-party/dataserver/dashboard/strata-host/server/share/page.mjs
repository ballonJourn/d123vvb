/**
 * The page PC2's browser opens: the list of files (name, size, modified, SHA-256) and a download link per file.
 * No video content is loaded, only the list. Self contained: no external script, font or image.
 * File names come from the network, so they are only ever put into the page with textContent / encodeURIComponent,
 * never as HTML.
 */
export const SCRIPT = `
(function () {
  var $ = function (id) { return document.getElementById(id); };
  function el(tag, cls, text) { var e = document.createElement(tag); if (cls) e.setAttribute('class', cls); if (text !== undefined) e.textContent = text; return e; }
  function size(n) { var u = ['B', 'KB', 'MB', 'GB', 'TB'], i = 0; while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; } return (i ? n.toFixed(n >= 100 ? 0 : 1) : String(n)) + ' ' + u[i]; }
  function href(name) { return '/d/' + name.split('/').map(encodeURIComponent).join('/'); }
  function render(d) {
    var body = $('rows'), rows = [];
    d.files.forEach(function (f) {
      var tr = el('tr');
      tr.appendChild(el('td', 'name', f.name));
      tr.appendChild(el('td', 'num', size(f.size)));
      tr.appendChild(el('td', 'num', new Date(f.mtimeMs).toLocaleString()));
      var h = el('td', 'hash', f.sha256 ? f.sha256 : (f.state === 'error' ? 'unavailable' : 'calculating...'));
      tr.appendChild(h);
      var td = el('td'), a = el('a', 'btn', 'Download');
      a.setAttribute('href', href(f.name)); a.setAttribute('download', f.name.split('/').pop());
      td.appendChild(a); tr.appendChild(td);
      rows.push(tr);
    });
    body.replaceChildren.apply(body, rows);
    $('empty').textContent = d.files.length ? '' : 'No files are shared right now.';
    $('status').textContent = d.files.length + (d.files.length === 1 ? ' file' : ' files') + (d.truncated ? ' (list cut off)' : '');
  }
  function tick() {
    fetch('/files.json', { cache: 'no-store' }).then(function (r) { return r.json(); }).then(function (d) {
      render(d); setTimeout(tick, d.files.some(function (f) { return f.state === 'hashing'; }) ? 1500 : 5000);
    }).catch(function () { $('status').textContent = 'Cannot reach the sender, retrying...'; setTimeout(tick, 3000); });
  }
  tick();
})();
`;

export const PAGE = `<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>D133 shared files</title>
<style>
:root{color-scheme:light dark;--bg:#fff;--fg:#1b1d21;--mut:#6b7280;--line:#e2e5ea;--acc:#2f6fed}
@media (prefers-color-scheme:dark){:root{--bg:#14161a;--fg:#e8eaee;--mut:#9aa1ad;--line:#2a2e35;--acc:#6b9cff}}
body{margin:0;padding:24px;background:var(--bg);color:var(--fg);font:15px/1.45 system-ui,-apple-system,"Segoe UI",sans-serif}
h1{font-size:20px;margin:0 0 4px}p{margin:0 0 16px;color:var(--mut)}
.wrap{overflow-x:auto}table{border-collapse:collapse;width:100%;min-width:640px}
th,td{text-align:left;padding:10px 12px;border-bottom:1px solid var(--line);vertical-align:top}
th{color:var(--mut);font-weight:600;font-size:13px}.num{white-space:nowrap}
.hash{font:12px ui-monospace,Consolas,monospace;word-break:break-all;color:var(--mut);max-width:34ch}
.name{word-break:break-all}a.btn{color:var(--acc);text-decoration:none;font-weight:600;white-space:nowrap}a.btn:hover{text-decoration:underline}
#empty{padding:16px 0;color:var(--mut)}small{display:block;margin-top:20px;color:var(--mut)}
</style></head><body>
<h1>Shared files</h1>
<p id="status">Loading...</p>
<div class="wrap"><table><thead><tr><th>Name</th><th>Size</th><th>Modified</th><th>SHA-256</th><th></th></tr></thead><tbody id="rows"></tbody></table></div>
<div id="empty"></div>
<small>To check a download: <code>certutil -hashfile "file" SHA256</code> (Windows) or <code>sha256sum file</code> (Linux/macOS) must print the SHA-256 above. An interrupted download can be resumed by the download manager of your browser.</small>
<script>${SCRIPT}</script>
</body></html>`;
