# D133 share: files from PC1 to PC2 through the board

PC1 (Ethernet) shares a folder, PC2 (WiFi AP) sees the list in a browser and downloads the files it picks.
The board only forwards the packets (IP forwarding between `e01` 192.168.1.1 and `w03` 192.168.169.1); nothing runs on it
for this and nothing on it changed. This is a **third plane**, next to the live UDP stream (`D133-STREAM.md`) and the pull
from the board's SD card (dataServer): whole files, TCP, so every byte arrives and is checked.

## Run it

PC1 (the PC on the board's Ethernet port, e.g. 192.168.1.10), with the dashboard:

```
node scripts/dev.mjs            (or npm run serve)  ->  http://127.0.0.1:8791  ->  D133 board  ->  Share files
  Folder on this PC: D:\sharefolds   [Use folder]   [Start sharing]
```

The section then shows the address for PC2, for example `http://192.168.1.10:8794/`. On PC2 open that in a browser: the list
(name, size, modified, SHA-256) and a **Download** link per file. Without the dashboard UI, from the shell:
`D133_SHARE_DIR=D:\sharefolds D133_SHARE_AUTOSTART=1 node server/index.mjs`.

| Variable | Default | |
|---|---|---|
| `D133_SHARE_DIR` | remembered folder | folder to share (wins over the remembered one) |
| `D133_SHARE_PORT` | host port + 3 | PC2's port; the next free one above it is used |
| `D133_SHARE_MAX_MBIT` | 20 (or the value last set in the dashboard) | speed cap for **all downloads together**, in Mbit/s; `0` = no limit; for this run it wins over the remembered value |
| `D133_SHARE_AUTOSTART` | off | open the port at start when a folder is set; otherwise only Start sharing opens it |

PC2 command line (Node 20, only `server/share/get.mjs` and `server/share/paths.mjs`, no `npm install`):

```
node server/share/get.mjs http://192.168.1.10:8794 --list
node server/share/get.mjs http://192.168.1.10:8794 demo.mp4 --out .\downloads      resumes, then checks the SHA-256
node server/share/get.mjs http://192.168.1.10:8794 --all --out .\downloads
```

If PC2 cannot open the page: PC1's firewall must allow that TCP port from the board's network, and PC1 must be able to ping PC2
(PC2 needs a route to 192.168.1.0/24 via 192.168.169.1 if it has another default route; the board's DHCP server hands out the gateway).

## What PC2 can reach

Only `GET /` (page), `GET /files.json` (list, never the path of the folder) and `GET /d/<name>` (a file). Everything else is 404, every method but
GET/HEAD is 405 (no upload), no CORS header, strict CSP. The Strata host (chat, models, settings, the controls of this section) stays on
127.0.0.1 and refuses requests whose Origin is not local.

## Where each statement went

**node** = `node --test server/share/test/*.test.mjs tests/d133-share.test.mjs` (real HTTP on loopback; the last file runs the real host),
**tsc** = `tsc --noEmit`, **board / PC / browser** = needs the real setup and **has not been done**.

| Statement | Code | Verified |
|---|---|---|
| The folder (e.g. `D:\sharefolds`) is set once and remembered | `share.mjs` `setDir` (absolute, existing, a folder; saved in `STRATA_HOME/d133-share.json`) | node `share.test` |
| Nothing is exposed until Start sharing | `share.mjs` `start` / `stop`; `autostart` is opt-in | node `share.test`, `d133-share.test` |
| The list: name, size, modified time, SHA-256 | `catalog.mjs` (regular files only, hash in the background, cached by name+size+mtime, a file that changes while read is hashed again) | node `catalog.test` |
| Download with resume | `serve.mjs` (Range `a-b`, `a-`, `-n`; 416; If-Range; ETag) | node `serve.test` (resume after an aborted transfer gives the identical file) |
| Reject `..` and other paths outside the folder | `paths.mjs` (+ real path inside real folder, symlinks followed) | node `paths.test`, `listener.test` (encoded and plain) |
| A separate read-only port, 0.0.0.0, three routes | `listener.mjs` | node `listener.test` (every other method 405, no host route exists there, no CORS header, 414) |
| The page lists the files, no video content loaded | `page.mjs` (self contained; names only as text) | node `page.test` against a small fake DOM (a hostile name stays text); **Chromium** (Playwright): list, hashes and sizes shown, no console errors; other browsers not tried |
| Click to download | `page.mjs` link `/d/<name>` + `serve.mjs` | node (the route); **Chromium**: Download of a 200 MB file saved by the browser, SHA-256 identical to the original |
| Check the download with SHA-256 | `get.mjs`: `.part` + ETag, automatic retries, renamed only when the SHA-256 on disk equals PC1's; the page shows it for a manual `certutil` / `sha256sum` | node `get.test` (whole, resume sends only the rest, other version discarded, cut connection resumed, one flipped byte caught) |
| Strata section: folder, start/stop, PC2's address, the files, the downloads | `D133Share.tsx`, `d133-types.ts`, `d133.css`, `index.mjs` `/api/d133/share*` | tsc clean; routes: node `d133-share.test` (real host, incl. 403 for a non-local Origin); **rendered in Chromium and looked at**: empty folder, sharing with a finished download of 200 MB, the folder remembered after a host restart and not shared until Start |
| Same style as Board and Stream | same components (`st-card`, `Btn`, `Pill`, `Bar`, `native-performance-table`) | tsc; the Share section was looked at on its own, not side by side with the other sections |
| Downloads shown with progress, resume offset, speed, state | `serve.mjs` `transfers()` -> `D133Share.tsx` | node `serve.test`, `share.test` |
| The board is not changed | `git diff 1aed2521..HEAD --stat` touches only `strata-host/` and the workflow | git |
| Downloads limited to 20 Mbit/s (all together; changeable in the dashboard while they run) | `serve.mjs` `pace` (16 KB pieces scheduled one after the other, no bursts), `share.mjs` `setLimit` / default 20 / remembered, `index.mjs` `POST /api/d133/share/limit`, `D133Share.tsx` field | node (`serve.test`: 3 MB at 8 Mbit/s within +-20 %, two downloads share 16, limit changed mid-download; `share.test`; `d133-share.test`); **Chromium**: 30 MB took 12.7 s (18.9 Mbit/s including the browser), the dashboard showed 20.00; setting 5 and 0 in the page took effect |
| 200 MB video | whole-file path on loopback: 200 MB, SHA-256 in 0.2 s, download 0.8 s, identical (`cmp`), process memory +13 MB (streamed) | loopback only |

## The board's CPU

The board forwards every packet in software (the Ethernet driver copies each received frame into an lwIP buffer, the WiFi driver copies it again
into its send buffer), so its CPU follows the packet rate, i.e. the speed. Nothing in this path decodes video, and the hardware checksum offload
of the Ethernet MAC is off in this build (see the notes at the end of this section before switching anything).

* The serial command `top` of this firmware is the `cpu_usage` package: it prints **one number** (`cpu: N`, the whole system), not per thread.
  **Never use `top -l N`**: it starts a thread that burns N % CPU on purpose. `list_thread` should not show a thread called `usage`.
* Per-thread numbers need the `cpu_load` package (`LPKG_USING_CPU_LOAD`, default n). It registers the same command name `top`, so `cpu_usage` must be
  switched off for it; that needs a rebuild and a flash and has not been tried.
* Hardware checksum: the Ethernet driver enables it only with `LPKG_LWIP_USING_TX/RX_HW_CHECKSUM` (a different lwIP package), lwIP skips its own checksums
  with `RT_LWIP_USING_HW_CHECKSUM`. They are separate switches; turning on only the second one would send packets without checksums.
* To find what the board can take, step the cap (5, 10, 20 ... Mbit/s, in the dashboard) and write down `cpu:` and `netmon` at each step.

## What only the real setup can confirm

* **Speed through the board.** The ramp test showed no UDP loss up to 20 Mbit/s; TCP through lwIP forwarding and the AIC8800 has not been measured. Watch the
  board's counters (`netmon`, the interface table, "Refused") during a download; a 200 MB file takes about 80 s at the default cap of 20 Mbit/s, 160 s at 10 Mbit/s. Whether 20 Mbit/s brings the board's CPU to an acceptable level has **not** been measured.
* PC1's firewall and routes, and PC2 reaching the page, as described above.
* Firefox / Edge, and a browser resuming an interrupted download by itself: the server supports it (Range, ETag); Chromium was only tried for a complete download.
