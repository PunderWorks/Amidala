// Tests for web/assets/command-picker.js (P3.2): building a command from the
// command library and reading one back. Node 18+ only, no npm packages:
//   node --test scripts/test_command_picker.mjs
// CI runs it in the native test job.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
for (const f of ['web/assets/command-library.js', 'web/assets/command-picker.js'])
  vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), ctx, {filename: f});
const CP = ctx.CommandPicker;
// Objects made inside the vm have another realm's prototypes, which
// deepStrictEqual counts as different: compare plain copies.
const plain = (o) => JSON.parse(JSON.stringify(o));

// Every set of values the tests try for a command: the defaults, each
// parameter's limits and every choice, each optional left out and given.
function valueSets(dev, cmd) {
  const ps = CP.params(dev, cmd);
  const base = plain(CP.defaults(dev, cmd));
  for (const p of ps) if (base[p.k] === '' && !p.o) base[p.k] = p.c ? p.c[0][0] : p.len !== undefined ? 'A'.repeat(p.ml || 1) : String(p.min);
  const sets = [base];
  for (const p of ps) {
    let vs;
    if (p.c) vs = p.c.map((c) => c[0]);
    else if (p.len !== undefined) vs = [p.chars === '0-9A-Fa-f' ? 'a'.repeat(p.ml || 1) : 'A'.repeat(p.ml || 1), (p.chars === '0-9A-Fa-f' ? 'F' : 'z').repeat(p.len)];
    else vs = [String(p.min), String(p.max)];
    if (p.o) vs.push('');
    for (const v of vs) sets.push({...base, [p.k]: v});
  }
  return sets;
}

test('every library command reads back to the values that built it', () => {
  let n = 0;
  for (const dev of CP.devices()) {
    for (const cmd of dev.cmds) {
      for (const vals of valueSets(dev, cmd)) {
        const sel = {dev: dev.id, cmd: cmd.id, vals, via: null};
        assert.deepEqual(plain(CP.problems(sel)), [], `${dev.id}/${cmd.id} ${JSON.stringify(vals)}`);
        const s = CP.build(sel);
        assert.ok(s.length <= CP.MAX_LEN, s);
        // The command itself reads back to exactly these values...
        assert.deepEqual(plain(CP.match(dev, cmd, s)), vals, `${dev.id}/${cmd.id}: ${s}`);
        // ...and parse(), trying this device first, finds a command of it
        // that writes the same string.
        const m = CP.parse(s, [dev.id]);
        assert.ok(m, `${dev.id}/${cmd.id}: ${s} not found`);
        assert.equal(m.dev, dev.id);
        assert.equal(CP.build(m), s);
        n++;
      }
    }
  }
  assert.ok(n > 300, `only ${n} commands tried`);
});

test('fill pads a number to its width and leaves an optional out', () => {
  const ap = CP.device('astropixels');
  assert.equal(CP.fill(ap, CP.command(ap, 'open'), {g: '00'}), ':OP00');
  const ma = CP.device('amidala');
  const sub = CP.command(ma, 'sub');
  assert.equal(CP.fill(ma, sub, {dev: '', n: '3', par: ''}), 'MA,sub,3');
  assert.equal(CP.fill(ma, sub, {dev: '12', n: '3', par: '500'}), 'MA12,sub,3,500');
  const fl = CP.device('flthyhp');
  assert.equal(CP.fill(fl, CP.command(fl, 'leia'), {d: 'F', t: '15'}), 'F001|15');
});

test('a command inside a WCB serial port command is read as its device', () => {
  const sel = {dev: 'astropixels', cmd: 'open', vals: {g: '00'}, via: {w: '', port: '2'}};
  assert.equal(CP.build(sel), ';S2:OP00');
  assert.deepEqual(plain(CP.parse(';S2:OP00')), sel);
  const onOther = {...sel, via: {w: '3', port: '2'}};
  assert.equal(CP.build(onOther), ';W3,;S2:OP00');
  assert.deepEqual(plain(CP.parse(';W3,;S2:OP00')), onOther);
  // Text that isn't a library command stays the WCB's own serial command.
  const raw = CP.parse(';S2hello');
  assert.equal(raw.dev, 'wcb');
  assert.equal(raw.cmd, 'serial');
  assert.equal(raw.via, null);
  // Amidala's own and the WCB's commands never go through a WCB port.
  assert.equal(CP.routable(CP.device('amidala')), false);
  assert.equal(CP.routable(CP.device('wcb')), false);
  assert.equal(CP.routable(CP.device('dome')), false);
  assert.equal(CP.routable(CP.device('sounds')), false);
  assert.equal(CP.routable(CP.device('sequences')), false);
  assert.equal(CP.routable(CP.device('i2c')), false);
  assert.equal(CP.routable(CP.device('psipro')), true);
});

test('strings that are not library commands are not matched', () => {
  for (const s of ['', 'hello', 'MA,sub', 'MA,sub,128', 'MA,sub,03', ':OP13', ':OP1', ';S6:OP00', ';S0x',
                   'DM:ALARM', ';L10,ON', ';L1,COL,12345', ';L1,COL,GG0000'])
    assert.equal(CP.parse(s), null, s);
});

test('the device order decides between identical templates', () => {
  // "@0T1" is both an AstroPixels logic mode and a PSI Pro pattern.
  assert.equal(CP.parse('@0T1', ['psipro', 'astropixels']).dev, 'psipro');
  assert.equal(CP.parse('@0T1', ['astropixels', 'psipro']).dev, 'astropixels');
});

test('problems name each bad value', () => {
  const p = (cmd, vals, via = null) => plain(CP.problems({dev: cmd[0], cmd: cmd[1], vals, via}));
  assert.deepEqual(p(['amidala', 'target'], {dev: '', ch: '24', v: '6000'}), ['Channel: 0 to 23']);
  assert.deepEqual(p(['amidala', 'target'], {dev: '', ch: '', v: '6000'}), ['Channel is needed']);
  assert.deepEqual(p(['amidala', 'target'], {dev: '', ch: '1.5', v: '6000'}), ['Channel: a whole number']);
  assert.deepEqual(p(['astropixels', 'text'], {l: '1', s: ''}), ['Text is needed']);
  assert.deepEqual(p(['astropixels', 'text'], {l: '1', s: 'hi!'}), ['Text: letters, digits and spaces']);
  assert.deepEqual(p(['wcb', 'wled-color'], {id: '1', v: 'FFF'}), ['Color (hex): 6 to 8 characters']);
  assert.deepEqual(p(['amidala', 'nope'], {}), ['Pick an action']);
  assert.deepEqual(p(['astropixels', 'open'], {g: '00'}, {w: '', port: '9'}), ['Port: 1 to 5']);
});

test('a command too long for a WCB serial port, or for Amidala, is refused', () => {
  const long = 'A'.repeat(20);
  // 23 characters is fine on its own...
  assert.deepEqual(plain(CP.problems({dev: 'astropixels', cmd: 'text', vals: {l: '1', s: long}, via: null})), []);
  // ...and inside a WCB command too, but a WCB's text is 60 at most.
  const ok = {dev: 'astropixels', cmd: 'text', vals: {l: '1', s: long}, via: {w: '20', port: '1'}};
  assert.deepEqual(plain(CP.problems(ok)), []);
  const big = {dev: 'wcb', cmd: 'serial', vals: {w: '20', port: '1', s: '~'.repeat(60)}, via: null};
  assert.deepEqual(plain(CP.problems(big)), []);
  assert.ok(CP.build(big).length <= CP.MAX_LEN);
});

test('the delimiter split shows the lines a command goes out as', () => {
  assert.equal(CP.delimiterSplit(';S2:OP00', '|'), null);
  assert.deepEqual(plain(CP.delimiterSplit(';S2:OP00', ':')), [';S2', 'OP00']);
  assert.deepEqual(plain(CP.delimiterSplit(':OP00', ':')), ['', 'OP00']);
  assert.deepEqual(plain(CP.delimiterSplit('F001|15', '|')), ['F001', '15']);
  assert.equal(CP.delimiterSplit('anything', ''), null);
});

test('configured devices follow the droid\'s own settings', () => {
  assert.deepEqual(plain(CP.configured({maestroport: 'none', wcbenable: 'n'})), ['wcb']);
  assert.deepEqual(plain(CP.configured({maestroport: 'serial1', wcbenable: 'n'})), ['amidala', 'wcb']);
  // The Maestro on the main port leaves no wired WCB; the mesh is still one.
  assert.deepEqual(plain(CP.configured({maestroport: 'main', wcbenable: 'n'})), ['amidala']);
  assert.deepEqual(plain(CP.configured({maestroport: 'main', wcbenable: 'y'})), ['amidala', 'wcb']);
  // Dome drive only with a RoboClaw dome; Sounds whenever audio hardware is set.
  assert.deepEqual(plain(CP.configured({maestroport: 'none', wcbenable: 'n', domehw: 'roboclaw', audiohw: 'none'})), ['dome', 'wcb']);
  assert.deepEqual(plain(CP.configured({maestroport: 'none', wcbenable: 'n', domehw: 'saber', audiohw: 'hcr'})), ['sounds', 'wcb']);
  assert.deepEqual(plain(CP.configured({maestroport: 'none', wcbenable: 'n', domehw: 'roboclaw', audiohw: 'native'})), ['dome', 'sounds', 'wcb']);
  assert.deepEqual(plain(CP.configured({maestroport: 'none', wcbenable: 'n', domehw: 'saber', audiohw: 'none'})), ['wcb']);
  assert.deepEqual(plain(CP.configured({maestroport: 'none', wcbenable: 'n', i2cenable: 'y'})), ['i2c', 'wcb']);
  assert.deepEqual(plain(CP.configured({maestroport: 'none', wcbenable: 'n', i2cenable: 'n'})), ['wcb']);
});

test('I2C commands build and read back', () => {
  assert.equal(CP.device('i2c').name, 'I2C device');
  assert.equal(CP.build({dev: 'i2c', cmd: 'i2c-text', vals: {addr: '10', s: 'HELLO,WORLD'}, via: null}), 'AM,I2C,10,HELLO,WORLD');
  assert.deepEqual(plain(CP.parse('AM,I2C,10,HELLO')), {dev: 'i2c', cmd: 'i2c-text', vals: {addr: '10', s: 'HELLO'}, via: null});
  assert.equal(CP.build({dev: 'i2c', cmd: 'i2c-byte', vals: {addr: '42', b: '255'}, via: null}), 'AM,I2C,BYTE,42,255');
  assert.deepEqual(plain(CP.parse('AM,I2C,BYTE,42,0')), {dev: 'i2c', cmd: 'i2c-byte', vals: {addr: '42', b: '0'}, via: null});
  // Never wrapped through WCB serial port.
  assert.equal(CP.parse(';S2AM,I2C,10,HI').dev, 'wcb');
});

test('Dome drive and Sounds commands build and read back', () => {
  assert.equal(CP.device('dome').name, 'Dome drive');
  assert.equal(CP.device('sounds').name, 'Sounds');
  assert.equal(CP.device('self'), null);
  assert.equal(CP.build({dev: 'dome', cmd: 'dome-angle', vals: {a: '90'}, via: null}), 'AM,DOME,90');
  assert.equal(CP.build({dev: 'dome', cmd: 'dome-turn', vals: {s: '-', n: '30'}, via: null}), 'AM,DOME,-30');
  assert.equal(CP.build({dev: 'dome', cmd: 'dome-pause', vals: {s: ''}, via: null}), 'AM,DOME,PAUSE');
  assert.equal(CP.build({dev: 'dome', cmd: 'dome-pause', vals: {s: '12'}, via: null}), 'AM,DOME,PAUSE,12');
  assert.deepEqual(plain(CP.parse('AM,DOME,RANDOM,ON')), {dev: 'dome', cmd: 'dome-random', vals: {v: 'ON'}, via: null});
  assert.equal(CP.build({dev: 'sounds', cmd: 'audio-vol', vals: {v: '65'}, via: null}), 'AM,AUDIO,VOL,65');
  assert.deepEqual(plain(CP.parse('AM,AUDIO,MUTE,TOGGLE')), {dev: 'sounds', cmd: 'audio-mute', vals: {v: 'TOGGLE'}, via: null});
  // Only through the WCB's own serial command, never wrapped as Amidala's.
  assert.equal(CP.parse(';S2AM,DOME,90').dev, 'wcb');
});

test('devices in use are found from saved commands', () => {
  assert.deepEqual(plain(CP.inUse([':OP00', 'DM:ALARM', ';S2F001|10', ':CL00'])), ['astropixels', 'flthyhp']);
  assert.deepEqual(plain(CP.inUse([])), []);
});

test('merges CAPI boards from CMD,LIST?, matches their commands, and replaces cleanly', () => {
  assert.equal(CP.formatDuration(450), '450 ms');
  assert.equal(CP.formatDuration(5000), '5 s');
  assert.equal(CP.formatDuration(1500), '1.5 s');

  const ids = plain(CP.setCapiBoards([
    {
      id: 'ASTRO',
      name: 'AstroPixels Plus',
      link: 'main',
      node: null,
      commands: [
        {index: 0, cmd: 'DM:ALARM', desc: 'Alarm: flash panels. Fast!', duration_ms: 5000},
        {index: 1, cmd: 'LIT:{BRACE}', desc: '', duration_ms: null},
      ],
    },
    {
      id: 'BODY',
      name: 'Body Controller',
      link: 'mesh',
      node: 4,
      commands: [
        {index: 0, cmd: 'BD:LEIA', desc: 'Leia clip', duration_ms: 12500},
      ],
    },
    {
      id: 'EMPTY',
      name: 'No Commands',
      link: 'can',
      node: 30,
      commands: [],
    },
  ]));
  assert.deepEqual(ids, ['capi:ASTRO', 'capi:BODY']);
  assert.deepEqual(plain(CP.capiDeviceIds()), ['capi:ASTRO', 'capi:BODY']);

  const astro = CP.device('capi:ASTRO');
  assert.ok(astro);
  assert.equal(astro.name, 'ASTRO \u2014 AstroPixels Plus');
  assert.equal(CP.routable(astro), false);
  assert.equal(astro.cmds[0].name, 'Alarm');
  assert.match(astro.cmds[0].desc, /\(5 s\)$/);
  assert.match(astro.note, /main serial port/);

  // Exact match & build work even when literal command text contains {braces}.
  const m1 = plain(CP.parse('DM:ALARM'));
  assert.deepEqual(m1, {dev: 'capi:ASTRO', cmd: 'cmd-0', vals: {}, via: null});
  assert.equal(CP.build(m1), 'DM:ALARM');

  const m2 = plain(CP.parse('LIT:{BRACE}'));
  assert.deepEqual(m2, {dev: 'capi:ASTRO', cmd: 'cmd-1', vals: {}, via: null});
  assert.equal(CP.build(m2), 'LIT:{BRACE}');

  const m3 = plain(CP.parse('BD:LEIA'));
  assert.deepEqual(m3, {dev: 'capi:BODY', cmd: 'cmd-0', vals: {}, via: null});
  assert.match(CP.device('capi:BODY').note, /WCB mesh, node 4/);

  // Built-in library devices are untouched and re-calling replaces prior CAPI boards.
  assert.deepEqual(plain(CP.setCapiBoards([])), []);
  assert.equal(CP.device('capi:ASTRO'), null);
  assert.ok(CP.device('astropixels'));
});

test('PSI Pro Connected supports direct serial and MarcDuino prefix, A/D/xPy, and 256s indefinite', () => {
  const cases = [
    ['mode', {p: '', a: '4', m: '6', t: '20'}, '4T6|20'],
    ['mode', {p: '', a: '4', m: '6', t: '256'}, '4T6|256'],
    ['mode', {p: '@', a: '4', m: '6', t: '20'}, '@4T6|20'],
    ['mode', {p: '@', a: '0', m: '7', t: ''}, '@0T7'],
    ['normal', {p: '', a: '5'}, '5A'],
    ['normal', {p: '@', a: '0'}, '@0A'],
    ['default', {p: '', a: '4'}, '4D'],
    ['default', {p: '@', a: '5'}, '@5D'],
    ['always', {p: '', v: '1'}, '0P1'],
    ['always', {p: '@', v: '0'}, '@0P0'],
    ['pot', {p: '', v: '1'}, '1P1'],
    ['bright', {p: '', v: '100'}, '2P100'],
    ['bright-temp', {p: '', v: '0'}, '3P0'],
    ['bright-temp', {p: '@', v: '150'}, '@3P150'],
  ];
  for (const [cmd, vals, expected] of cases) {
    assert.equal(CP.build({dev: 'psipro', cmd, vals, via: null}), expected);
    const parsed = plain(CP.parse(expected, ['psipro']));
    assert.deepEqual(parsed, {dev: 'psipro', cmd, vals, via: null}, expected);
  }
  assert.deepEqual(
    plain(CP.problems({dev: 'psipro', cmd: 'mode', vals: {p: '', a: '4', m: '6', t: '257'}, via: null})),
    ['Seconds (256 = indefinite): 1 to 256']
  );
});

test('CAPI CMD v1 extensions: groups, flags, signed int, rgb, enum, bool, str templates', () => {
  CP.setCapiBoards([{
    id: 'ASTRO', name: 'AstroPixels', link: 'main', node: null,
    commands: [
      { index: 0, cmd: 'DM:RESET', desc: 'Factory reset', duration_ms: null, group: 'Safety', admin: true, destructive: true, template: false, args: [] },
      { index: 1, cmd: 'DM:SET:{deg}:{col}:{mode}:{en}:{tag}', desc: 'Set pattern', duration_ms: 1500, group: 'Lights', admin: false, destructive: false, template: true,
        args: [
          { index: 0, name: 'deg', type: 'int', optional: false, min: -180, max: 180, default: '45', detail: 'deg' },
          { index: 1, name: 'col', type: 'rgb', optional: false, min: null, max: null, default: '0A84FF', detail: '' },
          { index: 2, name: 'mode', type: 'enum', optional: false, min: null, max: null, default: 'pulse', detail: 'solid|pulse|scan' },
          { index: 3, name: 'en', type: 'bool', optional: false, min: null, max: null, default: '1', detail: '' },
          { index: 4, name: 'tag', type: 'str', optional: false, min: null, max: null, default: 'hi', detail: '' },
        ] },
    ],
  }]);
  const dev = CP.device('capi:ASTRO');
  assert.equal(dev.cmds[0].group, 'Safety');
  assert.equal(dev.cmds[0].admin, true);
  assert.equal(dev.cmds[0].destructive, true);
  assert.match(dev.cmds[0].option, /\[Admin\] \[Destructive\]/);

  const built = CP.build({ dev: 'capi:ASTRO', cmd: 'cmd-1', vals: { deg: '-90', col: 'FF2D2D', mode: 'scan', en: '0', tag: 'ok' }, via: null });
  assert.equal(built, 'DM:SET:-90:FF2D2D:scan:0:ok');
  const parsed = plain(CP.parse(built, ['capi:ASTRO']));
  assert.deepEqual(parsed, { dev: 'capi:ASTRO', cmd: 'cmd-1', vals: { deg: '-90', col: 'FF2D2D', mode: 'scan', en: '0', tag: 'ok' }, via: null });

  const badRgb = CP.problems({ dev: 'capi:ASTRO', cmd: 'cmd-1', vals: { deg: '-90', col: 'ZZZZZZ', mode: 'scan', en: '0', tag: 'ok' }, via: null });
  assert.equal(badRgb.length, 1);
  const badRange = CP.problems({ dev: 'capi:ASTRO', cmd: 'cmd-1', vals: { deg: '-200', col: 'FF2D2D', mode: 'scan', en: '0', tag: 'ok' }, via: null });
  assert.equal(badRange.length, 1);
  CP.setCapiBoards([]);
});

test('liboff helpers parse, filter configured devices, and format cleanly', () => {
  assert.deepEqual(plain(CP.disabledDevices({})), []);
  assert.deepEqual(plain(CP.disabledDevices({ liboff: 'flthyhp, wcb, , FLTHYHP' })), ['flthyhp', 'wcb']);
  assert.equal(CP.isDeviceEnabled({ liboff: 'flthyhp,wcb' }, 'flthyhp'), false);
  assert.equal(CP.isDeviceEnabled({ liboff: 'flthyhp,wcb' }, 'psipro'), true);
  assert.equal(CP.formatDisabledDevices(['WCB', 'flthyhp', 'bad id!', 'wcb', 'rgb-dpl']), 'wcb,flthyhp,rgb-dpl');

  const cfgAll = { domehw: 'roboclaw', audiohw: 'native', maestroport: 'serial1', i2cenable: 'y', wcbenable: 'y', liboff: '' };
  assert.deepEqual(plain(CP.configured(cfgAll)), ['dome', 'sounds', 'amidala', 'i2c', 'wcb']);
  const cfgOff = { ...cfgAll, liboff: 'wcb,dome' };
  assert.deepEqual(plain(CP.configured(cfgOff)), ['sounds', 'amidala', 'i2c']);
});

test('CommandPicker handles all devices disabled gracefully in open() and draw()', () => {
  const host = { innerHTML: '', querySelectorAll: () => [] };
  const domCtx = vm.createContext({
    document: { getElementById: () => host },
  });
  for (const f of ['web/assets/command-library.js', 'web/assets/command-picker.js'])
    vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), domCtx, { filename: f });
  const DomCP = domCtx.CommandPicker;
  const allIds = DomCP.devices().map((d) => d.id);
  DomCP.attach('pk-host', { mine: [], hidden: allIds, delim: ':', onString: () => {} }, '');
  DomCP.open();
  assert.match(host.innerHTML, /No library devices are enabled/);
  assert.match(host.innerHTML, /\/config\/library/);
  assert.equal(DomCP.problem(), '');
});

test('Uppity Spinner periscope commands build and parse cleanly', () => {
  const cases = [
    ['home', {s: ''}, ':PH'],
    ['home', {s: '50'}, ':PH50'],
    ['pos', {p: '100', s: '40'}, ':PP100,40'],
    ['angle', {a: '-90', s: ''}, ':PA-90'],
    ['spin', {v: '-30'}, ':PR-30'],
    ['anim', {m: 'G'}, ':PMG'],
    ['anim', {m: ''}, ':PM'],
    ['wait', {r: 'R', n: '10'}, ':PWR10'],
    ['stop', {}, ':PX'],
    ['cal', {}, '#PSC'],
    ['aggr', {v: '2'}, '#PAGGRESSION2'],
    ['restart', {}, '#PRESTART'],
  ];
  for (const [cmd, vals, expected] of cases) {
    assert.equal(CP.build({dev: 'uppity', cmd, vals, via: null}), expected);
    const parsed = plain(CP.parse(expected, ['uppity']));
    assert.deepEqual(parsed, {dev: 'uppity', cmd, vals, via: null}, expected);
  }
});
