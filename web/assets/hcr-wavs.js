// hcr-wavs.js -- the WAV files on the HCR's SD card, on the Audio page
// (docs/roadmap/feature-gaps-plan.md, P4.5). GET /api/hcr/wavs gives the
// list (include/hcr_wavs_json.h); POST /api/hcr with cmd=play/stop plays one.
//
// Two halves:
//   - Plain functions (length, message, rows) with no DOM, so
//     scripts/test_hcr_wavs.mjs runs them under Node.
//   - mount(el): the list with play and stop, in an element of the page's.
var HcrWavs = (function () {
  'use strict';

  function esc(s) {
    return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }

  // A WAV's length for the list: "0.8 s", "12.4 s", "1:05"; '' if unknown.
  function length(ms) {
    if (typeof ms !== 'number' || ms < 0) return '';
    if (ms < 60000) return (Math.floor(ms / 100) / 10).toFixed(1) + ' s';
    var s = Math.floor(ms / 1000);
    return Math.floor(s / 60) + ':' + ('0' + (s % 60)).slice(-2);
  }

  // What to say above the list, or '' for nothing.
  function message(d) {
    if (!d || !d.available) return 'The audio board isn’t an HCR.';
    switch (d.state) {
      case 'idle': return 'The list is read once the HCR has started.';
      case 'reading': return 'Reading the HCR’s files… ' + d.count + ' so far.';
      case 'noreply':
        return 'The HCR didn’t list its files. Listing needs vocalizer firmware v7 or later, ' +
          'and the HCR’s replies have to reach Amidala.';
      case 'incomplete': return 'The HCR stopped answering partway: ' + d.count + ' files listed.';
      case 'done':
        if (!d.count) return 'No WAV files on the HCR’s SD card.';
        return d.truncated ? 'Showing the first ' + d.count + ' files.' : '';
    }
    return '';
  }

  // A file name for the list: without the number it starts with (shown in
  // its own column) or the .wav ending. "0012 beep.wav" gives "beep".
  function label(w) {
    var name = String(w.name || '');
    var m = /^0*(\d+)[ _-]+(.*)$/.exec(name);
    if (m && Number(m[1]) === w.n && m[2]) name = m[2];
    name = name.replace(/\.wav$/i, '');
    return name || String(w.name || '');
  }

  // One row per WAV: number, name and length, with play and stop.
  function rows(d) {
    if (!d || !d.wavs) return '';
    return d.wavs.map(function (w) {
      return '<div class="wav-row"><span class="wav-n">' + ('000' + w.n).slice(-4) + '</span>' +
        '<span class="wav-name" title="' + esc(w.name) + '">' + esc(label(w)) + '</span>' +
        '<span class="wav-len">' + length(w.ms) + '</span>' +
        '<button type="button" class="wav-btn" title="Play" aria-label="Play ' + esc(w.name) +
        '" onclick="HcrWavs.play(' + w.n + ')">&#9654;</button>' +
        '<button type="button" class="wav-btn" title="Stop" aria-label="Stop" ' +
        'onclick="HcrWavs.stop()">&#9632;</button></div>';
    }).join('');
  }

  // ---- DOM half ----

  var _el = null, _timer = null;

  function channel() {
    var sel = document.getElementById('wav-ch');
    return sel ? sel.value : 'A';
  }

  function send(params) {
    return fetch('/api/hcr', {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: new URLSearchParams(params).toString(),
    }).then(function (r) {
      if (!r.ok) return r.text().then(function (t) { showToast(t || 'Failed', true); });
    }).catch(function () { showToast('Failed', true); });
  }

  function play(n) { return send({cmd: 'play', n: n, ch: channel()}); }
  function stop() { return send({cmd: 'stop', ch: channel()}); }

  function render(d) {
    var msg = message(d);
    _el.querySelector('.wav-msg').textContent = msg;
    _el.querySelector('.wav-msg').hidden = !msg;
    _el.querySelector('.wav-list').innerHTML = rows(d);
    clearTimeout(_timer);
    if (d && d.state === 'reading') _timer = setTimeout(load, 700);
  }

  function load(method) {
    return fetch('/api/hcr/wavs', {method: method || 'GET'})
      .then(function (r) { return r.json(); })
      .then(render)
      .catch(function () { showToast('Couldn’t read the HCR’s files', true); });
  }

  function mount(el) {
    _el = el;
    el.innerHTML =
      '<div class="wav-head"><label>Play on <select id="wav-ch">' +
      '<option value="A">Channel A</option><option value="B">Channel B</option></select></label>' +
      '<button type="button" class="btn" onclick="HcrWavs.refresh()">Refresh</button></div>' +
      '<div class="wav-msg" hidden></div><div class="wav-list"></div>';
    return load();
  }

  return {
    length: length, message: message, label: label, rows: rows,
    mount: mount, play: play, stop: stop,
    refresh: function () { return load('POST'); },
  };
})();
