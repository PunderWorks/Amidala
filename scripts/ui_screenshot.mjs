#!/usr/bin/env node
// ui_screenshot.mjs -- screenshots a web UI page served by scripts/web_dev.py,
// for PR descriptions (see AGENTS.md, "Screenshots in UI PRs").
//
//   node scripts/ui_screenshot.mjs /backup shots/backup.png
//   node scripts/ui_screenshot.mjs /backup shots/problems.png \
//       --eval "showProblems({settings:3,problemCount:1,canForce:true,problems:[{line:2,why:'rejected',text:'foo=1'}]})"
//
// Options:
//   --base URL      the dev server (default http://localhost:8080)
//   --width N       viewport width in CSS px (default 900; 390 for a phone)
//   --height N      viewport height (default 900); the shot is the full page
//   --theme T       dark or light (default dark), as the theme toggle sets it
//   --eval JS       run after the page loads, to put it in the state to show
//                   (a promise is awaited)
//   --wait MS       settle time after load and after --eval (default 800)
//
// Drives headless Chrome over the DevTools protocol with Node's built-in
// WebSocket (Node 22+), so it needs no npm packages. Chrome is found at the
// usual macOS/Linux paths, or set CHROME=/path/to/chrome.

import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';

function usage(msg) {
  if (msg) console.error(msg);
  console.error('usage: node scripts/ui_screenshot.mjs <path> <out.png> [--base URL] [--width N] ' +
                '[--height N] [--theme dark|light] [--eval JS] [--wait MS]');
  process.exit(2);
}

const args = process.argv.slice(2);
const opts = { base: 'http://localhost:8080', width: 900, height: 900, theme: 'dark', eval: '', wait: 800 };
const positional = [];
for (let i = 0; i < args.length; i++) {
  const a = args[i];
  if (!a.startsWith('--')) { positional.push(a); continue; }
  const key = a.slice(2);
  if (!(key in opts) || i + 1 >= args.length) usage('bad option: ' + a);
  const v = args[++i];
  opts[key] = typeof opts[key] === 'number' ? Number(v) : v;
}
if (positional.length !== 2) usage();
const [pagePath, outPath] = positional;
if (typeof WebSocket === 'undefined') usage('needs Node 22 or later (built-in WebSocket)');

function findChrome() {
  const candidates = [
    process.env.CHROME,
    '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
    '/Applications/Chromium.app/Contents/MacOS/Chromium',
    '/usr/bin/google-chrome', '/usr/bin/google-chrome-stable',
    '/usr/bin/chromium', '/usr/bin/chromium-browser',
  ];
  const found = candidates.find((p) => p && existsSync(p));
  if (!found) usage('Chrome not found; set CHROME=/path/to/chrome');
  return found;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function devtoolsUrl(port) {
  for (let i = 0; i < 50; i++) {
    try {
      const r = await fetch(`http://127.0.0.1:${port}/json/version`);
      return (await r.json()).webSocketDebuggerUrl;
    } catch { await sleep(100); }
  }
  throw new Error('Chrome did not start');
}

const port = 9300 + Math.floor(Math.random() * 600);
const profile = mkdtempSync(join(tmpdir(), 'amidala-shot-'));
const chrome = spawn(findChrome(), [
  '--headless=new', '--disable-gpu', '--hide-scrollbars', '--no-first-run',
  '--no-default-browser-check', `--remote-debugging-port=${port}`, `--user-data-dir=${profile}`,
  'about:blank',
], { stdio: 'ignore' });

let ws;
try {
  ws = new WebSocket(await devtoolsUrl(port));
  await new Promise((res, rej) => { ws.onopen = res; ws.onerror = rej; });
  let nextId = 1;
  const pending = new Map();
  const waiters = [];
  ws.onmessage = (ev) => {
    const m = JSON.parse(ev.data);
    if (m.id && pending.has(m.id)) {
      const { res, rej } = pending.get(m.id);
      pending.delete(m.id);
      m.error ? rej(new Error(m.error.message)) : res(m.result);
    } else if (m.method) {
      for (const w of waiters.slice()) if (w.method === m.method) { waiters.splice(waiters.indexOf(w), 1); w.res(m.params); }
    }
  };
  const send = (method, params = {}, sessionId) => new Promise((res, rej) => {
    const id = nextId++;
    pending.set(id, { res, rej });
    ws.send(JSON.stringify({ id, method, params, sessionId }));
  });
  const once = (method) => new Promise((res) => waiters.push({ method, res }));

  const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
  const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true });
  const s = (method, params) => send(method, params, sessionId);
  await s('Page.enable');
  await s('Emulation.setDeviceMetricsOverride',
          { width: opts.width, height: opts.height, deviceScaleFactor: 2, mobile: opts.width < 600 });
  // The pages pick their theme from localStorage before they render.
  await s('Page.addScriptToEvaluateOnNewDocument',
          { source: `localStorage.setItem('amidala-theme', ${JSON.stringify(opts.theme)});` });
  const loaded = once('Page.loadEventFired');
  await s('Page.navigate', { url: new URL(pagePath, opts.base).href });
  await loaded;
  await sleep(opts.wait);
  if (opts.eval) {
    const r = await s('Runtime.evaluate', { expression: opts.eval, awaitPromise: true });
    if (r.exceptionDetails) throw new Error('--eval failed: ' + (r.exceptionDetails.exception?.description || r.exceptionDetails.text));
    await sleep(opts.wait);
  }
  const { cssContentSize } = await s('Page.getLayoutMetrics');
  const height = Math.max(opts.height, Math.ceil(cssContentSize.height));
  const shot = await s('Page.captureScreenshot', {
    format: 'png', captureBeyondViewport: true,
    clip: { x: 0, y: 0, width: opts.width, height, scale: 1 },
  });
  mkdirSync(dirname(outPath) || '.', { recursive: true });
  writeFileSync(outPath, Buffer.from(shot.data, 'base64'));
  console.log(`${outPath} (${opts.width}x${height})`);
} finally {
  try { ws?.close(); } catch {}
  chrome.kill();
  await sleep(200);
  rmSync(profile, { recursive: true, force: true });
}
