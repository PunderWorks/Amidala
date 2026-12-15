// native-sounds.js -- the sound library on the SD card (/sounds), on the
// Audio page when Amidala's own player is the audio board (full V2;
// docs/roadmap/feature-gaps-plan.md, P4.3). GET /api/sounds gives the list
// (include/sound_json.h), POST /api/sounds rescans the card, and POST
// /api/sounds/play and /api/sounds/stop try a sound.
//
// Two halves:
//   - Plain functions (ref, message, rows) with no DOM, so
//     scripts/test_native_sounds.mjs runs them under Node.
//   - mount(el): the list with play and stop, in an element of the page's.
var NativeSounds = (function () {
  'use strict';

  function esc(s) {
    return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }

  // How a sound is named in a command: "beep", or "happy/chirp" in a folder.
  function ref(s) { return s.folder ? s.folder + '/' + s.name : s.name; }

  // What to say above the list, or '' for nothing.
  function message(d) {
    if (!d || !d.available) return 'This board has no audio output of its own.';
    var parts = [];
    if (!d.count) parts.push('No sounds on the SD card. Put MP3 or WAV files in ' + d.root +
      ' (or in folders inside it, one level deep), then Rescan.');
    if (d.skipped) parts.push(d.skipped + (d.skipped === 1 ? ' file was' : ' files were') +
      ' skipped: a name too long, the same name twice (beep.mp3 and beep.wav), a folder too deep, or more than 1024 sounds.');
    return parts.join(' ');
  }

  var STOP = '<button type="button" class="wav-btn" title="Stop" aria-label="Stop" onclick="NativeSounds.stop()">&#9632;</button>';

  function playBtn(r, label) {
    // The name rides in a data attribute: quotes in it can't break the handler.
    return '<button type="button" class="wav-btn" title="Play" aria-label="Play ' + esc(label) +
      '" data-ref="' + esc(r) + '" onclick="NativeSounds.play(this.dataset.ref)">&#9654;</button>';
  }

  // The sounds, a heading per folder (top-level sounds first, as the API
  // sorts them). A folder's own ▶ plays a random sound from it.
  function rows(d) {
    if (!d || !d.sounds) return '';
    var h = '', folder = null;
    d.sounds.forEach(function (s) {
      if (s.folder !== folder) {
        folder = s.folder;
        if (folder) h += '<div class="snd-folder"><span class="snd-folder-name">' + esc(folder) + '/</span>' +
          '<span class="snd-folder-note">random</span>' + playBtn(folder, 'a random sound from ' + folder) + STOP + '</div>';
      }
      h += '<div class="wav-row' + (s.folder ? ' snd-in-folder' : '') + '">' +
        '<span class="wav-name" title="' + esc(ref(s)) + '.' + esc(s.format) + '">' + esc(s.name) + '</span>' +
        '<span class="wav-len">' + esc(s.format) + '</span>' + playBtn(ref(s), ref(s)) +
        STOP + '</div>';
    });
    return h;
  }

  // ---- DOM half ----

  var _el = null;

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

  function render(d) {
    var msg = message(d);
    _el.querySelector('.snd-count').textContent = d && d.available ? d.count + (d.count === 1 ? ' sound' : ' sounds') : '';
    _el.querySelector('.wav-msg').textContent = msg;
    _el.querySelector('.wav-msg').hidden = !msg;
    _el.querySelector('.wav-list').innerHTML = rows(d);
  }

  function load(method) {
    return fetch('/api/sounds', {method: method || 'GET'})
      .then(function (r) { return r.json(); })
      .then(render)
      .catch(function () { showToast('Couldn’t read the sound list', true); });
  }

  function mount(el) {
    _el = el;
    el.innerHTML =
      '<div class="wav-head"><span class="snd-count"></span>' +
      '<button type="button" class="btn" onclick="NativeSounds.rescan()">Rescan</button></div>' +
      '<div class="wav-msg" hidden></div><div class="wav-list"></div>';
    return load();
  }

  return {
    ref: ref, message: message, rows: rows,
    mount: mount, play: play, stop: stop,
    rescan: function () { return load('POST'); },
  };
})();
