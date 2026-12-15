// sound-action.js -- the "Play a Sound" button and gesture action on the
// Controllers page (docs/roadmap/feature-gaps-plan.md, P4.6).
//
// The action is type 17 (include/button_sound.h). In /api/config it reads
// {t:17, x:SOURCE, y:NUMBER, r:NAME}: SOURCE 0 is Amidala's sound library
// (r is the sound, or a folder for a random sound from it), 1 and 2 are an
// HCR WAV (y is its number) on channel A or B. It's saved as
// "17,0,0,<name>" or "17,<1|2>,<number>".
//
// Plain functions with no DOM, so scripts/test_sound_action.mjs runs them
// under Node. The page wires them to its selects.
var SoundAction = (function () {
  'use strict';

  var TYPE = 17;
  var NATIVE = 0, HCR_A = 1, HCR_B = 2;

  function esc(s) {
    return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }
  function lower(s) { return String(s || '').toLowerCase(); }

  function isSound(act) { return !!act && act.t === TYPE; }
  function source(act) { return (act && act.x) | 0; }

  // What the page saves.
  function nativeValue(ref) { return TYPE + ',' + NATIVE + ',0,' + ref; }
  function hcrValue(src, n) { return TYPE + ',' + (src === HCR_B ? HCR_B : HCR_A) + ',' + n; }

  // The action select's entry for it, per audio board, or '' for none.
  function optionLabel(audiohw) {
    return audiohw === 'native' ? 'Play a Sound…' : audiohw === 'hcr' ? 'Play an HCR WAV…' : '';
  }

  // What `ref` plays from the library, as the player finds it
  // (SoundLibrary::find()): a sound at the top of /sounds, a folder's sound
  // ("happy/chirp"), else a folder for a random sound. 'sound', 'folder' or ''.
  function find(lib, ref) {
    if (!lib || !ref) return '';
    var r = lower(ref), sounds = lib.sounds || [];
    var slash = r.indexOf('/');
    var folder = slash < 0 ? '' : r.slice(0, slash), name = slash < 0 ? r : r.slice(slash + 1);
    for (var i = 0; i < sounds.length; i++) {
      if (lower(sounds[i].folder) === folder && lower(sounds[i].name) === name) return 'sound';
    }
    if (slash < 0) {
      var folders = lib.folders || [];
      for (var k = 0; k < folders.length; k++) {
        if (lower(folders[k]) === r) return 'folder';
      }
    }
    return '';
  }

  function hasWav(wavs, n) {
    return !!(wavs && wavs.wavs && wavs.wavs.some(function (w) { return w.n === n; }));
  }

  // Why a sound action won't play on this board, or '' when it will. `lib`
  // (GET /api/sounds) and `wavs` (GET /api/hcr/wavs) may be null: unknown.
  function why(act, audiohw, lib, wavs) {
    if (!isSound(act)) return '';
    var src = source(act);
    if (audiohw !== 'native' && audiohw !== 'hcr') return 'There’s no audio board, so this plays nothing.';
    if (src === NATIVE && audiohw !== 'native') {
      return 'This plays “' + (act.r || '?') + '” from Amidala’s sound library, but the audio board is an HCR, ' +
        'so nothing plays. Choose one of the HCR’s WAVs.';
    }
    if (src !== NATIVE && audiohw !== 'hcr') {
      return 'This plays the HCR’s WAV #' + act.y + ', but the audio board is Amidala’s own player, ' +
        'so nothing plays. Choose a sound.';
    }
    if (src === NATIVE && lib && lib.available && !find(lib, act.r)) {
      return '“' + act.r + '” isn’t on the SD card, so nothing plays.';
    }
    if (src !== NATIVE && wavs && wavs.state === 'done' && !hasWav(wavs, act.y)) {
      return 'The HCR has no WAV #' + act.y + ', so nothing plays.';
    }
    return '';
  }

  function opt(v, label, sel) {
    return '<option value="' + esc(v) + '"' + (v === sel ? ' selected' : '') + '>' + esc(label) + '</option>';
  }

  // The library picker's options: folders (a random sound each press), then
  // the sounds, grouped by folder. A saved name the library doesn't have stays
  // listed, so it doesn't change by itself.
  function nativeOptions(lib, ref) {
    var sel = ref || '';
    var h = opt('', 'Choose a sound…', sel);
    var folders = (lib && lib.folders) || [], sounds = (lib && lib.sounds) || [];
    var have = !sel || !!find(lib, sel);
    if (!have) h += opt(sel, sel + ' (not on the SD card)', sel);
    // Matching ignores case (FAT does), so select the library's own spelling.
    function pick(v) { return have && lower(v) === lower(sel) ? sel : null; }
    if (folders.length) {
      h += '<optgroup label="A random sound from a folder">';
      folders.forEach(function (f) { h += opt(pick(f) || f, f + ' (random)', sel); });
      h += '</optgroup>';
    }
    var groups = {}, order = [];
    sounds.forEach(function (s) {
      var f = s.folder || '';
      if (!groups[f]) { groups[f] = []; order.push(f); }
      groups[f].push(s);
    });
    order.sort(function (a, b) { return a === '' ? -1 : b === '' ? 1 : lower(a) < lower(b) ? -1 : 1; });
    order.forEach(function (f) {
      h += '<optgroup label="' + esc(f || 'Sounds') + '">';
      groups[f].forEach(function (s) {
        var v = f ? f + '/' + s.name : s.name;
        h += opt(pick(v) || v, v, sel);  // the folder too: a closed select shows only this
      });
      h += '</optgroup>';
    });
    return h;
  }

  // A WAV's name without its leading number or .wav ending (as HcrWavs.label).
  function wavName(w) {
    var name = String(w.name || '');
    var m = /^0*(\d+)[ _-]+(.*)$/.exec(name);
    if (m && Number(m[1]) === w.n && m[2]) name = m[2];
    return name.replace(/\.wav$/i, '') || String(w.name || '');
  }

  // The HCR picker's WAV options. A saved number the list doesn't have stays.
  function hcrOptions(wavs, n) {
    var sel = n === undefined || n === null || n === '' ? '' : String(n);
    var h = opt('', 'Choose a WAV…', sel);
    var list = (wavs && wavs.wavs) || [];
    if (sel !== '' && !hasWav(wavs, Number(sel))) h += opt(sel, '#' + ('000' + sel).slice(-4) + ' (not listed)', sel);
    list.forEach(function (w) { h += opt(String(w.n), ('000' + w.n).slice(-4) + '  ' + wavName(w), sel); });
    return h;
  }

  function channelOptions(src) {
    var s = src === HCR_B ? 'B' : 'A';
    return opt('A', 'Channel A', s) + opt('B', 'Channel B', s);
  }

  // The picker's state for an action on this board: what to show selected.
  // A sound saved for the other kind of board shows as unchosen.
  function current(act, audiohw) {
    if (!isSound(act)) return {ref: '', wav: '', src: HCR_A};
    var src = source(act);
    if (audiohw === 'native') return {ref: src === NATIVE ? act.r || '' : '', wav: '', src: HCR_A};
    return {ref: '', wav: src === NATIVE ? '' : act.y, src: src === HCR_B ? HCR_B : HCR_A};
  }

  return {
    TYPE: TYPE, NATIVE: NATIVE, HCR_A: HCR_A, HCR_B: HCR_B,
    isSound: isSound, source: source, nativeValue: nativeValue, hcrValue: hcrValue,
    optionLabel: optionLabel, find: find, why: why, nativeOptions: nativeOptions,
    wavName: wavName, hcrOptions: hcrOptions, channelOptions: channelOptions, current: current,
  };
})();
