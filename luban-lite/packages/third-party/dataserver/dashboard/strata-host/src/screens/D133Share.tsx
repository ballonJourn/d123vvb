/**
 * Share a folder of PC1 with PC2 through the board (the board only forwards the packets).
 *
 *   folder       the path on this PC (e.g. D:\sharefolds), remembered; Start opens the read-only port
 *   speed cap    one limit for all downloads together (Mbit/s, 0 = none, default 20): the board's CPU follows the packet rate
 *   address      what to type in PC2's browser: http://<this PC's address on the board's Ethernet>:<port>/
 *   files        the same list PC2 sees: name, size, modified, SHA-256 (computed here, in the background)
 *   transfers    every download PC2 started: progress, speed, finished or interrupted
 *
 * Data: /api/d133/share, server/share/*. The port PC2 uses serves the list and the downloads only (GET/HEAD);
 * these controls exist only on this host's own address.
 */
import { tr } from '../lib/i18n';
import { useEffect, useState } from 'react';
import { api } from '../lib/client';
import { Bar, Btn, Pill } from '../components/ui';
import type { ShareState } from './d133-types';
import { bytes, bps } from './d133-format';

const STATE = { active: 'Downloading', done: 'Done', aborted: 'Interrupted' } as const;
const TONE = { active: 'warn', done: 'accent', aborted: 'danger' } as const;

export function D133Share() {
  const [st, setSt] = useState<ShareState | null>(null);
  const [dir, setDir] = useState(''), [dirTouched, setDirTouched] = useState(false);
  const [lim, setLim] = useState(''), [limTouched, setLimTouched] = useState(false);
  const [problem, setProblem] = useState<string | null>(null);
  const [copied, setCopied] = useState<string | null>(null);

  useEffect(() => {          // a second while a download or a hash is running, else every 3 s
    let live = true, id = 0;
    const tick = () => void api.get<ShareState>('/api/d133/share').then(s => {
      if (!live) return; setSt(s); setDir(d => d || s.dir || ''); setLim(l => l === '' ? String(s.limitMbit) : l);
      id = window.setTimeout(tick, s.active > 0 || s.hashing ? 1000 : 3000);
    }).catch(() => { if (live) id = window.setTimeout(tick, 3000); });
    tick();
    return () => { live = false; window.clearTimeout(id); };
  }, []);

  const run = async (path: string, body?: unknown) => {
    try { setSt(await api.post<ShareState>(path, body ?? {})); setProblem(null); }
    catch (e: any) { setProblem(String(e?.message ?? e)); }
  };
  const limNum = Number(lim), limOk = lim.trim() !== '' && Number.isFinite(limNum) && limNum >= 0 && limNum <= 10000;
  const setLimit = () => run('/api/d133/share/limit', { mbit: limNum }).then(() => { setLimTouched(false); setLim(String(limNum)); });
  const setFolder = () => run('/api/d133/share/dir', { dir: dir.trim() }).then(() => setDirTouched(false));
  const copy = (url: string) => { void navigator.clipboard?.writeText(url).then(() => { setCopied(url); window.setTimeout(() => setCopied(c => c === url ? null : c), 1500); }).catch(() => {}); };

  const files = st?.files ?? [], transfers = st?.transfers ?? [];
  return <section className="st-card">
    <div className="section-toolbar"><h2 className="h4">{tr('Share files: PC1 \u2192 D133 \u2192 PC2')}</h2>
      {tr(st ? <Pill tone={st.listening ? 'accent' : 'warn'} dot>{tr(st.listening ? 'Sharing' : 'Not sharing')}</Pill> : null)}</div>
    <p className="xs muted">{tr('Reliable copy of whole files (TCP, resumable, checked with SHA-256). The board only forwards the packets; PC2 opens a page that lists the files below and downloads the ones it picks.')}</p>
    <div className="d133-form d133-form--share">
      <label className="input-field"><span>{tr('Folder on this PC')}</span><input className="st-input" value={dir} placeholder="D:\sharefolds" onChange={e => { setDir(e.target.value); setDirTouched(true); }} onKeyDown={e => { if (e.key === 'Enter') void setFolder(); }} spellCheck={false} autoComplete="off"/></label>
      <div className="d133-form__actions">
        <Btn icon="folder" disabled={!dir.trim() || (!dirTouched && !!st?.dirOk && dir === st?.dir)} onClick={() => void setFolder()}>{tr('Use folder')}</Btn>
        {st?.listening
          ? <Btn icon="stop" onClick={() => void run('/api/d133/share/stop')}>{tr('Stop sharing')}</Btn>
          : <Btn variant="primary" icon="link" disabled={!st?.dirOk || dirTouched} onClick={() => void run('/api/d133/share/start')}>{tr('Start sharing')}</Btn>}
      </div>
    </div>
    <div className="d133-form d133-form--share">
      <label className="input-field"><span>{tr('Speed limit for all downloads together (Mbit/s, 0 = no limit)')}</span><input className="st-input" inputMode="decimal" value={lim} placeholder="20" onChange={e => { setLim(e.target.value); setLimTouched(true); }} onKeyDown={e => { if (e.key === 'Enter' && limOk) void setLimit(); }} spellCheck={false} autoComplete="off"/></label>
      <div className="d133-form__actions"><Btn disabled={!limTouched || !limOk} onClick={() => void setLimit()}>{tr('Set limit')}</Btn></div>
    </div>
    <p className="xs muted">{tr(st ? (st.limitMbit ? `Now limited to ${st.limitMbit} Mbit/s. ` : 'Now unlimited. ') : '')}{tr('The board forwards every packet in software, so its CPU load follows the speed: lower the limit if the board gets too busy.')}</p>
    {tr(st && st.dir && !st.dirOk ? <p className="xs inline-error">{tr('The folder is gone or not readable: ')}{tr(st.dir)}</p> : null)}
    {tr(problem ? <p className="xs inline-error">{tr(problem)}</p> : null)}
    {tr(st?.startError && !st.listening ? <p className="xs inline-error">{tr(st.startError)}</p> : null)}

    {tr(st?.listening ? <div className="d133-urls">
      <div className="small">{tr('On PC2 open (the address that is on the board\u2019s Ethernet network, normally 192.168.1.x):')}</div>
      {st.urls.length ? st.urls.map(u => <div key={u.url} className="d133-url"><code>{tr(u.url)}</code><span className="xs muted">{tr(u.iface)}</span>
        <Btn size="sm" icon={copied === u.url ? 'check' : 'copy'} onClick={() => copy(u.url)}>{tr(copied === u.url ? 'Copied' : 'Copy')}</Btn></div>)
        : <p className="xs inline-error">{tr('This PC has no network address.')}</p>}
      <p className="xs muted">{tr(`If PC2 cannot open it: allow TCP port ${st.port} in this PC\u2019s firewall for the board\u2019s network, and check that PC1 can ping PC2.`)}</p>
    </div> : null)}

    <div className="section-toolbar d133-share__sub"><h3 className="h4">{tr('Files PC2 can see')}</h3>
      {tr(st?.dir ? <span className="small muted">{tr(`${files.length} ${files.length === 1 ? 'file' : 'files'}`)}{tr(st.truncated ? ' \u00b7 list cut off' : '')}{tr(st.hashing ? ` \u00b7 SHA-256 of ${st.hashing.name}: ${st.hashing.total ? Math.floor(st.hashing.done / st.hashing.total * 100) : 100} %` : '')}</span> : null)}</div>
    <div className="st-tablewrap"><table className="st-table native-performance-table">
      <thead><tr><th>{tr('File')}</th><th>{tr('Size')}</th><th>{tr('Modified')}</th><th>{tr('SHA-256')}</th></tr></thead>
      <tbody>{tr(files.length ? files.map(f => <tr key={f.name}>
        <td><strong>{tr(f.name)}</strong></td><td className="num">{tr(bytes(f.size))}</td><td className="num">{tr(new Date(f.mtimeMs).toLocaleString())}</td>
        <td className="num"><small title={f.sha256 ?? ''}>{tr(f.sha256 ? `${f.sha256.slice(0, 16)}\u2026` : f.state === 'error' ? 'unavailable' : 'calculating\u2026')}</small></td>
      </tr>) : <tr><td colSpan={4}>{tr(st?.dir ? 'The folder has no files.' : 'Choose a folder to share, for example D:\\sharefolds.')}</td></tr>)}</tbody>
    </table></div>

    <div className="section-toolbar d133-share__sub"><h3 className="h4">{tr('Downloads by PC2')}</h3>{tr(st && st.active > 0 ? <span className="small muted">{tr(`${st.active} running`)}</span> : null)}</div>
    <div className="st-tablewrap"><table className="st-table native-performance-table">
      <thead><tr><th>{tr('File')}</th><th>{tr('PC2')}</th><th>{tr('Progress')}</th><th>{tr('Speed')}</th><th>{tr('State')}</th></tr></thead>
      <tbody>{tr(transfers.length ? transfers.map(t => <tr key={t.id}>
        <td><strong>{tr(t.name)}</strong>{tr(t.start > 0 ? <small>{tr(`resumed at ${bytes(t.start)}`)}</small> : null)}</td>
        <td className="num">{tr(t.peer)}</td>
        <td className="d133-progress"><Bar label={tr(`Download of ${t.name}`)} tone={t.state === 'aborted' ? 'danger' : 'accent'} value={t.total ? t.sent / t.total * 100 : 100}/><small>{tr(`${bytes(t.sent)} of ${bytes(t.total)}`)}</small></td>
        <td className="num">{tr(bps(t.mbit * 1e6))}</td>
        <td><Pill tone={TONE[t.state]} dot>{tr(STATE[t.state])}</Pill></td>
      </tr>) : <tr><td colSpan={5}>{tr('Nothing downloaded yet.')}</td></tr>)}</tbody>
    </table></div>
    <p className="xs muted">{tr('The SHA-256 is computed on this PC. After a download, compare it with certutil -hashfile <file> SHA256 (Windows) or sha256sum (Linux/macOS) on PC2.')}</p>
  </section>;
}
