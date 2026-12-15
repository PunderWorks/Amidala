// Tests for web/assets/sound-action.js (P4.6): the Play a Sound button and
// gesture action on the Controllers page. Node 18+ only, no npm packages:
//   node --test scripts/test_sound_action.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const ctx = vm.createContext({});
const f = 'web/assets/sound-action.js';
vm.runInContext(fs.readFileSync(path.join(root, f), 'utf8'), ctx, {filename: f});
const S = ctx.SoundAction;

const lib = {
  available: true,
  folders: ['happy', 'Sad'],
  sounds: [
    {folder: '', name: 'beep'},
    {folder: 'happy', name: 'chirp'},
    {folder: 'happy', name: 'whistle'},
    {folder: 'Sad', name: 'moan'},
  ],
};
const wavs = {available: true, state: 'done', count: 2, wavs: [{n: 1, name: '0001 hello.wav'}, {n: 12, name: 'scream.wav'}]};

test('values are what button_sound.h parses', () => {
  assert.equal(S.TYPE, 17);
  assert.equal(S.nativeValue('happy/chirp'), '17,0,0,happy/chirp');
  assert.equal(S.nativeValue('a, b'), '17,0,0,a, b');
  assert.equal(S.hcrValue(S.HCR_A, 12), '17,1,12');
  assert.equal(S.hcrValue(S.HCR_B, '7'), '17,2,7');
});

test('the action select offers it per audio board', () => {
  assert.equal(S.optionLabel('native'), 'Play a Sound…');
  assert.equal(S.optionLabel('hcr'), 'Play an HCR WAV…');
  assert.equal(S.optionLabel('none'), '');
});

test('names are found as the player finds them', () => {
  assert.equal(S.find(lib, 'beep'), 'sound');
  assert.equal(S.find(lib, 'HAPPY/Chirp'), 'sound');
  assert.equal(S.find(lib, 'happy'), 'folder');
  assert.equal(S.find(lib, 'sad'), 'folder');
  assert.equal(S.find(lib, 'happy/nope'), '');
  assert.equal(S.find(lib, 'nope'), '');
  assert.equal(S.find(lib, ''), '');
  assert.equal(S.find(null, 'beep'), '');
});

test('says why a sound will not play', () => {
  const nat = {t: 17, x: 0, y: 0, r: 'happy/chirp'};
  const hcr = {t: 17, x: 2, y: 12};
  assert.equal(S.why(nat, 'native', lib, null), '');
  assert.equal(S.why(hcr, 'hcr', null, wavs), '');
  assert.match(S.why(nat, 'none', lib, null), /no audio board/);
  assert.match(S.why(nat, 'hcr', null, wavs), /“happy\/chirp”.*audio board is an HCR/);
  assert.match(S.why(hcr, 'native', lib, null), /WAV #12.*Amidala’s own player/);
  assert.match(S.why({t: 17, x: 0, r: 'gone'}, 'native', lib, null), /“gone” isn’t on the SD card/);
  assert.match(S.why({t: 17, x: 1, y: 99}, 'hcr', null, wavs), /no WAV #99/);
  // Unknown lists, or a list still being read: no complaint.
  assert.equal(S.why({t: 17, x: 0, r: 'gone'}, 'native', null, null), '');
  assert.equal(S.why({t: 17, x: 1, y: 99}, 'hcr', null, {state: 'reading', wavs: []}), '');
  assert.equal(S.why({t: 5, x: 1}, 'none', null, null), '');
});

test('the library picker lists folders, then sounds by folder', () => {
  const h = S.nativeOptions(lib, 'happy/chirp');
  assert.match(h, /<option value="" >|<option value="">Choose a sound…/);
  assert.match(h, /<optgroup label="A random sound from a folder"><option value="happy">happy \(random\)/);
  assert.match(h, /<optgroup label="Sounds"><option value="beep">beep/);
  assert.match(h, /<option value="happy\/chirp" selected>happy\/chirp/);
  assert.ok(h.indexOf('label="Sounds"') < h.indexOf('label="happy"'));
  assert.ok(h.indexOf('label="happy"') < h.indexOf('label="Sad"'));
});

test('the saved spelling is selected whatever its case', () => {
  const h = S.nativeOptions(lib, 'SAD');
  assert.match(h, /<option value="SAD" selected>Sad \(random\)/);
  assert.doesNotMatch(h, /not on the SD card/);
});

test('a saved sound the library lacks stays listed', () => {
  const h = S.nativeOptions(lib, 'gone');
  assert.match(h, /<option value="gone" selected>gone \(not on the SD card\)/);
  assert.match(S.nativeOptions(null, ''), /<option value="" selected>Choose a sound…/);
});

test('names are escaped', () => {
  const odd = {folders: [], sounds: [{folder: '', name: '<b>&'}]};
  assert.match(S.nativeOptions(odd, ''), /value="&lt;b&gt;&amp;">&lt;b&gt;&amp;</);
});

test('the HCR picker lists WAVs by number', () => {
  const h = S.hcrOptions(wavs, 12);
  assert.match(h, /<option value="1">0001  hello/);
  assert.match(h, /<option value="12" selected>0012  scream/);
  assert.match(S.hcrOptions(wavs, 40), /<option value="40" selected>#0040 \(not listed\)/);
  assert.match(S.hcrOptions(null, ''), /<option value="" selected>Choose a WAV…/);
  assert.equal(S.wavName({n: 3, name: '0003_beep.WAV'}), 'beep');
});

test('channel A unless the action says B', () => {
  assert.match(S.channelOptions(S.HCR_B), /value="B" selected/);
  assert.match(S.channelOptions(S.HCR_A), /value="A" selected/);
});

test('the picker shows what is saved for this board only', () => {
  const nat = {t: 17, x: 0, y: 0, r: 'beep'};
  const hcr = {t: 17, x: 2, y: 12};
  assert.equal(S.current(nat, 'native').ref, 'beep');
  assert.equal(S.current(nat, 'hcr').wav, '');
  assert.equal(S.current(hcr, 'hcr').wav, 12);
  assert.equal(S.current(hcr, 'hcr').src, S.HCR_B);
  assert.equal(S.current(hcr, 'native').ref, '');
  assert.equal(S.current(null, 'native').ref, '');
});
