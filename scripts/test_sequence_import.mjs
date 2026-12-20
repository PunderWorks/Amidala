// Tests for web/assets/sequence-import.js:
//   node --test scripts/test_sequence_import.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
vm.runInContext(fs.readFileSync(path.join(root, 'web/assets/sequence-import.js'), 'utf8'), ctx, {
  filename: 'web/assets/sequence-import.js',
});
const SI = ctx.SequenceImport;
const plain = (v) => JSON.parse(JSON.stringify(v));

const CURRENT = [
  '# Amidala sequences (/sequences.txt)',
  'seq=Leia',
  'track=0|audio|Audio',
  'ev=0|0|1000|audio_emote|1|0|Old Leia',
  'seq=Wave',
  'ev=1|0|500|serial|WAVE|Wave',
  '',
].join('\n');

test('limits match sequence_store.h', () => {
  const h = fs.readFileSync(path.join(root, 'include/sequences/sequence_store.h'), 'utf8');
  const num = (name) => {
    const m = new RegExp('constexpr \\w+ ' + name + ' = ([0-9 *]+);').exec(h);
    assert.ok(m, name + ' not found');
    return Function('return ' + m[1])();
  };
  assert.equal(SI.MAX_SEQUENCES, num('kMaxSequences'));
  assert.equal(SI.MAX_NAME, num('kMaxSeqNameLen'));
  assert.equal(SI.MAX_FILE_BYTES, num('kMaxFileBytes'));
});

test('backup page allows sequence files up to the board limit, not the config limit', () => {
  // The page refused any sequences file over 64 KB (config.txt's limit) though
  // the board takes 512 KB.
  const html = fs.readFileSync(path.join(root, 'web/backup.html'), 'utf8');
  assert.ok(html.includes('<script src="/assets/sequence-import.js"></script>'));
  assert.ok(html.includes('maxBytes: SequenceImport.MAX_FILE_BYTES'));
});

test('new sequences are added after the current ones, lines unchanged', () => {
  const imp = '# shared file\nseq=Scream\r\nopt=relax_on_end|1\r\nev=1|0|100|serial|4T5|3|PSI\r\n';
  const r = SI.mergeText(CURRENT, imp, {overwrite: true});
  assert.equal(r.ok, true);
  assert.equal(r.text, CURRENT + 'seq=Scream\nopt=relax_on_end|1\nev=1|0|100|serial|4T5|3|PSI\n');
  assert.deepEqual(plain(r.added), ['Scream']);
  assert.deepEqual(plain(r.replaced), []);
  assert.deepEqual(plain(r.renamed), []);
});

test('overwrite replaces a same-named sequence in place, ignoring case', () => {
  const r = SI.mergeText(CURRENT, 'seq=LEIA\nev=0|0|900|audio_emote|2|1|New Leia\n', {overwrite: true});
  assert.equal(r.ok, true);
  assert.equal(r.text, [
    '# Amidala sequences (/sequences.txt)',
    'seq=LEIA',
    'ev=0|0|900|audio_emote|2|1|New Leia',
    'seq=Wave',
    'ev=1|0|500|serial|WAVE|Wave',
    '',
  ].join('\n'));
  assert.deepEqual(plain(r.replaced), ['LEIA']);
  assert.deepEqual(plain(r.added), []);
});

test('without overwrite a same-named sequence comes in as "Name 2"', () => {
  const r = SI.mergeText(CURRENT, 'seq=Leia\nev=0|0|900|audio_emote|2|1|New Leia\n', {overwrite: false});
  assert.equal(r.ok, true);
  assert.equal(r.text, CURRENT + 'seq=Leia 2\nev=0|0|900|audio_emote|2|1|New Leia\n');
  assert.deepEqual(plain(r.renamed), [{from: 'Leia', to: 'Leia 2'}]);
  assert.equal(SI.summary(r), 'Imported 1 sequence: 1 renamed');
});

test('renaming skips names already taken, including ones this import adds', () => {
  const current = 'seq=Leia\nseq=Leia 2\n';
  const r = SI.mergeText(current, 'seq=Leia\nseq=leia\n', {overwrite: false});
  assert.equal(r.ok, true);
  assert.deepEqual(plain(r.renamed), [{from: 'Leia', to: 'Leia 3'}, {from: 'leia', to: 'leia 4'}]);
});

test('freeName counts on from a number already at the end, and fits the name limit', () => {
  assert.equal(SI.freeName('Leia 2', {'leia 2': true}), 'Leia 3');
  assert.equal(SI.freeName('Show', {}), 'Show 2');
  assert.equal(SI.freeName('Theme 1977', {}), 'Theme 1977 2');
  const long = 'x'.repeat(35);
  const n = SI.freeName(long, {});
  assert.equal(n, 'x'.repeat(33) + ' 2');
  assert.equal(n.length, 35);
  assert.equal(SI.freeName('A'.repeat(32) + ' Bc', {}), 'A'.repeat(32) + ' 2');
});

test('a second copy in the same import replaces the first and counts once', () => {
  const r = SI.mergeText('', 'seq=Show\nev=1|0|1|serial|A|a\nseq=show\nev=1|0|1|serial|B|b\n', {overwrite: true});
  assert.equal(r.ok, true);
  assert.equal(r.text, 'seq=show\nev=1|0|1|serial|B|b\n');
  assert.deepEqual(plain(r.added), ['Show']);
  assert.deepEqual(plain(r.replaced), []);
});

test('lineMap points each merged line at its file and line, for problem reports', () => {
  const r = SI.mergeText(CURRENT, '\n# c\nseq=Leia\nev=bad\n', {overwrite: false});
  assert.equal(r.ok, true);
  const lines = r.text.split('\n');
  const bad = lines.indexOf('ev=bad');
  assert.deepEqual(plain(r.lineMap[bad]), {from: 'import', line: 4});
  assert.deepEqual(plain(r.lineMap[bad - 1]), {from: 'import', line: 3});
  assert.equal(lines[bad - 1], 'seq=Leia 2');
  assert.deepEqual(plain(r.lineMap[4]), {from: 'current', line: 5});
  assert.equal(r.lineMap.length, lines.length - 1);
});

test('an import into an empty droid is the file itself', () => {
  const imp = 'seq=A\nev=1|0|1|serial|X|x\n';
  const r = SI.mergeText('', imp, {overwrite: true});
  assert.equal(r.ok, true);
  assert.equal(r.text, imp);
});

test('refuses files with no sequences, stray lines, or too many sequences', () => {
  assert.equal(SI.mergeText(CURRENT, '# nothing\n\n', {}).error, 'empty');
  assert.deepEqual(plain(SI.mergeText(CURRENT, '# hi\nev=1|0|1|serial|X|x\nseq=A\n', {})),
                   {ok: false, error: 'stray', line: 2});
  let many = '';
  for (let i = 0; i < 99; i++) many += 'seq=S' + i + '\n';
  const r = SI.mergeText(CURRENT, many, {overwrite: true});
  assert.deepEqual(plain(r), {ok: false, error: 'tooMany', count: 101});
  // Replacing doesn't add to the count.
  assert.equal(SI.mergeText(CURRENT, many.replace('seq=S0', 'seq=Leia'), {overwrite: true}).ok, true);
});

test('refuses a merged file over the board size limit', () => {
  const ev = 'ev=1|0|1|serial|' + 'X'.repeat(70) + '|x\n';
  let imp = '';
  for (let s = 0; s < 40; s++) imp += 'seq=S' + s + '\n' + ev.repeat(192);
  const r = SI.mergeText('', imp, {});
  assert.equal(r.ok, false);
  assert.equal(r.error, 'tooBig');
  assert.ok(r.bytes > SI.MAX_FILE_BYTES);
});

test('overwrite defaults to on', () => {
  assert.deepEqual(plain(SI.mergeText(CURRENT, 'seq=Wave\n').replaced), ['Wave']);
});

test('summary lists what changed', () => {
  const r = SI.mergeText(CURRENT, 'seq=Leia\nseq=Wave\nseq=New\nseq=New Two\n', {overwrite: true});
  assert.equal(SI.summary(r), 'Imported 4 sequences: 2 added, 2 replaced');
});

test('pickOne takes the single sequence in a file, and refuses others', () => {
  const one = SI.pickOne('# Leia, from a friend\nseq=Leia\r\nev=1|0|1|serial|X|x\r\n');
  assert.deepEqual(plain(one), {ok: true, name: 'Leia', text: 'seq=Leia\nev=1|0|1|serial|X|x\n'});
  assert.deepEqual(plain(SI.pickOne(CURRENT)), {ok: false, error: 'several', count: 2});
  assert.equal(SI.pickOne('').error, 'empty');
  assert.equal(SI.pickOne('ev=1|0|1|serial|X|x\nseq=A\n').error, 'stray');
});

test('eventLineCount and exportFileName', () => {
  assert.equal(SI.eventLineCount('seq=A\nev=1\n  ev=2\nloop=1|2|3|x\n'), 2);
  assert.equal(SI.exportFileName('AP Leia Full'), 'AP-Leia-Full.txt');
  assert.equal(SI.exportFileName('Scream & Panels!'), 'Scream-Panels.txt');
  assert.equal(SI.exportFileName('***'), 'sequence.txt');
});
