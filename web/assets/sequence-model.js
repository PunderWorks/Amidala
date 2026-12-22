// sequence-model.js -- Pure timeline model, serialization, validation,
// ripple shift, audio overlap guard, playhead snapping, and asset-bin builders
// matching include/sequence_store.h. Zero DOM dependencies so
// scripts/test_sequence_model.mjs runs cleanly under Node.
var SequenceModel = (function () {
  'use strict';

  var MAX_SEQUENCES = 100;
  var MAX_TRACKS = 30; // track 0 = audio, tracks 1..29 = anim
  var MAX_EVENTS = 192;
  var MAX_LOOPS = 8;
  var MIN_LOOP_COUNT = 2;
  var MAX_LOOP_COUNT = 50;
  var MIN_LOOP_SPAN_MS = 100;
  var MAX_SEQ_NAME = 35;
  var MAX_TRACK_NAME = 28;
  var MAX_LABEL = 36;
  var MAX_ARG = 80;
  var MAX_BOARD = 16;
  var MAX_BRIDGE_LABEL = 32;  // a DroidCANBridge's label (sequence_store.h kMaxBridgeLabelLen)
  // A bridge event's line ending after its text; auto picks one from what's
  // attached (can_bridge_sender.h).
  var BRIDGE_EOLS = ['auto', 'cr', 'lf', 'crlf', 'none'];
  var BRIDGE_EOL_LABELS = {auto: 'Auto', cr: 'CR', lf: 'LF', crlf: 'CR+LF', none: 'None'};
  var DEFAULT_UNKNOWN_DUR_MS = 3000;
  var DEFAULT_EMOTE_DUR_MS = 1000;
  var DEFAULT_MIN_CLIP_MS = 100;

  var DECK_DEFAULT_HEIGHT = 220;
  var DECK_MIN_HEIGHT = 120;
  var DECK_MAX_HEIGHT = 560;

  var BIN_CATEGORIES = ['audio', 'servo', 'axis', 'light', 'dome', 'capi', 'library', 'serial', 'bridge', 'timing'];
  var BIN_CATEGORY_LABELS = {
    audio: 'Audio',
    servo: 'Servos',
    axis: 'Axes',
    light: 'Lights',
    dome: 'Dome',
    capi: 'Boards',
    library: 'Library',
    serial: 'Serial',
    bridge: 'Bridges',
    timing: 'Timing'
  };

  var EASING_OPTIONS = ['linear', 'ease-in', 'ease-out', 'ease-in-out', 'bounce'];
  var RAND_MODES = ['none', 'subset', 'flutter'];
  var DOME_OPS = ['goto', 'turn', 'front', 'stop', 'pause', 'resume'];
  var SERVO_OPS = ['home', 'relax'];
  var HCR_EMOTIONS = ['Happy', 'Sad', 'Mad', 'Scared', 'Overload'];
  var HCR_LEVELS = ['Moderate', 'Strong'];

  var _nextUid = 1;

  function createPrng(seed) {
    var s = (Number(seed) >>> 0) || 0x6D2B79F5;
    return {
      next: function () {
        var x = s || 0x6D2B79F5;
        x = (x ^ (x << 13)) >>> 0;
        x = (x ^ (x >>> 17)) >>> 0;
        x = (x ^ (x << 5)) >>> 0;
        s = x >>> 0;
        return s;
      },
      range: function (lo, hi) {
        lo = Math.floor(Number(lo) || 0);
        hi = Math.floor(Number(hi) || 0);
        if (lo >= hi) return lo;
        return lo + (this.next() % ((hi - lo) + 1));
      }
    };
  }

  function hasRandomizedEvents(seq) {
    if (!seq || !Array.isArray(seq.events)) return false;
    for (var i = 0; i < seq.events.length; i++) {
      var e = seq.events[i];
      if (e && e.type === 'servo_group' && e.rand_mode && e.rand_mode !== 'none') return true;
    }
    return false;
  }

  function uid() {
    return 'ev_' + (_nextUid++);
  }

  function sanitizeText(s, maxLen) {
    var raw = String(s === undefined || s === null ? '' : s);
    var out = '';
    for (var i = 0; i < raw.length; i++) {
      var code = raw.charCodeAt(i);
      if (code < 0x20 || code === 0x7f || raw.charAt(i) === '|') continue;
      out += raw.charAt(i);
      if (maxLen && out.length >= maxLen) break;
    }
    return out;
  }

  function sanitizeCommandText(s, maxLen) {
    var raw = String(s === undefined || s === null ? '' : s);
    var out = '';
    for (var i = 0; i < raw.length; i++) {
      var code = raw.charCodeAt(i);
      if (code < 0x20 || code === 0x7f) continue;
      out += raw.charAt(i);
      if (maxLen && out.length >= maxLen) break;
    }
    return out;
  }

  function validName(name) {
    if (typeof name !== 'string') return false;
    var trimmed = name.trim();
    if (!trimmed || trimmed.length > MAX_SEQ_NAME) return false;
    return sanitizeText(trimmed, MAX_SEQ_NAME) === trimmed;
  }

  function validTrackName(name) {
    if (typeof name !== 'string') return false;
    var trimmed = name.trim();
    if (!trimmed || trimmed.length > MAX_TRACK_NAME) return false;
    return sanitizeText(trimmed, MAX_TRACK_NAME) === trimmed;
  }

  function isForbiddenCommand(cmd) {
    if (typeof cmd !== 'string') return true;
    var t = cmd.trim();
    if (!t) return true;
    var upper = t.toUpperCase();
    return upper.indexOf('AM,SEQ') === 0 || upper.indexOf('AM,DRIVE') === 0;
  }

  function isAudioType(type) {
    return type === 'audio_native' || type === 'audio_hcr' || type === 'audio_emote';
  }

  function isAudioEvent(ev) {
    return !!ev && isAudioType(ev.type);
  }

  function clampInt(v, minV, maxV, fallback) {
    var n = Math.round(Number(v));
    if (!isFinite(n)) return fallback;
    if (n < minV) return minV;
    if (n > maxV) return maxV;
    return n;
  }

  function createEmptySequence(name) {
    var cleanName = sanitizeText((name || 'Untitled Sequence').trim(), MAX_SEQ_NAME) || 'Untitled Sequence';
    return {
      name: cleanName,
      home_on_stop: false,
      relax_on_end: false,
      tracks: [
        { index: 0, kind: 'audio', name: 'Audio' },
        { index: 1, kind: 'anim', name: 'Animation 1' }
      ],
      loops: [],
      events: []
    };
  }

  function cloneSequence(seq) {
    return JSON.parse(JSON.stringify(seq));
  }

  function effectiveDurationMs(ev) {
    if (!ev) return 0;
    var d = clampInt(ev.duration_ms, 0, 86400000, 0);
    if (ev.type === 'audio_emote' && d === 0) return DEFAULT_EMOTE_DUR_MS;
    return d;
  }

  function visualDurationMs(ev) {
    if (!ev) return 800;
    var d = effectiveDurationMs(ev);
    if (d > 0) return d;
    if (ev.type === 'audio_emote') return DEFAULT_EMOTE_DUR_MS;
    if (isAudioEvent(ev)) return DEFAULT_UNKNOWN_DUR_MS;
    return 800;
  }

  function defaultLabel(ev) {
    if (!ev) return 'Clip';
    if (ev.type === 'audio_native') {
      var ref = String(ev.ref || '');
      var idx = ref.lastIndexOf('/');
      return sanitizeText(idx >= 0 ? ref.slice(idx + 1) : ref, MAX_LABEL) || 'Sound';
    }
    if (ev.type === 'audio_hcr') {
      return 'HCR ' + (ev.ch === 'B' ? 'B' : 'A') + ' #' + clampInt(ev.wav, 0, 9999, 0);
    }
    if (ev.type === 'audio_emote') {
      var emo = HCR_EMOTIONS[clampInt(ev.emotion, 0, 4, 0)] || 'Happy';
      var lvl = HCR_LEVELS[clampInt(ev.level, 0, 1, 0)] || 'Moderate';
      return 'HCR ' + emo + ' ' + lvl;
    }
    if (ev.type === 'servo') {
      return sanitizeText((ev.board ? ev.board + ' ' : '') + 'Servo ' + clampInt(ev.id, 0, 65535, 0), MAX_LABEL);
    }
    if (ev.type === 'servo_group') {
      return sanitizeText(ev.group || 'Servo Group', MAX_LABEL) || 'Servo Group';
    }
    if (ev.type === 'dome') {
      var op = String(ev.op || 'goto');
      if (op === 'goto') return 'Dome ' + clampInt(ev.arg, 0, 359, 0) + '\u00b0';
      if (op === 'turn') {
        var d = clampInt(ev.arg, -359, 359, 45) || 45;
        return 'Dome ' + (d > 0 ? '+' + d : d) + '\u00b0';
      }
      if (op === 'front') return 'Dome Front';
      if (op === 'stop') return 'Dome Stop';
      if (op === 'pause') return 'Dome Pause ' + clampInt(ev.arg, 1, 300, 5) + 's';
      return 'Dome Resume';
    }
    if (ev.type === 'servo_op') {
      var sop = ev.op === 'relax' ? 'Relax' : 'Home';
      var sb = (ev.board && ev.board !== '*') ? ev.board : 'All Servos';
      return sanitizeText(sop + ' ' + sb, MAX_LABEL);
    }
    if (ev.type === 'axis') {
      var aop = ev.op || 'move';
      var aVerb = aop === 'rel' ? 'Step' : aop === 'vel' ? 'Spin' : aop === 'home' ? 'Home' : aop === 'stop' ? 'Stop' : 'Move';
      var aTgt = (ev.index === '*' || ev.index === 255) ? 'All' : ('#' + ev.index);
      return sanitizeText(aVerb + ' ' + (ev.board || 'AXIS') + ' ' + aTgt, MAX_LABEL);
    }
    if (ev.type === 'light') {
      var lop = ev.op || 'power';
      var lVerb = lop === 'bright' ? 'Dim' : lop === 'color' ? 'Color' : lop === 'mode' ? 'Mode' : (Number(ev.value) ? 'On' : 'Off');
      var lTgt = (ev.index === '*' || ev.index === 255) ? 'All' : ('#' + ev.index);
      return sanitizeText(lVerb + ' ' + (ev.board || 'LIGHT') + ' ' + lTgt, MAX_LABEL);
    }
    if (ev.type === 'capi') {
      return sanitizeText((ev.board ? ev.board + ': ' : '') + (ev.cmd || ''), MAX_LABEL) || 'Board Cmd';
    }
    if (ev.type === 'bridge') {
      return sanitizeText((ev.bridge ? ev.bridge + ': ' : '') + (ev.cmd || ''), MAX_LABEL) || 'Bridge Text';
    }
    return sanitizeText(ev.cmd || 'Serial Cmd', MAX_LABEL) || 'Serial Cmd';
  }

  function normalizeEvent(raw, trackCount) {
    var ev = raw ? Object.assign({}, raw) : {};
    ev._id = ev._id || uid();
    var audio = isAudioType(ev.type);
    var maxTrack = Math.max(1, (trackCount || 2) - 1);
    ev.track = audio ? 0 : clampInt(ev.track, 1, maxTrack, 1);
    ev.start_ms = clampInt(ev.start_ms, 0, 86400000, 0);
    ev.duration_ms = clampInt(ev.duration_ms, 0, 86400000, 0);
    if (ev.type === 'audio_emote' && ev.duration_ms === 0) {
      ev.duration_ms = DEFAULT_EMOTE_DUR_MS;
    }
    ev.label = sanitizeText(ev.label, MAX_LABEL) || defaultLabel(ev);

    if (ev.type === 'audio_native') {
      ev.ref = sanitizeText(ev.ref, MAX_ARG);
    } else if (ev.type === 'audio_hcr') {
      ev.ch = (ev.ch === 'B') ? 'B' : 'A';
      ev.wav = clampInt(ev.wav, 0, 9999, 1);
    } else if (ev.type === 'audio_emote') {
      ev.emotion = clampInt(ev.emotion, 0, 4, 0);
      ev.level = clampInt(ev.level, 0, 1, 0);
    } else if (ev.type === 'servo') {
      var sk = ev.servo_kind;
      ev.servo_kind = (sk === 'capi' || sk === 'manual') ? sk : 'amidala';
      ev.board = sanitizeText(ev.board, MAX_BOARD);
      ev.id = clampInt(ev.id, ev.servo_kind === 'manual' ? 1 : 0, ev.servo_kind === 'manual' ? 65535 : 254, ev.servo_kind === 'manual' ? 1 : 0);
      ev.start_pct = clampInt(ev.start_pct, -1, 100, -1);
      ev.end_pct = clampInt(ev.end_pct, 0, 100, 100);
      ev.easing = EASING_OPTIONS.indexOf(ev.easing) >= 0 ? ev.easing : 'linear';
      if (ev.duration_ms === 0) ev.duration_ms = 600;
    } else if (ev.type === 'servo_group') {
      ev.group = sanitizeText(ev.group, MAX_ARG);
      ev.start_pct = clampInt(ev.start_pct, -1, 100, -1);
      ev.end_pct = clampInt(ev.end_pct, 0, 100, 100);
      ev.easing = EASING_OPTIONS.indexOf(ev.easing) >= 0 ? ev.easing : 'linear';
      ev.stagger_ms = clampInt(ev.stagger_ms, 0, 5000, 0);
      var rm = String(ev.rand_mode || 'none');
      ev.rand_mode = RAND_MODES.indexOf(rm) >= 0 ? rm : 'none';
      ev.rand_count = clampInt(ev.rand_count, 0, 24, 0);
      ev.rand_min_pct = clampInt(ev.rand_min_pct, 0, 100, ev.rand_mode === 'flutter' ? 50 : 0);
      ev.rand_max_pct = clampInt(ev.rand_max_pct, 0, 100, 100);
      ev.rand_stagger_max_ms = clampInt(ev.rand_stagger_max_ms, 0, 5000, 0);
      ev.rand_speed_ms = clampInt(ev.rand_speed_ms, 0, 60000, ev.rand_mode === 'flutter' ? 200 : 0);
      if (ev.duration_ms === 0) ev.duration_ms = ev.rand_mode === 'flutter' ? 1500 : 600;
    } else if (ev.type === 'dome') {
      ev.op = DOME_OPS.indexOf(ev.op) >= 0 ? ev.op : 'goto';
      if (ev.op === 'goto') ev.arg = clampInt(ev.arg, 0, 359, 0);
      else if (ev.op === 'turn') {
        ev.arg = clampInt(ev.arg, -359, 359, 45);
        if (ev.arg === 0) ev.arg = 45;
      } else if (ev.op === 'pause') {
        ev.arg = clampInt(ev.arg, 1, 300, 5);
      } else {
        ev.arg = 0;
      }
    } else if (ev.type === 'servo_op') {
      ev.op = ev.op === 'relax' ? 'relax' : 'home';
      ev.board = sanitizeText(ev.board || '*', MAX_BOARD) || '*';
      if (ev.duration_ms === 0) ev.duration_ms = 300;
    } else if (ev.type === 'axis') {
      var aOps = { move: 1, rel: 1, vel: 1, home: 1, stop: 1 };
      ev.op = aOps[ev.op] ? ev.op : 'move';
      ev.board = sanitizeText(ev.board || '', MAX_BOARD);
      if (ev.index === '*' || ev.index === 255) {
        ev.index = (ev.op === 'home' || ev.op === 'stop') ? '*' : 0;
      } else {
        ev.index = clampInt(ev.index, 0, 254, 0);
      }
      if (ev.op === 'vel') {
        ev.value = clampInt(ev.value, -100, 100, 0);
      } else {
        ev.value = clampInt(ev.value, -2147483648, 2147483647, 0);
      }
      ev.speed = (ev.speed === null || ev.speed === undefined || ev.speed === '' || Number(ev.speed) < 0)
        ? null : clampInt(ev.speed, 0, 100, 0);
      if (ev.duration_ms === 0) ev.duration_ms = (ev.op === 'stop') ? 300 : 1200;
    } else if (ev.type === 'light') {
      var lOps = { power: 1, bright: 1, color: 1, mode: 1 };
      ev.op = lOps[ev.op] ? ev.op : 'power';
      ev.board = sanitizeText(ev.board || '', MAX_BOARD);
      if (ev.index === '*' || ev.index === 255) {
        ev.index = (ev.op === 'mode') ? 0 : '*';
      } else {
        ev.index = clampInt(ev.index, 0, 254, 0);
      }
      if (ev.op === 'power') {
        ev.value = (ev.value === 0 || ev.value === '0' || ev.value === false) ? 0 : 1;
      } else if (ev.op === 'bright') {
        ev.value = clampInt(ev.value, 0, 100, 100);
      } else if (ev.op === 'color') {
        var hx = String(ev.value || 'FFFFFF').replace(/^#/, '').toUpperCase();
        ev.value = /^[0-9A-F]{6}$/.test(hx) ? hx : 'FFFFFF';
      } else if (ev.op === 'mode') {
        if (String(ev.value).toUpperCase() === 'R' || ev.value === -1) ev.value = 'R';
        else ev.value = clampInt(ev.value, 0, 254, 0);
      }
      if (ev.duration_ms === 0) ev.duration_ms = 500;
    } else if (ev.type === 'capi') {
      ev.board = sanitizeText(ev.board, MAX_BOARD);
      ev.cmd = sanitizeText(ev.cmd, MAX_ARG);
    } else if (ev.type === 'bridge') {
      // The text goes to the device untouched, so '|' is kept (like serial),
      // and Amidala's own command rules don't apply to it.
      // Both are required by the firmware (sequence_store.h), so never empty.
      ev.bridge = sanitizeText(ev.bridge, MAX_BRIDGE_LABEL) || 'bridge-label';
      ev.eol = BRIDGE_EOLS.indexOf(ev.eol) >= 0 ? ev.eol : 'auto';
      ev.cmd = sanitizeCommandText(ev.cmd, MAX_ARG) || 'text';
    } else {
      ev.type = 'serial';
      ev.cmd = sanitizeCommandText(ev.cmd, MAX_ARG);
    }
    return ev;
  }

  function normalizeSequence(seq) {
    var src = seq || {};
    var out = {
      name: sanitizeText(String(src.name || 'Untitled').trim(), MAX_SEQ_NAME) || 'Untitled',
      home_on_stop: !!src.home_on_stop,
      relax_on_end: !!src.relax_on_end,
      tracks: [],
      loops: [],
      events: []
    };

    var rawTracks = Array.isArray(src.tracks) ? src.tracks : [];
    var highestTrack = 1;
    rawTracks.forEach(function (t) {
      if (t && typeof t.index === 'number' && t.index > highestTrack && t.index < MAX_TRACKS) {
        highestTrack = t.index;
      }
    });
    (src.events || []).forEach(function (ev) {
      if (ev && typeof ev.track === 'number' && ev.track > highestTrack && ev.track < MAX_TRACKS) {
        highestTrack = ev.track;
      }
    });

    for (var ti = 0; ti <= highestTrack; ti++) {
      var found = null;
      for (var ri = 0; ri < rawTracks.length; ri++) {
        if (rawTracks[ri] && rawTracks[ri].index === ti) { found = rawTracks[ri]; break; }
      }
      var fallbackName = ti === 0 ? 'Audio' : ('Animation ' + ti);
      var tName = ti === 0 ? 'Audio' : (sanitizeText(found && found.name, MAX_TRACK_NAME).trim() || fallbackName);
      out.tracks.push({
        index: ti,
        kind: ti === 0 ? 'audio' : 'anim',
        name: tName
      });
    }

    var rawLoops = Array.isArray(src.loops) ? src.loops : [];
    var normLoops = [];
    rawLoops.forEach(function (l) {
      var nl = normalizeLoop(l);
      if (!nl) return;
      if (normLoops.length >= MAX_LOOPS) return;
      if (hasLoopOverlap(normLoops, nl.start_ms, nl.end_ms, null)) return;
      normLoops.push(nl);
    });
    normLoops.sort(function (a, b) { return a.start_ms - b.start_ms; });
    out.loops = normLoops;

    var rawEvents = Array.isArray(src.events) ? src.events.slice(0, MAX_EVENTS) : [];
    rawEvents.forEach(function (ev) {
      out.events.push(normalizeEvent(ev, out.tracks.length));
    });
    out.events.sort(function (a, b) { return a.start_ms - b.start_ms; });
    return out;
  }

  function sortEvents(seq) {
    if (!seq || !Array.isArray(seq.events)) return seq;
    seq.events.sort(function (a, b) { return a.start_ms - b.start_ms; });
    return seq;
  }

  function normalizeLoop(raw) {
    if (!raw) return null;
    var st = clampInt(raw.start_ms, 0, 86400000, -1);
    var en = clampInt(raw.end_ms, 0, 86400000, -1);
    if (st < 0 || en <= st || (en - st) < MIN_LOOP_SPAN_MS) return null;
    var cnt = clampInt(raw.count, MIN_LOOP_COUNT, MAX_LOOP_COUNT, MIN_LOOP_COUNT);
    var lbl = sanitizeText(raw.label, MAX_LABEL).trim() || ('Loop x' + cnt);
    return {
      _id: raw._id || uid(),
      start_ms: st,
      end_ms: en,
      count: cnt,
      label: lbl
    };
  }

  function hasLoopOverlap(loops, startMs, endMs, excludeId) {
    var arr = Array.isArray(loops) ? loops : [];
    for (var i = 0; i < arr.length; i++) {
      var l = arr[i];
      if (!l || (excludeId && l._id === excludeId)) continue;
      if (startMs < l.end_ms && endMs > l.start_ms) return true;
    }
    return false;
  }

  function addLoopRegion(seq, startMs, endMs, count, label) {
    if (!seq) return { ok: false, reason: 'No sequence' };
    if (!Array.isArray(seq.loops)) seq.loops = [];
    if (seq.loops.length >= MAX_LOOPS) {
      return { ok: false, reason: 'Maximum ' + MAX_LOOPS + ' loop regions reached' };
    }
    var lp = normalizeLoop({ start_ms: startMs, end_ms: endMs, count: count || 2, label: label || '' });
    if (!lp) return { ok: false, reason: 'Invalid loop range' };
    if (hasLoopOverlap(seq.loops, lp.start_ms, lp.end_ms, null)) {
      return { ok: false, reason: 'Loop regions cannot overlap' };
    }
    seq.loops.push(lp);
    seq.loops.sort(function (a, b) { return a.start_ms - b.start_ms; });
    return { ok: true, loop: lp };
  }

  function removeLoopRegion(seq, loopId) {
    if (!seq || !Array.isArray(seq.loops)) return false;
    var before = seq.loops.length;
    seq.loops = seq.loops.filter(function (l) { return l._id !== loopId; });
    return seq.loops.length !== before;
  }

  function moveLoopRegion(seq, loopId, desiredStartMs) {
    if (!seq || !Array.isArray(seq.loops)) return { ok: false, reason: 'No loop' };
    var lp = null;
    for (var i = 0; i < seq.loops.length; i++) {
      if (seq.loops[i] && seq.loops[i]._id === loopId) { lp = seq.loops[i]; break; }
    }
    if (!lp) return { ok: false, reason: 'Loop not found' };
    var span = lp.end_ms - lp.start_ms;
    var candSt = Math.max(0, Math.round(desiredStartMs));
    var candEn = candSt + span;
    if (hasLoopOverlap(seq.loops, candSt, candEn, loopId)) {
      return { ok: false, reason: 'Loop regions cannot overlap' };
    }
    lp.start_ms = candSt;
    lp.end_ms = candEn;
    seq.loops.sort(function (a, b) { return a.start_ms - b.start_ms; });
    return { ok: true, start_ms: candSt, end_ms: candEn };
  }

  function wallShiftBefore(loops, timelineMs) {
    var arr = Array.isArray(loops) ? loops : [];
    var extra = 0;
    for (var i = 0; i < arr.length; i++) {
      var l = arr[i];
      if (l && l.end_ms <= timelineMs) {
        extra += (l.count - 1) * (l.end_ms - l.start_ms);
      }
    }
    return extra;
  }

  function wallToTimeline(seq, elapsedMs) {
    var loops = (seq && Array.isArray(seq.loops)) ? seq.loops : [];
    var el = Math.max(0, Number(elapsedMs || 0));
    var priorExtra = 0;
    for (var i = 0; i < loops.length; i++) {
      var l = loops[i];
      var loopWallStart = l.start_ms + priorExtra;
      var span = l.end_ms - l.start_ms;
      var loopWallTotal = span * l.count;
      if (el < loopWallStart) {
        return { timelineMs: el - priorExtra, loopIndex: -1, loopIter: 0, loopCount: 0 };
      }
      if (el < loopWallStart + loopWallTotal) {
        var into = el - loopWallStart;
        return {
          timelineMs: l.start_ms + (into % span),
          loopIndex: i,
          loopIter: Math.floor(into / span),
          loopCount: l.count
        };
      }
      priorExtra += (l.count - 1) * span;
    }
    return { timelineMs: Math.max(0, el - priorExtra), loopIndex: -1, loopIter: 0, loopCount: 0 };
  }

  function timelineDurationMs(seq) {
    if (!seq) return 0;
    var maxEnd = 0;
    (seq.events || []).forEach(function (ev) {
      var end = (ev.start_ms || 0) + effectiveDurationMs(ev);
      if (end > maxEnd) maxEnd = end;
    });
    (seq.loops || []).forEach(function (l) {
      if (l && l.end_ms > maxEnd) maxEnd = l.end_ms;
    });
    return maxEnd;
  }

  function totalDurationMs(seq) {
    if (!seq) return 0;
    var loops = Array.isArray(seq.loops) ? seq.loops : [];
    var events = Array.isArray(seq.events) ? seq.events : [];
    var maxEnd = 0;
    for (var li = 0; li < loops.length; li++) {
      var l = loops[li];
      var lEnd = l.start_ms + wallShiftBefore(loops, l.start_ms) + l.count * (l.end_ms - l.start_ms);
      if (lEnd > maxEnd) maxEnd = lEnd;
    }
    for (var i = 0; i < events.length; i++) {
      var ev = events[i];
      var wallStart = 0;
      var inLoop = false;
      for (var j = 0; j < loops.length; j++) {
        var lj = loops[j];
        if (ev.start_ms >= lj.start_ms && ev.start_ms < lj.end_ms) {
          var prior = wallShiftBefore(loops, lj.start_ms);
          var repOffset = isAudioEvent(ev) ? 0 : (lj.count - 1) * (lj.end_ms - lj.start_ms);
          wallStart = lj.start_ms + prior + repOffset + (ev.start_ms - lj.start_ms);
          inLoop = true;
          break;
        }
      }
      if (!inLoop) {
        wallStart = (ev.start_ms || 0) + wallShiftBefore(loops, ev.start_ms || 0);
      }
      var end = wallStart + effectiveDurationMs(ev);
      if (end > maxEnd) maxEnd = end;
    }
    return maxEnd;
  }

  function rippleShiftLoops(loops, fromMs, deltaMs) {
    var pivot = Math.max(0, Math.round(fromMs || 0));
    var delta = Math.round(deltaMs || 0);
    return (loops || []).map(function (l) {
      var copy = Object.assign({}, l);
      if (copy.start_ms >= pivot) {
        copy.start_ms = Math.max(0, copy.start_ms + delta);
        copy.end_ms = Math.max(copy.start_ms + MIN_LOOP_SPAN_MS, copy.end_ms + delta);
      }
      return copy;
    });
  }

  function addAnimationTrack(seq, name) {
    if (!seq || !Array.isArray(seq.tracks)) return { ok: false, reason: 'No sequence' };
    if (seq.tracks.length >= MAX_TRACKS) {
      return { ok: false, reason: 'Maximum ' + (MAX_TRACKS - 1) + ' animation tracks reached' };
    }
    var idx = seq.tracks.length;
    var label = sanitizeText((name || ('Animation ' + idx)).trim(), MAX_TRACK_NAME) || ('Animation ' + idx);
    seq.tracks.push({ index: idx, kind: 'anim', name: label });
    return { ok: true, index: idx };
  }

  function renameTrack(seq, idx, name) {
    if (!seq || idx <= 0 || idx >= seq.tracks.length) return { ok: false, reason: 'Invalid track' };
    var clean = sanitizeText(String(name || '').trim(), MAX_TRACK_NAME);
    if (!clean) return { ok: false, reason: 'Track name cannot be empty' };
    seq.tracks[idx].name = clean;
    return { ok: true };
  }

  function removeAnimationTrack(seq, idx) {
    if (!seq || !Array.isArray(seq.tracks)) return { ok: false, reason: 'No sequence' };
    if (idx <= 0 || idx >= seq.tracks.length) return { ok: false, reason: 'Cannot delete audio track' };
    if (seq.tracks.length <= 2) return { ok: false, reason: 'Keep at least one animation track' };

    seq.tracks.splice(idx, 1);
    for (var i = 0; i < seq.tracks.length; i++) {
      seq.tracks[i].index = i;
    }
    var kept = [];
    for (var j = 0; j < seq.events.length; j++) {
      var ev = seq.events[j];
      if (ev.track === idx) continue;
      if (ev.track > idx) ev.track -= 1;
      kept.push(ev);
    }
    seq.events = kept;
    return { ok: true };
  }

  function audioSpanMs(ev) {
    if (!ev) return DEFAULT_UNKNOWN_DUR_MS;
    var d = clampInt(ev.duration_ms, 0, 86400000, 0);
    if (d > 0) return d;
    return ev.type === 'audio_emote' ? DEFAULT_EMOTE_DUR_MS : DEFAULT_UNKNOWN_DUR_MS;
  }

  function audioIntervals(events, excludeId) {
    var list = [];
    (events || []).forEach(function (ev) {
      if (!ev || !isAudioEvent(ev)) return;
      if (excludeId && ev._id === excludeId) return;
      var st = clampInt(ev.start_ms, 0, 86400000, 0);
      var dur = audioSpanMs(ev);
      list.push({ start: st, end: st + dur, id: ev._id });
    });
    list.sort(function (a, b) { return a.start - b.start; });
    return list;
  }

  function hasAudioOverlap(events, startMs, durationMs, excludeId) {
    var st = Math.max(0, Math.round(startMs || 0));
    var dur = Math.max(1, Math.round(durationMs || DEFAULT_UNKNOWN_DUR_MS));
    var en = st + dur;
    var list = audioIntervals(events, excludeId);
    for (var i = 0; i < list.length; i++) {
      if (st < list[i].end && en > list[i].start) return true;
    }
    return false;
  }

  // Prevents overlaps on Track 0: returns the closest non-overlapping start >= 0
  // to desiredStartMs (checking 0, right edges, and left edges).
  function resolveAudioStart(events, desiredStartMs, durationMs, excludeId) {
    var desired = Math.max(0, Math.round(desiredStartMs || 0));
    var dur = Math.max(1, Math.round(durationMs || DEFAULT_UNKNOWN_DUR_MS));
    var list = audioIntervals(events, excludeId);

    function fits(s) {
      if (s < 0 || s > 86400000) return false;
      var e = s + dur;
      for (var i = 0; i < list.length; i++) {
        if (s < list[i].end && e > list[i].start) return false;
      }
      return true;
    }

    if (fits(desired)) return { ok: true, startMs: desired, shifted: false };

    var candidates = [0];
    for (var i = 0; i < list.length; i++) {
      candidates.push(list[i].end);
      if (list[i].start - dur >= 0) candidates.push(list[i].start - dur);
    }

    var best = null;
    var bestDist = Infinity;
    for (var c = 0; c < candidates.length; c++) {
      var cand = candidates[c];
      if (!fits(cand)) continue;
      var dist = Math.abs(cand - desired);
      if (dist < bestDist || (dist === bestDist && cand > best)) {
        best = cand;
        bestDist = dist;
      }
    }
    if (best === null) return { ok: false, startMs: desired, shifted: false };
    return { ok: true, startMs: best, shifted: best !== desired };
  }

  function collectSnapTargets(seq, opts) {
    if (!seq) return [];
    var exEv = opts && opts.excludeEventId;
    var exLp = opts && opts.excludeLoopId;
    var map = {};
    (seq.events || []).forEach(function (ev) {
      if (!ev || (exEv && ev._id === exEv)) return;
      var st = Math.max(0, Math.round(ev.start_ms || 0));
      var en = st + Math.max(100, Math.round(visualDurationMs(ev) || 0));
      map[st] = true;
      map[en] = true;
    });
    (seq.loops || []).forEach(function (lp) {
      if (!lp || (exLp && lp._id === exLp)) return;
      map[Math.max(0, Math.round(lp.start_ms || 0))] = true;
      map[Math.max(0, Math.round(lp.end_ms || 0))] = true;
    });
    return Object.keys(map).map(Number).sort(function (a, b) { return a - b; });
  }

  function jumpClipEdge(seq, currentMs, direction) {
    var cur = Math.max(0, Math.round(currentMs || 0));
    var edges = collectSnapTargets(seq);
    var map = { 0: true };
    var tlEnd = Math.round(timelineDurationMs(seq) || 0);
    if (tlEnd > 0) map[tlEnd] = true;
    edges.forEach(function (t) { map[t] = true; });
    var sorted = Object.keys(map).map(Number).sort(function (a, b) { return a - b; });
    if (direction < 0) {
      var prev = 0;
      for (var i = 0; i < sorted.length; i++) {
        if (sorted[i] < cur) prev = sorted[i];
        else break;
      }
      return prev;
    }
    if (direction > 0) {
      for (var j = 0; j < sorted.length; j++) {
        if (sorted[j] > cur) return sorted[j];
      }
      return cur;
    }
    return cur;
  }

  function snapTime(ms, playheadMs, gridMs, snapThresholdMs, extraTargets) {
    var val = Math.max(0, Math.round(ms || 0));
    var thr = typeof snapThresholdMs === 'number' ? snapThresholdMs : 120;
    var bestDist = thr + 1;
    var bestMs = null;
    var snappedToPlayhead = false;
    var snappedToEdge = false;

    if (typeof playheadMs === 'number') {
      var ph = Math.max(0, Math.round(playheadMs));
      var dPh = Math.abs(val - ph);
      if (dPh <= thr) {
        bestDist = dPh;
        bestMs = ph;
        snappedToPlayhead = true;
        snappedToEdge = false;
      }
    }
    if (Array.isArray(extraTargets)) {
      for (var i = 0; i < extraTargets.length; i++) {
        var t = Math.max(0, Math.round(extraTargets[i]));
        var d = Math.abs(val - t);
        if (d < bestDist) {
          bestDist = d;
          bestMs = t;
          snappedToPlayhead = false;
          snappedToEdge = true;
        }
      }
    }
    if (bestMs !== null) {
      return { ms: bestMs, snappedToPlayhead: snappedToPlayhead, snappedToEdge: snappedToEdge, snapLineMs: bestMs };
    }
    if (gridMs && gridMs > 0) {
      var q = Math.round(val / gridMs) * gridMs;
      return { ms: Math.max(0, q), snappedToPlayhead: false, snappedToEdge: false, snapLineMs: null };
    }
    return { ms: val, snappedToPlayhead: false, snappedToEdge: false, snapLineMs: null };
  }

  // Shifts every event with start_ms >= fromMs by deltaMs.
  // Negative deltas clamp so no shifted event crosses 0 and no shifted audio
  // clip overlaps any unshifted audio clip before fromMs.
  function rippleShift(events, fromMs, deltaMs) {
    var list = (events || []).map(function (ev) { return Object.assign({}, ev); });
    var pivot = Math.max(0, Math.round(fromMs || 0));
    var delta = Math.round(deltaMs || 0);
    if (!delta) {
      return { events: list, appliedDeltaMs: 0, clamped: false, movedCount: 0 };
    }

    var moving = [];
    var fixedAudioEnd = 0;
    var minMovingStart = Infinity;
    var minMovingAudioStart = Infinity;

    for (var i = 0; i < list.length; i++) {
      var ev = list[i];
      if (ev.start_ms >= pivot) {
        moving.push(ev);
        if (ev.start_ms < minMovingStart) minMovingStart = ev.start_ms;
        if (isAudioEvent(ev) && ev.start_ms < minMovingAudioStart) {
          minMovingAudioStart = ev.start_ms;
        }
      } else if (isAudioEvent(ev)) {
        var end = ev.start_ms + audioSpanMs(ev);
        if (end > fixedAudioEnd) fixedAudioEnd = end;
      }
    }

    if (!moving.length) {
      return { events: list, appliedDeltaMs: 0, clamped: false, movedCount: 0 };
    }

    var applied = delta;
    if (delta < 0) {
      var floor = -minMovingStart;
      if (minMovingAudioStart < Infinity) {
        var audioFloor = fixedAudioEnd - minMovingAudioStart;
        if (audioFloor > floor) floor = audioFloor;
      }
      if (applied < floor) applied = Math.min(0, floor);
    }

    for (var j = 0; j < moving.length; j++) {
      moving[j].start_ms = Math.max(0, moving[j].start_ms + applied);
    }
    list.sort(function (a, b) { return a.start_ms - b.start_ms; });
    return {
      events: list,
      appliedDeltaMs: applied,
      clamped: applied !== delta,
      movedCount: moving.length
    };
  }

  function forwardGroupIds(events, fromMs) {
    var pivot = Math.max(0, Math.round(fromMs || 0));
    var ids = [];
    (events || []).forEach(function (ev) {
      if (ev && ev.start_ms >= pivot && ev._id !== undefined && ev._id !== null) {
        ids.push(ev._id);
      }
    });
    return ids;
  }

  function isTextEntryElement(el) {
    if (!el) return false;
    if (el.isContentEditable) return true;
    var tag = String(el.tagName || '').toUpperCase();
    if (tag === 'TEXTAREA' || tag === 'SELECT') return true;
    if (tag === 'INPUT') {
      var tp = String(el.type || 'text').toLowerCase();
      return tp !== 'button' && tp !== 'submit' && tp !== 'reset' &&
        tp !== 'checkbox' && tp !== 'radio' && tp !== 'range' &&
        tp !== 'file' && tp !== 'color' && tp !== 'image' && tp !== 'hidden';
    }
    return false;
  }

  function serializeSequence(seq) {
    var s = normalizeSequence(seq);
    var lines = ['seq=' + s.name];
    if (s.home_on_stop) lines.push('opt=home_on_stop|1');
    if (s.relax_on_end) lines.push('opt=relax_on_end|1');
    s.tracks.forEach(function (t) {
      lines.push('track=' + t.index + '|' + (t.kind === 'audio' ? 'audio' : 'anim') + '|' + sanitizeText(t.name, MAX_TRACK_NAME));
    });
    (s.loops || []).forEach(function (l) {
      lines.push('loop=' + l.start_ms + '|' + l.end_ms + '|' + l.count + '|' + sanitizeText(l.label, MAX_LABEL));
    });
    s.events.forEach(function (e) {
      var base = 'ev=' + e.track + '|' + e.start_ms + '|' + e.duration_ms + '|' + e.type + '|';
      var lbl = sanitizeText(e.label, MAX_LABEL);
      if (e.type === 'audio_native') {
        lines.push(base + sanitizeText(e.ref, MAX_ARG) + '|' + lbl);
      } else if (e.type === 'audio_hcr') {
        lines.push(base + (e.ch === 'B' ? 'B' : 'A') + '|' + clampInt(e.wav, 0, 9999, 0) + '|' + lbl);
      } else if (e.type === 'audio_emote') {
        lines.push(base + clampInt(e.emotion, 0, 4, 0) + '|' + clampInt(e.level, 0, 1, 0) + '|' + lbl);
      } else if (e.type === 'servo') {
        lines.push(base + e.servo_kind + '|' + sanitizeText(e.board, MAX_BOARD) + '|' +
          e.id + '|' + e.start_pct + '|' + e.end_pct + '|' + e.easing + '|' + lbl);
      } else if (e.type === 'servo_group') {
        var sgLine = base + sanitizeText(e.group, MAX_ARG) + '|' + e.start_pct + '|' +
          e.end_pct + '|' + e.easing + '|' + clampInt(e.stagger_ms, 0, 5000, 0) + '|' + lbl;
        if (e.rand_mode && e.rand_mode !== 'none') {
          sgLine += '|' + e.rand_mode + '|' + clampInt(e.rand_count, 0, 24, 0) + '|' +
            clampInt(e.rand_min_pct, 0, 100, 0) + '|' + clampInt(e.rand_max_pct, 0, 100, 100) + '|' +
            clampInt(e.rand_stagger_max_ms, 0, 5000, 0) + '|' + clampInt(e.rand_speed_ms, 0, 60000, 0);
        }
        lines.push(sgLine);
      } else if (e.type === 'dome') {
        lines.push(base + e.op + '|' + e.arg + '|' + lbl);
      } else if (e.type === 'servo_op') {
        lines.push(base + (e.op === 'relax' ? 'relax' : 'home') + '|' + sanitizeText(e.board || '*', MAX_BOARD) + '|' + lbl);
      } else if (e.type === 'axis') {
        var axIdx = (e.index === '*' || e.index === 255) ? '*' : clampInt(e.index, 0, 254, 0);
        var axSpd = (e.speed === null || e.speed === undefined || e.speed < 0) ? -1 : clampInt(e.speed, 0, 100, 0);
        lines.push(base + sanitizeText(e.board || '', MAX_BOARD) + '|' + axIdx + '|' + e.op + '|' +
          clampInt(e.value, -2147483648, 2147483647, 0) + '|' + axSpd + '|' + lbl);
      } else if (e.type === 'light') {
        var ltIdx = (e.index === '*' || e.index === 255) ? '*' : clampInt(e.index, 0, 254, 0);
        var ltVal = e.op === 'color' ? String(e.value || 'FFFFFF').replace(/^#/, '').toUpperCase()
                  : e.op === 'mode' && String(e.value).toUpperCase() === 'R' ? 'R'
                  : String(clampInt(e.value, 0, e.op === 'power' ? 1 : (e.op === 'bright' ? 100 : 254), 0));
        lines.push(base + sanitizeText(e.board || '', MAX_BOARD) + '|' + ltIdx + '|' + e.op + '|' + ltVal + '|' + lbl);
      } else if (e.type === 'capi') {
        lines.push(base + sanitizeText(e.board, MAX_BOARD) + '|' + sanitizeText(e.cmd, MAX_ARG) + '|' + lbl);
      } else if (e.type === 'bridge') {
        lines.push(base + e.bridge + '|' + e.eol + '|' + e.cmd + '|' + lbl);
      } else {
        lines.push(base + sanitizeCommandText(e.cmd, MAX_ARG) + '|' + lbl);
      }
    });
    return lines.join('\n') + '\n';
  }

  function serializeAll(sequences) {
    var out = ['# Amidala sequences (/sequences.txt)'];
    (sequences || []).forEach(function (s) {
      out.push(serializeSequence(s).replace(/\n$/, ''));
    });
    return out.join('\n') + '\n';
  }

  function parseText(text) {
    var seqs = [];
    var cur = null;
    var lines = String(text || '').split(/\r?\n/);
    for (var i = 0; i < lines.length; i++) {
      var line = lines[i].trim();
      if (!line || line.charAt(0) === '#') continue;
      if (line.indexOf('seq=') === 0) {
        cur = createEmptySequence(line.slice(4));
        seqs.push(cur);
      } else if (cur && line.indexOf('opt=') === 0) {
        var op = line.slice(4).split('|');
        if (op.length === 2) {
          if (op[0] === 'home_on_stop') cur.home_on_stop = op[1] === '1';
          else if (op[0] === 'relax_on_end') cur.relax_on_end = op[1] === '1';
          // Legacy opt=pause_dome and opt=on_stop are silently ignored.
        }
      } else if (cur && line.indexOf('track=') === 0) {
        var tp = line.slice(6).split('|');
        if (tp.length === 3) {
          var ti = parseInt(tp[0], 10);
          if (ti >= 0 && ti < MAX_TRACKS) {
            while (cur.tracks.length <= ti) {
              var ni = cur.tracks.length;
              cur.tracks.push({ index: ni, kind: ni === 0 ? 'audio' : 'anim', name: ni === 0 ? 'Audio' : ('Animation ' + ni) });
            }
            cur.tracks[ti] = { index: ti, kind: tp[1] === 'audio' ? 'audio' : 'anim', name: tp[2] };
          }
        }
      } else if (cur && line.indexOf('loop=') === 0) {
        var lp = line.slice(5).split('|');
        if (lp.length === 4) {
          var nl = normalizeLoop({
            start_ms: parseInt(lp[0], 10),
            end_ms: parseInt(lp[1], 10),
            count: parseInt(lp[2], 10),
            label: lp[3]
          });
          if (nl) cur.loops.push(nl);
        }
      } else if (cur && line.indexOf('ev=') === 0) {
        var p = line.slice(3).split('|');
        if (p.length >= 6) {
          var kind = p[3];
          var ev = {
            _id: uid(),
            track: parseInt(p[0], 10),
            start_ms: parseInt(p[1], 10),
            duration_ms: parseInt(p[2], 10),
            type: kind,
            label: kind === 'servo_group' && p.length >= 10 ? p[9] : p[p.length - 1]
          };
          if (kind === 'audio_native' && p.length === 6) {
            ev.ref = p[4];
          } else if (kind === 'audio_hcr' && p.length === 7) {
            ev.ch = p[4]; ev.wav = parseInt(p[5], 10);
          } else if (kind === 'audio_emote' && p.length === 7) {
            ev.emotion = parseInt(p[4], 10); ev.level = parseInt(p[5], 10);
          } else if (kind === 'servo' && p.length === 11) {
            ev.servo_kind = p[4]; ev.board = p[5]; ev.id = parseInt(p[6], 10);
            ev.start_pct = parseInt(p[7], 10); ev.end_pct = parseInt(p[8], 10); ev.easing = p[9];
          } else if (kind === 'servo_group' && (p.length === 10 || p.length === 16)) {
            ev.group = p[4]; ev.start_pct = parseInt(p[5], 10); ev.end_pct = parseInt(p[6], 10);
            ev.easing = p[7]; ev.stagger_ms = parseInt(p[8], 10);
            if (p.length === 16) {
              if (RAND_MODES.indexOf(p[10]) < 0) continue;
              ev.rand_mode = p[10];
              ev.rand_count = parseInt(p[11], 10);
              ev.rand_min_pct = parseInt(p[12], 10);
              ev.rand_max_pct = parseInt(p[13], 10);
              ev.rand_stagger_max_ms = parseInt(p[14], 10);
              ev.rand_speed_ms = parseInt(p[15], 10);
            }
          } else if (kind === 'dome' && p.length === 7) {
            ev.op = p[4]; ev.arg = parseInt(p[5], 10);
          } else if (kind === 'servo_op' && p.length === 7) {
            ev.op = p[4]; ev.board = p[5];
          } else if (kind === 'axis' && p.length === 10) {
            ev.board = p[4];
            ev.index = p[5] === '*' ? '*' : parseInt(p[5], 10);
            ev.op = p[6];
            ev.value = parseInt(p[7], 10);
            var parsedSpd = parseInt(p[8], 10);
            ev.speed = (isNaN(parsedSpd) || parsedSpd < 0) ? null : parsedSpd;
          } else if (kind === 'light' && p.length === 9) {
            ev.board = p[4];
            ev.index = p[5] === '*' ? '*' : parseInt(p[5], 10);
            ev.op = p[6];
            if (ev.op === 'color') ev.value = String(p[7]).replace(/^#/, '').toUpperCase();
            else if (ev.op === 'mode' && String(p[7]).toUpperCase() === 'R') ev.value = 'R';
            else ev.value = parseInt(p[7], 10);
          } else if (kind === 'capi' && p.length === 7) {
            ev.board = p[4]; ev.cmd = p[5];
          } else if (kind === 'serial' && p.length >= 6) {
            ev.cmd = p.slice(4, p.length - 1).join('|');
          } else if (kind === 'bridge' && p.length >= 8) {
            ev.bridge = p[4]; ev.eol = p[5];
            ev.cmd = p.slice(6, p.length - 1).join('|');
          } else {
            continue;
          }
          cur.events.push(normalizeEvent(ev, MAX_TRACKS));
        }
      }
    }
    return seqs.map(normalizeSequence);
  }

  function formatTime(ms) {
    var s = Math.max(0, Number(ms || 0)) / 1000;
    var mins = Math.floor(s / 60);
    var rem = s - mins * 60;
    if (mins > 0) {
      return mins + ':' + (rem < 10 ? '0' : '') + rem.toFixed(1);
    }
    return s.toFixed(1) + 's';
  }

  function clipSummary(ev) {
    if (!ev) return '';
    if (ev.type === 'audio_native') return ev.ref || 'Native sound';
    if (ev.type === 'audio_hcr') return 'HCR Ch ' + (ev.ch === 'B' ? 'B' : 'A') + ' · #' + ev.wav;
    if (ev.type === 'audio_emote') {
      var emo = HCR_EMOTIONS[ev.emotion] || 'Emote';
      var lvl = HCR_LEVELS[ev.level] || '';
      return emo + (lvl ? ' (' + lvl + ')' : '') + ' · ~' + formatTime(effectiveDurationMs(ev));
    }
    if (ev.type === 'servo') {
      var fromTxt = (ev.start_pct !== undefined && ev.start_pct >= 0) ? (ev.start_pct + '%') : 'now';
      return fromTxt + ' \u2192 ' + ev.end_pct + '% · ' + (ev.easing || 'linear');
    }
    if (ev.type === 'servo_group') {
      if (ev.rand_mode === 'subset') {
        var nTxt = ev.rand_count > 0 ? ('Subset ' + ev.rand_count) : 'Shuffle all';
        return (ev.group || 'Group') + ' · ' + nTxt + ' · ' + ev.rand_min_pct + '\u2013' + ev.rand_max_pct + '%';
      }
      if (ev.rand_mode === 'flutter') {
        var spd = ev.rand_speed_ms > 0 ? ev.rand_speed_ms : 200;
        return (ev.group || 'Group') + ' · Flutter ' + ev.rand_min_pct + '\u2013' + ev.rand_max_pct + '% · ' + spd + 'ms';
      }
      var gFrom = (ev.start_pct !== undefined && ev.start_pct >= 0) ? (ev.start_pct + '%') : 'now';
      var stag = ev.stagger_ms > 0 ? (' · wave ' + ev.stagger_ms + 'ms') : '';
      return (ev.group || 'Group') + ': ' + gFrom + ' \u2192 ' + ev.end_pct + '% · ' + (ev.easing || 'linear') + stag;
    }
    if (ev.type === 'dome') {
      if (ev.op === 'goto') return 'Go to ' + ev.arg + '\u00b0';
      if (ev.op === 'turn') return 'Turn ' + (ev.arg > 0 ? '+' : '') + ev.arg + '\u00b0';
      if (ev.op === 'pause') return 'Pause ' + ev.arg + 's';
      return ev.op ? (ev.op.charAt(0).toUpperCase() + ev.op.slice(1)) : 'Dome';
    }
    if (ev.type === 'servo_op') {
      return (ev.op === 'relax' ? 'Relax ' : 'Home ') + ((ev.board && ev.board !== '*') ? ev.board : 'All Boards');
    }
    if (ev.type === 'axis') {
      var aLabel = (ev.board || 'AXIS') + ' ' + ((ev.index === '*' || ev.index === 255) ? 'All' : ('#' + ev.index));
      if (ev.op === 'move') return aLabel + ' \u2192 ' + ev.value + (ev.speed != null ? ' @' + ev.speed + '%' : '');
      if (ev.op === 'rel') return aLabel + ' ' + (ev.value >= 0 ? '+' : '') + ev.value + (ev.speed != null ? ' @' + ev.speed + '%' : '');
      if (ev.op === 'vel') return aLabel + ' vel ' + ev.value;
      if (ev.op === 'home') return 'Home ' + aLabel;
      return 'Stop ' + aLabel;
    }
    if (ev.type === 'light') {
      var lLabel = (ev.board || 'LIGHT') + ' ' + ((ev.index === '*' || ev.index === 255) ? 'All' : ('#' + ev.index));
      if (ev.op === 'power') return lLabel + ' ' + (Number(ev.value) ? 'On' : 'Off');
      if (ev.op === 'bright') return lLabel + ' ' + ev.value + '%';
      if (ev.op === 'color') return lLabel + ' #' + String(ev.value || 'FFFFFF').replace(/^#/, '').toUpperCase();
      return lLabel + ' ' + (String(ev.value).toUpperCase() === 'R' ? 'Random' : ('Mode ' + ev.value));
    }
    if (ev.type === 'capi') return (ev.board ? ev.board + ' · ' : '') + (ev.cmd || '');
    if (ev.type === 'bridge') return (ev.bridge || '?') + ' · ' + (ev.cmd || '');
    return ev.cmd || '';
  }

  // ---- Asset Bin builders from live /api/* payloads -----------------------

  function buildAudioAssets(cfg, soundsData, hcrWavsData) {
    var out = [];
    var hw = (cfg && cfg.audiohw) || 'native';
    var sounds = (soundsData && soundsData.sounds) || [];
    sounds.forEach(function (s) {
      if (!s || !s.name) return;
      var ref = s.folder ? (s.folder + '/' + s.name) : s.name;
      var hasDur = s.duration_ms != null && s.duration_ms > 0;
      var dur = hasDur ? clampInt(s.duration_ms, 100, 86400000, DEFAULT_UNKNOWN_DUR_MS) : DEFAULT_UNKNOWN_DUR_MS;
      out.push({
        id: 'aud_nat_' + ref,
        category: 'audio',
        kindLabel: s.folder || 'Sound',
        label: s.name,
        badge: formatTime(dur) + (hasDur ? '' : ' ~'),
        event: {
          track: 0,
          duration_ms: dur,
          type: 'audio_native',
          ref: ref,
          label: sanitizeText(s.name, MAX_LABEL)
        }
      });
    });

    var wavs = (hcrWavsData && hcrWavsData.wavs) || [];
    if (hw === 'hcr' || wavs.length > 0) {
      wavs.forEach(function (w) {
        if (!w || w.n == null) return;
        var dur = (w.ms != null && w.ms > 0) ? clampInt(w.ms, 100, 86400000, DEFAULT_UNKNOWN_DUR_MS) : DEFAULT_UNKNOWN_DUR_MS;
        var lbl = w.name || ('WAV #' + w.n);
        out.push({
          id: 'aud_hcr_' + w.n,
          category: 'audio',
          kindLabel: 'HCR WAV',
          label: lbl,
          badge: '#' + w.n + ' · ' + formatTime(dur),
          event: {
            track: 0,
            duration_ms: dur,
            type: 'audio_hcr',
            ch: 'A',
            wav: clampInt(w.n, 0, 9999, 0),
            label: sanitizeText(lbl, MAX_LABEL)
          }
        });
      });

      HCR_EMOTIONS.forEach(function (emo, ei) {
        HCR_LEVELS.forEach(function (lvl, li) {
          out.push({
            id: 'aud_emo_' + ei + '_' + li,
            category: 'audio',
            kindLabel: 'HCR Emote',
            label: emo + ' (' + lvl + ')',
            badge: '~1.0s',
            event: {
              track: 0,
              duration_ms: DEFAULT_EMOTE_DUR_MS,
              type: 'audio_emote',
              emotion: ei,
              level: li,
              label: sanitizeText(emo + ' ' + lvl, MAX_LABEL)
            }
          });
        });
      });

      var hcrControls = [
        { id: 'hcr_muse_off', lbl: 'HCR: Pause Muse', badge: 'AM,AUDIO', cmd: 'AM,AUDIO,MUSE,OFF' },
        { id: 'hcr_muse_on', lbl: 'HCR: Resume Muse', badge: 'AM,AUDIO', cmd: 'AM,AUDIO,MUSE,ON' },
        { id: 'hcr_stop', lbl: 'HCR: Stop Audio/Emote', badge: 'AM,AUDIO', cmd: 'AM,AUDIO,STOP' },
        { id: 'hcr_mute', lbl: 'HCR: Mute Toggle', badge: 'AM,AUDIO', cmd: 'AM,AUDIO,MUTE,TOGGLE' },
        { id: 'hcr_vol', lbl: 'HCR: Set Volume', badge: 'Vol 50', cmd: 'AM,AUDIO,VOL,50' }
      ];
      hcrControls.forEach(function (hc) {
        out.push({
          id: hc.id,
          category: 'audio',
          kindLabel: 'HCR Control',
          label: hc.lbl,
          badge: hc.badge,
          event: {
            track: 1,
            duration_ms: 200,
            type: 'serial',
            cmd: hc.cmd,
            label: sanitizeText(hc.lbl, MAX_LABEL)
          }
        });
      });
    }
    return out;
  }

  function buildServoAssets(servosData) {
    var out = [
      {
        id: 'srv_op_home_all',
        category: 'servo',
        kindLabel: 'All Boards',
        label: 'Home All Servos',
        badge: 'HOME',
        event: { track: 1, duration_ms: 300, type: 'servo_op', op: 'home', board: '*', label: 'Home All Servos' }
      },
      {
        id: 'srv_op_relax_all',
        category: 'servo',
        kindLabel: 'All Boards',
        label: 'Relax All Servos',
        badge: 'RELAX',
        event: { track: 1, duration_ms: 300, type: 'servo_op', op: 'relax', board: '*', label: 'Relax All Servos' }
      }
    ];
    var data = servosData || {};
    (data.groups || []).forEach(function (g) {
      if (!g || !g.name) return;
      var cnt = (g.members || []).length;
      out.push({
        id: 'srv_grp_' + g.name,
        category: 'servo',
        kindLabel: 'Servo Group',
        label: g.name,
        badge: 'GROUP · ' + cnt,
        event: {
          track: 1,
          duration_ms: 800,
          type: 'servo_group',
          group: sanitizeText(g.name, MAX_ARG),
          start_pct: -1,
          end_pct: 100,
          easing: 'ease-in-out',
          stagger_ms: 0,
          label: sanitizeText(g.name, MAX_LABEL)
        }
      });
    });
    (data.boards || []).forEach(function (b) {
      if (!b || !b.id) return;
      out.push({
        id: 'srv_op_home_' + b.id,
        category: 'servo',
        kindLabel: b.id,
        label: 'Home ' + b.id,
        badge: 'HOME',
        event: { track: 1, duration_ms: 300, type: 'servo_op', op: 'home', board: b.id, label: sanitizeText('Home ' + b.id, MAX_LABEL) }
      });
      out.push({
        id: 'srv_op_relax_' + b.id,
        category: 'servo',
        kindLabel: b.id,
        label: 'Relax ' + b.id,
        badge: 'RELAX',
        event: { track: 1, duration_ms: 300, type: 'servo_op', op: 'relax', board: b.id, label: sanitizeText('Relax ' + b.id, MAX_LABEL) }
      });
      (b.servos || []).forEach(function (s) {
        if (!s || s.index == null) return;
        var lbl = s.label || s.channel || ('Servo ' + s.index);
        out.push({
          id: 'srv_capi_' + b.id + '_' + s.index,
          category: 'servo',
          kindLabel: b.id,
          label: lbl,
          badge: s.channel || ('#' + s.index),
          event: {
            track: 1,
            duration_ms: 800,
            type: 'servo',
            servo_kind: 'capi',
            board: b.id,
            id: clampInt(s.index, 0, 254, 0),
            start_pct: -1,
            end_pct: 100,
            easing: 'ease-in-out',
            label: sanitizeText(lbl, MAX_LABEL)
          }
        });
      });
    });

    (data.amidala || []).forEach(function (s) {
      if (!s || s.index == null) return;
      var lbl = s.label || s.channel || ('Servo ' + (s.index + 1));
      var owner = s.owner ? String(s.owner) : '';
      out.push({
        id: 'srv_am_' + s.index,
        category: 'servo',
        kindLabel: 'Amidala',
        label: lbl,
        badge: owner ? ('Owned: ' + owner) : (s.channel || ('#' + (s.index + 1))),
        disabled: !!owner,
        disabledReason: owner ? ('Assigned to ' + owner) : '',
        event: {
          track: 1,
          duration_ms: 800,
          type: 'servo',
          servo_kind: 'amidala',
          board: '',
          id: clampInt(s.index, 0, 254, 0),
          start_pct: -1,
          end_pct: 100,
          easing: 'ease-in-out',
          label: sanitizeText(lbl, MAX_LABEL)
        }
      });
    });

    (data.manual || []).forEach(function (m) {
      if (!m || !m.id) return;
      var lbl = m.label || m.channel || ('Manual ' + m.id);
      var supported = (m.kind === 'maestro' || m.kind === 'wcb_maestro' || m.kind === 'bridge_maestro');
      out.push({
        id: 'srv_man_' + m.id,
        category: 'servo',
        kindLabel: m.board || 'Maestro',
        label: lbl,
        badge: supported ? (m.channel || ('#' + m.id)) : (m.kind || 'manual'),
        disabled: !supported,
        disabledReason: supported ? '' : 'Not animatable via timeline',
        event: {
          track: 1,
          duration_ms: 800,
          type: 'servo',
          servo_kind: 'manual',
          board: sanitizeText(m.board || 'Maestro', MAX_BOARD),
          id: clampInt(m.id, 1, 65535, 1),
          start_pct: -1,
          end_pct: 100,
          easing: 'ease-in-out',
          label: sanitizeText(lbl, MAX_LABEL)
        }
      });
    });
    return out;
  }

  function buildDomeAssets() {
    var specs = [
      { id: 'dome_front', lbl: 'Face Front', badge: '0\u00b0', op: 'front', arg: 0, dur: 1200 },
      { id: 'dome_goto_90', lbl: 'Go to 90\u00b0', badge: 'Right', op: 'goto', arg: 90, dur: 1200 },
      { id: 'dome_goto_180', lbl: 'Go to 180\u00b0', badge: 'Rear', op: 'goto', arg: 180, dur: 1500 },
      { id: 'dome_goto_270', lbl: 'Go to 270\u00b0', badge: 'Left', op: 'goto', arg: 270, dur: 1200 },
      { id: 'dome_turn_l45', lbl: 'Turn -45\u00b0', badge: 'CCW', op: 'turn', arg: -45, dur: 800 },
      { id: 'dome_turn_r45', lbl: 'Turn +45\u00b0', badge: 'CW', op: 'turn', arg: 45, dur: 800 },
      { id: 'dome_turn_r90', lbl: 'Turn +90\u00b0', badge: 'CW', op: 'turn', arg: 90, dur: 1000 },
      { id: 'dome_pause', lbl: 'Pause Random', badge: '5s', op: 'pause', arg: 5, dur: 400 },
      { id: 'dome_resume', lbl: 'Resume Random', badge: 'Random', op: 'resume', arg: 0, dur: 400 },
      { id: 'dome_stop', lbl: 'Dome Stop', badge: 'Halt', op: 'stop', arg: 0, dur: 400 }
    ];
    return specs.map(function (s) {
      return {
        id: s.id,
        category: 'dome',
        kindLabel: 'Dome',
        label: s.lbl,
        badge: s.badge,
        event: {
          track: 1,
          duration_ms: s.dur,
          type: 'dome',
          op: s.op,
          arg: s.arg,
          label: s.lbl
        }
      };
    });
  }

  function fillCapiTemplateDefaults(cmdObj) {
    var args = (cmdObj && Array.isArray(cmdObj.args)) ? cmdObj.args : [];
    if (!args.length) return String((cmdObj && cmdObj.cmd) || '');
    var byName = {};
    args.forEach(function (a) { if (a && a.name) byName[a.name] = a; });
    return String(cmdObj.cmd || '').replace(/\{([A-Za-z0-9_-]+)\}/g, function (_, k) {
      var a = byName[k];
      if (!a) return '';
      if (a.default !== undefined && a.default !== null && a.default !== '') return String(a.default);
      if (a.type === 'bool') return '1';
      if (a.type === 'rgb') return 'FFFFFF';
      if (a.type === 'enum') return String(a.detail || '').split('|')[0] || '';
      if (a.type === 'int') return (a.min !== undefined && a.min !== null) ? String(a.min) : '0';
      return '';
    });
  }

  function buildCapiAssets(capiCmdsData) {
    var out = [];
    var boards = (capiCmdsData && capiCmdsData.boards) || [];
    boards.forEach(function (b) {
      if (!b || !b.id) return;
      (b.commands || []).forEach(function (c) {
        if (!c || !c.cmd || isForbiddenCommand(c.cmd)) return;
        var resolvedCmd = fillCapiTemplateDefaults(c);
        var dur = (c.duration_ms != null && c.duration_ms > 0) ? clampInt(c.duration_ms, 100, 86400000, 1000) : 1000;
        var lbl = (c.desc && String(c.desc).trim()) ? String(c.desc).trim() : c.cmd;
        var badge = c.destructive ? 'DESTRUCTIVE' : (c.admin ? 'ADMIN' : (c.group ? c.group : c.cmd));
        out.push({
          id: 'capi_' + b.id + '_' + c.cmd,
          category: 'capi',
          kindLabel: c.group ? (b.id + ' \u00b7 ' + c.group) : b.id,
          label: lbl,
          badge: badge,
          group: c.group || '',
          admin: !!c.admin,
          destructive: !!c.destructive,
          template: !!(c.template || (c.args && c.args.length)),
          args: c.args || [],
          event: {
            track: 1,
            duration_ms: dur,
            type: 'capi',
            board: sanitizeText(b.id, MAX_BOARD),
            cmd: sanitizeText(resolvedCmd, MAX_ARG),
            label: sanitizeText(lbl, MAX_LABEL)
          }
        });
      });
    });
    return out;
  }

  function buildSerialAssets(cfg) {
    var out = [];
    var sstr = (cfg && cfg.sstr) || [];
    sstr.forEach(function (s, idx) {
      if (!s || !s.c || isForbiddenCommand(s.c)) return;
      var lbl = s.n || ('Command ' + (idx + 1));
      out.push({
        id: 'ser_' + idx,
        category: 'serial',
        kindLabel: 'Saved Cmd',
        label: lbl,
        badge: s.c,
        event: {
          track: 1,
          duration_ms: 800,
          type: 'serial',
          cmd: sanitizeText(s.c, MAX_ARG),
          label: sanitizeText(lbl, MAX_LABEL)
        }
      });
    });
    out.push({
      id: 'ser_custom',
      category: 'serial',
      kindLabel: 'Custom',
      label: 'Custom Serial…',
      badge: 'Edit cmd',
      event: {
        track: 1,
        duration_ms: 800,
        type: 'serial',
        cmd: 'LE:0',
        label: 'Custom Serial'
      }
    });
    return out;
  }

  // One asset per labelled DroidCANBridge on the bus, from /api/network
  // (network_json.h), plus a blank one for a bridge not plugged in now.
  function buildBridgeAssets(network) {
    var out = [];
    var seen = {};
    ((network && network.nodes) || []).forEach(function (n) {
      var b = n && n.bridge;
      if (!b || b.info !== 'known' || !b.label) return;
      var key = b.label.toLowerCase();
      if (seen[key]) return;  // two with one label: Amidala won't send to it anyway
      seen[key] = true;
      out.push({
        id: 'bridge_' + n.id,
        category: 'bridge',
        kindLabel: b.profile || 'Bridge',
        label: b.label,
        badge: 'node ' + n.id,
        event: {
          track: 1,
          duration_ms: 500,
          type: 'bridge',
          bridge: sanitizeText(b.label, MAX_BRIDGE_LABEL),
          eol: 'auto',
          cmd: 'text',
          label: sanitizeText(b.label + ': text', MAX_LABEL)
        }
      });
    });
    out.push({
      id: 'bridge_custom',
      category: 'bridge',
      kindLabel: 'Custom',
      label: 'Text to a Bridge…',
      badge: 'Edit label',
      event: { track: 1, duration_ms: 500, type: 'bridge', bridge: 'bridge-label', eol: 'auto', cmd: 'text',
               label: 'Bridge Text' }
    });
    return out;
  }

  // The labels of the online bridges on the bus, for the inspector's picker.
  function bridgeLabels(network) {
    var out = [];
    var seen = {};
    ((network && network.nodes) || []).forEach(function (n) {
      var b = n && n.bridge;
      if (!b || n.online === false || b.info !== 'known' || !b.label || seen[b.label.toLowerCase()]) return;
      seen[b.label.toLowerCase()] = true;  // labels match ignoring case
      out.push(b.label);
    });
    return out.sort(function (a, c) { return a.toLowerCase() < c.toLowerCase() ? -1 : 1; });
  }

  // Why a step sending to the bridge labelled `label` wouldn't go out right
  // now, from /api/network, or '' when it would (what can_bridge_sender.h
  // checks, short of the e-stop).
  function bridgeProblem(label, network) {
    if (!network || !network.available) return 'This board has no CAN, so bridge steps won’t send';
    if (!network.enabled) return 'CAN is off, so bridge steps won’t send';
    var want = String(label || '').toLowerCase();
    var hits = 0;
    ((network.nodes) || []).forEach(function (n) {
      var b = n && n.bridge;
      if (b && n.online !== false && b.info === 'known' && String(b.label || '').toLowerCase() === want) hits++;
    });
    if (hits === 0) return 'No bridge on the bus is labelled ' + label;
    if (hits > 1) return 'Two bridges on the bus are labelled ' + label;
    return '';
  }

  // The profile (serial::kProfile*) of the one online bridge labelled
  // `label`, or null when there's none or two share the label.
  function bridgeProfileId(label, network) {
    var want = String(label || '').toLowerCase();
    var found = [];
    ((network && network.nodes) || []).forEach(function (n) {
      var b = n && n.bridge;
      if (b && n.online !== false && b.info === 'known' && String(b.label || '').toLowerCase() === want) found.push(b);
    });
    if (found.length !== 1 || typeof found[0].profile_id !== 'number') return null;
    return found[0].profile_id;
  }

  // Command-library devices that sit behind a bridge of each profile, offered
  // first in the bridge step's command form. A Maestro takes binary packets
  // (the Servos page's "Maestro behind a DroidCANBridge" sends those), and
  // the library has no HCR text commands, so both offer none; a Custom
  // bridge, or one whose profile isn't known, could have anything behind it.
  var BRIDGE_PROFILE_DEVICES = {1: ['astropixels'], 2: ['psipro'], 3: [], 4: []};
  function bridgeProfileDevices(profileId) {
    var d = BRIDGE_PROFILE_DEVICES[profileId];
    return d ? d.slice() : null;
  }

  // Library devices a bridge step never offers: Amidala's own commands and
  // ones addressed through Amidala (a WCB, its Maestro port, its I2C header).
  var BRIDGE_HIDDEN_DEVICES = ['amidala', 'dome', 'sounds', 'sequences', 'i2c', 'bridges', 'wcb'];

  // The problems a sequence's bridge steps have right now: one line each,
  // once per label (or once for "no CAN" / "CAN off"). [] when there are
  // none, or no bridge steps.
  function sequenceBridgeProblems(seq, network) {
    var out = [];
    var seen = {};
    ((seq && seq.events) || []).forEach(function (ev) {
      if (!ev || ev.type !== 'bridge') return;
      var why = bridgeProblem(ev.bridge, network);
      if (!why || seen[why.toLowerCase()]) return;
      seen[why.toLowerCase()] = true;
      out.push(why);
    });
    return out;
  }

  function placeholderForParam(dev, cmd, p) {
    if (p.chars === '0-9A-Fa-f') return 'FF0000';
    if (dev.id === 'sounds') return 'beep';
    if (dev.id === 'i2c') return '4T6';
    if (dev.id === 'wcb' && cmd.id === 'serial') return '@0T1';
    return 'A'.repeat(p.ml || 1);
  }

  function buildLibraryAssets(lib, picker, disabledIds) {
    var out = [];
    if (!lib || !Array.isArray(lib.devices) || !picker) return out;
    var off = Array.isArray(disabledIds) ? disabledIds : [];
    lib.devices.forEach(function (dev) {
      if (!dev || !dev.id || dev.id === 'sequences' || off.indexOf(dev.id) >= 0) return;
      (dev.cmds || []).forEach(function (cmd) {
        if (!cmd || !cmd.id) return;
        var vals = picker.defaults(dev, cmd);
        picker.params(dev, cmd).forEach(function (p) {
          if (!p.o && (vals[p.k] === '' || vals[p.k] === undefined)) {
            vals[p.k] = placeholderForParam(dev, cmd, p);
          }
        });
        var built = picker.fill(dev, cmd, vals);
        if (!built || isForbiddenCommand(built)) return;
        out.push({
          id: 'lib_' + dev.id + '_' + cmd.id,
          category: 'library',
          deviceId: dev.id,
          deviceName: dev.name,
          kindLabel: dev.name,
          label: cmd.name,
          desc: cmd.desc || '',
          badge: dev.name,
          cmdPreview: built,
          event: {
            track: 1,
            duration_ms: 800,
            type: 'serial',
            cmd: sanitizeCommandText(built, MAX_ARG),
            label: sanitizeText(dev.name + ': ' + cmd.name, MAX_LABEL)
          }
        });
      });
    });
    return out;
  }

  function buildAxisAssets(axesPayload) {
    var out = [];
    var boards = (axesPayload && axesPayload.boards) || [];
    boards.forEach(function (b) {
      if (!b || !b.id) return;
      var axes = b.axes || [];
      axes.forEach(function (a) {
        if (!a || a.managed) return;
        var name = a.label || ('Axis ' + a.index);
        var u = a.unit && a.unit !== 'unknown' ? (' ' + a.unit) : '';
        out.push({
          id: 'axis_' + b.id + '_' + a.index,
          category: 'axis',
          kindLabel: 'Axis Move',
          label: name,
          badge: b.id,
          event: {
            track: 1,
            duration_ms: 1200,
            type: 'axis',
            board: b.id,
            index: a.index,
            op: 'move',
            value: a.max,
            speed: null,
            label: sanitizeText(name + ' ' + a.max + u, MAX_LABEL)
          }
        });
        if (a.canHome) {
          out.push({
            id: 'axis_home_' + b.id + '_' + a.index,
            category: 'axis',
            kindLabel: 'Axis Home',
            label: 'Home ' + name,
            badge: 'HOME',
            event: {
              track: 1, duration_ms: 1200, type: 'axis', board: b.id,
              index: a.index, op: 'home', value: 0, speed: null,
              label: sanitizeText('Home ' + name, MAX_LABEL)
            }
          });
        }
        out.push({
          id: 'axis_stop_' + b.id + '_' + a.index,
          category: 'axis',
          kindLabel: 'Axis Stop',
          label: 'Stop ' + name,
          badge: 'STOP',
          event: {
            track: 1, duration_ms: 300, type: 'axis', board: b.id,
            index: a.index, op: 'stop', value: 0, speed: null,
            label: sanitizeText('Stop ' + name, MAX_LABEL)
          }
        });
      });
    });
    return out;
  }

  function buildLightAssets(lightsPayload) {
    var out = [];
    var boards = (lightsPayload && lightsPayload.boards) || [];
    boards.forEach(function (b) {
      if (!b || !b.id) return;
      var zones = b.zones || [];
      if (zones.length) {
        out.push({
          id: 'light_all_off_' + b.id,
          category: 'light',
          kindLabel: 'Blackout',
          label: 'Blackout ' + b.id,
          badge: 'OFF',
          event: {
            track: 1, duration_ms: 300, type: 'light', board: b.id,
            index: '*', op: 'power', value: 0,
            label: sanitizeText('Blackout ' + b.id, MAX_LABEL)
          }
        });
      }
      zones.forEach(function (z) {
        if (!z) return;
        var name = z.label || ('Zone ' + z.index);
        if (z.canPower) {
          out.push({
            id: 'light_on_' + b.id + '_' + z.index,
            category: 'light',
            kindLabel: 'Light On',
            label: name + ' On',
            badge: b.id,
            event: {
              track: 1, duration_ms: 300, type: 'light', board: b.id,
              index: z.index, op: 'power', value: 1,
              label: sanitizeText(name + ' On', MAX_LABEL)
            }
          });
          out.push({
            id: 'light_off_' + b.id + '_' + z.index,
            category: 'light',
            kindLabel: 'Light Off',
            label: name + ' Off',
            badge: b.id,
            event: {
              track: 1, duration_ms: 300, type: 'light', board: b.id,
              index: z.index, op: 'power', value: 0,
              label: sanitizeText(name + ' Off', MAX_LABEL)
            }
          });
        }
        if (z.canBright) {
          out.push({
            id: 'light_bright_' + b.id + '_' + z.index,
            category: 'light',
            kindLabel: 'Light Bright',
            label: name + ' Brightness',
            badge: b.id,
            event: {
              track: 1, duration_ms: 400, type: 'light', board: b.id,
              index: z.index, op: 'bright', value: z.brightness != null ? z.brightness : 100,
              label: sanitizeText(name + ' Bright', MAX_LABEL)
            }
          });
        }
        if (z.canColor) {
          var hx = String(z.color || 'FFFFFF').replace(/^#/, '').toUpperCase();
          out.push({
            id: 'light_color_' + b.id + '_' + z.index,
            category: 'light',
            kindLabel: 'Light Color',
            label: name + ' Color',
            badge: b.id,
            event: {
              track: 1, duration_ms: 400, type: 'light', board: b.id,
              index: z.index, op: 'color', value: /^[0-9A-F]{6}$/.test(hx) ? hx : 'FFFFFF',
              label: sanitizeText(name + ' Color', MAX_LABEL)
            }
          });
        }
        if (z.canMode) {
          var modes = z.modes || [];
          var firstMode = modes.length ? modes[0].index : 0;
          out.push({
            id: 'light_mode_' + b.id + '_' + z.index,
            category: 'light',
            kindLabel: 'Light Mode',
            label: name + ' Mode',
            badge: b.id,
            event: {
              track: 1, duration_ms: 500, type: 'light', board: b.id,
              index: z.index, op: 'mode', value: firstMode,
              label: sanitizeText(name + ' Mode', MAX_LABEL)
            }
          });
          if (z.canRandom) {
            out.push({
              id: 'light_rand_' + b.id + '_' + z.index,
              category: 'light',
              kindLabel: 'Light Random',
              label: name + ' Random Mode',
              badge: 'RND',
              event: {
                track: 1, duration_ms: 500, type: 'light', board: b.id,
                index: z.index, op: 'mode', value: 'R',
                label: sanitizeText(name + ' Random', MAX_LABEL)
              }
            });
          }
        }
      });
    });
    return out;
  }

  function buildTimingAssets() {
    return [{
      id: 'timing_loop',
      category: 'timing',
      kindLabel: 'Timing',
      label: 'Loop Region',
      badge: '2\u201350\u00d7',
      isLoop: true,
      defaultSpanMs: 2000,
      defaultCount: 4
    }];
  }

  function assetMatchesQuery(asset, query) {
    var q = String(query || '').trim().toLowerCase();
    if (!q) return true;
    var tokens = q.split(/\s+/).filter(Boolean);
    if (!tokens.length) return true;
    var cat = (asset && asset.category) || '';
    var catLbl = BIN_CATEGORY_LABELS[cat] || '';
    var hay = [
      asset && asset.label,
      asset && asset.kindLabel,
      asset && asset.badge,
      asset && asset.deviceName,
      asset && asset.desc,
      asset && asset.cmdPreview,
      cat,
      catLbl
    ].join(' ').toLowerCase();
    for (var i = 0; i < tokens.length; i++) {
      if (hay.indexOf(tokens[i]) < 0) return false;
    }
    return true;
  }

  function filterBinAssets(assetsByCat, opts) {
    var o = opts || {};
    var activeCat = o.activeCategory || 'audio';
    var q = String(o.query || '').trim();
    var searching = q.length > 0;
    var tabLocked = !!(searching && o.searchTabLocked);
    var libDev = o.libDeviceFilter || '';
    var map = assetsByCat || {};
    var counts = {};
    var matchedByCat = {};
    var totalMatches = 0;

    BIN_CATEGORIES.forEach(function (cat) {
      var list = Array.isArray(map[cat]) ? map[cat] : [];
      if (cat === 'library' && libDev && (!searching || tabLocked) && activeCat === 'library') {
        list = list.filter(function (a) { return a && a.deviceId === libDev; });
      }
      var hits = searching ? list.filter(function (a) { return assetMatchesQuery(a, q); }) : list;
      counts[cat] = hits.length;
      matchedByCat[cat] = hits;
      totalMatches += hits.length;
    });

    if (searching && !tabLocked) {
      var groups = [];
      var flat = [];
      BIN_CATEGORIES.forEach(function (cat) {
        var hits = matchedByCat[cat];
        if (!hits.length) return;
        groups.push({ cat: cat, label: BIN_CATEGORY_LABELS[cat] || cat, items: hits });
        for (var i = 0; i < hits.length; i++) flat.push(hits[i]);
      });
      return {
        searching: true,
        crossCategory: true,
        counts: counts,
        totalMatches: totalMatches,
        groups: groups,
        items: flat
      };
    }

    var activeItems = matchedByCat[activeCat] || [];
    return {
      searching: searching,
      crossCategory: false,
      counts: counts,
      totalMatches: searching ? totalMatches : activeItems.length,
      groups: [{ cat: activeCat, label: BIN_CATEGORY_LABELS[activeCat] || activeCat, items: activeItems }],
      items: activeItems
    };
  }

  function clampDeckHeight(px, viewportHeight) {
    var vh = Number(viewportHeight) || 0;
    var maxH = vh >= 480
      ? Math.max(DECK_MIN_HEIGHT, Math.min(DECK_MAX_HEIGHT, Math.floor(vh * 0.65)))
      : DECK_MAX_HEIGHT;
    var val = Number(px);
    if (!isFinite(val) || val <= 0) val = DECK_DEFAULT_HEIGHT;
    return Math.round(Math.max(DECK_MIN_HEIGHT, Math.min(maxH, val)));
  }

  return {
    MAX_SEQUENCES: MAX_SEQUENCES,
    MAX_TRACKS: MAX_TRACKS,
    MAX_EVENTS: MAX_EVENTS,
    MAX_LOOPS: MAX_LOOPS,
    MIN_LOOP_COUNT: MIN_LOOP_COUNT,
    MAX_LOOP_COUNT: MAX_LOOP_COUNT,
    MIN_LOOP_SPAN_MS: MIN_LOOP_SPAN_MS,
    MAX_SEQ_NAME: MAX_SEQ_NAME,
    MAX_TRACK_NAME: MAX_TRACK_NAME,
    MAX_LABEL: MAX_LABEL,
    MAX_ARG: MAX_ARG,
    MAX_BOARD: MAX_BOARD,
    DEFAULT_UNKNOWN_DUR_MS: DEFAULT_UNKNOWN_DUR_MS,
    DEFAULT_EMOTE_DUR_MS: DEFAULT_EMOTE_DUR_MS,
    DEFAULT_MIN_CLIP_MS: DEFAULT_MIN_CLIP_MS,
    DECK_DEFAULT_HEIGHT: DECK_DEFAULT_HEIGHT,
    DECK_MIN_HEIGHT: DECK_MIN_HEIGHT,
    DECK_MAX_HEIGHT: DECK_MAX_HEIGHT,
    BIN_CATEGORIES: BIN_CATEGORIES,
    BIN_CATEGORY_LABELS: BIN_CATEGORY_LABELS,
    EASING_OPTIONS: EASING_OPTIONS,
    RAND_MODES: RAND_MODES,
    createPrng: createPrng,
    hasRandomizedEvents: hasRandomizedEvents,
    DOME_OPS: DOME_OPS,
    SERVO_OPS: SERVO_OPS,
    HCR_EMOTIONS: HCR_EMOTIONS,
    HCR_LEVELS: HCR_LEVELS,
    sanitizeText: sanitizeText,
    sanitizeCommandText: sanitizeCommandText,
    validName: validName,
    validTrackName: validTrackName,
    isForbiddenCommand: isForbiddenCommand,
    isAudioType: isAudioType,
    isAudioEvent: isAudioEvent,
    createEmptySequence: createEmptySequence,
    cloneSequence: cloneSequence,
    effectiveDurationMs: effectiveDurationMs,
    visualDurationMs: visualDurationMs,
    defaultLabel: defaultLabel,
    normalizeEvent: normalizeEvent,
    normalizeSequence: normalizeSequence,
    sortEvents: sortEvents,
    normalizeLoop: normalizeLoop,
    hasLoopOverlap: hasLoopOverlap,
    addLoopRegion: addLoopRegion,
    removeLoopRegion: removeLoopRegion,
    moveLoopRegion: moveLoopRegion,
    collectSnapTargets: collectSnapTargets,
    jumpClipEdge: jumpClipEdge,
    wallShiftBefore: wallShiftBefore,
    wallToTimeline: wallToTimeline,
    timelineDurationMs: timelineDurationMs,
    totalDurationMs: totalDurationMs,
    rippleShiftLoops: rippleShiftLoops,
    addAnimationTrack: addAnimationTrack,
    renameTrack: renameTrack,
    removeAnimationTrack: removeAnimationTrack,
    audioSpanMs: audioSpanMs,
    hasAudioOverlap: hasAudioOverlap,
    resolveAudioStart: resolveAudioStart,
    snapTime: snapTime,
    rippleShift: rippleShift,
    forwardGroupIds: forwardGroupIds,
    isTextEntryElement: isTextEntryElement,
    serializeSequence: serializeSequence,
    serializeAll: serializeAll,
    parseText: parseText,
    formatTime: formatTime,
    clipSummary: clipSummary,
    buildAudioAssets: buildAudioAssets,
    buildServoAssets: buildServoAssets,
    buildAxisAssets: buildAxisAssets,
    buildLightAssets: buildLightAssets,
    buildDomeAssets: buildDomeAssets,
    buildCapiAssets: buildCapiAssets,
    buildSerialAssets: buildSerialAssets,
    buildBridgeAssets: buildBridgeAssets,
    bridgeLabels: bridgeLabels,
    bridgeProblem: bridgeProblem,
    sequenceBridgeProblems: sequenceBridgeProblems,
    bridgeProfileId: bridgeProfileId,
    bridgeProfileDevices: bridgeProfileDevices,
    BRIDGE_HIDDEN_DEVICES: BRIDGE_HIDDEN_DEVICES,
    MAX_BRIDGE_LABEL: MAX_BRIDGE_LABEL,
    BRIDGE_EOLS: BRIDGE_EOLS,
    BRIDGE_EOL_LABELS: BRIDGE_EOL_LABELS,
    buildLibraryAssets: buildLibraryAssets,
    buildTimingAssets: buildTimingAssets,
    assetMatchesQuery: assetMatchesQuery,
    filterBinAssets: filterBinAssets,
    clampDeckHeight: clampDeckHeight
  };
})();
