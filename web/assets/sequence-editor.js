// sequence-editor.js -- Interactive multi-track Sequence Builder UI (#352, #353).
// Relies on edit.js (showToast, esc), sequence-model.js (SequenceModel) and
// sequence-import.js (SequenceImport).
(function () {
  'use strict';

  var SM = window.SequenceModel;
  var SI = window.SequenceImport;
  var DECK_STORAGE_KEY = 'amidala-seq-deck-collapsed';
  var DECK_HEIGHT_STORAGE_KEY = 'amidala-seq-deck-height';

  var _state = {
    index: [],
    currentSeq: null,
    savedName: '',
    activeIndex: 0,
    dirty: false,
    playheadMs: 0,
    wallMs: 0,
    activeLoopIdx: -1,
    activeLoopIter: 0,
    selectedId: null,
    selectedLoopId: null,
    zoomPxPerSec: 90,
    snapEnabled: true,
    deckCollapsed: false,
    deckHeight: null,
    binCategory: 'audio',
    binFilter: '',
    binSearchTabLocked: false,
    libDeviceFilter: '',
    tool: 'select',
    liveOnDroid: false,
    playing: false,
    stoppedBySafety: false,
    stopReason: '',
    phoneView: 'cues',
    undoStack: [],
    redoStack: []
  };

  var _assets = { audio: [], servo: [], axis: [], light: [], dome: [], capi: [], library: [], serial: [], bridge: [], timing: [] };
  var _axesData = null;
  var _lightsData = null;
  var _network = null;  // /api/network: the DroidCANBridges on the bus (V2 and later)
  var _cfg = {};
  var _dragAsset = null;
  var _playRaf = null;
  var _playLastTs = 0;
  var _statusPoll = null;
  var _audioEl = null;
  var _triggeredAudioIds = {};
  var _pendingUnsavedCb = null;
  var _dlgResolve = null;
  var _spaceHandled = false;

  var ICON_PLAY = '<svg width="15" height="15" viewBox="0 0 16 16" fill="currentColor" aria-hidden="true"><polygon points="4,2.5 13.5,8 4,13.5"/></svg>';
  var ICON_PAUSE = '<svg width="15" height="15" viewBox="0 0 16 16" fill="currentColor" aria-hidden="true"><rect x="3.5" y="2.5" width="3.2" height="11" rx="0.7"/><rect x="9.3" y="2.5" width="3.2" height="11" rx="0.7"/></svg>';

  function $(id) { return document.getElementById(id); }

  function escHtml(s) {
    return String(s === undefined || s === null ? '' : s)
      .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }

  function currentSeq() {
    return _state.currentSeq;
  }

  function selectedEvent() {
    var seq = currentSeq();
    if (!seq || !_state.selectedId) return null;
    for (var i = 0; i < seq.events.length; i++) {
      if (seq.events[i]._id === _state.selectedId) return seq.events[i];
    }
    return null;
  }

  function selectedLoop() {
    var seq = currentSeq();
    if (!seq || !_state.selectedLoopId || !Array.isArray(seq.loops)) return null;
    for (var i = 0; i < seq.loops.length; i++) {
      if (seq.loops[i]._id === _state.selectedLoopId) return seq.loops[i];
    }
    return null;
  }

  function setDirty(flag) {
    _state.dirty = !!flag;
    var badge = $('dirty-badge');
    if (badge) {
      badge.classList.toggle('dirty', _state.dirty);
      badge.textContent = _state.dirty ? 'Unsaved' : 'Saved';
    }
    var saveBtn = $('btn-save');
    if (saveBtn) saveBtn.disabled = false;
  }

  function pushUndo() {
    var seq = currentSeq();
    if (!seq) return;
    _state.undoStack.push({
      seq: SM.cloneSequence(seq),
      selectedId: _state.selectedId,
      playheadMs: _state.playheadMs
    });
    if (_state.undoStack.length > 40) _state.undoStack.shift();
    _state.redoStack = [];
    updateHistoryButtons();
  }

  function updateHistoryButtons() {
    if ($('btn-undo')) $('btn-undo').disabled = _state.undoStack.length === 0;
    if ($('btn-redo')) $('btn-redo').disabled = _state.redoStack.length === 0;
  }

  function applyUndo() {
    if (!_state.undoStack.length) return;
    var seq = currentSeq();
    _state.redoStack.push({
      seq: SM.cloneSequence(seq),
      selectedId: _state.selectedId,
      playheadMs: _state.playheadMs
    });
    var snap = _state.undoStack.pop();
    _state.currentSeq = snap.seq;
    _state.selectedId = snap.selectedId;
    _state.playheadMs = snap.playheadMs;
    setDirty(true);
    updateHistoryButtons();
    renderAll();
  }

  function applyRedo() {
    if (!_state.redoStack.length) return;
    var seq = currentSeq();
    _state.undoStack.push({
      seq: SM.cloneSequence(seq),
      selectedId: _state.selectedId,
      playheadMs: _state.playheadMs
    });
    var snap = _state.redoStack.pop();
    _state.currentSeq = snap.seq;
    _state.selectedId = snap.selectedId;
    _state.playheadMs = snap.playheadMs;
    setDirty(true);
    updateHistoryButtons();
    renderAll();
  }

  // ---- Collapsible Top Deck ----

  function setDeckCollapsed(collapsed) {
    _state.deckCollapsed = !!collapsed;
    try { localStorage.setItem(DECK_STORAGE_KEY, _state.deckCollapsed ? '1' : '0'); } catch (e) {}
    var deck = $('top-deck');
    var btn = $('btn-deck-toggle');
    var lbl = $('deck-toggle-label');
    if (deck) deck.classList.toggle('collapsed', _state.deckCollapsed);
    if (btn) btn.setAttribute('aria-expanded', _state.deckCollapsed ? 'false' : 'true');
    if (lbl) lbl.textContent = _state.deckCollapsed ? 'Expand Bin' : 'Collapse Bin';
  }

  function applyDeckHeight(px, persist) {
    var body = $('deck-body');
    var handle = $('deck-resize-handle');
    var h = SM.clampDeckHeight(px, window.innerHeight);
    _state.deckHeight = h;
    if (body) body.style.height = h + 'px';
    if (handle) {
      var maxH = SM.clampDeckHeight(SM.DECK_MAX_HEIGHT, window.innerHeight);
      handle.setAttribute('aria-valuemin', String(SM.DECK_MIN_HEIGHT));
      handle.setAttribute('aria-valuemax', String(maxH));
      handle.setAttribute('aria-valuenow', String(h));
    }
    if (persist) {
      try { localStorage.setItem(DECK_HEIGHT_STORAGE_KEY, String(h)); } catch (e) {}
    }
    return h;
  }

  function resetDeckHeight() {
    var body = $('deck-body');
    var handle = $('deck-resize-handle');
    _state.deckHeight = null;
    if (body) body.style.height = '';
    if (handle) handle.setAttribute('aria-valuenow', String(SM.DECK_DEFAULT_HEIGHT));
    try { localStorage.removeItem(DECK_HEIGHT_STORAGE_KEY); } catch (e) {}
  }

  // ---- Unsaved Guard & Native Dialogs ----

  function setupUnsavedDialog() {
    var dlg = $('unsaved-dialog');
    if (!dlg) return;

    dlg.addEventListener('cancel', function (e) {
      e.preventDefault();
      var note = $('unsaved-note');
      if (note) note.classList.add('visible');
      var discardBtn = $('dlg-discard');
      if (discardBtn) {
        discardBtn.setAttribute('aria-describedby', 'unsaved-note');
      }
    });

    dlg.addEventListener('close', function () {
      var val = dlg.returnValue;
      dlg.returnValue = '';
      var note = $('unsaved-note');
      if (note) note.classList.remove('visible');
      var cb = _pendingUnsavedCb;
      _pendingUnsavedCb = null;
      if (cb) cb(val || 'cancel');
    });

    $('dlg-cancel').onclick = function () { dlg.close('cancel'); };
    $('dlg-discard').onclick = function () { dlg.close('discard'); };
    $('dlg-save').onclick = function () { dlg.close('save'); };
  }

  function guardUnsaved(onProceed) {
    if (!_state.dirty) {
      onProceed();
      return;
    }
    var dlg = $('unsaved-dialog');
    if (!dlg || typeof dlg.showModal !== 'function') {
      onProceed();
      return;
    }
    _pendingUnsavedCb = function (choice) {
      if (choice === 'discard') {
        setDirty(false);
        onProceed();
      } else if (choice === 'save') {
        saveCurrentSequence().then(function (ok) {
          if (ok) onProceed();
        });
      }
    };
    dlg.showModal();
  }

  function setupNameDialog() {
    var dlg = $('name-dialog');
    if (!dlg) return;
    dlg.addEventListener('close', function () {
      var val = dlg.returnValue;
      dlg.returnValue = '';
      var res = _dlgResolve;
      _dlgResolve = null;
      if (!res) return;
      if (val === 'ok') res($('name-dlg-input').value.trim());
      else res(null);
    });
  }

  function askName(title, label, initial, maxLen) {
    return new Promise(function (resolve) {
      var dlg = $('name-dialog');
      $('name-dlg-title').textContent = title;
      $('name-dlg-label').textContent = label;
      var inp = $('name-dlg-input');
      inp.value = initial || '';
      inp.maxLength = maxLen || SM.MAX_SEQ_NAME;
      var err = $('name-dlg-err');
      err.textContent = '';
      err.classList.remove('visible');
      _dlgResolve = resolve;
      dlg.showModal();
      inp.focus();
      inp.select();
    });
  }

  // ---- Data Loading & Saving (per-sequence API) ----

  function fetchOneSequence(name) {
    return fetch('/api/sequences/one?name=' + encodeURIComponent(name), { cache: 'no-store' })
      .then(function (r) {
        if (!r.ok) throw new Error('load failed');
        return r.json();
      })
      .then(SM.normalizeSequence);
  }

  function refreshIndexOnly() {
    return fetch('/api/sequences', { cache: 'no-store' })
      .then(function (r) { return r.json(); })
      .then(function (d) {
        _state.index = (d && d.sequences) || [];
        _state.stoppedBySafety = !!(d && d.stopped);
        _state.stopReason = (d && d.stop_reason) || '';
      }).catch(function () {});
  }

  function loadAllData() {
    return Promise.all([
      fetch('/api/sequences', { cache: 'no-store' }).then(function (r) { return r.json(); }).catch(function () { return {}; }),
      fetch('/api/config', { cache: 'no-store' }).then(function (r) { return r.json(); }).catch(function () { return {}; }),
      fetch('/api/sounds', { cache: 'no-store' }).then(function (r) { return r.json(); }).catch(function () { return {}; }),
      fetch('/api/hcr/wavs', { cache: 'no-store' }).then(function (r) { return r.json(); }).catch(function () { return {}; }),
      fetch('/api/servos', { cache: 'no-store' }).then(function (r) { return r.json(); }).catch(function () { return {}; }),
      fetch('/api/capi/commands', { cache: 'no-store' }).then(function (r) { return r.json(); }).catch(function () { return {}; }),
      fetch('/api/axes', { cache: 'no-store' }).then(function (r) { return r.json(); }).catch(function () { return {}; }),
      fetch('/api/lights', { cache: 'no-store' }).then(function (r) { return r.json(); }).catch(function () { return {}; }),
      fetch('/api/network', { cache: 'no-store' }).then(function (r) { return r.json(); }).catch(function () { return {}; })
    ]).then(function (res) {
      var seqPayload = res[0] || {};
      _cfg = res[1] || {};
      var soundsData = res[2] || {};
      var hcrData = res[3] || {};
      var servosData = res[4] || {};
      var capiCmdsData = res[5] || {};
      _axesData = res[6] || {};
      _lightsData = res[7] || {};
      _network = res[8] || {};

      _state.index = seqPayload.sequences || [];
      _state.stoppedBySafety = !!seqPayload.stopped;
      _state.stopReason = seqPayload.stop_reason || '';
      _state.servoGroups = (servosData && servosData.groups) || [];

      _assets.audio = SM.buildAudioAssets(_cfg, soundsData, hcrData);
      _assets.servo = SM.buildServoAssets(servosData);
      _assets.axis = SM.buildAxisAssets(_axesData);
      _assets.light = SM.buildLightAssets(_lightsData);
      _assets.dome = SM.buildDomeAssets();
      _assets.capi = SM.buildCapiAssets(capiCmdsData);
      var disabledLibDevs = window.CommandPicker ? window.CommandPicker.disabledDevices(_cfg || {}) : [];
      _assets.library = (window.COMMAND_LIBRARY && window.CommandPicker)
        ? SM.buildLibraryAssets(window.COMMAND_LIBRARY, window.CommandPicker, disabledLibDevs)
        : [];
      _assets.serial = SM.buildSerialAssets(_cfg);
      // Bridges are CAN boards: only boards with CAN (V2 and later) get the tab.
      _assets.bridge = _network.available ? SM.buildBridgeAssets(_network) : [];
      var bridgeTab = document.querySelector('.bin-tab[data-cat="bridge"]');
      if (bridgeTab) bridgeTab.hidden = !_network.available;
      _assets.timing = SM.buildTimingAssets();

      var libSel = $('bin-lib-device');
      if (libSel) {
        var seenDev = {};
        var lh = '<option value="">All Devices</option>';
        var mineDevs = window.CommandPicker ? window.CommandPicker.configured(_cfg || {}) : [];
        var devList = [];
        _assets.library.forEach(function (a) {
          if (seenDev[a.deviceId]) return;
          seenDev[a.deviceId] = true;
          devList.push({ id: a.deviceId, name: a.deviceName, mine: mineDevs.indexOf(a.deviceId) >= 0 });
        });
        devList.sort(function (a, b) {
          if (a.mine !== b.mine) return a.mine ? -1 : 1;
          return 0;
        });
        devList.forEach(function (d) {
          lh += '<option value="' + escHtml(d.id) + '">' + escHtml(d.name) + '</option>';
        });
        libSel.innerHTML = lh;
        libSel.value = _state.libDeviceFilter || '';
      }

      var first = _state.index[0];
      if (!first) {
        _state.currentSeq = SM.createEmptySequence('Show 1');
        _state.savedName = '';
        _state.activeIndex = 0;
        _state.selectedId = null;
        _state.undoStack = [];
        _state.redoStack = [];
        updateHistoryButtons();
        setDirty(false);
        renderAll();
        return;
      }

      // If /api/sequences already includes events (legacy fallback), use it directly.
      var p = Array.isArray(first.events)
        ? Promise.resolve(SM.normalizeSequence(first))
        : fetchOneSequence(first.name).catch(function () { return SM.createEmptySequence(first.name); });

      return p.then(function (loaded) {
        _state.currentSeq = loaded;
        _state.savedName = loaded.name;
        _state.activeIndex = 0;
        _state.selectedId = loaded.events[0] ? loaded.events[0]._id : null;
        _state.undoStack = [];
        _state.redoStack = [];
        updateHistoryButtons();
        setDirty(false);
        renderAll();
      });
    });
  }

  function nameTaken(name) {
    var k = String(name).toLowerCase();
    return _state.index.some(function (e) { return e.name.toLowerCase() === k; });
  }

  // Opens an imported sequence as a new, unsaved one. Its name is asked for,
  // starting from a free one ("Leia 2" when there's a "Leia"); keeping a taken
  // name means Save replaces that sequence, so that's confirmed first.
  function openImported(seq, eventLines) {
    var taken = {};
    _state.index.forEach(function (e) { taken[e.name.toLowerCase()] = true; });
    var name0 = SM.sanitizeText(seq.name, SM.MAX_SEQ_NAME) || 'Imported';
    var initial = nameTaken(name0) ? SI.freeName(name0, taken) : name0;
    askName('Import Sequence', 'Sequence name', initial, SM.MAX_SEQ_NAME).then(function (name) {
      if (!name) return;
      var replacing = nameTaken(name);
      if (replacing && !confirm('There\u2019s already a sequence called "' + name + '". Saving will replace it. Go on?')) return;
      if (!replacing && _state.index.length >= SM.MAX_SEQUENCES) {
        showToast('Maximum ' + SM.MAX_SEQUENCES + ' sequences reached', true);
        return;
      }
      stopPlayback(true);
      seq.name = SM.sanitizeText(name, SM.MAX_SEQ_NAME);
      _state.currentSeq = seq;
      _state.savedName = '';
      _state.activeIndex = -1;
      _state.selectedId = seq.events[0] ? seq.events[0]._id : null;
      _state.undoStack = [];
      _state.redoStack = [];
      updateHistoryButtons();
      setDirty(true);
      renderAll();
      var dropped = eventLines - seq.events.length;
      if (dropped > 0) {
        showToast('Imported "' + seq.name + '", but ' + dropped + (dropped === 1 ? ' step wasn\u2019t' : ' steps weren\u2019t')
          + ' understood and ' + (dropped === 1 ? 'was' : 'were') + ' left out. Save to keep it.', true);
      } else {
        showToast('Imported "' + seq.name + '". Save to keep it.');
      }
    });
  }

  function saveCurrentSequence() {
    var seq = currentSeq();
    if (!seq) return Promise.resolve(false);
    var body = SM.serializeSequence(seq);
    var btn = $('btn-save');
    if (btn) { btn.disabled = true; btn.textContent = 'Saving…'; }
    var url = '/api/sequences/one';
    if (_state.savedName && _state.savedName !== seq.name) {
      url += '?replace=' + encodeURIComponent(_state.savedName);
    }
    return fetch(url, {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain' },
      body: body
    }).then(function (r) {
      if (btn) { btn.disabled = false; btn.textContent = 'Save'; }
      if (r.ok) {
        _state.savedName = seq.name;
        return refreshIndexOnly().then(function () {
          var idx = -1;
          for (var i = 0; i < _state.index.length; i++) {
            if (_state.index[i].name.toLowerCase() === seq.name.toLowerCase()) { idx = i; break; }
          }
          _state.activeIndex = idx >= 0 ? idx : 0;
          setDirty(false);
          renderSequenceBar();
          showToast('Saved "' + seq.name + '"');
          return true;
        });
      }
      return r.text().then(function (t) {
        showToast('Save failed: ' + (t || r.status), true);
        return false;
      });
    }).catch(function () {
      if (btn) { btn.disabled = false; btn.textContent = 'Save'; }
      showToast('Network error saving sequence', true);
      return false;
    });
  }

  // ---- Asset Insertion, Dragging, Ripple Shift ----

  function insertAssetAt(asset, targetTrack, desiredStartMs) {
    var seq = currentSeq();
    if (!seq || !asset || asset.disabled) return;
    if (seq.events.length >= SM.MAX_EVENTS) {
      showToast('Maximum ' + SM.MAX_EVENTS + ' events reached', true);
      return;
    }

    if (asset.isLoop) {
      var lSt = Math.max(0, Math.round(desiredStartMs != null ? desiredStartMs : _state.playheadMs));
      if (_state.snapEnabled && desiredStartMs != null) {
        lSt = SM.snapTime(lSt, _state.playheadMs, 50, 120, SM.collectSnapTargets(seq)).ms;
      } else {
        lSt = Math.round(lSt / 50) * 50;
      }
      var lEn = lSt + (asset.defaultSpanMs || 2000);
      var lRes = SM.addLoopRegion(seq, lSt, lEn, asset.defaultCount || 4, 'Loop ' + ((seq.loops ? seq.loops.length : 0) + 1));
      if (!lRes.ok) {
        showToast(lRes.reason, true);
        return;
      }
      pushUndo();
      _state.selectedLoopId = lRes.loop._id;
      _state.selectedId = null;
      setDirty(true);
      renderTimelineAndViews();
      return;
    }

    var proto = Object.assign({}, asset.event);
    var isAudio = SM.isAudioType(proto.type);
    var tr = isAudio ? 0 : (targetTrack >= 1 && targetTrack < seq.tracks.length ? targetTrack : 1);
    var dur = SM.visualDurationMs(proto);
    var st = Math.max(0, Math.round(desiredStartMs != null ? desiredStartMs : _state.playheadMs));

    if (_state.snapEnabled && desiredStartMs != null) {
      st = SM.snapTime(st, _state.playheadMs, 50, 120, SM.collectSnapTargets(seq)).ms;
    }

    if (isAudio) {
      var res = SM.resolveAudioStart(seq.events, st, dur, null);
      if (!res.ok) {
        showToast('No space on audio track', true);
        return;
      }
      if (res.shifted) {
        showToast('Placed at ' + SM.formatTime(res.startMs) + ' to avoid audio overlap');
      }
      st = res.startMs;
    }

    pushUndo();
    proto.track = tr;
    proto.start_ms = st;
    var ev = SM.normalizeEvent(proto, seq.tracks.length);
    seq.events.push(ev);
    SM.sortEvents(seq);
    _state.selectedId = ev._id;
    setDirty(true);
    renderTimelineAndViews();
  }

  function scrollPlayheadIntoView() {
    var scroller = $('tl-scroller');
    if (!scroller) return;
    var px = (_state.playheadMs / 1000) * _state.zoomPxPerSec;
    if (px < scroller.scrollLeft + 24 || px > scroller.scrollLeft + scroller.clientWidth - 24) {
      scroller.scrollLeft = Math.max(0, px - scroller.clientWidth * 0.5);
    }
  }

  function jumpToStart() {
    stopPlayback(true);
    var scroller = $('tl-scroller');
    if (scroller) scroller.scrollLeft = 0;
  }

  function jumpToEnd() {
    stopPlayback(false);
    var seq = currentSeq();
    _state.playheadMs = seq ? SM.timelineDurationMs(seq) : 0;
    _state.wallMs = seq ? SM.totalDurationMs(seq) : 0;
    _state.activeLoopIdx = -1;
    _state.activeLoopIter = 0;
    updateTransportUI();
    updatePlayheadVisuals();
    scrollPlayheadIntoView();
  }

  function jumpEdge(direction) {
    stopPlayback(false);
    var seq = currentSeq();
    if (!seq) return;
    _state.playheadMs = SM.jumpClipEdge(seq, _state.playheadMs, direction);
    _state.wallMs = _state.playheadMs;
    _state.activeLoopIdx = -1;
    _state.activeLoopIter = 0;
    updateTransportUI();
    updatePlayheadVisuals();
    scrollPlayheadIntoView();
  }

  function setTool(tool) {
    _state.tool = (tool === 'forward') ? 'forward' : 'select';
    highlightForwardFrom(null);
    updateTransportUI();
  }

  function highlightForwardFrom(ms) {
    var seq = currentSeq();
    var map = {};
    if (seq && ms !== null && ms !== undefined) {
      SM.forwardGroupIds(seq.events, ms).forEach(function (id) { map[id] = true; });
    }
    document.querySelectorAll('.tl-clip[data-ev-id]').forEach(function (el) {
      el.classList.toggle('forward-group', !!map[el.dataset.evId]);
    });
  }

  function deleteSelectedClip() {
    var seq = currentSeq();
    var ev = selectedEvent();
    if (!seq || !ev) return;
    pushUndo();
    seq.events = seq.events.filter(function (e) { return e._id !== ev._id; });
    _state.selectedId = seq.events[0] ? seq.events[0]._id : null;
    setDirty(true);
    renderTimelineAndViews();
  }

  // ---- Playback (Browser Preview vs. Live on Droid) ----

  function stopPlaybackAudio() {
    if (_audioEl) {
      try { _audioEl.pause(); _audioEl.currentTime = 0; } catch (e) {}
    }
    _triggeredAudioIds = {};
  }

  function stopPlayback(resetZero) {
    _state.playing = false;
    if (_playRaf) { cancelAnimationFrame(_playRaf); _playRaf = null; }
    if (_statusPoll) { clearInterval(_statusPoll); _statusPoll = null; }
    stopPlaybackAudio();
    if (_state.liveOnDroid) {
      fetch('/api/sequences/stop', { method: 'POST' }).catch(function () {});
    }
    if (resetZero) {
      _state.playheadMs = 0;
      _state.wallMs = 0;
      _state.activeLoopIdx = -1;
      _state.activeLoopIter = 0;
    }
    updateTransportUI();
    updatePlayheadVisuals();
  }

  function triggerNativeAudioCrossing(prevMs, nextMs) {
    var seq = currentSeq();
    if (!seq || _state.liveOnDroid) return;
    seq.events.forEach(function (ev) {
      if (ev.type !== 'audio_native' || !ev.ref) return;
      if (_triggeredAudioIds[ev._id]) return;
      if (ev.start_ms >= prevMs && ev.start_ms <= nextMs) {
        _triggeredAudioIds[ev._id] = true;
        if (!_audioEl) _audioEl = new Audio();
        _audioEl.src = '/api/sounds/file?ref=' + encodeURIComponent(ev.ref);
        var p = _audioEl.play();
        if (p && typeof p.catch === 'function') p.catch(function () {});
      }
    });
  }

  function startBrowserPlayback() {
    var seq = currentSeq();
    if (!seq) return;
    var total = SM.totalDurationMs(seq);
    if (total <= 0) { showToast('Sequence has no duration yet'); return; }
    var startWall = _state.playheadMs + SM.wallShiftBefore(seq.loops || [], _state.playheadMs);
    if (startWall >= total) {
      startWall = 0;
      _state.playheadMs = 0;
    }
    _state.wallMs = startWall;
    _triggeredAudioIds = {};
    // Fire audio already spanning or starting right at playheadMs on start.
    triggerNativeAudioCrossing(_state.playheadMs, _state.playheadMs);
    _state.playing = true;
    _playLastTs = performance.now();
    updateTransportUI();

    function step(now) {
      if (!_state.playing || _state.liveOnDroid) return;
      var dt = Math.max(0, now - _playLastTs);
      _playLastTs = now;
      var prevWall = _state.wallMs;
      var nextWall = prevWall + dt;
      var prevMap = SM.wallToTimeline(seq, prevWall);
      var nextMap = SM.wallToTimeline(seq, nextWall);
      if (nextMap.loopIter === 0 && prevMap.loopIndex === nextMap.loopIndex && nextMap.timelineMs >= prevMap.timelineMs) {
        triggerNativeAudioCrossing(prevMap.timelineMs, nextMap.timelineMs);
      } else if (nextMap.loopIndex < 0 && prevMap.loopIndex < 0 && nextMap.timelineMs >= prevMap.timelineMs) {
        triggerNativeAudioCrossing(prevMap.timelineMs, nextMap.timelineMs);
      }
      if (nextWall >= total) {
        _state.wallMs = total;
        _state.playheadMs = SM.timelineDurationMs(seq);
        _state.activeLoopIdx = -1;
        _state.activeLoopIter = 0;
        _state.playing = false;
        stopPlaybackAudio();
        updateTransportUI();
        updatePlayheadVisuals();
        return;
      }
      _state.wallMs = nextWall;
      _state.playheadMs = nextMap.timelineMs;
      _state.activeLoopIdx = nextMap.loopIndex;
      _state.activeLoopIter = nextMap.loopIter;
      updateTransportUI();
      updatePlayheadVisuals();
      _playRaf = requestAnimationFrame(step);
    }
    _playRaf = requestAnimationFrame(step);
  }

  function startLivePlayback() {
    var seq = currentSeq();
    if (!seq) return;
    if (!seq.events.length) { showToast('Add at least one clip first', true); return; }
    if (_state.stoppedBySafety) {
      showToast('Motors/safety stopped: ' + (_state.stopReason || 'reset E-Stop first'), true);
      return;
    }
    var txt = SM.serializeSequence(seq);
    var url = '/api/sequences/preview';
    fetch(url, {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain' },
      body: txt
    }).then(function (r) {
      if (!r.ok) {
        return r.text().then(function (t) { showToast(t || 'Failed to start live preview', true); });
      }
      _state.playing = true;
      updateTransportUI();
      _statusPoll = setInterval(pollLiveStatus, 140);
    }).catch(function () {
      showToast('Network error starting live preview', true);
    });
  }

  function pollLiveStatus() {
    fetch('/api/sequences/status', { cache: 'no-store' })
      .then(function (r) { return r.json(); })
      .then(function (st) {
        _state.stoppedBySafety = !!st.stopped;
        _state.stopReason = st.stop_reason || '';
        renderSafetyBanner();
        if (!st.running) {
          _state.playing = false;
          if (_statusPoll) { clearInterval(_statusPoll); _statusPoll = null; }
          if (st.last_stop_reason && st.last_stop_reason !== 'finished') {
            showToast('Stopped: ' + st.last_stop_reason, true);
          }
          updateTransportUI();
          updatePlayheadVisuals();
          return;
        }
        _state.wallMs = Number(st.elapsed_ms || 0);
        _state.playheadMs = Number(st.timeline_ms != null ? st.timeline_ms : st.elapsed_ms || 0);
        _state.activeLoopIdx = (st.loop_idx != null) ? Number(st.loop_idx) : -1;
        _state.activeLoopIter = Number(st.loop_iter || 0);
        updateTransportUI();
        updatePlayheadVisuals();
      }).catch(function () {});
  }

  function togglePlayPause() {
    if (_state.playing) {
      stopPlayback(false);
    } else if (_state.liveOnDroid) {
      startLivePlayback();
    } else {
      startBrowserPlayback();
    }
  }

  // ---- Rendering ----

  function renderAll() {
    renderSafetyBanner();
    renderBridgeBanner();
    renderSequenceBar();
    renderBin();
    renderTimelineAndViews();
    updateTransportUI();
  }

  function renderSafetyBanner() {
    var b = $('safety-banner');
    if (!b) return;
    if (!_state.stoppedBySafety) {
      b.hidden = true;
      return;
    }
    b.hidden = false;
    b.textContent = 'Hardware Safety Active: ' + (_state.stopReason || 'Motors locked') + ' (Live hardware preview paused)';
  }

  // What stands in the way of this sequence's bridge steps right now: a
  // missing or shared label, or CAN off (#bridge plan item 6).
  function renderBridgeBanner() {
    var b = $('bridge-banner');
    if (!b) return;
    var problems = SM.sequenceBridgeProblems(currentSeq(), _network);
    b.hidden = !problems.length;
    b.textContent = problems.length ? 'Bridge steps: ' + problems.join('. ') + '.' : '';
  }

  function renderSequenceBar() {
    var sel = $('seq-select');
    if (!sel) return;
    var cur = currentSeq();
    var h = '';
    var foundCur = false;
    _state.index.forEach(function (s, idx) {
      var isActive = (idx === _state.activeIndex && cur && s.name.toLowerCase() === (_state.savedName || cur.name).toLowerCase());
      var displayName = isActive && cur ? cur.name : s.name;
      var durMs = isActive && cur ? SM.totalDurationMs(cur) : (s.duration_ms || 0);
      if (isActive) foundCur = true;
      h += '<option value="' + idx + '"' + (isActive ? ' selected' : '') + '>' +
        escHtml(displayName) + ' (' + SM.formatTime(durMs) + ')</option>';
    });
    if (cur && !foundCur) {
      h += '<option value="__unsaved__" selected>' + escHtml(cur.name) + ' (' + SM.formatTime(SM.totalDurationMs(cur)) + ' · new)</option>';
    }
    sel.innerHTML = h;
    $('btn-seq-del').disabled = !_state.savedName && _state.index.length === 0;

    if ($('opt-home-on-stop')) {
      $('opt-home-on-stop').setAttribute('aria-pressed', (cur && cur.home_on_stop) ? 'true' : 'false');
    }
    if ($('opt-relax-on-end')) {
      $('opt-relax-on-end').setAttribute('aria-pressed', (cur && cur.relax_on_end) ? 'true' : 'false');
    }
    setDirty(_state.dirty);
  }

  function renderBin() {
    var res = SM.filterBinAssets(_assets, {
      activeCategory: _state.binCategory,
      query: _state.binFilter,
      libDeviceFilter: _state.libDeviceFilter,
      searchTabLocked: _state.binSearchTabLocked
    });

    document.querySelectorAll('.bin-tab').forEach(function (btn) {
      var cat = btn.dataset.cat;
      var baseLbl = btn.dataset.baseLabel || btn.textContent;
      if (!btn.dataset.baseLabel) btn.dataset.baseLabel = baseLbl;
      var isActive = res.crossCategory ? false : (cat === _state.binCategory);
      btn.classList.toggle('active', isActive);
      btn.classList.toggle('no-matches', res.searching && (res.counts[cat] || 0) === 0);
      if (res.searching) {
        btn.innerHTML = escHtml(baseLbl) + '<span class="bin-tab-cnt">' + (res.counts[cat] || 0) + '</span>';
      } else {
        btn.textContent = baseLbl;
      }
    });

    var clrBtn = $('bin-filter-clear');
    if (clrBtn) clrBtn.hidden = !(_state.binFilter && _state.binFilter.length > 0);

    var statusEl = $('bin-search-status');
    var binHint = $('bin-hint');
    if (statusEl) {
      if (res.searching) {
        statusEl.hidden = false;
        var matchWord = res.totalMatches === 1 ? 'match' : 'matches';
        var stHtml = '<span>' + res.totalMatches + ' ' + matchWord + '</span>';
        if (!res.crossCategory) {
          stHtml += '<button type="button" class="bin-scope-btn" id="bin-scope-all">All</button>';
        }
        statusEl.innerHTML = stHtml;
        var scopeAll = $('bin-scope-all');
        if (scopeAll) {
          scopeAll.onclick = function () {
            _state.binSearchTabLocked = false;
            renderBin();
          };
        }
      } else {
        statusEl.hidden = true;
        statusEl.innerHTML = '';
      }
    }

    var timingHelp = $('bin-timing-help');
    if (timingHelp) timingHelp.hidden = res.crossCategory || (_state.binCategory !== 'timing');
    var libSel = $('bin-lib-device');
    if (libSel) {
      libSel.hidden = res.crossCategory || (_state.binCategory !== 'library') || !_assets.library.length;
    }
    if (binHint) {
      binHint.hidden = res.searching;
      binHint.textContent = _state.binCategory === 'timing'
        ? 'Drag onto timeline ruler/lanes or click to insert at playhead'
        : 'Drag onto timeline or click to insert at playhead';
    }

    var grid = $('bin-grid');
    if (!res.items.length) {
      if (!res.searching && _state.binCategory === 'library' && !_assets.library.length) {
        grid.innerHTML = '<div class="bin-empty">All library devices are disabled. Enable devices in <a href="/config/library">Library</a>.</div>';
      } else if (res.searching) {
        grid.innerHTML = '<div class="bin-empty">No assets match “' + escHtml(_state.binFilter.trim()) + '”.</div>';
      } else {
        grid.innerHTML = '<div class="bin-empty">No matching items in this category.</div>';
      }
      return;
    }

    var h = '';
    res.groups.forEach(function (grp) {
      if (res.crossCategory) {
        h += '<div class="bin-group-hdr"><span>' + escHtml(grp.label) + '</span><span>' + grp.items.length + '</span></div>';
      }
      grp.items.forEach(function (a) {
        var title = a.disabled ? (a.disabledReason || 'Unavailable') : ('Drag onto timeline or click to insert ' + a.label);
        h += '<button type="button" class="asset-chip" draggable="' + (!a.disabled) + '" data-asset-id="' + escHtml(a.id) + '" title="' + escHtml(title) + '"' + (a.disabled ? ' disabled' : '') + '>' +
          '<span class="asset-chip-main"><span class="asset-grip">&#8942;&#8942;</span><span class="asset-lbl">' + escHtml(a.label) + '</span></span>' +
          '<span class="asset-badge">' + escHtml(a.badge) + '</span>' +
          '</button>';
      });
    });
    grid.innerHTML = h;

    grid.querySelectorAll('.asset-chip').forEach(function (btn) {
      var asset = findAssetById(btn.dataset.assetId);
      if (!asset || asset.disabled) return;
      btn.addEventListener('click', function () {
        insertAssetAt(asset, null, null);
      });
      btn.addEventListener('dragstart', function (e) {
        _dragAsset = asset;
        if (e.dataTransfer) {
          e.dataTransfer.effectAllowed = 'copy';
          e.dataTransfer.setData('text/plain', asset.id);
        }
      });
      btn.addEventListener('dragend', function () {
        _dragAsset = null;
        clearDropTargets();
      });
    });
  }

  function findAssetById(id) {
    var list = _assets[_state.binCategory] || [];
    for (var i = 0; i < list.length; i++) {
      if (list[i].id === id) return list[i];
    }
    var cats = Object.keys(_assets);
    for (var c = 0; c < cats.length; c++) {
      var arr = _assets[cats[c]];
      for (var j = 0; j < arr.length; j++) {
        if (arr[j].id === id) return arr[j];
      }
    }
    return null;
  }

  function clearDropTargets() {
    document.querySelectorAll('.tl-lane.drop-target, .tl-ruler.drop-target').forEach(function (el) {
      el.classList.remove('drop-target');
    });
    var snap = $('tl-snap-line');
    if (snap) snap.hidden = true;
  }

  function showSnapLine(snapLineMs) {
    var sl = $('tl-snap-line');
    if (!sl) return;
    if (snapLineMs === null || snapLineMs === undefined) {
      sl.hidden = true;
    } else {
      sl.style.left = ((snapLineMs / 1000) * _state.zoomPxPerSec) + 'px';
      sl.hidden = false;
    }
  }

  function updateTransportUI() {
    var seq = currentSeq();
    var total = seq ? SM.totalDurationMs(seq) : 0;
    var dispMs = _state.playing ? _state.wallMs : _state.playheadMs;
    var tcText = SM.formatTime(dispMs) + ' / ' + SM.formatTime(total);
    if (_state.playing && _state.activeLoopIdx >= 0 && seq && seq.loops && seq.loops[_state.activeLoopIdx]) {
      var actLoop = seq.loops[_state.activeLoopIdx];
      tcText += ' · Loop ' + (_state.activeLoopIter + 1) + '/' + actLoop.count;
    }
    $('timecode').textContent = tcText;
    var playBtn = $('btn-play');
    if (playBtn) {
      playBtn.innerHTML = _state.playing ? ICON_PAUSE : ICON_PLAY;
      playBtn.setAttribute('aria-label', _state.playing ? 'Pause' : 'Play');
    }
    var card = $('timeline-card');
    if (card) card.dataset.tool = _state.tool;
    var ts = $('tool-select'), tf = $('tool-forward');
    if (ts) {
      ts.classList.toggle('active', _state.tool === 'select');
      ts.setAttribute('aria-checked', _state.tool === 'select' ? 'true' : 'false');
    }
    if (tf) {
      tf.classList.toggle('active', _state.tool === 'forward');
      tf.setAttribute('aria-checked', _state.tool === 'forward' ? 'true' : 'false');
    }
    var liveSw = $('live-toggle');
    if (liveSw) {
      liveSw.classList.toggle('on', _state.liveOnDroid);
      liveSw.setAttribute('aria-checked', _state.liveOnDroid ? 'true' : 'false');
      $('live-label').textContent = _state.liveOnDroid ? 'Live on Droid: ON' : 'Live on Droid: OFF';
    }
    $('zoom-range').value = String(_state.zoomPxPerSec);
    $('zoom-val').textContent = _state.zoomPxPerSec + 'px/s';
  }

  function updatePlayheadVisuals() {
    var px = (_state.playheadMs / 1000) * _state.zoomPxPerSec;
    var ph = $('tl-playhead');
    if (ph) ph.style.left = px + 'px';

    var seq = currentSeq();
    if (!seq) return;
    var activeMap = {};
    seq.events.forEach(function (ev) {
      var dur = Math.max(100, SM.visualDurationMs(ev));
      if (_state.playheadMs >= ev.start_ms && _state.playheadMs <= ev.start_ms + dur) {
        activeMap[ev._id] = true;
      }
    });
    document.querySelectorAll('.tl-clip[data-ev-id]').forEach(function (el) {
      el.classList.toggle('playing-now', !!activeMap[el.dataset.evId]);
    });
    document.querySelectorAll('.cue-card[data-ev-id]').forEach(function (el) {
      el.classList.toggle('playing-now', !!activeMap[el.dataset.evId]);
    });
    document.querySelectorAll('.tl-loop-bar[data-loop-idx]').forEach(function (el) {
      var li = parseInt(el.dataset.loopIdx, 10);
      el.classList.toggle('active-loop', _state.playing && li === _state.activeLoopIdx);
    });
  }

  function renderTimelineAndViews() {
    renderTimeline();
    renderInspector();
    renderCueSheet();
    renderSequenceBar();
    updateTransportUI();
    updatePlayheadVisuals();
  }

  function clipClass(type) {
    if (SM.isAudioType(type)) return 'clip-audio';
    if (type === 'servo' || type === 'servo_op' || type === 'servo_group') return 'clip-servo';
    if (type === 'axis') return 'clip-axis';
    if (type === 'light') return 'clip-light';
    if (type === 'dome') return 'clip-dome';
    if (type === 'capi') return 'clip-capi';
    return 'clip-serial';
  }

  function renderTimeline() {
    var seq = currentSeq();
    if (!seq) return;

    $('track-count').textContent = seq.tracks.length + '/' + SM.MAX_TRACKS;
    $('btn-add-track').disabled = seq.tracks.length >= SM.MAX_TRACKS;

    // Left track headers
    var hh = '';
    seq.tracks.forEach(function (t) {
      var isAudio = t.kind === 'audio';
      hh += '<div class="tl-track-hdr">' +
        '<div class="tl-track-meta">' +
          '<div class="tl-track-name" title="' + escHtml(t.name) + '">' + escHtml(t.name) + '</div>' +
          '<div class="tl-track-kind ' + (isAudio ? 'audio' : '') + '">' + (isAudio ? 'Audio (1 track)' : 'Animation') + '</div>' +
        '</div>' +
        '<div class="tl-track-btns">' +
          (!isAudio ? '<button type="button" class="tl-mini-btn" data-ren-track="' + t.index + '" title="Rename track">&#9998;</button>' : '') +
          (!isAudio && seq.tracks.length > 2 ? '<button type="button" class="tl-mini-btn del" data-del-track="' + t.index + '" title="Remove track">&times;</button>' : '') +
        '</div>' +
      '</div>';
    });
    var hdrList = $('tl-header-list');
    hdrList.innerHTML = hh;

    hdrList.querySelectorAll('[data-ren-track]').forEach(function (btn) {
      btn.onclick = function () {
        var idx = parseInt(btn.dataset.renTrack, 10);
        var tr = seq.tracks[idx];
        askName('Rename Track', 'Track name', tr ? tr.name : '', SM.MAX_TRACK_NAME).then(function (val) {
          if (!val) return;
          pushUndo();
          var res = SM.renameTrack(seq, idx, val);
          if (!res.ok) showToast(res.reason, true);
          else { setDirty(true); renderTimelineAndViews(); }
        });
      };
    });
    hdrList.querySelectorAll('[data-del-track]').forEach(function (btn) {
      btn.onclick = function () {
        var idx = parseInt(btn.dataset.delTrack, 10);
        pushUndo();
        var res = SM.removeAnimationTrack(seq, idx);
        if (!res.ok) showToast(res.reason, true);
        else { setDirty(true); renderTimelineAndViews(); }
      };
    });

    // Canvas width = max(duration + 4s, scroller width)
    var durMs = Math.max(8000, SM.timelineDurationMs(seq) + 4000, _state.playheadMs + 2000);
    var pxPerSec = _state.zoomPxPerSec;
    var canvasPx = Math.max(700, Math.ceil((durMs / 1000) * pxPerSec));
    $('tl-canvas').style.width = canvasPx + 'px';

    // Ruler ticks + loop region bars
    var stepSec = pxPerSec >= 120 ? 0.5 : (pxPerSec >= 60 ? 1 : 2);
    var majorEvery = stepSec < 1 ? 2 : 1;
    var totalTicks = Math.floor((canvasPx / pxPerSec) / stepSec);
    var rh = '';
    for (var ti = 0; ti <= totalTicks; ti++) {
      var sec = ti * stepSec;
      var left = sec * pxPerSec;
      var major = (ti % majorEvery === 0);
      rh += '<div class="tl-tick' + (major ? ' major' : '') + '" style="left:' + left + 'px">';
      if (major) rh += '<span class="tl-tick-lbl">' + sec.toFixed(stepSec < 1 ? 1 : 0) + 's</span>';
      rh += '</div>';
    }
    (seq.loops || []).forEach(function (lp, li) {
      var lLeft = (lp.start_ms / 1000) * pxPerSec;
      var lW = Math.max(24, ((lp.end_ms - lp.start_ms) / 1000) * pxPerSec);
      var lSel = lp._id === _state.selectedLoopId ? ' selected' : '';
      var lAct = (_state.playing && li === _state.activeLoopIdx) ? ' active-loop' : '';
      rh += '<div class="tl-loop-bar' + lSel + lAct + '" data-loop-id="' + escHtml(lp._id) + '" data-loop-idx="' + li + '" style="left:' + lLeft + 'px;width:' + lW + 'px" title="' + escHtml(lp.label + ' (' + lp.count + 'x)') + '">' +
        '<div class="tl-loop-handle left" data-loop-resize="left" data-loop-id="' + escHtml(lp._id) + '"></div>' +
        '<span class="tl-loop-lbl">' + escHtml(lp.label) + ' \u00d7' + lp.count + '</span>' +
        '<div class="tl-loop-handle right" data-loop-resize="right" data-loop-id="' + escHtml(lp._id) + '"></div>' +
      '</div>';
    });
    var rulerEl = $('tl-ruler');
    rulerEl.innerHTML = rh;

    // Lanes, loop shaded bands, and clips
    var lh = '';
    (seq.loops || []).forEach(function (lp) {
      var bLeft = (lp.start_ms / 1000) * pxPerSec;
      var bW = Math.max(24, ((lp.end_ms - lp.start_ms) / 1000) * pxPerSec);
      var bSel = lp._id === _state.selectedLoopId ? ' selected' : '';
      lh += '<div class="tl-loop-band' + bSel + '" data-loop-id="' + escHtml(lp._id) + '" style="left:' + bLeft + 'px;width:' + bW + 'px"></div>';
    });
    seq.tracks.forEach(function (t) {
      lh += '<div class="tl-lane' + (t.kind === 'audio' ? ' audio-lane' : '') + '" data-track-idx="' + t.index + '">';
      seq.events.forEach(function (ev) {
        if (ev.track !== t.index) return;
        var left = (ev.start_ms / 1000) * pxPerSec;
        var dur = Math.max(200, SM.visualDurationMs(ev));
        var width = Math.max(26, (dur / 1000) * pxPerSec);
        var sel = ev._id === _state.selectedId ? ' selected' : '';
        var badge = '';
        if (ev.type === 'servo_group' && ev.rand_mode && ev.rand_mode !== 'none') {
          badge = '<span class="clip-rand-badge">' + (ev.rand_mode === 'flutter' ? 'Flutter' : 'Rand') + '</span>';
        }
        var warn = ev.type === 'bridge' ? SM.bridgeProblem(ev.bridge, _network) : '';
        lh += '<div class="tl-clip ' + clipClass(ev.type) + sel + (warn ? ' clip-warn' : '') + '" data-ev-id="' + escHtml(ev._id) + '"' +
          (warn ? ' title="' + escHtml(warn) + '"' : '') + ' style="left:' + left + 'px;width:' + width + 'px">' +
          '<div class="clip-title">' + badge + escHtml(ev.label) + '</div>' +
          '<div class="clip-sub">' + escHtml(SM.clipSummary(ev)) + '</div>' +
          ((ev.type === 'servo' || ev.type === 'servo_group') ? '<div class="clip-resize" data-resize-id="' + escHtml(ev._id) + '" title="Drag to adjust duration"></div>' : '') +
        '</div>';
      });
      lh += '</div>';
    });
    var lanesEl = $('tl-lanes');
    lanesEl.innerHTML = lh;

    wireLaneDrops(lanesEl, seq);
    wireClipInteractions(lanesEl, seq);
    wireLoopInteractions(rulerEl, seq);
  }

  function wireLoopInteractions(rulerEl, seq) {
    rulerEl.querySelectorAll('.tl-loop-bar').forEach(function (bar) {
      var lid = bar.dataset.loopId;
      bar.addEventListener('pointerdown', function (e) {
        e.stopPropagation();
        _state.selectedLoopId = lid;
        _state.selectedId = null;
        var lp = selectedLoop();
        document.querySelectorAll('.tl-clip.selected').forEach(function (c) { c.classList.remove('selected'); });
        document.querySelectorAll('.tl-loop-bar, .tl-loop-band').forEach(function (c) {
          c.classList.toggle('selected', c.dataset.loopId === lid);
        });
        renderInspector();
        if (!lp) return;

        var side = e.target && e.target.dataset ? e.target.dataset.loopResize : '';
        e.preventDefault();
        var startX = e.clientX;
        var origStart = lp.start_ms;
        var origEnd = lp.end_ms;
        var span = origEnd - origStart;
        var targets = SM.collectSnapTargets(seq, { excludeLoopId: lp._id });
        var moved = false;
        var bandEl = document.querySelector('.tl-loop-band[data-loop-id="' + lp._id + '"]');
        if (!side) bar.classList.add('dragging');

        function onMove(mv) {
          var dx = mv.clientX - startX;
          if (!moved && Math.abs(dx) < 3) return;
          if (!moved) { pushUndo(); moved = true; }
          var rawDeltaMs = (dx / _state.zoomPxPerSec) * 1000;
          var candSt = origStart, candEn = origEnd;
          var guideMs = null;

          if (side === 'left') {
            var rawLeft = Math.max(0, Math.min(origEnd - SM.MIN_LOOP_SPAN_MS, origStart + rawDeltaMs));
            if (_state.snapEnabled) {
              var snL = SM.snapTime(rawLeft, _state.playheadMs, 50, 120, targets);
              candSt = Math.min(origEnd - SM.MIN_LOOP_SPAN_MS, snL.ms);
              guideMs = snL.snapLineMs;
            } else {
              candSt = Math.round(rawLeft / 50) * 50;
            }
          } else if (side === 'right') {
            var rawRight = Math.max(origStart + SM.MIN_LOOP_SPAN_MS, origEnd + rawDeltaMs);
            if (_state.snapEnabled) {
              var snR = SM.snapTime(rawRight, _state.playheadMs, 50, 120, targets);
              candEn = Math.max(origStart + SM.MIN_LOOP_SPAN_MS, snR.ms);
              guideMs = snR.snapLineMs;
            } else {
              candEn = Math.round(rawRight / 50) * 50;
            }
          } else {
            var rawSt = Math.max(0, origStart + rawDeltaMs);
            if (_state.snapEnabled) {
              var snStart = SM.snapTime(rawSt, _state.playheadMs, 50, 120, targets);
              var snEnd = SM.snapTime(rawSt + span, _state.playheadMs, 50, 120, targets);
              var dSt = snStart.snapLineMs !== null ? Math.abs(rawSt - snStart.snapLineMs) : Infinity;
              var dEn = snEnd.snapLineMs !== null ? Math.abs((rawSt + span) - snEnd.snapLineMs) : Infinity;
              if (dSt <= dEn && dSt < Infinity) {
                candSt = snStart.ms;
                guideMs = snStart.snapLineMs;
              } else if (dEn < Infinity) {
                candSt = Math.max(0, snEnd.ms - span);
                guideMs = snEnd.snapLineMs;
              } else {
                candSt = Math.max(0, Math.round(rawSt / 50) * 50);
              }
            } else {
              candSt = Math.max(0, Math.round(rawSt / 50) * 50);
            }
            candEn = candSt + span;
          }

          showSnapLine(guideMs);
          if (!SM.hasLoopOverlap(seq.loops, candSt, candEn, lp._id)) {
            lp.start_ms = candSt;
            lp.end_ms = candEn;
            var leftPx = (candSt / 1000) * _state.zoomPxPerSec;
            var widthPx = Math.max(24, ((candEn - candSt) / 1000) * _state.zoomPxPerSec);
            bar.style.left = leftPx + 'px';
            bar.style.width = widthPx + 'px';
            if (bandEl) {
              bandEl.style.left = leftPx + 'px';
              bandEl.style.width = widthPx + 'px';
            }
            renderInspector();
          }
        }
        function onUp() {
          window.removeEventListener('pointermove', onMove);
          window.removeEventListener('pointerup', onUp);
          bar.classList.remove('dragging');
          showSnapLine(null);
          if (moved) {
            seq.loops.sort(function (a, b) { return a.start_ms - b.start_ms; });
            setDirty(true);
            renderTimelineAndViews();
          }
        }
        window.addEventListener('pointermove', onMove);
        window.addEventListener('pointerup', onUp);
      });
    });
  }

  function wireLaneDrops(lanesEl, seq) {
    lanesEl.querySelectorAll('.tl-lane').forEach(function (lane) {
      var trackIdx = parseInt(lane.dataset.trackIdx, 10);
      lane.addEventListener('dragover', function (e) {
        if (!_dragAsset) return;
        if (_dragAsset.isLoop) {
          e.preventDefault();
          var rEl = $('tl-ruler');
          if (rEl) rEl.classList.add('drop-target');
          var rRect = $('tl-canvas').getBoundingClientRect();
          var rMs = Math.max(0, ((e.clientX - rRect.left) / _state.zoomPxPerSec) * 1000);
          if (_state.snapEnabled) {
            var rSn = SM.snapTime(rMs, _state.playheadMs, 50, 120, SM.collectSnapTargets(seq));
            showSnapLine(rSn.snapLineMs);
          } else {
            showSnapLine(null);
          }
          return;
        }
        var isAudio = SM.isAudioType(_dragAsset.event.type);
        if ((isAudio && trackIdx !== 0) || (!isAudio && trackIdx === 0)) return;
        e.preventDefault();
        lane.classList.add('drop-target');
        var rect = $('tl-canvas').getBoundingClientRect();
        var rawMs = Math.max(0, ((e.clientX - rect.left) / _state.zoomPxPerSec) * 1000);
        if (_state.snapEnabled) {
          var sn = SM.snapTime(rawMs, _state.playheadMs, 50, 120, SM.collectSnapTargets(seq));
          showSnapLine(sn.snapLineMs);
        } else {
          showSnapLine(null);
        }
      });
      lane.addEventListener('dragleave', function () {
        lane.classList.remove('drop-target');
      });
      lane.addEventListener('drop', function (e) {
        e.preventDefault();
        clearDropTargets();
        if (!_dragAsset) return;
        var rect = $('tl-canvas').getBoundingClientRect();
        var dropMs = Math.max(0, ((e.clientX - rect.left) / _state.zoomPxPerSec) * 1000);
        if (_dragAsset.isLoop) {
          insertAssetAt(_dragAsset, null, dropMs);
          _dragAsset = null;
          return;
        }
        var isAudio = SM.isAudioType(_dragAsset.event.type);
        if ((isAudio && trackIdx !== 0) || (!isAudio && trackIdx === 0)) {
          showToast(isAudio ? 'Audio clips stay on the Audio track' : 'Drop animations onto an Animation track', true);
          return;
        }
        insertAssetAt(_dragAsset, trackIdx, dropMs);
        _dragAsset = null;
      });
    });
  }

  function startForwardDrag(anchorMs, startX, seq, lanesEl) {
    var origEvents = seq.events.map(function (item) { return Object.assign({}, item); });
    var groupIds = SM.forwardGroupIds(origEvents, anchorMs);
    if (!groupIds.length) return;
    highlightForwardFrom(anchorMs);

    var snapTargets = SM.collectSnapTargets(seq);
    var moved = false;
    var lastResult = null;
    var pill = $('tl-drag-delta');

    function onMove(mv) {
      var dx = mv.clientX - startX;
      if (!moved && Math.abs(dx) < 3) return;
      if (!moved) { pushUndo(); moved = true; }

      var rawDelta = Math.round((dx / _state.zoomPxPerSec) * 1000);
      var snappedDelta = Math.round(rawDelta / 50) * 50;
      if (_state.snapEnabled) {
        var sn = SM.snapTime(Math.max(0, anchorMs + rawDelta), _state.playheadMs, 50, 120, snapTargets);
        if (sn.snapLineMs !== null) snappedDelta = sn.ms - anchorMs;
        showSnapLine(sn.snapLineMs);
      }

      lastResult = SM.rippleShift(origEvents, anchorMs, snappedDelta);
      var byId = {};
      lastResult.events.forEach(function (ev) { byId[ev._id] = ev; });
      lanesEl.querySelectorAll('.tl-clip[data-ev-id]').forEach(function (clipEl) {
        var updated = byId[clipEl.dataset.evId];
        if (updated) clipEl.style.left = ((updated.start_ms / 1000) * _state.zoomPxPerSec) + 'px';
      });
      if (pill) {
        var dSec = lastResult.appliedDeltaMs / 1000;
        pill.textContent = (dSec >= 0 ? '+' : '') + dSec.toFixed(2) + 's';
        pill.style.left = (Math.max(0, anchorMs + lastResult.appliedDeltaMs) / 1000 * _state.zoomPxPerSec) + 'px';
        pill.hidden = false;
      }
    }

    function onUp() {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
      $('tl-snap-line').hidden = true;
      if (pill) pill.hidden = true;
      highlightForwardFrom(null);
      if (moved && lastResult) {
        seq.events = lastResult.events;
        if (seq.loops && seq.loops.length) {
          seq.loops = SM.rippleShiftLoops(seq.loops, anchorMs, lastResult.appliedDeltaMs);
        }
        setDirty(true);
        renderTimelineAndViews();
        if (lastResult.clamped) {
          showToast('Clamped at ' + (lastResult.appliedDeltaMs / 1000).toFixed(2) + 's to keep audio/start clean');
        }
      }
    }

    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  }

  function wireClipInteractions(lanesEl, seq) {
    lanesEl.onpointerdown = function (e) {
      if (_state.tool !== 'forward') return;
      if (e.target && e.target.closest && e.target.closest('.tl-clip')) return;
      var rect = $('tl-canvas').getBoundingClientRect();
      var clickMs = Math.max(0, Math.round(((e.clientX - rect.left) / _state.zoomPxPerSec) * 1000));
      startForwardDrag(clickMs, e.clientX, seq, lanesEl);
    };

    lanesEl.querySelectorAll('.tl-clip').forEach(function (el) {
      var id = el.dataset.evId;
      el.addEventListener('mouseenter', function () {
        if (_state.tool !== 'forward') return;
        for (var i = 0; i < seq.events.length; i++) {
          if (seq.events[i]._id === id) { highlightForwardFrom(seq.events[i].start_ms); break; }
        }
      });
      el.addEventListener('mouseleave', function () {
        if (_state.tool === 'forward') highlightForwardFrom(null);
      });
      el.addEventListener('pointerdown', function (e) {
        e.stopPropagation();
        _state.selectedId = id;
        _state.selectedLoopId = null;
        renderInspector();
        document.querySelectorAll('.tl-clip').forEach(function (c) {
          c.classList.toggle('selected', c.dataset.evId === id);
        });
        document.querySelectorAll('.tl-loop-bar, .tl-loop-band').forEach(function (c) {
          c.classList.remove('selected');
        });

        var ev = selectedEvent();
        if (!ev) return;

        var isResize = e.target && e.target.dataset && e.target.dataset.resizeId === id;
        if (_state.tool === 'forward' && !isResize) {
          startForwardDrag(ev.start_ms, e.clientX, seq, lanesEl);
          return;
        }

        var startX = e.clientX;
        var startY = e.clientY;
        var origStartMs = ev.start_ms;
        var origDurMs = ev.duration_ms;
        var origTrack = ev.track;
        var snapTargets = SM.collectSnapTargets(seq, { excludeEventId: ev._id });
        var moved = false;
        var isAudio = SM.isAudioEvent(ev);

        function onMove(mv) {
          var dx = mv.clientX - startX;
          var dy = mv.clientY - startY;
          if (!moved && Math.abs(dx) < 3 && Math.abs(dy) < 3) return;
          if (!moved) { pushUndo(); moved = true; }

          if (isResize) {
            var rawEnd = ev.start_ms + Math.max(SM.DEFAULT_MIN_CLIP_MS, origDurMs + (dx / _state.zoomPxPerSec) * 1000);
            if (_state.snapEnabled) {
              var snEnd = SM.snapTime(rawEnd, _state.playheadMs, 50, 120, snapTargets);
              ev.duration_ms = Math.max(SM.DEFAULT_MIN_CLIP_MS, snEnd.ms - ev.start_ms);
              showSnapLine(snEnd.snapLineMs);
            } else {
              ev.duration_ms = Math.max(SM.DEFAULT_MIN_CLIP_MS, Math.round((rawEnd - ev.start_ms) / 50) * 50);
              showSnapLine(null);
            }
            el.style.width = Math.max(26, (ev.duration_ms / 1000) * _state.zoomPxPerSec) + 'px';
            renderInspector();
            return;
          }

          var rawStart = Math.max(0, Math.round(origStartMs + (dx / _state.zoomPxPerSec) * 1000));
          if (_state.snapEnabled) {
            var sn = SM.snapTime(rawStart, _state.playheadMs, 50, 120, snapTargets);
            rawStart = sn.ms;
            showSnapLine(sn.snapLineMs);
          } else {
            showSnapLine(null);
          }

          if (isAudio) {
            var res = SM.resolveAudioStart(seq.events, rawStart, SM.audioSpanMs(ev), ev._id);
            if (res.ok) ev.start_ms = res.startMs;
          } else {
            ev.start_ms = rawStart;
            var laneOffset = Math.round(dy / 54);
            var targetTr = Math.max(1, Math.min(seq.tracks.length - 1, origTrack + laneOffset));
            if (targetTr !== ev.track) {
              ev.track = targetTr;
              var targetLane = lanesEl.querySelector('.tl-lane[data-track-idx="' + targetTr + '"]');
              if (targetLane && el.parentNode !== targetLane) targetLane.appendChild(el);
            }
          }
          el.style.left = ((ev.start_ms / 1000) * _state.zoomPxPerSec) + 'px';
        }

        function onUp() {
          window.removeEventListener('pointermove', onMove);
          window.removeEventListener('pointerup', onUp);
          $('tl-snap-line').hidden = true;
          if (moved) {
            SM.sortEvents(seq);
            setDirty(true);
            renderTimelineAndViews();
          }
        }
        window.addEventListener('pointermove', onMove);
        window.addEventListener('pointerup', onUp);
      });
    });
  }

  // ---- Clip Inspector ----

  function renderLoopInspector(box, seq, lp) {
    var spanMs = lp.end_ms - lp.start_ms;
    var totalMs = spanMs * lp.count;
    box.innerHTML = '<div class="insp-hdr">' +
      '<div class="insp-title-row">' +
        '<span class="kind-pill clip-dome">loop region</span>' +
        '<strong>' + escHtml(lp.label) + ' \u00d7' + lp.count + '</strong>' +
      '</div>' +
      '<div class="seq-bar-right">' +
        '<button type="button" class="sb-btn danger" id="lp-del">Delete Loop</button>' +
      '</div>' +
    '</div>' +
    '<div class="insp-grid">' +
      '<div class="field"><label for="lp-lbl">Label</label><input id="lp-lbl" class="sb-input" maxlength="' + SM.MAX_LABEL + '" value="' + escHtml(lp.label) + '"></div>' +
      '<div class="field"><label for="lp-st">Start (sec)</label><input id="lp-st" type="number" class="sb-input" min="0" step="0.05" value="' + (lp.start_ms / 1000).toFixed(2) + '"></div>' +
      '<div class="field"><label for="lp-en">End (sec)</label><input id="lp-en" type="number" class="sb-input" min="0.1" step="0.05" value="' + (lp.end_ms / 1000).toFixed(2) + '"></div>' +
      '<div class="field"><label for="lp-cnt">Repeats (' + SM.MIN_LOOP_COUNT + '–' + SM.MAX_LOOP_COUNT + ')</label><input id="lp-cnt" type="number" class="sb-input" min="' + SM.MIN_LOOP_COUNT + '" max="' + SM.MAX_LOOP_COUNT + '" step="1" value="' + lp.count + '"></div>' +
      '<div class="field"><label>Total Span</label><div class="sb-input" style="opacity:.75">' + SM.formatTime(spanMs) + ' \u00d7 ' + lp.count + ' = ' + SM.formatTime(totalMs) + '</div></div>' +
    '</div>';

    $('lp-del').onclick = function () {
      pushUndo();
      SM.removeLoopRegion(seq, lp._id);
      _state.selectedLoopId = null;
      setDirty(true);
      renderTimelineAndViews();
    };
    $('lp-lbl').onchange = function () {
      pushUndo();
      lp.label = SM.sanitizeText(this.value, SM.MAX_LABEL).trim() || ('Loop x' + lp.count);
      setDirty(true);
      renderTimelineAndViews();
    };
    $('lp-st').onchange = function () {
      var ms = Math.max(0, Math.round((parseFloat(this.value) || 0) * 1000));
      if (ms + SM.MIN_LOOP_SPAN_MS > lp.end_ms || SM.hasLoopOverlap(seq.loops, ms, lp.end_ms, lp._id)) {
        showToast('Invalid or overlapping loop start', true);
        renderInspector();
        return;
      }
      pushUndo();
      lp.start_ms = ms;
      seq.loops.sort(function (a, b) { return a.start_ms - b.start_ms; });
      setDirty(true);
      renderTimelineAndViews();
    };
    $('lp-en').onchange = function () {
      var ms = Math.round((parseFloat(this.value) || 0) * 1000);
      if (ms < lp.start_ms + SM.MIN_LOOP_SPAN_MS || SM.hasLoopOverlap(seq.loops, lp.start_ms, ms, lp._id)) {
        showToast('Invalid or overlapping loop end', true);
        renderInspector();
        return;
      }
      pushUndo();
      lp.end_ms = ms;
      setDirty(true);
      renderTimelineAndViews();
    };
    $('lp-cnt').onchange = function () {
      var n = Math.max(SM.MIN_LOOP_COUNT, Math.min(SM.MAX_LOOP_COUNT, Math.round(Number(this.value) || 2)));
      pushUndo();
      lp.count = n;
      setDirty(true);
      renderTimelineAndViews();
    };
  }

  // The command form built a command for step `ev`: put it in the step and
  // its text field `inputId`, and refresh the clip and cue sheet.
  function applyPickedCommand(ev, cmdStr, inputId) {
    if (SM.isForbiddenCommand(cmdStr)) return;
    var cur = selectedEvent();
    if (!cur || cur._id !== ev._id) return;
    var clean = SM.sanitizeCommandText(cmdStr, SM.MAX_ARG);
    if (cur.cmd === clean) return;
    pushUndo();
    cur.cmd = clean;
    var inp = $(inputId);
    if (inp) inp.value = clean;
    var err = $('f-cmd-err');
    if (err) err.hidden = true;
    var clipEl = document.querySelector('.tl-clip[data-ev-id="' + cur._id + '"]');
    if (clipEl) {
      var sub = clipEl.querySelector('.clip-sub');
      if (sub) sub.textContent = SM.clipSummary(cur);
    }
    setDirty(true);
    renderCueSheet();
  }

  function renderInspector() {
    var box = $('inspector');
    var seq = currentSeq();
    var ev = selectedEvent();
    if (!box) return;
    if (!ev && seq) {
      var lp = selectedLoop();
      if (lp) {
        renderLoopInspector(box, seq, lp);
        return;
      }
    }
    if (!ev || !seq) {
      box.innerHTML = '<div class="insp-empty"><span>Select any clip or loop region on the timeline to inspect or fine-tune its timing and parameters.</span>' +
        '<button type="button" class="sb-btn" onclick="window._seqQuickAddSerial()">+ Quick Serial Step</button></div>';
      return;
    }

    var trackOpts = '';
    if (!SM.isAudioEvent(ev)) {
      seq.tracks.forEach(function (t) {
        if (t.index === 0) return;
        trackOpts += '<option value="' + t.index + '"' + (t.index === ev.track ? ' selected' : '') + '>' + escHtml(t.name) + '</option>';
      });
    }

    var h = '<div class="insp-hdr">' +
      '<div class="insp-title-row">' +
        '<span class="kind-pill ' + clipClass(ev.type) + '">' + escHtml(ev.type.replace('_', ' ')) + '</span>' +
        '<strong>' + escHtml(ev.label) + '</strong>' +
      '</div>' +
      '<div class="seq-bar-right">' +
        '<button type="button" class="sb-btn" id="insp-dup">Duplicate</button>' +
        '<button type="button" class="sb-btn danger" id="insp-del">Delete Clip</button>' +
      '</div>' +
    '</div>';

    h += '<div class="insp-grid">';
    h += '<div class="field"><label for="f-label">Label</label><input id="f-label" class="sb-input" maxlength="' + SM.MAX_LABEL + '" value="' + escHtml(ev.label) + '"></div>';
    h += '<div class="field"><label for="f-start">Start (sec)</label><input id="f-start" type="number" class="sb-input" min="0" step="0.05" value="' + (ev.start_ms / 1000).toFixed(2) + '"></div>';
    if (!SM.isAudioEvent(ev)) {
      h += '<div class="field"><label for="f-track">Track</label><select id="f-track" class="sb-select">' + trackOpts + '</select></div>';
    }

    if (ev.type === 'audio_emote' || ev.type === 'servo' || ev.type === 'servo_group' || ev.type === 'servo_op' || ev.type === 'axis' || ev.type === 'light' || ev.type === 'capi' || ev.type === 'serial' || ev.type === 'bridge' || ev.type === 'dome') {
      h += '<div class="field"><label for="f-dur">Duration (sec)</label><input id="f-dur" type="number" class="sb-input" min="0.1" max="3600" step="0.1" value="' + (SM.effectiveDurationMs(ev) / 1000).toFixed(2) + '"></div>';
    } else {
      h += '<div class="field"><label>Duration</label><div class="sb-input" style="opacity:.75">' + SM.formatTime(SM.effectiveDurationMs(ev)) + ' (WAV)</div></div>';
    }

    if (ev.type === 'servo') {
      var fromCur = ev.start_pct < 0;
      h += '<div class="field"><label>Start %</label><div class="field-inline">' +
        '<label style="font-size:11px;text-transform:none;display:inline-flex;align-items:center;gap:4px"><input type="checkbox" id="f-srv-cur"' + (fromCur ? ' checked' : '') + '> Current</label>' +
        '<input id="f-srv-sp" type="number" class="sb-input" min="0" max="100" value="' + (fromCur ? 0 : ev.start_pct) + '"' + (fromCur ? ' disabled' : '') + ' style="width:68px">' +
      '</div></div>';
      h += '<div class="field"><label for="f-srv-ep">End %</label><input id="f-srv-ep" type="number" class="sb-input" min="0" max="100" value="' + ev.end_pct + '"></div>';
      h += '<div class="field"><label for="f-srv-ease">Easing</label><select id="f-srv-ease" class="sb-select">' +
        SM.EASING_OPTIONS.map(function (ea) { return '<option value="' + ea + '"' + (ea === ev.easing ? ' selected' : '') + '>' + ea + '</option>'; }).join('') +
      '</select></div>';
    } else if (ev.type === 'servo_group') {
      var rm = ev.rand_mode || 'none';
      var gFromCur = ev.start_pct < 0;
      var gList = _state.servoGroups || [];
      var gFound = gList.some(function (g) { return g && g.name === ev.group; });
      var gOpts = '';
      if (!gFound && ev.group) {
        gOpts += '<option value="' + escHtml(ev.group) + '" selected>' + escHtml(ev.group) + ' (missing)</option>';
      }
      gList.forEach(function (g) {
        if (!g || !g.name) return;
        gOpts += '<option value="' + escHtml(g.name) + '"' + (g.name === ev.group ? ' selected' : '') + '>' + escHtml(g.name + ' (' + ((g.members || []).length) + ')') + '</option>';
      });
      h += '<div class="field"><label for="f-sg-name">Servo Group</label><select id="f-sg-name" class="sb-select">' + gOpts + '</select></div>';
      h += '<div class="field"><label for="f-sg-rmode">Randomize</label><select id="f-sg-rmode" class="sb-select">' +
        '<option value="none"' + (rm === 'none' ? ' selected' : '') + '>Off (All / Wave)</option>' +
        '<option value="subset"' + (rm === 'subset' ? ' selected' : '') + '>Random Subset</option>' +
        '<option value="flutter"' + (rm === 'flutter' ? ' selected' : '') + '>Random Flutter</option>' +
      '</select></div>';
      if (rm === 'subset') {
        h += '<div class="field"><label for="f-sg-rcnt">Pick Count (0 = all)</label><input id="f-sg-rcnt" type="number" class="sb-input" min="0" max="24" value="' + (ev.rand_count || 0) + '"></div>';
        h += '<div class="field"><label for="f-sg-rminp">Target Min %</label><input id="f-sg-rminp" type="number" class="sb-input" min="0" max="100" value="' + (ev.rand_min_pct !== undefined ? ev.rand_min_pct : 0) + '"></div>';
        h += '<div class="field"><label for="f-sg-rmaxp">Target Max %</label><input id="f-sg-rmaxp" type="number" class="sb-input" min="0" max="100" value="' + (ev.rand_max_pct !== undefined ? ev.rand_max_pct : 100) + '"></div>';
        h += '<div class="field"><label for="f-sg-stag">Stagger Min (ms)</label><input id="f-sg-stag" type="number" class="sb-input" min="0" max="5000" step="10" value="' + (ev.stagger_ms || 0) + '"></div>';
        h += '<div class="field"><label for="f-sg-rmaxst">Stagger Max (ms)</label><input id="f-sg-rmaxst" type="number" class="sb-input" min="0" max="5000" step="10" value="' + (ev.rand_stagger_max_ms || 0) + '"></div>';
        h += '<div class="field"><label for="f-sg-rspd">Slow-Drift Max (ms)</label><input id="f-sg-rspd" type="number" class="sb-input" min="0" max="60000" step="50" value="' + (ev.rand_speed_ms || 0) + '"></div>';
        h += '<div class="field"><label for="f-srv-ease">Easing</label><select id="f-srv-ease" class="sb-select">' +
          SM.EASING_OPTIONS.map(function (ea) { return '<option value="' + ea + '"' + (ea === ev.easing ? ' selected' : '') + '>' + ea + '</option>'; }).join('') +
        '</select></div>';
      } else if (rm === 'flutter') {
        h += '<div class="field"><label for="f-sg-close">Closed %</label><input id="f-sg-close" type="number" class="sb-input" min="0" max="100" value="' + (gFromCur ? 0 : ev.start_pct) + '"></div>';
        h += '<div class="field"><label for="f-sg-rminp">Open Min %</label><input id="f-sg-rminp" type="number" class="sb-input" min="0" max="100" value="' + (ev.rand_min_pct !== undefined ? ev.rand_min_pct : 50) + '"></div>';
        h += '<div class="field"><label for="f-sg-rmaxp">Open Max %</label><input id="f-sg-rmaxp" type="number" class="sb-input" min="0" max="100" value="' + (ev.rand_max_pct !== undefined ? ev.rand_max_pct : 100) + '"></div>';
        h += '<div class="field"><label for="f-sg-rspd">Pulse Speed (ms)</label><input id="f-sg-rspd" type="number" class="sb-input" min="50" max="5000" step="10" value="' + (ev.rand_speed_ms || 200) + '"></div>';
        h += '<div class="field"><label for="f-sg-stag">Stagger Min (ms)</label><input id="f-sg-stag" type="number" class="sb-input" min="0" max="5000" step="10" value="' + (ev.stagger_ms || 0) + '"></div>';
        h += '<div class="field"><label for="f-sg-rmaxst">Stagger Max (ms)</label><input id="f-sg-rmaxst" type="number" class="sb-input" min="0" max="5000" step="10" value="' + (ev.rand_stagger_max_ms || 0) + '"></div>';
        h += '<div class="field"><label for="f-srv-ease">Easing</label><select id="f-srv-ease" class="sb-select">' +
          SM.EASING_OPTIONS.map(function (ea) { return '<option value="' + ea + '"' + (ea === ev.easing ? ' selected' : '') + '>' + ea + '</option>'; }).join('') +
        '</select></div>';
        h += '<div class="field" style="grid-column:1/-1;font-size:11px;color:var(--muted)">Drag the clip edge on the timeline to set how long random pulses keep firing.</div>';
      } else {
        h += '<div class="field"><label>Start %</label><div class="field-inline">' +
          '<label style="font-size:11px;text-transform:none;display:inline-flex;align-items:center;gap:4px"><input type="checkbox" id="f-srv-cur"' + (gFromCur ? ' checked' : '') + '> Current</label>' +
          '<input id="f-srv-sp" type="number" class="sb-input" min="0" max="100" value="' + (gFromCur ? 0 : ev.start_pct) + '"' + (gFromCur ? ' disabled' : '') + ' style="width:68px">' +
        '</div></div>';
        h += '<div class="field"><label for="f-srv-ep">End %</label><input id="f-srv-ep" type="number" class="sb-input" min="0" max="100" value="' + ev.end_pct + '"></div>';
        h += '<div class="field"><label for="f-srv-ease">Easing</label><select id="f-srv-ease" class="sb-select">' +
          SM.EASING_OPTIONS.map(function (ea) { return '<option value="' + ea + '"' + (ea === ev.easing ? ' selected' : '') + '>' + ea + '</option>'; }).join('') +
        '</select></div>';
        h += '<div class="field"><label for="f-sg-stag">Wave Stagger (ms)</label><input id="f-sg-stag" type="number" class="sb-input" min="0" max="5000" step="10" value="' + (ev.stagger_ms || 0) + '"></div>';
      }
    } else if (ev.type === 'dome') {
      h += '<div class="field"><label for="f-dome-op">Dome Action</label><select id="f-dome-op" class="sb-select">' +
        SM.DOME_OPS.map(function (op) { return '<option value="' + op + '"' + (op === ev.op ? ' selected' : '') + '>' + op + '</option>'; }).join('') +
      '</select></div>';
      if (ev.op === 'goto' || ev.op === 'turn' || ev.op === 'pause') {
        var argLbl = ev.op === 'pause' ? 'Seconds (1-300)' : (ev.op === 'turn' ? 'Delta (-359..359)' : 'Angle (0-359)');
        h += '<div class="field"><label for="f-dome-arg">' + argLbl + '</label><input id="f-dome-arg" type="number" class="sb-input" value="' + ev.arg + '"></div>';
      }
    } else if (ev.type === 'servo_op') {
      h += '<div class="field"><label for="f-sop">Action</label><select id="f-sop" class="sb-select">' +
        '<option value="home"' + (ev.op !== 'relax' ? ' selected' : '') + '>Home (close all)</option>' +
        '<option value="relax"' + (ev.op === 'relax' ? ' selected' : '') + '>Relax (release torque)</option></select></div>';
      h += '<div class="field"><label for="f-sop-board">Board (* = all)</label><input id="f-sop-board" class="sb-input" maxlength="' + SM.MAX_BOARD + '" value="' + escHtml(ev.board || '*') + '"></div>';
    } else if (ev.type === 'axis') {
      var axMeta = null;
      ((_axesData && _axesData.boards) || []).forEach(function (b) {
        if (b.id !== ev.board) return;
        (b.axes || []).forEach(function (a) { if (a.index === ev.index) axMeta = a; });
      });
      var axUnit = axMeta && axMeta.unit && axMeta.unit !== 'unknown' ? (' ' + axMeta.unit) : '';
      var axRange = axMeta ? (' (' + axMeta.min + '–' + axMeta.max + axUnit + ')') : '';
      h += '<div class="field"><label for="f-ax-board">Board</label><input id="f-ax-board" class="sb-input" maxlength="' + SM.MAX_BOARD + '" value="' + escHtml(ev.board || '') + '"></div>';
      h += '<div class="field"><label for="f-ax-idx">Axis (* = all)</label><input id="f-ax-idx" class="sb-input" value="' + escHtml(ev.index === '*' ? '*' : String(ev.index)) + '"></div>';
      h += '<div class="field"><label for="f-ax-op">Axis Action</label><select id="f-ax-op" class="sb-select">' +
        '<option value="move"' + (ev.op === 'move' ? ' selected' : '') + '>Move to target</option>' +
        '<option value="rel"' + (ev.op === 'rel' ? ' selected' : '') + '>Relative move</option>' +
        '<option value="vel"' + (ev.op === 'vel' ? ' selected' : '') + '>Velocity / spin</option>' +
        '<option value="home"' + (ev.op === 'home' ? ' selected' : '') + '>Home</option>' +
        '<option value="stop"' + (ev.op === 'stop' ? ' selected' : '') + '>Stop</option></select></div>';
      if (ev.op === 'move' || ev.op === 'rel' || ev.op === 'vel') {
        var vLbl = ev.op === 'vel' ? 'Speed (-100..100)' : (ev.op === 'rel' ? ('Delta' + axUnit) : ('Target' + axRange));
        h += '<div class="field"><label for="f-ax-val">' + escHtml(vLbl) + '</label><input id="f-ax-val" type="number" class="sb-input" value="' + (ev.value || 0) + '"></div>';
      }
      if (ev.op === 'move' || ev.op === 'rel') {
        h += '<div class="field"><label for="f-ax-spd">Speed % (optional)</label><input id="f-ax-spd" type="number" class="sb-input" min="0" max="100" placeholder="default" value="' + (ev.speed != null ? ev.speed : '') + '"></div>';
      }
    } else if (ev.type === 'light') {
      var ltMeta = null;
      ((_lightsData && _lightsData.boards) || []).forEach(function (b) {
        if (b.id !== ev.board) return;
        (b.zones || []).forEach(function (z) { if (z.index === ev.index) ltMeta = z; });
      });
      h += '<div class="field"><label for="f-lt-board">Board</label><input id="f-lt-board" class="sb-input" maxlength="' + SM.MAX_BOARD + '" value="' + escHtml(ev.board || '') + '"></div>';
      h += '<div class="field"><label for="f-lt-idx">Zone (* = all)</label><input id="f-lt-idx" class="sb-input" value="' + escHtml(ev.index === '*' ? '*' : String(ev.index)) + '"></div>';
      h += '<div class="field"><label for="f-lt-op">Light Action</label><select id="f-lt-op" class="sb-select">' +
        '<option value="power"' + (ev.op === 'power' ? ' selected' : '') + '>Power (on/off)</option>' +
        '<option value="bright"' + (ev.op === 'bright' ? ' selected' : '') + '>Brightness (0–100%)</option>' +
        '<option value="color"' + (ev.op === 'color' ? ' selected' : '') + '>RGB Color</option>' +
        '<option value="mode"' + (ev.op === 'mode' ? ' selected' : '') + '>Mode</option></select></div>';
      if (ev.op === 'power') {
        h += '<div class="field"><label for="f-lt-val">State</label><select id="f-lt-val" class="sb-select">' +
          '<option value="1"' + (Number(ev.value) ? ' selected' : '') + '>On</option>' +
          '<option value="0"' + (!Number(ev.value) ? ' selected' : '') + '>Off (Blackout)</option></select></div>';
      } else if (ev.op === 'bright') {
        h += '<div class="field"><label for="f-lt-val">Brightness %</label><input id="f-lt-val" type="number" class="sb-input" min="0" max="100" value="' + (ev.value != null ? ev.value : 100) + '"></div>';
      } else if (ev.op === 'color') {
        var ltHex = String(ev.value || 'FFFFFF').replace(/^#/, '').toUpperCase();
        h += '<div class="field"><label for="f-lt-color">Color</label><input id="f-lt-color" type="color" class="sb-input" style="height:2.1rem;padding:2px" value="#' + escHtml(/^[0-9A-F]{6}$/.test(ltHex) ? ltHex : 'FFFFFF') + '"></div>';
      } else if (ev.op === 'mode') {
        var modes = (ltMeta && Array.isArray(ltMeta.modes)) ? ltMeta.modes : [];
        if (modes.length) {
          h += '<div class="field"><label for="f-lt-val">Mode</label><select id="f-lt-val" class="sb-select">';
          modes.forEach(function (m) {
            h += '<option value="' + m.index + '"' + (String(ev.value) === String(m.index) ? ' selected' : '') + '>' + escHtml(m.label || ('Mode ' + m.index)) + '</option>';
          });
          if (ltMeta.canRandom) {
            h += '<option value="R"' + (String(ev.value).toUpperCase() === 'R' ? ' selected' : '') + '>Random</option>';
          }
          h += '</select></div>';
        } else {
          h += '<div class="field"><label for="f-lt-val">Mode (0–254 or R)</label><input id="f-lt-val" class="sb-input" value="' + escHtml(String(ev.value != null ? ev.value : 0)) + '"></div>';
        }
      }
    } else if (ev.type === 'capi') {
      h += '<div class="field"><label for="f-capi-board">Board</label><input id="f-capi-board" class="sb-input" maxlength="' + SM.MAX_BOARD + '" value="' + escHtml(ev.board) + '"></div>';
      h += '<div class="field"><label for="f-capi-cmd">Command</label><input id="f-capi-cmd" class="sb-input" maxlength="' + SM.MAX_ARG + '" value="' + escHtml(ev.cmd) + '"></div>';
    } else if (ev.type === 'bridge') {
      var known = SM.bridgeLabels(_network);
      var brWhy = SM.bridgeProblem(ev.bridge, _network);
      h += '<div class="field"><label for="f-br-label">Bridge</label><input id="f-br-label" class="sb-input" list="f-br-labels" maxlength="' + SM.MAX_BRIDGE_LABEL + '" value="' + escHtml(ev.bridge) + '">' +
        '<datalist id="f-br-labels">' + known.map(function (l) { return '<option value="' + escHtml(l) + '">'; }).join('') + '</datalist>' +
        (brWhy ? '<div class="field-err">' + escHtml(brWhy) + '.</div>' : '') + '</div>';
      h += '<div class="field"><label for="f-br-eol">Line ending</label><select id="f-br-eol" class="sb-select">' +
        SM.BRIDGE_EOLS.map(function (e) { return '<option value="' + e + '"' + (e === ev.eol ? ' selected' : '') + '>' + escHtml(SM.BRIDGE_EOL_LABELS[e]) + '</option>'; }).join('') +
      '</select></div>';
      h += '<div class="field" style="grid-column:1 / -1"><label for="f-br-cmd">Text</label><input id="f-br-cmd" class="sb-input" maxlength="' + SM.MAX_ARG + '" value="' + escHtml(ev.cmd) + '">' +
        '<div class="field-hint">Sent to the device behind the bridge exactly as written, then the line ending. Auto adds CR, or nothing for an HCR Vocalizer or a Maestro.</div>' +
        '<button type="button" id="f-br-to-serial" class="sb-btn as-link">Send through Amidala’s serial routes instead</button></div>';
      if (SM.bridgeProfileId(ev.bridge, _network) === 3) {
        h += '<div class="field-hint" style="grid-column:1 / -1">This bridge drives a Maestro, which takes binary packets rather than text. To move its servos, add it on the Servos page as a Maestro behind a DroidCANBridge.</div>';
      }
      h += '<div id="seq-cmd-picker" class="seq-cmd-picker"></div>';
    } else if (ev.type === 'serial') {
      var bridgesHere = SM.bridgeLabels(_network);
      if (bridgesHere.length) {
        h += '<div class="field"><label for="f-ser-to">Send to</label><select id="f-ser-to" class="sb-select">' +
          '<option value="" selected>Amidala’s serial routes</option>' +
          bridgesHere.map(function (l) { return '<option value="' + escHtml(l) + '">Bridge: ' + escHtml(l) + '</option>'; }).join('') +
        '</select></div>';
      }
      h += '<div class="field" style="grid-column:1 / -1"><label for="f-ser-cmd">Serial Command</label><input id="f-ser-cmd" class="sb-input" maxlength="' + SM.MAX_ARG + '" value="' + escHtml(ev.cmd) + '"><div id="f-cmd-err" class="field-err" hidden></div></div>';
      h += '<div id="seq-cmd-picker" class="seq-cmd-picker"></div>';
    } else if (ev.type === 'audio_hcr') {
      h += '<div class="field"><label for="f-hcr-ch">Channel</label><select id="f-hcr-ch" class="sb-select">' +
        '<option value="A"' + (ev.ch !== 'B' ? ' selected' : '') + '>Ch A</option>' +
        '<option value="B"' + (ev.ch === 'B' ? ' selected' : '') + '>Ch B</option></select></div>';
    }
    h += '</div>';
    box.innerHTML = h;

    $('insp-del').onclick = deleteSelectedClip;
    $('insp-dup').onclick = function () {
      var copy = Object.assign({}, ev);
      delete copy._id;
      var offset = Math.max(250, SM.visualDurationMs(ev));
      insertAssetAt({ event: copy, label: copy.label }, ev.track, ev.start_ms + offset);
    };

    $('f-label').onchange = function () {
      pushUndo();
      ev.label = SM.sanitizeText(this.value, SM.MAX_LABEL) || SM.defaultLabel(ev);
      setDirty(true);
      renderTimelineAndViews();
    };
    $('f-start').onchange = function () {
      var sec = parseFloat(this.value);
      if (!isFinite(sec) || sec < 0) { renderInspector(); return; }
      var ms = Math.round(sec * 1000);
      if (SM.isAudioEvent(ev)) {
        var r = SM.resolveAudioStart(seq.events, ms, SM.audioSpanMs(ev), ev._id);
        if (!r.ok) { showToast('Overlaps existing audio clip', true); renderInspector(); return; }
        ms = r.startMs;
        if (r.shifted) showToast('Adjusted to ' + SM.formatTime(ms) + ' to prevent audio overlap');
      }
      pushUndo();
      ev.start_ms = ms;
      SM.sortEvents(seq);
      setDirty(true);
      renderTimelineAndViews();
    };
    if ($('f-track')) {
      $('f-track').onchange = function () {
        pushUndo();
        ev.track = parseInt(this.value, 10) || 1;
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-dur')) {
      $('f-dur').onchange = function () {
        var sec = parseFloat(this.value);
        if (!isFinite(sec) || sec < 0.1) { renderInspector(); return; }
        var ms = Math.round(sec * 1000);
        if (SM.isAudioEvent(ev) && SM.hasAudioOverlap(seq.events, ev.start_ms, ms, ev._id)) {
          showToast('Duration would overlap another audio clip', true);
          renderInspector();
          return;
        }
        pushUndo();
        ev.duration_ms = ms;
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-srv-cur')) {
      $('f-srv-cur').onchange = function () {
        pushUndo();
        ev.start_pct = this.checked ? -1 : 0;
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-srv-sp').onchange = function () {
        pushUndo();
        ev.start_pct = Math.max(0, Math.min(100, Math.round(Number(this.value) || 0)));
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-srv-ep').onchange = function () {
        pushUndo();
        ev.end_pct = Math.max(0, Math.min(100, Math.round(Number(this.value) || 0)));
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-srv-ease').onchange = function () {
        pushUndo();
        ev.easing = this.value;
        setDirty(true);
        renderTimelineAndViews();
      };
    } else if ($('f-srv-ease')) {
      $('f-srv-ease').onchange = function () {
        pushUndo();
        ev.easing = this.value;
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-sg-name')) {
      $('f-sg-name').onchange = function () {
        pushUndo();
        ev.group = this.value;
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-sg-rmode')) {
      $('f-sg-rmode').onchange = function () {
        pushUndo();
        ev.rand_mode = this.value;
        if (ev.rand_mode === 'flutter') {
          if (ev.rand_min_pct === undefined || ev.rand_min_pct === 0) ev.rand_min_pct = 50;
          if (!ev.rand_speed_ms || ev.rand_speed_ms < 50) ev.rand_speed_ms = 200;
          if (ev.duration_ms < 1000) ev.duration_ms = 1500;
        }
        SM.normalizeEvent(ev, seq.tracks.length);
        setDirty(true);
        updateTransportUI();
        renderTimelineAndViews();
      };
    }
    if ($('f-sg-rcnt')) {
      $('f-sg-rcnt').onchange = function () {
        pushUndo();
        ev.rand_count = Math.max(0, Math.min(24, Math.round(Number(this.value) || 0)));
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-sg-close')) {
      $('f-sg-close').onchange = function () {
        pushUndo();
        ev.start_pct = Math.max(0, Math.min(100, Math.round(Number(this.value) || 0)));
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-sg-rminp')) {
      $('f-sg-rminp').onchange = function () {
        pushUndo();
        ev.rand_min_pct = Math.max(0, Math.min(100, Math.round(Number(this.value) || 0)));
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-sg-rmaxp')) {
      $('f-sg-rmaxp').onchange = function () {
        pushUndo();
        ev.rand_max_pct = Math.max(0, Math.min(100, Math.round(Number(this.value) || 0)));
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-sg-rmaxst')) {
      $('f-sg-rmaxst').onchange = function () {
        pushUndo();
        ev.rand_stagger_max_ms = Math.max(0, Math.min(5000, Math.round(Number(this.value) || 0)));
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-sg-rspd')) {
      $('f-sg-rspd').onchange = function () {
        pushUndo();
        var maxV = ev.rand_mode === 'flutter' ? 5000 : 60000;
        var minV = ev.rand_mode === 'flutter' ? 50 : 0;
        ev.rand_speed_ms = Math.max(minV, Math.min(maxV, Math.round(Number(this.value) || 0)));
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-sg-stag')) {
      $('f-sg-stag').onchange = function () {
        pushUndo();
        ev.stagger_ms = Math.max(0, Math.min(5000, Math.round(Number(this.value) || 0)));
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-dome-op')) {
      $('f-dome-op').onchange = function () {
        pushUndo();
        ev.op = this.value;
        ev.arg = ev.op === 'turn' ? 45 : (ev.op === 'pause' ? 5 : 0);
        ev = SM.normalizeEvent(ev, seq.tracks.length);
        setDirty(true);
        renderTimelineAndViews();
      };
      if ($('f-dome-arg')) {
        $('f-dome-arg').onchange = function () {
          pushUndo();
          ev.arg = parseInt(this.value, 10) || 0;
          SM.normalizeEvent(ev, seq.tracks.length);
          setDirty(true);
          renderTimelineAndViews();
        };
      }
    }
    if ($('f-sop')) {
      $('f-sop').onchange = function () {
        pushUndo();
        ev.op = this.value === 'relax' ? 'relax' : 'home';
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-sop-board').onchange = function () {
        pushUndo();
        ev.board = SM.sanitizeText(this.value.trim() || '*', SM.MAX_BOARD) || '*';
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-ax-op')) {
      $('f-ax-board').onchange = function () {
        pushUndo();
        ev.board = SM.sanitizeText(this.value.trim(), SM.MAX_BOARD);
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-ax-idx').onchange = function () {
        pushUndo();
        var v = this.value.trim();
        ev.index = v === '*' ? '*' : (parseInt(v, 10) || 0);
        ev = SM.normalizeEvent(ev, seq.tracks.length);
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-ax-op').onchange = function () {
        pushUndo();
        ev.op = this.value;
        ev = SM.normalizeEvent(ev, seq.tracks.length);
        setDirty(true);
        renderTimelineAndViews();
      };
      if ($('f-ax-val')) {
        $('f-ax-val').onchange = function () {
          pushUndo();
          ev.value = parseInt(this.value, 10) || 0;
          ev = SM.normalizeEvent(ev, seq.tracks.length);
          setDirty(true);
          renderTimelineAndViews();
        };
      }
      if ($('f-ax-spd')) {
        $('f-ax-spd').onchange = function () {
          pushUndo();
          var v = this.value.trim();
          ev.speed = v === '' ? null : (parseInt(v, 10) || 0);
          ev = SM.normalizeEvent(ev, seq.tracks.length);
          setDirty(true);
          renderTimelineAndViews();
        };
      }
    }
    if ($('f-lt-board')) {
      $('f-lt-board').onchange = function () {
        pushUndo();
        ev.board = SM.sanitizeText(this.value, SM.MAX_BOARD);
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-lt-idx').onchange = function () {
        pushUndo();
        var v = this.value.trim();
        ev.index = v === '*' ? '*' : (parseInt(v, 10) || 0);
        ev = SM.normalizeEvent(ev, seq.tracks.length);
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-lt-op').onchange = function () {
        pushUndo();
        ev.op = this.value;
        ev = SM.normalizeEvent(ev, seq.tracks.length);
        setDirty(true);
        renderTimelineAndViews();
      };
      if ($('f-lt-val')) {
        $('f-lt-val').onchange = function () {
          pushUndo();
          var v = String(this.value).trim();
          ev.value = (ev.op === 'mode' && v.toUpperCase() === 'R') ? 'R' : (parseInt(v, 10) || 0);
          ev = SM.normalizeEvent(ev, seq.tracks.length);
          setDirty(true);
          renderTimelineAndViews();
        };
      }
      if ($('f-lt-color')) {
        $('f-lt-color').onchange = function () {
          pushUndo();
          ev.value = String(this.value || 'FFFFFF').replace(/^#/, '').toUpperCase();
          ev = SM.normalizeEvent(ev, seq.tracks.length);
          setDirty(true);
          renderTimelineAndViews();
        };
      }
    }
    if ($('f-capi-board')) {
      $('f-capi-board').onchange = function () {
        pushUndo();
        ev.board = SM.sanitizeText(this.value, SM.MAX_BOARD);
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-capi-cmd').onchange = function () {
        if (SM.isForbiddenCommand(this.value)) {
          showToast('AM,DRIVE and AM,SEQ commands cannot be used inside sequences', true);
          renderInspector();
          return;
        }
        pushUndo();
        ev.cmd = SM.sanitizeText(this.value, SM.MAX_ARG);
        setDirty(true);
        renderTimelineAndViews();
      };
    }
    if ($('f-br-label')) {
      // A step's type change: keep its timing, label and text.
      var retype = function (fields) {
        pushUndo();
        Object.keys(fields).forEach(function (k) {
          if (fields[k] === undefined) delete ev[k];
          else ev[k] = fields[k];
        });
        var fresh = SM.normalizeEvent(ev, currentSeq().tracks.length);
        Object.keys(fresh).forEach(function (k) { ev[k] = fresh[k]; });
        setDirty(true);
        renderTimelineAndViews();
        renderInspector();
      };
      $('f-br-label').onchange = function () {
        var v = SM.sanitizeText(this.value.trim(), SM.MAX_BRIDGE_LABEL);
        if (!v) { renderInspector(); return; }
        pushUndo();
        ev.bridge = v;
        setDirty(true);
        renderTimelineAndViews();
        renderInspector();
      };
      $('f-br-eol').onchange = function () {
        pushUndo();
        ev.eol = this.value;
        setDirty(true);
        renderTimelineAndViews();
      };
      if (window.CommandPicker && $('seq-cmd-picker')) {
        // Presets for what's behind this bridge first (by its profile), and
        // never Amidala's own commands, which would be sent to the device
        // as text.
        var brMine = SM.bridgeProfileDevices(SM.bridgeProfileId(ev.bridge, _network)) || [];
        var brHidden = SM.BRIDGE_HIDDEN_DEVICES.concat(window.CommandPicker.capiDeviceIds());
        window.CommandPicker.attach('seq-cmd-picker', {
          mine: brMine,
          hidden: brHidden,
          onString: function (cmdStr) { applyPickedCommand(ev, cmdStr, 'f-br-cmd'); }
        }, ev.cmd);
      }
      $('f-br-cmd').onchange = function () {
        var v = SM.sanitizeCommandText(this.value, SM.MAX_ARG);
        if (!v) { renderInspector(); return; }
        pushUndo();
        ev.cmd = v;
        if (window.CommandPicker) window.CommandPicker.rawEdited(ev.cmd);
        setDirty(true);
        renderTimelineAndViews();
      };
      $('f-br-to-serial').onclick = function () {
        if (SM.isForbiddenCommand(ev.cmd)) {
          showToast('AM,DRIVE and AM,SEQ commands cannot be used inside sequences', true);
          return;
        }
        retype({ type: 'serial', bridge: undefined, eol: undefined });
      };
    }
    if ($('f-ser-to')) {
      $('f-ser-to').onchange = function () {
        if (!this.value) return;
        pushUndo();
        ev.type = 'bridge';
        ev.bridge = this.value;
        ev.eol = 'auto';
        var fresh = SM.normalizeEvent(ev, currentSeq().tracks.length);
        Object.keys(fresh).forEach(function (k) { ev[k] = fresh[k]; });
        setDirty(true);
        renderTimelineAndViews();
        renderInspector();
      };
    }
    if ($('f-ser-cmd')) {
      if (window.CommandPicker && $('seq-cmd-picker')) {
        var mine = window.CommandPicker.configured(_cfg || {});
        var hidden = ['sequences'];
        window.CommandPicker.disabledDevices(_cfg || {}).forEach(function (id) {
          if (hidden.indexOf(id) < 0) hidden.push(id);
        });
        window.CommandPicker.attach('seq-cmd-picker', {
          mine: mine,
          hidden: hidden,
          delim: _cfg && _cfg.serialdelim,
          onString: function (cmdStr) { applyPickedCommand(ev, cmdStr, 'f-ser-cmd'); }
        }, ev.cmd);
      }
      $('f-ser-cmd').onchange = function () {
        var val = this.value.trim();
        var err = $('f-cmd-err');
        if (SM.isForbiddenCommand(val)) {
          err.textContent = 'Foot drive (AM,DRIVE) and nested sequences (AM,SEQ) are disallowed.';
          err.hidden = false;
          return;
        }
        err.hidden = true;
        pushUndo();
        ev.cmd = SM.sanitizeCommandText(val, SM.MAX_ARG);
        if (window.CommandPicker) window.CommandPicker.rawEdited(ev.cmd);
        setDirty(true);
        var clipEl = document.querySelector('.tl-clip[data-ev-id="' + ev._id + '"]');
        if (clipEl) {
          var sub = clipEl.querySelector('.clip-sub');
          if (sub) sub.textContent = SM.clipSummary(ev);
        }
        renderCueSheet();
      };
    }
    if ($('f-hcr-ch')) {
      $('f-hcr-ch').onchange = function () {
        pushUndo();
        ev.ch = this.value === 'B' ? 'B' : 'A';
        setDirty(true);
        renderTimelineAndViews();
      };
    }
  }

  window._seqQuickAddSerial = function () {
    var list = _assets.serial || [];
    if (list.length) insertAssetAt(list[0], 1, _state.playheadMs);
  };

  // ---- Phone Cue Sheet ----

  function renderCueSheet() {
    var box = $('cue-list');
    var seq = currentSeq();
    if (!box || !seq) return;
    if (!seq.events.length) {
      box.innerHTML = '<div class="bin-empty">No steps yet. Tap "+ Add Step" above or pick from the Asset Bin.</div>';
      return;
    }
    var h = '';
    seq.events.forEach(function (ev) {
      var tr = seq.tracks[ev.track];
      var cueWarn = ev.type === 'bridge' ? SM.bridgeProblem(ev.bridge, _network) : '';
      h += '<button type="button" class="cue-card' + (cueWarn ? ' cue-warn' : '') + '" data-ev-id="' + escHtml(ev._id) + '">' +
        '<div class="cue-time">' + SM.formatTime(ev.start_ms) + '</div>' +
        '<div class="cue-main">' +
          '<div class="cue-title">' + escHtml(ev.label) + '</div>' +
          '<div class="cue-meta">' + escHtml((tr ? tr.name : '') + ' · ' + SM.clipSummary(ev)) + '</div>' +
          (cueWarn ? '<div class="cue-warn-text">' + escHtml(cueWarn) + '</div>' : '') +
        '</div>' +
        '<span class="kind-pill ' + clipClass(ev.type) + '">' + escHtml(SM.isAudioType(ev.type) ? 'Audio' : ev.type.replace(/_/g, ' ')) + '</span>' +
      '</button>';
    });
    box.innerHTML = h;
    box.querySelectorAll('.cue-card').forEach(function (btn) {
      btn.onclick = function () {
        _state.selectedId = btn.dataset.evId;
        openPhoneEditDialog();
      };
    });
  }

  function openPhoneEditDialog() {
    var dlg = $('phone-dlg');
    var body = $('phone-dlg-body');
    var seq = currentSeq();
    var ev = selectedEvent();
    if (!dlg || !body || !seq || !ev) return;

    $('phone-dlg-title').textContent = 'Edit Step — ' + ev.label;
    body.innerHTML = '<div class="insp-grid">' +
      '<div class="field"><label for="ph-lbl">Label</label><input id="ph-lbl" class="sb-input" maxlength="' + SM.MAX_LABEL + '" value="' + escHtml(ev.label) + '"></div>' +
      '<div class="field"><label for="ph-st">Start (sec)</label><input id="ph-st" type="number" class="sb-input" min="0" step="0.1" value="' + (ev.start_ms / 1000).toFixed(2) + '"></div>' +
      '<div class="field"><label for="ph-dur">Duration (sec)</label><input id="ph-dur" type="number" class="sb-input" min="0.1" step="0.1" value="' + (SM.effectiveDurationMs(ev) / 1000).toFixed(2) + '"></div>' +
      '</div>' +
      '<div class="dlg-actions">' +
        '<button type="button" class="sb-btn danger" id="ph-del">Delete</button>' +
        '<button type="button" class="sb-btn" id="ph-close">Cancel</button>' +
        '<button type="button" class="sb-btn primary" id="ph-ok">Apply</button>' +
      '</div>';

    $('ph-close').onclick = function () { dlg.close(); };
    $('ph-del').onclick = function () { dlg.close(); deleteSelectedClip(); };
    $('ph-ok').onclick = function () {
      var ms = Math.max(0, Math.round((parseFloat($('ph-st').value) || 0) * 1000));
      var dur = Math.max(100, Math.round((parseFloat($('ph-dur').value) || 0.5) * 1000));
      if (SM.isAudioEvent(ev) && SM.hasAudioOverlap(seq.events, ms, dur, ev._id)) {
        showToast('Audio clips cannot overlap', true);
        return;
      }
      pushUndo();
      ev.label = SM.sanitizeText($('ph-lbl').value, SM.MAX_LABEL) || ev.label;
      ev.start_ms = ms;
      if (ev.type !== 'audio_native' && ev.type !== 'audio_hcr') ev.duration_ms = dur;
      SM.sortEvents(seq);
      setDirty(true);
      dlg.close();
      renderTimelineAndViews();
    };
    dlg.showModal();
  }

  // ---- Wire Controls & Keyboard Shortcuts ----

  function setupRulerScrub() {
    var ruler = $('tl-ruler');
    var cap = $('tl-playhead-cap');
    function seekClientX(clientX) {
      var rect = $('tl-canvas').getBoundingClientRect();
      var x = Math.max(0, clientX - rect.left);
      _state.playheadMs = Math.max(0, Math.round((x / _state.zoomPxPerSec) * 1000));
      updateTransportUI();
      updatePlayheadVisuals();
    }
    function startScrub(e) {
      e.preventDefault();
      seekClientX(e.clientX);
      function onMove(mv) { seekClientX(mv.clientX); }
      function onUp() {
        window.removeEventListener('pointermove', onMove);
        window.removeEventListener('pointerup', onUp);
      }
      window.addEventListener('pointermove', onMove);
      window.addEventListener('pointerup', onUp);
    }
    ruler.addEventListener('pointerdown', startScrub);
    cap.addEventListener('pointerdown', startScrub);
    ruler.addEventListener('dragover', function (e) {
      if (!_dragAsset || !_dragAsset.isLoop) return;
      e.preventDefault();
      ruler.classList.add('drop-target');
      var seq = currentSeq();
      var rect = $('tl-canvas').getBoundingClientRect();
      var rawMs = Math.max(0, ((e.clientX - rect.left) / _state.zoomPxPerSec) * 1000);
      if (_state.snapEnabled && seq) {
        var sn = SM.snapTime(rawMs, _state.playheadMs, 50, 120, SM.collectSnapTargets(seq));
        showSnapLine(sn.snapLineMs);
      } else {
        showSnapLine(null);
      }
    });
    ruler.addEventListener('dragleave', function () {
      ruler.classList.remove('drop-target');
    });
    ruler.addEventListener('drop', function (e) {
      if (!_dragAsset || !_dragAsset.isLoop) return;
      e.preventDefault();
      clearDropTargets();
      var rect = $('tl-canvas').getBoundingClientRect();
      var dropMs = Math.max(0, ((e.clientX - rect.left) / _state.zoomPxPerSec) * 1000);
      insertAssetAt(_dragAsset, null, dropMs);
      _dragAsset = null;
    });
  }

  function wireControls() {
    $('btn-deck-toggle').onclick = function () { setDeckCollapsed(!_state.deckCollapsed); };
    try {
      setDeckCollapsed(localStorage.getItem(DECK_STORAGE_KEY) === '1');
      var savedH = parseInt(localStorage.getItem(DECK_HEIGHT_STORAGE_KEY) || '', 10);
      if (savedH > 0) applyDeckHeight(savedH, false);
    } catch (e) { setDeckCollapsed(false); }

    var resizeHandle = $('deck-resize-handle');
    if (resizeHandle) {
      var draggingDeck = false;
      var dragStartY = 0;
      var dragStartH = SM.DECK_DEFAULT_HEIGHT;
      var finishDeckDrag = function (ev) {
        if (!draggingDeck) return;
        draggingDeck = false;
        resizeHandle.classList.remove('resizing');
        document.body.classList.remove('deck-resizing');
        if (ev && resizeHandle.releasePointerCapture && ev.pointerId != null) {
          try { resizeHandle.releasePointerCapture(ev.pointerId); } catch (e) {}
        }
        if (_state.deckHeight != null) applyDeckHeight(_state.deckHeight, true);
      };
      resizeHandle.addEventListener('pointerdown', function (e) {
        if (e.button !== undefined && e.button !== 0) return;
        if (_state.deckCollapsed) return;
        var body = $('deck-body');
        if (!body) return;
        e.preventDefault();
        draggingDeck = true;
        dragStartY = e.clientY;
        dragStartH = body.getBoundingClientRect().height || SM.DECK_DEFAULT_HEIGHT;
        resizeHandle.classList.add('resizing');
        document.body.classList.add('deck-resizing');
        if (resizeHandle.setPointerCapture && e.pointerId != null) {
          try { resizeHandle.setPointerCapture(e.pointerId); } catch (err) {}
        }
      });
      resizeHandle.addEventListener('pointermove', function (e) {
        if (!draggingDeck) return;
        e.preventDefault();
        applyDeckHeight(dragStartH + (e.clientY - dragStartY), false);
      });
      resizeHandle.addEventListener('pointerup', finishDeckDrag);
      resizeHandle.addEventListener('pointercancel', finishDeckDrag);
      resizeHandle.addEventListener('dblclick', function () {
        resetDeckHeight();
      });
      resizeHandle.addEventListener('keydown', function (e) {
        var body = $('deck-body');
        var curH = _state.deckHeight != null ? _state.deckHeight : (body ? body.getBoundingClientRect().height : SM.DECK_DEFAULT_HEIGHT);
        var step = e.shiftKey ? 60 : 24;
        if (e.key === 'ArrowDown') {
          e.preventDefault();
          applyDeckHeight(curH + step, true);
        } else if (e.key === 'ArrowUp') {
          e.preventDefault();
          applyDeckHeight(curH - step, true);
        } else if (e.key === 'Home') {
          e.preventDefault();
          applyDeckHeight(SM.DECK_MIN_HEIGHT, true);
        } else if (e.key === 'End') {
          e.preventDefault();
          applyDeckHeight(SM.DECK_MAX_HEIGHT, true);
        } else if (e.key === '0' || e.key === 'Enter') {
          e.preventDefault();
          resetDeckHeight();
        }
      });
    }

    document.querySelectorAll('.bin-tab').forEach(function (tab) {
      tab.onclick = function () {
        var cat = tab.dataset.cat;
        if ((_state.binFilter || '').trim()) {
          if (_state.binSearchTabLocked && _state.binCategory === cat) {
            _state.binSearchTabLocked = false;
          } else {
            _state.binCategory = cat;
            _state.binSearchTabLocked = true;
          }
        } else {
          _state.binCategory = cat;
        }
        renderBin();
      };
    });
    var binFilterEl = $('bin-filter');
    if (binFilterEl) {
      binFilterEl.oninput = function () {
        _state.binFilter = this.value;
        _state.binSearchTabLocked = false;
        renderBin();
      };
      binFilterEl.addEventListener('keydown', function (e) {
        if (e.key === 'Escape' && this.value) {
          e.preventDefault();
          e.stopPropagation();
          this.value = '';
          _state.binFilter = '';
          _state.binSearchTabLocked = false;
          renderBin();
        }
      });
    }
    var binClearEl = $('bin-filter-clear');
    if (binClearEl) {
      binClearEl.onclick = function () {
        if (binFilterEl) {
          binFilterEl.value = '';
          binFilterEl.focus();
        }
        _state.binFilter = '';
        _state.binSearchTabLocked = false;
        renderBin();
      };
    }
    if ($('bin-lib-device')) {
      $('bin-lib-device').onchange = function () {
        _state.libDeviceFilter = this.value;
        renderBin();
      };
    }

    $('btn-play').onclick = togglePlayPause;
    $('btn-jump-start').onclick = jumpToStart;
    $('btn-prev-edge').onclick = function () { jumpEdge(-1); };
    $('btn-next-edge').onclick = function () { jumpEdge(1); };
    $('btn-jump-end').onclick = jumpToEnd;
    $('tool-select').onclick = function () { setTool('select'); };
    $('tool-forward').onclick = function () { setTool('forward'); };
    $('btn-save').onclick = saveCurrentSequence;
    $('btn-undo').onclick = applyUndo;
    $('btn-redo').onclick = applyRedo;

    if ($('opt-home-on-stop')) {
      $('opt-home-on-stop').onclick = function () {
        var s = currentSeq(); if (!s) return;
        pushUndo();
        s.home_on_stop = !s.home_on_stop;
        this.setAttribute('aria-pressed', s.home_on_stop ? 'true' : 'false');
        setDirty(true);
      };
    }
    if ($('opt-relax-on-end')) {
      $('opt-relax-on-end').onclick = function () {
        var s = currentSeq(); if (!s) return;
        pushUndo();
        s.relax_on_end = !s.relax_on_end;
        this.setAttribute('aria-pressed', s.relax_on_end ? 'true' : 'false');
        setDirty(true);
      };
    }

    $('live-toggle').onclick = function () {
      var next = !_state.liveOnDroid;
      if (!next && _state.playing) stopPlayback(false);
      _state.liveOnDroid = next;
      updateTransportUI();
      showToast(next ? 'Live on Droid ON — Play will run on hardware' : 'Live on Droid OFF — Browser preview');
    };

    $('snap-toggle').onchange = function () { _state.snapEnabled = this.checked; };
    $('zoom-range').oninput = function () {
      _state.zoomPxPerSec = parseInt(this.value, 10) || 90;
      renderTimeline();
      updateTransportUI();
      updatePlayheadVisuals();
    };
    $('btn-zoom-in').onclick = function () {
      _state.zoomPxPerSec = Math.min(260, _state.zoomPxPerSec + 25);
      renderTimeline(); updateTransportUI(); updatePlayheadVisuals();
    };
    $('btn-zoom-out').onclick = function () {
      _state.zoomPxPerSec = Math.max(25, _state.zoomPxPerSec - 25);
      renderTimeline(); updateTransportUI(); updatePlayheadVisuals();
    };
    $('btn-zoom-fit').onclick = function () {
      var seq = currentSeq();
      var dur = Math.max(2000, seq ? SM.timelineDurationMs(seq) : 5000);
      var w = Math.max(300, ($('tl-scroller').clientWidth || 680) - 40);
      _state.zoomPxPerSec = Math.max(25, Math.min(260, Math.round(w / (dur / 1000))));
      renderTimeline(); updateTransportUI(); updatePlayheadVisuals();
    };

    $('btn-add-track').onclick = function () {
      var seq = currentSeq();
      if (!seq) return;
      pushUndo();
      var res = SM.addAnimationTrack(seq);
      if (!res.ok) showToast(res.reason, true);
      else { setDirty(true); renderTimelineAndViews(); }
    };

    $('seq-select').onchange = function () {
      var val = this.value;
      if (val === '__unsaved__') return;
      var target = parseInt(val, 10) || 0;
      var entry = _state.index[target];
      if (!entry) return;
      if (target === _state.activeIndex && _state.savedName === entry.name) return;
      this.value = _state.savedName ? String(_state.activeIndex) : '__unsaved__';
      guardUnsaved(function () {
        stopPlayback(true);
        fetchOneSequence(entry.name).then(function (loaded) {
          _state.currentSeq = loaded;
          _state.savedName = loaded.name;
          _state.activeIndex = target;
          _state.selectedId = loaded.events[0] ? loaded.events[0]._id : null;
          _state.undoStack = [];
          _state.redoStack = [];
          updateHistoryButtons();
          setDirty(false);
          renderAll();
        }).catch(function () {
          showToast('Failed to load "' + entry.name + '"', true);
        });
      });
    };

    $('btn-seq-new').onclick = function () {
      if (_state.index.length >= SM.MAX_SEQUENCES) {
        showToast('Maximum ' + SM.MAX_SEQUENCES + ' sequences reached', true);
        return;
      }
      guardUnsaved(function () {
        askName('New Sequence', 'Sequence name', 'Show ' + (_state.index.length + 1), SM.MAX_SEQ_NAME).then(function (name) {
          if (!name) return;
          stopPlayback(true);
          _state.currentSeq = SM.createEmptySequence(name);
          _state.savedName = '';
          _state.activeIndex = -1;
          _state.selectedId = null;
          _state.undoStack = [];
          _state.redoStack = [];
          updateHistoryButtons();
          setDirty(true);
          renderAll();
        });
      });
    };

    $('btn-seq-dup').onclick = function () {
      if (_state.index.length >= SM.MAX_SEQUENCES) {
        showToast('Maximum ' + SM.MAX_SEQUENCES + ' sequences reached', true);
        return;
      }
      var cur = currentSeq();
      if (!cur) return;
      askName('Duplicate Sequence', 'New sequence name', cur.name + ' Copy', SM.MAX_SEQ_NAME).then(function (name) {
        if (!name) return;
        stopPlayback(true);
        var copy = SM.cloneSequence(cur);
        copy.name = SM.sanitizeText(name, SM.MAX_SEQ_NAME);
        copy.events.forEach(function (ev) { delete ev._id; });
        copy = SM.normalizeSequence(copy);
        _state.currentSeq = copy;
        _state.savedName = '';
        _state.activeIndex = -1;
        _state.selectedId = copy.events[0] ? copy.events[0]._id : null;
        _state.undoStack = [];
        _state.redoStack = [];
        updateHistoryButtons();
        setDirty(true);
        renderAll();
      });
    };

    $('btn-seq-ren').onclick = function () {
      var cur = currentSeq();
      if (!cur) return;
      askName('Rename Sequence', 'Sequence name', cur.name, SM.MAX_SEQ_NAME).then(function (name) {
        if (!name) return;
        cur.name = SM.sanitizeText(name, SM.MAX_SEQ_NAME);
        setDirty(true);
        renderSequenceBar();
      });
    };

    $('btn-seq-del').onclick = function () {
      stopPlayback(true);
      if (!_state.savedName) {
        // Discarding an unsaved new sequence
        loadAllData();
        return;
      }
      var delName = _state.savedName;
      fetch('/api/sequences/one?name=' + encodeURIComponent(delName), { method: 'DELETE' })
        .then(function (r) {
          if (!r.ok) return r.text().then(function (t) { showToast('Delete failed: ' + (t || r.status), true); });
          showToast('Deleted "' + delName + '"');
          return loadAllData();
        })
        .catch(function () { showToast('Network error deleting sequence', true); });
    };

    // Import: opens one shared sequence in the editor, unsaved, for a look
    // before Save. The file picker opens first, while the click still counts
    // as a user gesture; the unsaved-changes check comes after.
    $('btn-seq-import').onclick = function () {
      var inp = $('seq-import-file');
      inp.value = '';
      inp.click();
    };
    $('seq-import-file').onchange = function () {
      var file = this.files && this.files[0];
      if (!file) return;
      if (file.size > SI.MAX_FILE_BYTES) {
        showToast('That file is too big to be a sequence', true);
        return;
      }
      file.text().then(function (text) {
        var one = SI.pickOne(text);
        if (!one.ok) {
          showToast(one.error === 'several'
            ? 'That file has ' + one.count + ' sequences. Import it on the Backup & Restore page.'
            : one.error === 'stray'
              ? 'Line ' + one.line + ' comes before the sequence (a seq= line), so that isn\u2019t a sequence file.'
              : 'That file has no sequence in it.', true);
          return;
        }
        var parsed = SM.parseText(one.text)[0];
        guardUnsaved(function () { openImported(parsed, SI.eventLineCount(one.text)); });
      });
    };

    $('btn-seq-export').onclick = function () {
      var seq = currentSeq();
      if (!seq) return;
      var body = '# Amidala sequence. Import it with Import in the Sequences editor,\n'
        + '# or on the Backup & Restore page to add it straight to the droid.\n'
        + SM.serializeSequence(seq);
      var a = document.createElement('a');
      a.href = URL.createObjectURL(new Blob([body], { type: 'text/plain' }));
      a.download = SI.exportFileName(seq.name);
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(function () { URL.revokeObjectURL(a.href); }, 1000);
      if (_state.dirty) showToast('Exported "' + seq.name + '" with its unsaved changes');
    };

    $('vp-cues').onclick = function () {
      _state.phoneView = 'cues';
      $('seq-shell').dataset.phoneView = 'cues';
      $('vp-cues').classList.add('active');
      $('vp-timeline').classList.remove('active');
    };
    $('vp-timeline').onclick = function () {
      _state.phoneView = 'timeline';
      $('seq-shell').dataset.phoneView = 'timeline';
      $('vp-timeline').classList.add('active');
      $('vp-cues').classList.remove('active');
    };
    $('btn-phone-add').onclick = function () {
      setDeckCollapsed(false);
      $('top-deck').scrollIntoView({ behavior: 'smooth', block: 'start' });
    };

    // Intercept BACK and other links when dirty
    document.addEventListener('click', function (e) {
      var a = e.target.closest ? e.target.closest('a[href]') : null;
      if (!a || !_state.dirty) return;
      e.preventDefault();
      var href = a.getAttribute('href');
      guardUnsaved(function () { location.href = href; });
    });

    window.addEventListener('beforeunload', function (e) {
      if (!_state.dirty) return;
      e.preventDefault();
      e.returnValue = '';
    });

    // Global keyboard shortcuts: Space play/pause (even after clicking toolbar buttons/sliders),
    // Home/End jump, V/A cursor tools, B deck toggle, Ctrl/Cmd+Z undo, Delete clip
    document.addEventListener('keydown', function (e) {
      if (document.querySelector('dialog[open]')) return;
      var inText = SM.isTextEntryElement(document.activeElement);

      if (e.code === 'Space') {
        if (!inText) {
          e.preventDefault();
          _spaceHandled = true;
          if (!e.repeat) togglePlayPause();
        }
        return;
      }
      if (inText) return;
      if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'z') {
        e.preventDefault();
        if (e.shiftKey) applyRedo(); else applyUndo();
      } else if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 's') {
        e.preventDefault();
        saveCurrentSequence();
      } else if (e.key === 'Home') {
        e.preventDefault();
        jumpToStart();
      } else if (e.key === '[') {
        e.preventDefault();
        jumpEdge(-1);
      } else if (e.key === ']') {
        e.preventDefault();
        jumpEdge(1);
      } else if (e.key === 'End') {
        e.preventDefault();
        jumpToEnd();
      } else if (e.key.toLowerCase() === 'v' && !e.metaKey && !e.ctrlKey && !e.altKey) {
        setTool('select');
      } else if (e.key.toLowerCase() === 'a' && !e.metaKey && !e.ctrlKey && !e.altKey) {
        setTool('forward');
      } else if (e.key === 'Delete' || e.key === 'Backspace') {
        if (_state.selectedId) {
          e.preventDefault();
          deleteSelectedClip();
        } else if (_state.selectedLoopId) {
          var lseq = currentSeq();
          if (lseq) {
            e.preventDefault();
            pushUndo();
            SM.removeLoopRegion(lseq, _state.selectedLoopId);
            _state.selectedLoopId = null;
            setDirty(true);
            renderTimelineAndViews();
          }
        }
      } else if (e.key.toLowerCase() === 'b' && !e.metaKey && !e.ctrlKey && !e.altKey) {
        setDeckCollapsed(!_state.deckCollapsed);
      }
    });

    document.addEventListener('keyup', function (e) {
      if (e.code === 'Space' && _spaceHandled) {
        e.preventDefault();
        _spaceHandled = false;
      }
    });
  }

  // Expose tiny test/screenshot hook for deterministic UI state captures
  window._seqDebug = {
    state: _state,
    openUnsavedDialog: function () {
      setDirty(true);
      guardUnsaved(function () {});
    },
    setDeckCollapsed: setDeckCollapsed,
    setDeckHeight: function (px) { return applyDeckHeight(px, false); },
    setTool: setTool,
    highlightForwardFrom: highlightForwardFrom,
    setPhoneView: function (v) {
      $('seq-shell').dataset.phoneView = v;
      $('vp-cues').classList.toggle('active', v === 'cues');
      $('vp-timeline').classList.toggle('active', v === 'timeline');
    }
  };

  setupUnsavedDialog();
  setupNameDialog();
  setupRulerScrub();
  wireControls();
  loadAllData();
})();
