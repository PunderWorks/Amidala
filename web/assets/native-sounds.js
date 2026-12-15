// native-sounds.js -- the sound library on the SD card (/sounds), on the
// Sounds page when Amidala's own player is the audio board (full V2;
// docs/roadmap/feature-gaps-plan.md, P4.3). GET /api/sounds gives the list
// (include/sound_json.h), POST /api/sounds rescans the card, POST
// /api/sounds/play and /api/sounds/stop try a sound, POST
// /api/sounds/upload puts a file on the card (include/sound_upload.h), and
// POST /api/sounds/folder, /folder/delete and /move organize it
// (include/sound_organize.h).
//
// Tiles, so a big card doesn't make a long page: /sounds shows a tile per
// folder, then its own sounds; a folder shows its sounds, under a
// "Sounds › happy" breadcrumb. The open folder is the URL's #hash, so the
// browser's back button leaves a folder. Only sounds have a ▶. One Stop,
// since one sound plays at a time. Upload puts files in the open folder.
//
// Organizing: "+ New folder" makes an empty folder, and an empty folder can
// be deleted. Drag a sound onto a folder (a tile, the "Sounds" breadcrumb,
// or the "Move to" bar that shows while dragging) to move it. Phones can't
// drag reliably, so Select mode does the same: tap sounds to pick them, then
// a folder in the bar. Dragging a picked sound moves every picked one.
//
// Two halves:
//   - Plain functions (ref, folders, message, view, targets, moveBar,
//     nameRefusal, plan) with
//     no DOM, so scripts/test_native_sounds.mjs runs them under Node.
//   - mount(el): the tiles, in an element of the page's.
var NativeSounds = (function () {
  'use strict';

  var MAX_NAME = 47, MAX_FOLDER = 31;   // SoundEntry::kNameLen/kFolderLen - 1

  function esc(s) {
    return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }

  // How a sound is named in a command: "beep", or "happy/chirp" in a folder.
  function ref(s) { return s.folder ? s.folder + '/' + s.name : s.name; }

  // The folders in /sounds and how many sounds each holds, empty ones too,
  // in the API's order (sorted by name).
  function folders(d) {
    var out = [], at = {};
    var names = (d && d.folders) || [];
    names.forEach(function (f) { at[f.toLowerCase()] = out.length; out.push({folder: f, count: 0}); });
    ((d && d.sounds) || []).forEach(function (s) {
      if (!s.folder) return;
      var k = s.folder.toLowerCase();
      if (!(k in at)) { at[k] = out.length; out.push({folder: s.folder, count: 0}); }
      out[at[k]].count++;
    });
    return out;
  }

  // What to say above the tiles, or '' for nothing.
  function message(d) {
    if (!d || !d.available) return 'This board has no audio output of its own.';
    var parts = [];
    if (!d.count) parts.push('No sounds on the SD card yet. Upload MP3 or WAV files, or put them in ' + d.root +
      ' on the card (or in folders inside it, one level deep), then Rescan.');
    if (d.skipped) parts.push(d.skipped + (d.skipped === 1 ? ' file was' : ' files were') +
      ' skipped: a name too long, the same name twice (beep.mp3 and beep.wav), a folder too deep, or more than 1024 sounds.');
    return parts.join(' ');
  }

  function plural(n) { return n + (n === 1 ? ' sound' : ' sounds'); }

  function same(a, b) { return String(a).toLowerCase() === String(b).toLowerCase(); }

  // Where you are: "Sounds" at the top, "Sounds › happy" in a folder, with
  // "Sounds" a link back.
  function crumb(folder, count) {
    if (!folder) return '<nav class="snd-crumb"><span class="snd-here">Sounds</span></nav>';
    return '<nav class="snd-crumb"><a href="#" class="snd-up snd-drop" data-folder="" onclick="return NativeSounds.open(\'\')">Sounds</a>' +
      '<span class="snd-sep">&rsaquo;</span><span class="snd-here">' + esc(folder) + '</span>' +
      '<span class="snd-sub">' + plural(count) + '</span></nav>';
  }

  // A sound: tap to play it (or, selecting, to pick it); drag to move it.
  function soundTile(s, sel) {
    var r = ref(s), picked = !!(sel && sel.refs && sel.refs[r]);
    return '<button type="button" class="snd-tile snd-sound' + (picked ? ' snd-picked' : '') + '" draggable="true" title="' +
      esc(r) + '.' + esc(s.format) + '" data-ref="' + esc(r) + '"' +
      (sel && sel.on ? ' aria-pressed="' + picked + '"' : '') + ' onclick="NativeSounds.tap(this.dataset.ref)">' +
      '<span class="snd-play">' + (sel && sel.on ? (picked ? '&#9745;' : '&#9744;') : '&#9654;') + '</span>' +
      '<span class="snd-name">' + esc(s.name) + '</span>' +
      '<span class="snd-sub">' + esc(s.format) + '</span></button>';
  }

  // The tiles for `folder`: '' for /sounds (its folders, then its own
  // sounds) or a folder's name. `sel` is {on, refs}: Select mode, and the
  // sounds picked. Names ride in data attributes, so quotes in them can't
  // break a handler.
  function view(d, folder, sel) {
    folder = folder || '';
    var sounds = (d && d.sounds) || [];
    var h = '', count = 0;
    if (!folder) {
      folders(d).forEach(function (f) {
        if (!f.folder) return;
        h += '<button type="button" class="snd-tile snd-folder snd-drop" data-folder="' + esc(f.folder) +
          '" onclick="NativeSounds.open(this.dataset.folder)">' +
          '<span class="snd-name">' + esc(f.folder) + '</span>' +
          '<span class="snd-sub">' + plural(f.count) + '</span></button>';
      });
    }
    sounds.forEach(function (s) {
      if (s.folder !== folder) return;
      count++;
      h += soundTile(s, sel);
    });
    if (!h && !folder) return crumb('', 0);
    return crumb(folder, count) + (h ? '<div class="snd-grid">' + h + '</div>' :
      '<div class="snd-empty">No sounds here.' + (folder ? ' <button type="button" class="btn" data-folder="' +
        esc(folder) + '" onclick="NativeSounds.removeFolder(this.dataset.folder)">Delete folder</button>' : '') + '</div>');
  }

  // Where a sound in `folder` can move: the top of /sounds, then every other
  // folder.
  function targets(d, folder) {
    folder = folder || '';
    var out = folder ? [{folder: '', label: 'Sounds'}] : [];
    folders(d).forEach(function (f) {
      if (!same(f.folder, folder)) out.push({folder: f.folder, label: f.folder});
    });
    return out;
  }

  // The "Move to" bar, for `n` sounds picked or being dragged.
  function moveBar(d, folder, n) {
    var t = targets(d, folder);
    var h = '<span class="snd-move-label">' + (n ? 'Move ' + plural(n) + ' to' : 'Pick sounds to move') + '</span>';
    if (!t.length) return h + '<span class="snd-sub">Make a folder first.</span>';
    t.forEach(function (x) {
      h += '<button type="button" class="snd-chip snd-drop" data-folder="' + esc(x.folder) + '"' + (n ? '' : ' disabled') +
        ' onclick="NativeSounds.moveTo(this.dataset.folder)">' + (x.folder ? '' : '&#8962; ') + esc(x.label) + '</button>';
    });
    return h;
  }

  // Why a folder or file name can't go on the card, or '' (the firmware's
  // rules, sound_upload.h). isFolder: a folder's name, else a sound's
  // name without its ending.
  function nameRefusal(name, isFolder) {
    if (!name) return isFolder ? 'Give the folder a name.' : 'The file has no name.';
    if (name.charAt(0) === '.') return 'A name can’t start with a dot.';
    if (/[\x00-\x1f\/\\:*?"<>|]/.test(name)) return 'A name can’t hold / \\ : * ? " < > | .';
    if (/[. ]$/.test(name)) return 'A name can’t end with a dot or a space.';
    if (name.length > (isFolder ? MAX_FOLDER : MAX_NAME))
      return isFolder ? 'A folder name is 31 characters at most.' : 'A sound’s name is 47 characters at most, without the ending.';
    return '';
  }

  // What uploading `fileNames` into `folder` would do: the files that go
  // (replace: true for a sound already there, by name whatever its ending),
  // and the ones refused, with why.
  function plan(d, folder, fileNames) {
    folder = folder || '';
    var out = {upload: [], refused: []}, seen = {};
    var fr = folder ? nameRefusal(folder, true) : '';
    fileNames.forEach(function (fn) {
      var m = /^(.*)\.(mp3|wav)$/i.exec(fn);
      var why = fr || (m ? nameRefusal(m[1], false) : 'Only MP3 and WAV files can be sounds.');
      if (!why && seen[m[1].toLowerCase()]) why = 'Two files with the same name.';
      if (why) { out.refused.push({file: fn, why: why}); return; }
      seen[m[1].toLowerCase()] = true;
      var replace = ((d && d.sounds) || []).some(function (s) { return same(s.folder, folder) && same(s.name, m[1]); });
      out.upload.push({file: fn, name: m[1], replace: replace});
    });
    return out;
  }

  // ---- DOM half ----

  var _el = null, _data = null, _folder = '', _busy = false;
  var _select = false, _picked = {}, _drag = null;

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

  // POSTs a change that answers with the new list: resolves '' (and keeps
  // the list) or why it was refused.
  function change(url, params) {
    return fetch(url, {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: new URLSearchParams(params).toString(),
    }).then(function (r) {
      if (r.ok) return r.json().then(function (d) { _data = d; return ''; });
      return r.text().then(function (t) { return t || 'Failed'; });
    }).catch(function () { return 'Failed: lost the connection'; });
  }
  function stop() { return post('/api/sounds/stop'); }

  function fromHash() {
    try { return decodeURIComponent(location.hash.slice(1)); } catch (e) { return ''; }
  }

  function render() {
    var d = _data;
    // A folder that a rescan took away (or a stale link): back to the top.
    var real = folders(d).filter(function (f) { return f.folder && same(f.folder, _folder); })[0];
    _folder = real ? real.folder : '';
    var msg = message(d);
    _el.querySelector('.snd-count').textContent = d && d.available ? plural(d.count) : '';
    _el.querySelector('.wav-msg').textContent = msg;
    _el.querySelector('.wav-msg').hidden = !msg;
    _el.querySelector('.snd-up-btn').hidden = !(d && d.available);
    _el.querySelector('.snd-tiles').innerHTML = d && d.available ? view(d, _folder, {on: _select, refs: _picked}) : '';
    _el.querySelector('.snd-select').textContent = _select ? 'Done' : 'Select';
    _el.querySelector('.snd-select').hidden = !(d && d.available && d.count);
    showBar();
  }

  function pickedRefs() { return Object.keys(_picked); }

  // The "Move to" bar: while selecting, or while dragging.
  function showBar() {
    var bar = _el.querySelector('.snd-movebar');
    var n = _drag ? _drag.length : pickedRefs().length;
    bar.hidden = !(_select || _drag);
    if (!bar.hidden) bar.innerHTML = moveBar(_data, _folder, n);
  }

  function tap(r) {
    if (!_select) return play(r);
    if (_picked[r]) delete _picked[r];
    else _picked[r] = true;
    render();
  }

  function toggleSelect() {
    _select = !_select;
    _picked = {};
    render();
  }

  // Moves `refs` into `to`, one at a time, then says what didn't move.
  function moveRefs(refs, to) {
    if (_busy || !refs.length) return Promise.resolve();
    _busy = true;
    var moved = 0, problems = [], i = 0;
    function next() {
      if (i >= refs.length) return Promise.resolve();
      var r = refs[i++];
      return change('/api/sounds/move', {ref: r, to: to}).then(function (why) {
        if (why) problems.push(r + ': ' + why);
        else moved++;
        return next();
      });
    }
    return next().then(function () {
      _busy = false;
      _picked = {};
      render();
      if (moved) showToast((moved === 1 ? 'Moved 1 sound' : 'Moved ' + moved + ' sounds') + ' to ' + (to || 'Sounds'));
      showProblems(problems, 'Not moved');
    });
  }

  function moveTo(to) { return moveRefs(pickedRefs(), to); }

  function makeFolder() {
    var input = _el.querySelector('.snd-new input');
    var name = input.value.trim();
    var why = nameRefusal(name, true);
    if (why) { showToast(why, true); return Promise.resolve(); }
    return change('/api/sounds/folder', {name: name}).then(function (why) {
      if (why) { showToast(why, true); return; }
      input.value = '';
      _el.querySelector('.snd-new').hidden = true;
      render();
      showToast('Made the folder ' + name);
    });
  }

  function removeFolder(name) {
    return change('/api/sounds/folder/delete', {name: name}).then(function (why) {
      if (why) { showToast(why, true); return; }
      showToast('Deleted the folder ' + name);
      open('');
    });
  }

  // Drag and drop, on the whole widget: a sound tile starts a drag, and any
  // .snd-drop (a folder tile, the "Sounds" breadcrumb, a chip in the bar)
  // takes it. Only the bar is redrawn while dragging, since redrawing the
  // tile being dragged would end the drag.
  function wireDrag(el) {
    el.addEventListener('dragstart', function (e) {
      var t = e.target.closest && e.target.closest('[data-ref]');
      if (!t) return;
      var r = t.dataset.ref;
      _drag = _picked[r] ? pickedRefs() : [r];
      e.dataTransfer.effectAllowed = 'move';
      e.dataTransfer.setData('text/plain', r);
      showBar();
    });
    el.addEventListener('dragend', function () {
      _drag = null;
      el.querySelectorAll('.snd-over').forEach(function (x) { x.classList.remove('snd-over'); });
      showBar();
    });
    el.addEventListener('dragover', function (e) {
      var t = _drag && e.target.closest && e.target.closest('.snd-drop');
      if (!t) return;
      e.preventDefault();
      e.dataTransfer.dropEffect = 'move';
      t.classList.add('snd-over');
    });
    el.addEventListener('dragleave', function (e) {
      var t = e.target.closest && e.target.closest('.snd-drop');
      if (t && !t.contains(e.relatedTarget)) t.classList.remove('snd-over');
    });
    el.addEventListener('drop', function (e) {
      var t = _drag && e.target.closest && e.target.closest('.snd-drop');
      if (!t) return;
      e.preventDefault();
      var refs = _drag;
      _drag = null;
      moveRefs(refs, t.dataset.folder);
    });
  }

  function open(folder) {
    _folder = folder || '';
    _picked = {};  // picks are per folder, so the bar's count is what you see
    var h = _folder ? '#' + encodeURIComponent(_folder) : '';
    if (location.hash !== h) history.pushState(null, '', h || location.pathname);
    render();
    return false;
  }

  function load(method) {
    return fetch('/api/sounds', {method: method || 'GET'})
      .then(function (r) { return r.json(); })
      .then(function (d) { _data = d; render(); })
      .catch(function () { showToast('Couldn’t read the sound list', true); });
  }

  // ---- upload ----

  function progress(text, frac) {
    var p = _el.querySelector('.snd-prog');
    p.hidden = !text;
    p.querySelector('.snd-prog-label').textContent = text || '';
    p.querySelector('progress').value = frac || 0;
  }

  function sendOne(file, folder, replace, label) {
    return new Promise(function (resolve) {
      var x = new XMLHttpRequest();
      var q = '?folder=' + encodeURIComponent(folder) + (replace ? '&replace=1' : '');
      x.open('POST', '/api/sounds/upload' + q);
      x.upload.onprogress = function (e) { if (e.lengthComputable) progress(label, e.loaded / e.total); };
      x.onload = function () {
        if (x.status === 200) {
          try { _data = JSON.parse(x.responseText); } catch (e) { /* the next load() fixes it */ }
          resolve('');
        } else {
          resolve(x.responseText || 'Upload failed');
        }
      };
      x.onerror = function () { resolve('Upload failed: lost the connection'); };
      var fd = new FormData();
      fd.append('file', file, file.name);
      x.send(fd);
    });
  }

  function upload(fileList, folder) {
    if (_busy || !fileList || !fileList.length) return Promise.resolve();
    var files = Array.prototype.slice.call(fileList);
    var p = plan(_data, folder, files.map(function (f) { return f.name; }));
    var problems = p.refused.map(function (r) { return r.file + ': ' + r.why; });
    var go = p.upload;
    var dup = go.filter(function (u) { return u.replace; });
    if (dup.length && !confirm('Replace ' + (dup.length === 1 ? 'the sound ' : dup.length + ' sounds ') +
        'already called ' + dup.map(function (u) { return u.name; }).join(', ') + '?')) {
      go = go.filter(function (u) { return !u.replace; });
    }
    _busy = true;
    var done = 0, i = 0;
    function next() {
      if (i >= go.length) return Promise.resolve();
      var u = go[i++], file = files.filter(function (f) { return f.name === u.file; })[0];
      var label = 'Uploading ' + u.file + (go.length > 1 ? ' (' + i + ' of ' + go.length + ')' : '');
      progress(label, 0);
      return sendOne(file, folder, u.replace, label).then(function (why) {
        if (why) problems.push(u.file + ': ' + why);
        else done++;
        return next();
      });
    }
    return next().then(function () {
      _busy = false;
      progress('');
      if (done && folder) open(folder);
      else render();
      if (done) showToast(done === 1 ? 'Uploaded 1 sound' : 'Uploaded ' + done + ' sounds');
      showProblems(problems, 'Not uploaded');
    });
  }

  function showProblems(list, title) {
    var el = _el.querySelector('.snd-problems');
    el.hidden = !list.length;
    el.innerHTML = list.length ? '<strong>' + esc(title) + '</strong><ul>' +
      list.map(function (s) { return '<li>' + esc(s) + '</li>'; }).join('') + '</ul>' : '';
  }

  // The file picker, for the open folder.
  function pick(folder) {
    var input = _el.querySelector('.snd-file');
    input.dataset.folder = folder || '';
    input.value = '';
    input.click();
  }

  function newFolder() {
    var form = _el.querySelector('.snd-new');
    form.hidden = !form.hidden;
    if (!form.hidden) form.querySelector('input').focus();
  }

  function mount(el) {
    _el = el;
    el.innerHTML =
      '<div class="wav-head"><span class="snd-count"></span><span class="snd-actions">' +
      '<button type="button" class="btn snd-select" hidden onclick="NativeSounds.toggleSelect()">Select</button>' +
      '<button type="button" class="btn" onclick="NativeSounds.stop()">&#9632; Stop</button>' +
      '<button type="button" class="btn" onclick="NativeSounds.rescan()">Rescan</button></span></div>' +
      '<div class="wav-msg" hidden></div>' +
      '<div class="snd-up-btn" hidden><button type="button" class="btn" onclick="NativeSounds.pickHere()">&#8679; Upload here</button>' +
      '<button type="button" class="btn" onclick="NativeSounds.newFolder()">+ New folder</button>' +
      '<form class="snd-new" hidden onsubmit="NativeSounds.makeFolder();return false">' +
      '<input type="text" maxlength="' + MAX_FOLDER + '" placeholder="Folder name" autocomplete="off">' +
      '<button type="submit" class="btn">Create</button></form></div>' +
      '<input type="file" class="snd-file" hidden multiple accept=".mp3,.wav,audio/mpeg,audio/wav">' +
      '<div class="snd-prog" hidden><div class="snd-prog-label"></div><progress max="1" value="0"></progress></div>' +
      '<div class="snd-problems problems" hidden></div>' +
      '<div class="snd-tiles"></div>' +
      '<div class="snd-movebar" hidden></div>';
    wireDrag(el);
    el.querySelector('.snd-file').addEventListener('change', function () {
      upload(this.files, this.dataset.folder);
    });
    _folder = fromHash();
    window.addEventListener('popstate', function () { _folder = fromHash(); render(); });
    return load();
  }

  return {
    ref: ref, folders: folders, message: message, view: view, targets: targets, moveBar: moveBar,
    nameRefusal: nameRefusal, plan: plan,
    mount: mount, open: open, play: play, stop: stop, upload: upload, newFolder: newFolder,
    makeFolder: makeFolder, removeFolder: removeFolder, tap: tap, toggleSelect: toggleSelect, moveTo: moveTo,
    showProblems: showProblems,
    pickHere: function () { pick(_folder); },
    rescan: function () { return load('POST'); },
  };
})();
