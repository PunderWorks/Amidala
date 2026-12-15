// native-sounds.js -- the sound library on the SD card (/sounds), on the
// Audio page when Amidala's own player is the audio board (full V2;
// docs/roadmap/feature-gaps-plan.md, P4.3). GET /api/sounds gives the list
// (include/sound_json.h), POST /api/sounds rescans the card, and POST
// /api/sounds/play and /api/sounds/stop try a sound.
//
// Tiles, so a big card doesn't make a long page: first a tile per folder
// (with a ▶ for a random sound from it), then, inside a folder, a tile per
// sound that plays it when tapped. One Stop, since one sound plays at a time.
//
// Two halves:
//   - Plain functions (ref, folders, message, view) with no DOM, so
//     scripts/test_native_sounds.mjs runs them under Node.
//   - mount(el): the tiles, in an element of the page's.
var NativeSounds = (function () {
  'use strict';

  function esc(s) {
    return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }

  // How a sound is named in a command: "beep", or "happy/chirp" in a folder.
  function ref(s) { return s.folder ? s.folder + '/' + s.name : s.name; }

  // The folders and how many sounds each holds, in the API's order (sounds at
  // the top of /sounds first, as folder '').
  function folders(d) {
    var out = [];
    ((d && d.sounds) || []).forEach(function (s) {
      var last = out[out.length - 1];
      if (last && last.folder === s.folder) last.count++;
      else out.push({folder: s.folder, count: 1});
    });
    return out;
  }

  // What to say above the tiles, or '' for nothing.
  function message(d) {
    if (!d || !d.available) return 'This board has no audio output of its own.';
    var parts = [];
    if (!d.count) parts.push('No sounds on the SD card. Put MP3 or WAV files in ' + d.root +
      ' (or in folders inside it, one level deep), then Rescan.');
    if (d.skipped) parts.push(d.skipped + (d.skipped === 1 ? ' file was' : ' files were') +
      ' skipped: a name too long, the same name twice (beep.mp3 and beep.wav), a folder too deep, or more than 1024 sounds.');
    return parts.join(' ');
  }

  function plural(n) { return n + (n === 1 ? ' sound' : ' sounds'); }

  // The tiles for `folder`: null for the folder tiles, '' for the sounds at
  // the top of /sounds, or a folder's name. Names ride in data attributes,
  // so quotes in them can't break a handler.
  function view(d, folder) {
    if (!d || !d.sounds || !d.sounds.length) return '';
    var h = '';
    if (folder === null) {
      folders(d).forEach(function (f) {
        var name = f.folder || 'Top level';
        h += '<div class="snd-tile snd-folder">' +
          '<button type="button" class="snd-open" data-folder="' + esc(f.folder) +
          '" onclick="NativeSounds.open(this.dataset.folder)">' +
          '<span class="snd-name">' + esc(name) + '</span><span class="snd-sub">' + plural(f.count) + '</span></button>';
        // A random sound from a folder; the top level has no name to ask for.
        if (f.folder) h += '<button type="button" class="snd-rand" title="Play a random sound" ' +
          'aria-label="Play a random sound from ' + esc(f.folder) + '" data-ref="' + esc(f.folder) +
          '" onclick="NativeSounds.play(this.dataset.ref)">&#9654;</button>';
        h += '</div>';
      });
      return '<div class="snd-grid">' + h + '</div>';
    }
    var count = 0;
    d.sounds.forEach(function (s) {
      if (s.folder !== folder) return;
      count++;
      h += '<button type="button" class="snd-tile snd-sound" title="' + esc(ref(s)) + '.' + esc(s.format) +
        '" data-ref="' + esc(ref(s)) + '" onclick="NativeSounds.play(this.dataset.ref)">' +
        '<span class="snd-play">&#9654;</span><span class="snd-name">' + esc(s.name) + '</span>' +
        '<span class="snd-sub">' + esc(s.format) + '</span></button>';
    });
    var crumb = '<div class="snd-crumb"><button type="button" class="snd-back" onclick="NativeSounds.open(null)">' +
      '&#9664; All folders</button><span class="snd-here">' + esc(folder || 'Top level') + ' · ' + plural(count) + '</span>' +
      (folder ? '<button type="button" class="btn" data-ref="' + esc(folder) +
        '" onclick="NativeSounds.play(this.dataset.ref)">&#9654; Random</button>' : '') + '</div>';
    return crumb + '<div class="snd-grid">' + h + '</div>';
  }

  // ---- DOM half ----

  var _el = null, _data = null, _folder = null;

  function post(url, params) {
    return fetch(url, {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: new URLSearchParams(params || {}).toString(),
    }).then(function (r) {
      if (!r.ok) return r.text().then(function (t) { showToast(t || 'Failed', true); });
    }).catch(function () { showToast('Failed', true); });
  }

  function play(r) { return post('/api/sounds/play', {ref: r}); }
  function stop() { return post('/api/sounds/stop'); }

  function render() {
    var d = _data;
    // A folder that a rescan took away: back to the folders.
    if (_folder !== null && !folders(d).some(function (f) { return f.folder === _folder; })) _folder = null;
    var msg = message(d);
    _el.querySelector('.snd-count').textContent = d && d.available ? plural(d.count) : '';
    _el.querySelector('.wav-msg').textContent = msg;
    _el.querySelector('.wav-msg').hidden = !msg;
    _el.querySelector('.snd-tiles').innerHTML = view(d, _folder);
  }

  function open(folder) {
    _folder = folder;
    render();
  }

  function load(method) {
    return fetch('/api/sounds', {method: method || 'GET'})
      .then(function (r) { return r.json(); })
      .then(function (d) { _data = d; render(); })
      .catch(function () { showToast('Couldn’t read the sound list', true); });
  }

  function mount(el) {
    _el = el;
    el.innerHTML =
      '<div class="wav-head"><span class="snd-count"></span><span class="snd-actions">' +
      '<button type="button" class="btn" onclick="NativeSounds.stop()">&#9632; Stop</button>' +
      '<button type="button" class="btn" onclick="NativeSounds.rescan()">Rescan</button></span></div>' +
      '<div class="wav-msg" hidden></div><div class="snd-tiles"></div>';
    return load();
  }

  return {
    ref: ref, folders: folders, message: message, view: view,
    mount: mount, open: open, play: play, stop: stop,
    rescan: function () { return load('POST'); },
  };
})();
