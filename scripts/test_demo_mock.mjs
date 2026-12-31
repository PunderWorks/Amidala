// Tests for scripts/demo/demo-mock.js (#355 Live Web UI Demo):
// verifies zero API route drift against web/, stateful CRUD & persistence,
// audio synthesis, firmware upload blocking, and external URL sandboxing.
// Run with: node --test scripts/test_demo_mock.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const seedJson = execFileSync(
  'python3',
  [path.join(root, 'scripts', 'build_demo.py'), '--seed-only'],
  { encoding: 'utf8', maxBuffer: 10 * 1024 * 1024 }
);
const SEED = JSON.parse(seedJson);

const ctx = vm.createContext({ URL, TextDecoder, TextEncoder });
vm.runInContext(
  fs.readFileSync(path.join(root, 'scripts', 'demo', 'demo-mock.js'), 'utf8'),
  ctx,
  { filename: 'scripts/demo/demo-mock.js' }
);
const DemoMock = ctx.DemoMock;

function makeMemoryStorage() {
  const map = new Map();
  return {
    getItem: (k) => (map.has(k) ? map.get(k) : null),
    setItem: (k, v) => { map.set(k, String(v)); },
    removeItem: (k) => { map.delete(k); },
    clear: () => { map.clear(); },
  };
}

function collectWebApiRoutes() {
  const webDir = path.join(root, 'web');
  const found = new Set();
  const re = /['"](\/api\/[a-z0-9/_-]+|\/update)(?:\?[^'"]*)?['"]/gi;
  function walk(dir) {
    for (const ent of fs.readdirSync(dir, { withFileTypes: true })) {
      const full = path.join(dir, ent.name);
      if (ent.isDirectory()) walk(full);
      else if (/\.(html|js)$/i.test(ent.name)) {
        const text = fs.readFileSync(full, 'utf8');
        let m;
        while ((m = re.exec(text)) !== null) {
          let route = m[1].replace(/\/+$/, '') || '/';
          // Prefix string templates like '/api/capi/find?id=' have query stripped above;
          // ignore bare '/api/' prefix concatenation literals like "/api/sounds/"
          if (m[0].endsWith('/"') || m[0].endsWith("/'")) continue;
          found.add(route);
        }
      }
    }
  }
  walk(webDir);
  return [...found].sort();
}

test('every /api/* and /update endpoint referenced in web/ is covered by DemoMock.ROUTES', () => {
  const webRoutes = collectWebApiRoutes();
  assert.ok(webRoutes.length > 40, `Expected >40 API routes in web/, saw ${webRoutes.length}`);
  const mockSet = new Set([...DemoMock.ROUTES]);
  const missing = webRoutes.filter((r) => !mockSet.has(r));
  assert.deepEqual(missing, [], `Routes missing from scripts/demo/demo-mock.js: ${missing.join(', ')}`);
});

test('info and config reflect V2 Full preset and persist in sessionStorage until reset()', () => {
  const storage = makeMemoryStorage();
  const eng = DemoMock.createDemoEngine(SEED, storage);

  const versionHeader = fs.readFileSync(path.join(root, 'include', 'version.h'), 'utf8');
  const expectedVersion = ['MAJOR', 'MINOR', 'PATCH'].map((k) => {
    const m = versionHeader.match(new RegExp(`#define\\s+FIRMWARE_${k}\\s+(\\d+)`));
    assert.ok(m, `Missing FIRMWARE_${k} in include/version.h`);
    return m[1];
  }).join('.');

  const infoRes = eng.handleRequest('GET', '/api/info');
  assert.equal(infoRes.status, 200);
  const info = JSON.parse(infoRes.body);
  assert.equal(info.version, expectedVersion);
  assert.equal(info.board, 'V2');
  assert.equal(info.audio, 'native');
  assert.equal(info.power_seen, true);
  assert.equal(info.poweralert, null);
  assert.equal(info.estop, false);
  assert.equal(info.dome_state, 'homed');
  assert.equal(info.dome_hall_active, false);
  assert.equal(info.dome_homing_failed, false);
  assert.equal(info.dome_error, null);
  assert.ok(info.sstr_used > 0);

  const saveRes = eng.handleRequest('POST', '/api/config', 'key=wifissid&value=r2-demo-edited');
  assert.equal(saveRes.status, 200);

  // Re-instantiate with the same storage -> change survives page navigation
  const eng2 = DemoMock.createDemoEngine(SEED, storage);
  const cfg2 = JSON.parse(eng2.handleRequest('GET', '/api/config').body);
  assert.equal(cfg2.wifissid, 'r2-demo-edited');

  // Reset restores seed
  eng2.reset();
  const cfgReset = JSON.parse(eng2.handleRequest('GET', '/api/config').body);
  assert.notEqual(cfgReset.wifissid, 'r2-demo-edited');
});

test('sounds endpoints list files, synthesize RIFF WAV audio, and support upload/folder/volume', () => {
  const eng = DemoMock.createDemoEngine(SEED, makeMemoryStorage());

  const list = JSON.parse(eng.handleRequest('GET', '/api/sounds').body);
  assert.equal(list.available, true);
  assert.equal(list.root, '/sounds');
  assert.equal(list.count, list.sounds.length);
  assert.ok(Array.isArray(list.sounds) && list.sounds.length > 0);
  const first = list.sounds[0];
  const ref = first.folder ? `${first.folder}/${first.name}` : first.name;

  const wav = eng.handleRequest('GET', `/api/sounds/file?ref=${encodeURIComponent(ref)}`);
  assert.equal(wav.status, 200);
  assert.equal(wav.contentType, 'audio/wav');
  assert.ok(ArrayBuffer.isView(wav.body));
  assert.equal(String.fromCharCode(wav.body[0], wav.body[1], wav.body[2], wav.body[3]), 'RIFF');
  assert.equal(String.fromCharCode(wav.body[8], wav.body[9], wav.body[10], wav.body[11]), 'WAVE');

  const mkDir = eng.handleRequest('POST', '/api/sounds/folder', 'name=Custom');
  assert.equal(mkDir.status, 200);

  const up = eng.handleRequest('POST', '/api/sounds/upload?folder=Custom', '', {
    filename: 'alert.wav',
    size: 16384,
  });
  assert.equal(up.status, 200);

  const after = JSON.parse(eng.handleRequest('GET', '/api/sounds').body);
  assert.ok(after.sounds.some((s) => s.name === 'alert' && s.folder === 'Custom'));

  const play = eng.handleRequest('POST', '/api/sounds/play', `ref=${encodeURIComponent(ref)}`);
  assert.equal(play.status, 200);
  assert.equal(eng.handleRequest('POST', '/api/sounds/stop').status, 200);
  assert.equal(eng.handleRequest('POST', '/api/volume', 'ch=0&vol=72').status, 200);
});

test('sequences CRUD, run/status/stop, and preview work cleanly', () => {
  const eng = DemoMock.createDemoEngine(SEED, makeMemoryStorage());
  const seqs = JSON.parse(eng.handleRequest('GET', '/api/sequences').body);
  assert.ok(Array.isArray(seqs.sequences) && seqs.sequences.length > 0);
  const existingName = seqs.sequences[0].name;

  const origFile = eng.handleRequest('GET', '/api/sequencesfile').body;
  const sndList = JSON.parse(eng.handleRequest('GET', '/api/sounds').body).sounds;
  const sndRef = sndList[0].folder ? `${sndList[0].folder}/${sndList[0].name}` : sndList[0].name;
  const validSeqFile = `${origFile.trim()}\nseq=Test Demo Seq\nev=0|0|900|audio_native|${sndRef}|Chirp\n`;
  const saved = eng.handleRequest('POST', '/api/sequences', validSeqFile);
  assert.equal(saved.status, 200);

  const after = JSON.parse(eng.handleRequest('GET', '/api/sequences').body);
  assert.ok(after.sequences.some((s) => s.name === 'Test Demo Seq'));

  const run = eng.handleRequest('POST', `/api/sequences/run?name=${encodeURIComponent(existingName)}`);
  assert.equal(run.status, 200);
  const st = JSON.parse(eng.handleRequest('GET', '/api/sequences/status').body);
  assert.equal(st.running, true);

  assert.equal(eng.handleRequest('POST', '/api/sequences/stop').status, 200);
  const stAfter = JSON.parse(eng.handleRequest('GET', '/api/sequences/status').body);
  assert.equal(stAfter.running, false);

  assert.equal(
    eng.handleRequest('POST', '/api/sequences/preview', `seq=Preview\nev=0|0|900|audio_native|${sndRef}|Chirp\n`).status,
    200
  );
  assert.equal(eng.handleRequest('POST', '/api/sequences/stop').status, 200);
});

test('power, network/capi, servos, monitor/estop/resume, configfile, and pins return expected shapes', () => {
  const eng = DemoMock.createDemoEngine(SEED, makeMemoryStorage());

  const pw = JSON.parse(eng.handleRequest('GET', '/api/power').body);
  assert.ok(Array.isArray(pw.circuits) && pw.circuits.length >= 2);
  assert.equal(pw.can_available, true);
  assert.equal(pw.can.state, 'running');
  const hist = JSON.parse(eng.handleRequest('GET', '/api/power/history?c=1').body);
  assert.equal(hist.circuit, 1);
  assert.ok(Array.isArray(hist.points) && hist.points.length > 0);

  const net = JSON.parse(eng.handleRequest('GET', '/api/network').body);
  assert.equal(net.available, true);
  assert.equal(net.enabled, true);
  assert.ok(Array.isArray(net.nodes) && net.nodes.length > 0);
  const capi = JSON.parse(eng.handleRequest('GET', '/api/capi').body);
  assert.ok(Array.isArray(capi.boards) && capi.boards.length > 0);

  const sv = JSON.parse(eng.handleRequest('GET', '/api/servos').body);
  assert.ok(Array.isArray(sv.boards) && sv.boards.length > 0);
  const bId = sv.boards[0].id;
  assert.equal(
    eng.handleRequest('POST', '/api/servos/move', `board=${encodeURIComponent(bId)}&index=0&pos=1650`).status,
    200
  );
  assert.equal(
    eng.handleRequest('POST', '/api/servos/home', `board=${encodeURIComponent(bId)}&index=0`).status,
    200
  );

  assert.equal(eng.handleRequest('POST', '/api/estop').status, 200);
  const infoEstop = JSON.parse(eng.handleRequest('GET', '/api/info').body);
  assert.equal(infoEstop.estop, true);
  assert.equal(eng.handleRequest('POST', '/api/resume').status, 200);
  const infoResumed = JSON.parse(eng.handleRequest('GET', '/api/info').body);
  assert.equal(infoResumed.estop, false);

  const pins = JSON.parse(eng.handleRequest('GET', '/api/pins').body);
  assert.ok(pins && Array.isArray(pins.dout) && Array.isArray(pins.ain));
  assert.equal(eng.handleRequest('GET', '/api/configfile').status, 200);
  assert.equal(eng.handleRequest('GET', '/api/servosfile').status, 200);
  assert.equal(eng.handleRequest('GET', '/api/sequencesfile').status, 200);
  assert.equal(eng.handleRequest('GET', '/api/logs').status, 200);
});

test('firmware /update is refused with 409 and sandbox blocks external/droid URLs', () => {
  const eng = DemoMock.createDemoEngine(SEED, makeMemoryStorage());
  const upd = eng.handleRequest('POST', '/update', '');
  assert.equal(upd.status, 409);

  const demoOrigin = 'https://punderworks.github.io';
  assert.equal(DemoMock.isExternalUrl('/api/info', demoOrigin), false);
  assert.equal(DemoMock.isExternalUrl('https://punderworks.github.io/Amidala/demo/assets/edit.js', demoOrigin), false);
  assert.equal(DemoMock.isExternalUrl('http://amidala.local/api/info', demoOrigin), true);
  assert.equal(DemoMock.isExternalUrl('http://192.168.4.1/api/estop', demoOrigin), true);
  assert.equal(DemoMock.isExternalUrl('https://evil.example/exfil', demoOrigin), true);
  assert.equal(DemoMock.isExternalUrl('blob:https://punderworks.github.io/123', demoOrigin), false);
});

test('resolveDemoHref handles root-relative page links across subpaths', () => {
  assert.equal(DemoMock.resolveDemoHref('/', ''), './');
  assert.equal(DemoMock.resolveDemoHref('/', '../../'), '../../');
  assert.equal(DemoMock.resolveDemoHref('/droid-control', '../'), '../droid-control/');
  assert.equal(
    DemoMock.resolveDemoHref('/power/circuit?c=1#graph', '../'),
    '../power/circuit/?c=1#graph'
  );
  assert.equal(DemoMock.resolveDemoHref('/api/configfile', '../../'), '/api/configfile');
});

test('V2 demo seed has mainSerialLabel, no serial port conflicts, and native audio clips', () => {
  const eng = DemoMock.createDemoEngine(SEED, makeMemoryStorage());
  const cfg = JSON.parse(eng.handleRequest('GET', '/api/config').body);
  assert.equal(cfg.mainSerialLabel, 'Serial 1');
  assert.equal(cfg.serial1Label, 'Serial 2');
  assert.equal(cfg.serial2Label, 'Serial 3');

  const physicalPorts = [cfg.domeserialport, cfg.dpsport1, cfg.dpsport2, cfg.maestroport]
    .filter((p) => p === 'serial1' || p === 'serial2');
  assert.equal(new Set(physicalPorts).size, physicalPorts.length);
  assert.equal(cfg.dpsport1, 'none');
  assert.equal(cfg.dpsport2, 'wcb');
  assert.equal(cfg.maestroport, 'serial2');

  const seqText = eng.handleRequest('GET', '/api/sequencesfile').body;
  const audioEvents = seqText.split(/\r?\n/)
    .filter((line) => line.startsWith('ev='))
    .map((line) => line.slice(3).split('|')[3])
    .filter((type) => type && type.startsWith('audio_'));
  assert.ok(audioEvents.length > 0);
  assert.ok(audioEvents.every((type) => type === 'audio_native'));
});

test('POST /api/monitor handles dome=status, dome=home, and AM,DOME,90', () => {
  const eng = DemoMock.createDemoEngine(SEED, makeMemoryStorage());

  assert.equal(eng.handleRequest('POST', '/api/monitor', 'cmd=dome%3Dstatus').status, 200);
  assert.equal(eng.handleRequest('POST', '/api/monitor', 'cmd=dome%3Dhome').status, 200);
  const afterHome = JSON.parse(eng.handleRequest('GET', '/api/info').body);
  assert.equal(afterHome.dome_degrees, 0);
  assert.equal(afterHome.dome_homed, true);

  assert.equal(eng.handleRequest('POST', '/api/monitor', 'cmd=AM%2CDOME%2C90').status, 200);
  const afterGo = JSON.parse(eng.handleRequest('GET', '/api/info').body);
  assert.equal(afterGo.dome_degrees, 90);

  const mon = JSON.parse(eng.handleRequest('GET', '/api/monitor').body);
  assert.ok(mon.lines.some((l) => l.t.includes('LOG: Dome: 127deg')));
  assert.ok(mon.lines.some((l) => l.t.includes('LOG: DOME: Homing complete')));
  assert.ok(mon.lines.some((l) => l.t.includes('LOG: DOME: Go to 90 deg')));
});

test('named servo groups CRUD and /api/servos/move source=group', () => {
  const eng = DemoMock.createDemoEngine(SEED, makeMemoryStorage());
  const initial = JSON.parse(eng.handleRequest('GET', '/api/servos').body);
  assert.ok(Array.isArray(initial.groups));
  assert.ok(initial.groups.some((g) => g.name === 'Pie Panels'));

  const addRes = eng.handleRequest('POST', '/api/servos/group', 'name=Test+Wave&members=c%3AASTRO%3A8%2C~c%3AASTRO%3A9');
  assert.equal(addRes.status, 200);
  const afterAdd = JSON.parse(eng.handleRequest('GET', '/api/servos').body);
  const added = afterAdd.groups.find((g) => g.name === 'Test Wave');
  assert.ok(added);
  assert.equal(added.members.length, 2);
  assert.equal(added.members[1].invert, true);

  assert.equal(eng.handleRequest('POST', '/api/servos/move', 'source=group&name=Test+Wave&pct=75').status, 200);
  assert.equal(eng.handleRequest('POST', '/api/servos/group/delete', 'name=Test+Wave').status, 200);
  assert.equal(eng.handleRequest('POST', '/api/servos/move', 'source=group&name=Test+Wave&pct=0').status, 404);
});

test('sbind targets 8/9 and button toggle actions 21/22 in demo mock', () => {
  const eng = DemoMock.createDemoEngine(SEED, makeMemoryStorage());
  const initialCfg = JSON.parse(eng.handleRequest('GET', '/api/config').body);
  assert.equal(initialCfg.snips_bindings[0].t, 8);
  assert.equal(initialCfg.snips_bindings[0].p, 'Pie Panels');
  assert.equal(initialCfg.snips_bindings[0].ap, 'Lower Panels');

  assert.equal(
    eng.handleRequest('POST', '/api/config', 'key=sbind_2&value=' + encodeURIComponent('0,0,8,0,0,100,0,Utility Arms')).status,
    200
  );
  // Case-insensitive conflict on target 8
  assert.equal(
    eng.handleRequest('POST', '/api/config', 'key=sbind_3&value=' + encodeURIComponent('1,0,8,0,0,100,0,utility arms')).status,
    409
  );
  assert.equal(
    eng.handleRequest('POST', '/api/config', 'key=sbind_4&value=' + encodeURIComponent('0,0,9,0,0,100,0,ASTRO:8')).status,
    200
  );
  // liboff validation and persistence
  assert.equal(eng.handleRequest('POST', '/api/config', 'key=liboff&value=flthyhp,wcb').status, 200);
  assert.equal(JSON.parse(eng.handleRequest('GET', '/api/config').body).liboff, 'flthyhp,wcb');
  assert.equal(eng.handleRequest('POST', '/api/config', 'key=liboff&value=BAD%20ID').status, 400);
  assert.equal(
    eng.handleRequest('POST', '/api/config', 'key=sbind_5&value=' + encodeURIComponent('1,0,9,0,0,100,0,ASTRO:8')).status,
    409
  );

  assert.equal(
    eng.handleRequest('POST', '/api/config', 'key=btn_1_press&value=' + encodeURIComponent('21,0,g:Utility Arms')).status,
    200
  );
  assert.equal(
    eng.handleRequest('POST', '/api/config', 'key=btn_2_press&value=' + encodeURIComponent('22,0,Open|Close')).status,
    200
  );
  const cfg = JSON.parse(eng.handleRequest('GET', '/api/config').body);
  assert.equal(cfg.buttons[0].p.t, 21);
  assert.equal(cfg.buttons[0].p.tg, 'g:Utility Arms');
  assert.equal(cfg.buttons[1].p.t, 22);
  assert.equal(cfg.buttons[1].p.o, 'Open');
  assert.equal(cfg.buttons[1].p.cl, 'Close');
});

test('POST /api/sequences/preview accepts optional seed query param', () => {
  const eng = DemoMock.createDemoEngine(SEED, makeMemoryStorage());
  const body =
    'seq=RandPrev\ntrack=0|audio|Audio\ntrack=1|anim|Panels\n' +
    'ev=1|0|1200|servo_group|Pie Panels|0|100|linear|100|Flut|flutter|0|50|100|200|180\n';
  const res = eng.handleRequest('POST', '/api/sequences/preview?seed=4242', body);
  assert.equal(res.status, 200);
});
