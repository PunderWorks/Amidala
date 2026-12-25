// demo-mock.js -- Self-contained mocked firmware REST API & network sandbox
// for the static Amidala Live Web UI Demo (#355).
//
// Zero external dependencies so scripts/test_demo_mock.mjs tests the entire
// API engine directly under Node, while browsers load the same file with
// window.AMIDALA_DEMO_SEED generated from scripts/web_dev.py.
(function (root) {
  'use strict';

  var STORAGE_KEY = 'amidala-demo-state-v1';

  var ROUTES = [
    '/api/info',
    '/api/config',
    '/api/restartcheck',
    '/api/whatsnew',
    '/api/whatsnew/seen',
    '/api/sounds',
    '/api/sounds/file',
    '/api/sounds/play',
    '/api/sounds/stop',
    '/api/sounds/upload',
    '/api/sounds/folder',
    '/api/sounds/folder/delete',
    '/api/sounds/move',
    '/api/hcr',
    '/api/hcr/wavs',
    '/api/volume',
    '/api/sequences',
    '/api/sequences/one',
    '/api/sequences/delete',
    '/api/sequences/status',
    '/api/sequences/run',
    '/api/sequences/stop',
    '/api/sequences/preview',
    '/api/capi',
    '/api/capi/find',
    '/api/capi/register',
    '/api/capi/forget',
    '/api/capi/reread',
    '/api/capi/ping',
    '/api/capi/wifiap',
    '/api/capi/sys',
    '/api/capi/commands',
    '/api/servos',
    '/api/servos/move',
    '/api/servos/set',
    '/api/servos/home',
    '/api/servos/save',
    '/api/servos/override',
    '/api/servos/manual',
    '/api/servos/manual/delete',
    '/api/servos/group',
    '/api/servos/group/delete',
    '/api/servos/refresh',
    '/api/servos/reset',
    '/api/axes',
    '/api/axes/move',
    '/api/axes/rel',
    '/api/axes/vel',
    '/api/axes/home',
    '/api/axes/stop',
    '/api/axes/refresh',
    '/api/lights',
    '/api/lights/power',
    '/api/lights/bright',
    '/api/lights/color',
    '/api/lights/mode',
    '/api/lights/refresh',
    '/api/telem',
    '/api/telem/poll',
    '/api/params',
    '/api/params/set',
    '/api/params/save',
    '/api/params/reset',
    '/api/params/refresh',
    '/api/network',
    '/api/network/image',
    '/api/network/clear',
    '/api/network/update',
    '/api/network/bridge/send',
    '/api/network/wireless/generate',
    '/api/power',
    '/api/power/history',
    '/api/powerlog',
    '/api/monitor',
    '/api/estop',
    '/api/resume',
    '/api/reboot',
    '/api/pins',
    '/api/logs',
    '/api/configfile',
    '/api/configfile/info',
    '/api/configfile/previous',
    '/api/servosfile',
    '/api/servosfile/info',
    '/api/servosfile/previous',
    '/api/sequencesfile',
    '/api/sequencesfile/info',
    '/api/sequencesfile/previous',
    '/api/bt/status',
    '/api/bt/scan',
    '/api/bt/results',
    '/api/bt/pair',
    '/api/bt/forget',
    '/api/gesture/capture/start',
    '/api/gesture/capture/status',
    '/api/gesture/capture/stop',
    '/api/xbee/linkkey',
    '/api/xbee/query',
    '/api/xbee/set',
    '/api/xbee/status',
    '/api/wcb/status',
    '/api/rc/channels',
    '/api/dome',
    '/api/gadget-cmd',
    '/api/serial',
    '/api/periscope/seqs',
    '/api/periscope/seq',
    '/api/periscope/seq/delete',
    '/update'
  ];

  function clone(v) {
    return JSON.parse(JSON.stringify(v));
  }

  function decodeParam(s) {
    try { return decodeURIComponent(String(s || '').replace(/\+/g, ' ')); }
    catch (e) { return String(s || ''); }
  }

  function parseQueryStr(q) {
    var out = {};
    if (!q) return out;
    q.split('&').forEach(function (part) {
      if (!part) return;
      var eq = part.indexOf('=');
      var k = eq < 0 ? decodeParam(part) : decodeParam(part.slice(0, eq));
      var v = eq < 0 ? '' : decodeParam(part.slice(eq + 1));
      out[k] = v;
    });
    return out;
  }

  function extractUrlParts(rawUrl) {
    var s = String(rawUrl || '');
    var hashIdx = s.indexOf('#');
    if (hashIdx >= 0) s = s.slice(0, hashIdx);
    var qIdx = s.indexOf('?');
    var qStr = qIdx >= 0 ? s.slice(qIdx + 1) : '';
    var pathOnly = qIdx >= 0 ? s.slice(0, qIdx) : s;
    pathOnly = pathOnly.replace(/^[a-zA-Z][a-zA-Z0-9+.-]*:\/\/[^/]*/, '');
    var apiIdx = pathOnly.indexOf('/api/');
    var route = pathOnly;
    if (apiIdx >= 0) route = pathOnly.slice(apiIdx);
    else if (pathOnly === '/api' || pathOnly.slice(-4) === '/api') route = '/api/';
    else if (pathOnly === '/update' || pathOnly.slice(-7) === '/update') route = '/update';
    return { path: route, query: parseQueryStr(qStr), rawPath: pathOnly };
  }

  function makeButton() {
    return { p: { t: 0 }, l: { t: 0 }, a: { t: 0 }, d: { t: 0 } };
  }

  function makeWavBytes(durMs, seedStr) {
    var sr = 16000;
    var duration = Math.max(250, Math.min(4000, Number(durMs || 900)));
    var count = Math.floor(sr * duration / 1000);
    var hash = 0;
    var txt = String(seedStr || 'r2');
    for (var h = 0; h < txt.length; h++) hash = ((hash * 31) + txt.charCodeAt(h)) >>> 0;
    var baseFreq = 440 + (hash % 420);
    var dataSize = count * 2;
    var buf = new Uint8Array(44 + dataSize);
    var dv = new DataView(buf.buffer);
    function wStr(off, str) {
      for (var i = 0; i < str.length; i++) buf[off + i] = str.charCodeAt(i);
    }
    wStr(0, 'RIFF'); dv.setUint32(4, 36 + dataSize, true); wStr(8, 'WAVE');
    wStr(12, 'fmt '); dv.setUint32(16, 16, true);
    dv.setUint16(20, 1, true); dv.setUint16(22, 1, true);
    dv.setUint32(24, sr, true); dv.setUint32(28, sr * 2, true);
    dv.setUint16(32, 2, true); dv.setUint16(34, 16, true);
    wStr(36, 'data'); dv.setUint32(40, dataSize, true);

    var phase = 0;
    for (var i = 0; i < count; i++) {
      var seg = Math.floor((i / count) * 4);
      var f = baseFreq * (seg === 1 ? 1.35 : seg === 2 ? 0.85 : seg === 3 ? 1.5 : 1.0)
            + 90 * Math.sin((i / sr) * 28);
      phase += (2 * Math.PI * f) / sr;
      var env = Math.min(1, i / 250, (count - i) / 400);
      var s = Math.max(-32767, Math.min(32767, Math.round(12000 * env * Math.sin(phase))));
      dv.setInt16(44 + i * 2, s, true);
    }
    return buf;
  }

  // ---- Pure firmware logic mirrors -----------------------------------------

  function assignSstrIds(sstrs) {
    var nxt = 1;
    sstrs.forEach(function (e) { if (e.id && e.id >= nxt) nxt = e.id + 1; });
    sstrs.forEach(function (e) { if (!e.id) e.id = nxt++; });
  }

  function soundAction(text) {
    var p = String(text || '').split(',');
    if (p.length >= 3 && p[0] === '0') {
      var r = p.slice(2).join(',').trim();
      if (r) return { t: 17, x: 0, y: 0, r: r };
    }
    var src = parseInt(p[0], 10);
    var wav = parseInt(p[1], 10);
    if ((src === 1 || src === 2) && !isNaN(wav) && wav >= 0 && wav <= 9999) {
      return { t: 17, x: src, y: wav };
    }
    return null;
  }

  function capiAction(text) {
    var p = String(text || '').split(',');
    if (p.length < 3 || isNaN(parseInt(p[0], 10))) return null;
    var b = p[1].trim(), c = p.slice(2).join(',').trim();
    return (b && c) ? { t: 18, x: 0, b: b, c: c } : null;
  }

  function seqAction(text) {
    var idx = String(text || '').indexOf(',');
    if (idx < 0 || isNaN(parseInt(text.slice(0, idx), 10))) return null;
    var n = text.slice(idx + 1).trim();
    return n ? { t: 19, x: 0, n: n } : null;
  }

  function validGroupTarget(s) {
    if (!s) return true;
    return s.length <= 28 && /^[ -~]{1,28}$/.test(s) && !/[|,"\\]/.test(s);
  }

  function validCapiServo(s) {
    if (!s) return true;
    var ci = s.indexOf(':');
    if (ci <= 0 || ci > 16 || ci >= s.length - 1) return false;
    var board = s.slice(0, ci);
    var idxStr = s.slice(ci + 1);
    if (!/^[!-~]+$/.test(board) || /[:,"|\\]/.test(board)) return false;
    if (!/^\d{1,3}$/.test(idxStr)) return false;
    return parseInt(idxStr, 10) <= 254;
  }

  function servoToggleAction(text) {
    var s = String(text || '');
    var idx = s.indexOf(',');
    if (idx < 0 || isNaN(parseInt(s.slice(0, idx), 10))) return null;
    var tg = s.slice(idx + 1).trim();
    if (tg.length < 3 || tg.charAt(1) !== ':') return null;
    var k = tg.charAt(0), rest = tg.slice(2);
    if (k === 'g' && (!rest || !validGroupTarget(rest))) return null;
    if (k === 'c' && (!rest || !validCapiServo(rest))) return null;
    if (k === 'a' && (!/^\d{1,3}$/.test(rest) || parseInt(rest, 10) > 254)) return null;
    if (k === 'm' && (!/^\d{1,5}$/.test(rest) || parseInt(rest, 10) < 1 || parseInt(rest, 10) > 65535)) return null;
    if ('gcam'.indexOf(k) < 0) return null;
    return { t: 21, x: 0, tg: tg };
  }

  function seqToggleAction(text) {
    var s = String(text || '');
    var idx = s.indexOf(',');
    if (idx < 0 || isNaN(parseInt(s.slice(0, idx), 10))) return null;
    var rest = s.slice(idx + 1).trim();
    var bar = rest.indexOf('|');
    if (bar <= 0) return null;
    var o = rest.slice(0, bar).trim();
    var cl = rest.slice(bar + 1).trim();
    if (!o || !cl || o.length >= 36 || cl.length >= 36 || cl.indexOf('|') >= 0) return null;
    return { t: 22, x: 0, o: o, cl: cl };
  }

  function axisAction(text) {
    var comma = text.indexOf(',');
    if (comma < 0) return null;
    var spec = text.slice(comma + 1).trim();
    var parts = spec.split(':');
    if (parts.length < 3 || spec.length >= 40 || !parts[0]) return null;
    if (['toggle', 'move', 'rel', 'vel', 'home', 'stop'].indexOf(parts[2]) < 0) return null;
    return { t: 23, x: 0, ax: spec };
  }

  function lightAction(text) {
    var idx = text.indexOf(',');
    if (idx < 0) return null;
    var sid = parseInt(text.slice(0, idx), 10);
    if (isNaN(sid)) return null;
    var spec = text.slice(idx + 1).trim();
    var parts = spec.split(':');
    if (parts.length < 3 || spec.length >= 40 || !parts[0]) return null;
    if (['toggle', 'power', 'bright', 'color', 'mode'].indexOf(parts[2]) < 0) return null;
    return { t: 24, x: 0, lt: spec };
  }

  function webAction(value) {
    var s = String(value || '');
    if (s.indexOf('17,') === 0) return soundAction(s.slice(3));
    if (s.indexOf('18,') === 0) return capiAction(s.slice(3));
    if (s.indexOf('19,') === 0) return seqAction(s.slice(3));
    if (s.indexOf('21,') === 0) return servoToggleAction(s.slice(3));
    if (s.indexOf('22,') === 0) return seqToggleAction(s.slice(3));
    if (s.indexOf('23,') === 0) return axisAction(s.slice(3));
    if (s.indexOf('24,') === 0) return lightAction(s.slice(3));
    var nums = (s && s !== '0') ? s.split(',').filter(Boolean).map(function (x) { return parseInt(x, 10) || 0; }) : [0];
    var t = nums[0] || 0;
    var act = { t: t };
    if ((t === 5 || t === 9 || t === 11) && nums.length > 1) act.x = nums[1];
    if ((t === 7 || t === 10) && nums.length > 2) { act.x = nums[1]; act.y = nums[2]; }
    if (t === 16) act.x = nums.length > 1 ? nums[1] : 0;
    return act;
  }

  function validPrefix(p) {
    if (!p) return true;
    return p.length <= 15 && /^[!#-+-\[\]-~]{1,15}$/.test(p);
  }

  function commandFor(norm, alt, altHeld, needNorm) {
    if (needNorm && !norm) return '';
    return (altHeld && alt) ? alt : norm;
  }

  function clashingCommand(n1, a1, n2, a2, needNorm) {
    for (var i = 0; i < 2; i++) {
      var held = i === 1;
      var c1 = commandFor(n1, a1, held, needNorm);
      if (c1 && c1 === commandFor(n2, a2, held, needNorm)) return c1;
    }
    return null;
  }

  function validBindingTarget(t, val) {
    if (t === 8) return validGroupTarget(val);
    if (t === 9) return validCapiServo(val);
    return validPrefix(val);
  }

  function parseBinding(csv) {
    var parts = String(csv || '').split(',');
    if (parts.length < 7 || parts.length > 9) return null;
    var nums = parts.slice(0, 7).map(function (x) { return parseInt(x, 10); });
    if (nums.some(isNaN)) return null;
    var t = nums[2];
    if (t < 0 || t > 9) return null;
    var p = parts[7] || '', ap = parts[8] || '';
    if (!validBindingTarget(t, p) || !validBindingTarget(t, ap)) return null;
    return {
      u: 1, s: nums[0], src: nums[1], t: t, a: nums[3],
      min: nums[4], max: nums[5], inv: nums[6] ? 1 : 0, p: p, ap: ap
    };
  }

  var BIND_ONE_PER_SIDE = { 1: 'Drive accelerator', 2: 'Dome speed', 7: 'Dome flick' };

  function bindingConflict(all, idx, cand) {
    if (!cand.u || !cand.t) return '';
    for (var j = 0; j < all.length; j++) {
      var o = all[j];
      if (j === idx || !o.u || !o.t) continue;
      var side = o.s ? 'left' : 'right';
      if (cand.t === 3 && o.t === 3) return 'Dome position is already set on the ' + side + ' controller';
      if (cand.t === 2 && o.t === 2 && (cand.s === o.s || cand.a === o.a)) return 'Dome speed is already set on the ' + side + ' controller';
      if (cand.t === 4 && o.t === 4 && cand.a === o.a) return 'Servo ' + cand.a + ' is already controlled by the ' + side + ' controller';
      if (cand.t === 6 && o.t === 6) {
        var c = clashingCommand(cand.p, cand.ap, o.p, o.ap, false);
        if (c) return 'Another input already sends ' + c;
      }
      if (cand.t === 8 && o.t === 8) {
        for (var h = 0; h < 2; h++) {
          var g1 = commandFor(cand.p, cand.ap, h === 1, false);
          var g2 = commandFor(o.p, o.ap, h === 1, false);
          if (g1 && g2 && g1.toLowerCase() === g2.toLowerCase()) {
            return 'Another input already moves group ' + g1;
          }
        }
      }
      if (cand.t === 9 && o.t === 9) {
        var cs = clashingCommand(cand.p, cand.ap, o.p, o.ap, false);
        if (cs) return 'Another input already moves servo ' + cs;
      }
      if (BIND_ONE_PER_SIDE[cand.t] && o.t === cand.t && o.s === cand.s) {
        return BIND_ONE_PER_SIDE[cand.t] + ' is already set on the ' + side + ' controller';
      }
    }
    return '';
  }

  function sharesInput(all, idx) {
    var b = all[idx];
    if (!b || !b.u) return false;
    for (var j = 0; j < all.length; j++) {
      if (j !== idx && all[j].u && all[j].s === b.s && all[j].src === b.src) return true;
    }
    return false;
  }

  function parseRcAux(val) {
    var parts = String(val || '').split(',').map(function (x) { return x.trim(); });
    if (parts.length < 1 || parts.length > 5) return null;
    var nums = [];
    for (var i = 0; i < parts.length; i++) {
      if (!/^\d+$/.test(parts[i])) return null;
      nums.push(parseInt(parts[i], 10));
    }
    while (nums.length < 5) nums.push(0);
    var m = nums[0], sw = nums[1], inv = nums[2], t1 = nums[3], t2 = nums[4];
    if (m < 0 || m > 3 || sw < 0 || sw > 8 || (inv !== 0 && inv !== 1)) return null;
    if ((t1 !== 0 && (t1 < 50 || t1 > 950)) || (t2 !== 0 && (t2 < 50 || t2 > 950))) return null;
    if (m === 3) {
      var lo = t1 || 333, hi = t2 || 667;
      if (hi < lo + 80) return null;
    }
    return { m: m, sw: sw, inv: inv, t1: t1, t2: t2 };
  }

  function linkKeyHexFromText(text) {
    var s = String(text || '').replace(/ +$/, '').toUpperCase();
    if (!s || s.length > 16 || !/^[A-Z0-9 -]+$/.test(s)) return null;
    var hex = '';
    for (var i = 0; i < s.length; i++) {
      hex += ('0' + s.charCodeAt(i).toString(16).toUpperCase()).slice(-2);
    }
    return hex;
  }

  function linkKeyTextFromHex(hexKey) {
    var h = String(hexKey || '');
    if (!h || h.length % 2 || h.length > 32 || !/^[0-9A-Fa-f]+$/.test(h)) return '';
    var txt = '';
    for (var i = 0; i < h.length; i += 2) {
      txt += String.fromCharCode(parseInt(h.slice(i, i + 2), 16));
    }
    if (!/^[A-Z0-9 -]+$/.test(txt) || / $/.test(txt)) return '';
    return txt;
  }

  function calcSeqWallDuration(seq) {
    var loops = (seq.loops || []).slice().sort(function (a, b) { return a.start_ms - b.start_ms; });
    function shiftBefore(ms) {
      var extra = 0;
      loops.forEach(function (l) { if (l.end_ms <= ms) extra += (l.count - 1) * (l.end_ms - l.start_ms); });
      return extra;
    }
    var maxEnd = 0;
    loops.forEach(function (l) {
      var lEnd = l.start_ms + shiftBefore(l.start_ms) + l.count * (l.end_ms - l.start_ms);
      if (lEnd > maxEnd) maxEnd = lEnd;
    });
    (seq.events || []).forEach(function (ev) {
      var st = ev.start_ms || 0, ws = 0, inLoop = false;
      for (var i = 0; i < loops.length; i++) {
        var l = loops[i];
        if (st >= l.start_ms && st < l.end_ms) {
          ws = l.start_ms + shiftBefore(l.start_ms) + (ev.track === 0 ? 0 : (l.count - 1) * (l.end_ms - l.start_ms)) + (st - l.start_ms);
          inLoop = true;
          break;
        }
      }
      if (!inLoop) ws = st + shiftBefore(st);
      if (ws + (ev.duration_ms || 0) > maxEnd) maxEnd = ws + (ev.duration_ms || 0);
    });
    return maxEnd;
  }

  function parseSequencesText(text) {
    var seqs = [];
    var cur = null;
    String(text || '').split(/\r?\n/).forEach(function (raw) {
      var s = raw.trim();
      if (!s || s.charAt(0) === '#') return;
      if (s.indexOf('seq=') === 0) {
        cur = {
          name: s.slice(4),
          home_on_stop: false, relax_on_end: false,
          tracks: [{ index: 0, kind: 'audio', name: 'Audio' }, { index: 1, kind: 'anim', name: 'Animation 1' }],
          loops: [],
          events: [],
          duration_ms: 0
        };
        seqs.push(cur);
      } else if (cur && s.indexOf('opt=') === 0) {
        var op = s.slice(4).split('|');
        if (op.length === 2) {
          if (op[0] === 'home_on_stop') cur.home_on_stop = op[1] === '1';
          else if (op[0] === 'relax_on_end') cur.relax_on_end = op[1] === '1';
          // Legacy pause_dome / on_stop silently ignored.
        }
      } else if (cur && s.indexOf('track=') === 0) {
        var tp = s.slice(6).split('|');
        if (tp.length === 3) {
          var tidx = parseInt(tp[0], 10);
          while (cur.tracks.length <= tidx) {
            var ni = cur.tracks.length;
            cur.tracks.push({ index: ni, kind: ni === 0 ? 'audio' : 'anim', name: ni === 0 ? 'Audio' : ('Animation ' + ni) });
          }
          cur.tracks[tidx] = { index: tidx, kind: tp[1], name: tp[2] };
        }
      } else if (cur && s.indexOf('loop=') === 0) {
        var lp = s.slice(5).split('|');
        if (lp.length === 4) {
          var lst = parseInt(lp[0], 10) || 0, len = parseInt(lp[1], 10) || 0, lcnt = parseInt(lp[2], 10) || 2;
          if (len - lst >= 100 && lcnt >= 2 && lcnt <= 50 && cur.loops.length < 8) {
            if (!cur.loops.some(function (x) { return lst < x.end_ms && len > x.start_ms; })) {
              cur.loops.push({ start_ms: lst, end_ms: len, count: lcnt, label: lp[3] || ('Loop x' + lcnt) });
              cur.loops.sort(function (a, b) { return a.start_ms - b.start_ms; });
            }
          }
        }
      } else if (cur && s.indexOf('ev=') === 0) {
        var p = s.slice(3).split('|');
        if (p.length >= 6) {
          var kind = p[3];
          var ev = {
            track: parseInt(p[0], 10) || 0,
            start_ms: parseInt(p[1], 10) || 0,
            duration_ms: parseInt(p[2], 10) || 0,
            type: kind,
            label: (kind === 'servo_group' && p.length >= 10) ? p[9] : p[p.length - 1]
          };
          if (kind === 'audio_native') ev.ref = p[4];
          else if (kind === 'audio_hcr') { ev.ch = p[4]; ev.wav = parseInt(p[5], 10) || 0; }
          else if (kind === 'audio_emote') {
            ev.emotion = parseInt(p[4], 10) || 0;
            ev.level = parseInt(p[5], 10) || 0;
            if (!ev.duration_ms) ev.duration_ms = 1000;
          } else if (kind === 'servo' && p.length >= 11) {
            ev.servo_kind = p[4]; ev.board = p[5]; ev.id = parseInt(p[6], 10) || 0;
            ev.start_pct = parseInt(p[7], 10) || 0; ev.end_pct = parseInt(p[8], 10) || 0; ev.easing = p[9];
          } else if (kind === 'servo_group' && (p.length === 10 || p.length === 16)) {
            ev.group = p[4]; ev.start_pct = parseInt(p[5], 10) || 0; ev.end_pct = parseInt(p[6], 10) || 0;
            ev.easing = p[7]; ev.stagger_ms = parseInt(p[8], 10) || 0;
            if (p.length === 16 && (p[10] === 'none' || p[10] === 'subset' || p[10] === 'flutter')) {
              ev.rand_mode = p[10];
              ev.rand_count = parseInt(p[11], 10) || 0;
              ev.rand_min_pct = parseInt(p[12], 10) || 0;
              ev.rand_max_pct = parseInt(p[13], 10) || 0;
              ev.rand_stagger_max_ms = parseInt(p[14], 10) || 0;
              ev.rand_speed_ms = parseInt(p[15], 10) || 0;
            }
          } else if (kind === 'dome' && p.length >= 7) {
            ev.op = p[4]; ev.arg = parseInt(p[5], 10) || 0;
          } else if (kind === 'servo_op' && p.length >= 7) {
            ev.op = p[4]; ev.board = p[5];
          } else if (kind === 'axis' && p.length === 10) {
            ev.board = p[4];
            ev.index = p[5] === '*' ? '*' : (parseInt(p[5], 10) || 0);
            ev.op = p[6];
            ev.value = parseInt(p[7], 10) || 0;
            var axSpd = parseInt(p[8], 10);
            ev.speed = (isNaN(axSpd) || axSpd < 0) ? null : axSpd;
          } else if (kind === 'light' && p.length === 9) {
            ev.board = p[4];
            ev.index = p[5] === '*' ? '*' : (parseInt(p[5], 10) || 0);
            ev.op = p[6];
            if (ev.op === 'color') ev.value = String(p[7]).replace(/^#/, '').toUpperCase();
            else if (ev.op === 'mode' && String(p[7]).toUpperCase() === 'R') ev.value = 'R';
            else ev.value = parseInt(p[7], 10) || 0;
          } else if (kind === 'capi' && p.length >= 7) {
            ev.board = p[4]; ev.cmd = p[5];
          } else if (kind === 'serial' && p.length >= 6) {
            ev.cmd = p.slice(4, p.length - 1).join('|');
            ev.label = p[p.length - 1];
          } else if (kind === 'bridge' && p.length >= 8) {
            // sequence_store.h: bridge|<bridge label>|<eol>|<text>|<label>
            ev.bridge = p[4]; ev.eol = p[5];
            ev.cmd = p.slice(6, p.length - 1).join('|');
            ev.label = p[p.length - 1];
          }
          cur.events.push(ev);
        }
      }
    });
    seqs.forEach(function (sq) { sq.duration_ms = calcSeqWallDuration(sq); });
    return seqs;
  }

  function serializeSequencesAll(seqs) {
    var lines = ['# Amidala sequences (/sequences.txt)'];
    (seqs || []).forEach(function (s) {
      lines.push('seq=' + s.name);
      if (s.home_on_stop) lines.push('opt=home_on_stop|1');
      if (s.relax_on_end) lines.push('opt=relax_on_end|1');
      (s.tracks || []).forEach(function (t) { lines.push('track=' + t.index + '|' + t.kind + '|' + t.name); });
      (s.loops || []).forEach(function (l) { lines.push('loop=' + l.start_ms + '|' + l.end_ms + '|' + l.count + '|' + l.label); });
      (s.events || []).forEach(function (e) {
        var b = 'ev=' + e.track + '|' + e.start_ms + '|' + e.duration_ms + '|' + e.type + '|';
        var lbl = e.label || '';
        if (e.type === 'audio_native') lines.push(b + e.ref + '|' + lbl);
        else if (e.type === 'audio_hcr') lines.push(b + e.ch + '|' + e.wav + '|' + lbl);
        else if (e.type === 'audio_emote') lines.push(b + e.emotion + '|' + e.level + '|' + lbl);
        else if (e.type === 'servo') lines.push(b + e.servo_kind + '|' + e.board + '|' + e.id + '|' + e.start_pct + '|' + e.end_pct + '|' + e.easing + '|' + lbl);
        else if (e.type === 'servo_group') {
          var sg = b + e.group + '|' + e.start_pct + '|' + e.end_pct + '|' + e.easing + '|' + (e.stagger_ms || 0) + '|' + lbl;
          if (e.rand_mode && e.rand_mode !== 'none') {
            sg += '|' + e.rand_mode + '|' + (e.rand_count || 0) + '|' + (e.rand_min_pct || 0) +
              '|' + (e.rand_max_pct !== undefined ? e.rand_max_pct : 100) +
              '|' + (e.rand_stagger_max_ms || 0) + '|' + (e.rand_speed_ms || 0);
          }
          lines.push(sg);
        }
        else if (e.type === 'dome') lines.push(b + e.op + '|' + e.arg + '|' + lbl);
        else if (e.type === 'servo_op') lines.push(b + e.op + '|' + (e.board || '*') + '|' + lbl);
        else if (e.type === 'axis') lines.push(b + (e.board || '') + '|' + (e.index === '*' ? '*' : (e.index || 0)) + '|' + (e.op || 'move') + '|' + (e.value || 0) + '|' + (e.speed == null ? -1 : e.speed) + '|' + lbl);
        else if (e.type === 'capi') lines.push(b + e.board + '|' + e.cmd + '|' + lbl);
        else if (e.type === 'bridge') lines.push(b + e.bridge + '|' + e.eol + '|' + e.cmd + '|' + lbl);
        else lines.push(b + e.cmd + '|' + lbl);
      });
    });
    return lines.join('\n') + '\n';
  }

  function checkSequencesTxt(text) {
    if (String(text || '').length > 512 * 1024) {
      return { ok: false, canForce: false, tooBig: true, outOfMemory: false, settings: 0, accepted: 0, problemCount: 0, problems: [] };
    }
    var settings = 0, accepted = 0, problemCount = 0, problems = [], seenSeq = false;
    String(text || '').split(/\r?\n/).forEach(function (raw, idx) {
      var s = raw.trim();
      if (!s || s.charAt(0) === '#') return;
      settings++;
      var good = false;
      if (s.indexOf('seq=') === 0 && s.length > 4) { seenSeq = true; good = true; }
      else if (seenSeq && s.indexOf('opt=') === 0 && s.slice(4).split('|').length === 2) {
        good = ['pause_dome', 'home_on_stop', 'relax_on_end', 'on_stop'].indexOf(s.slice(4).split('|')[0]) >= 0;
      } else if (seenSeq && s.indexOf('track=') === 0 && s.slice(6).split('|').length === 3) good = true;
      else if (seenSeq && s.indexOf('loop=') === 0 && s.slice(5).split('|').length === 4) {
        var lpp = s.slice(5).split('|');
        good = (parseInt(lpp[1], 10) - parseInt(lpp[0], 10) >= 100) && parseInt(lpp[2], 10) >= 2 && parseInt(lpp[2], 10) <= 50;
      }
      else if (seenSeq && s.indexOf('ev=') === 0 && s.slice(3).split('|').length >= 6) {
        var p = s.slice(3).split('|');
        if (p[3] === 'bridge') {  // its text is the device's: Amidala's command rules don't apply
          good = p.length >= 8 && !!p[4] && ['auto', 'none', 'cr', 'lf', 'crlf'].indexOf(p[5]) >= 0 && !!p.slice(6, p.length - 1).join('|');
        } else if (s.toUpperCase().indexOf('AM,DRIVE') < 0 && s.toUpperCase().indexOf('AM,SEQ') < 0) {
          good = ['audio_native', 'audio_hcr', 'audio_emote', 'servo', 'servo_group', 'dome', 'servo_op', 'axis', 'capi', 'serial', 'light'].indexOf(p[3]) >= 0;
        }
      }
      if (good) accepted++;
      else {
        problemCount++;
        if (problems.length < 20) problems.push({ line: idx + 1, why: 'rejected', text: raw.slice(0, 47) });
      }
    });
    return {
      ok: settings > 0 && problemCount === 0, canForce: accepted > 0,
      tooBig: false, outOfMemory: false, settings: settings, accepted: accepted,
      problemCount: problemCount, problems: problems
    };
  }

  function checkConfigTxt(text) {
    var settings = 0, accepted = 0, problemCount = 0, problems = [];
    String(text || '').split(/\r?\n/).forEach(function (raw, idx) {
      var s = raw.trim();
      if (!s || s.charAt(0) === '#' || s.indexOf('//') === 0) return;
      settings++;
      var eq = s.indexOf('=');
      if (eq > 0 && /^[A-Za-z0-9_]+$/.test(s.slice(0, eq))) {
        accepted++;
      } else {
        problemCount++;
        if (problems.length < 20) problems.push({ line: idx + 1, why: 'unknown setting', text: raw.slice(0, 47) });
      }
    });
    return {
      ok: settings > 0 && problemCount === 0, canForce: accepted > 0,
      tooBig: false, outOfMemory: false, settings: settings, accepted: accepted,
      problemCount: problemCount, problems: problems
    };
  }

  function fmtMember(m) {
    var inv = m.invert ? '~' : '';
    if (m.kind === 'capi') return inv + 'c:' + m.board + ':' + m.id;
    if (m.kind === 'amidala') return inv + 'a:' + m.id;
    return inv + 'm:' + m.id;
  }

  function parseMemberList(csv) {
    if (!csv) return null;
    var out = [], seen = {};
    var parts = String(csv).split(',');
    for (var i = 0; i < parts.length; i++) {
      var tok = parts[i].trim();
      if (!tok || out.length >= 24) return null;
      var inv = tok.charAt(0) === '~';
      if (inv) tok = tok.slice(1);
      var m = null, key = '';
      if (tok.indexOf('c:') === 0) {
        var cp = tok.slice(2).split(':');
        if (cp.length !== 2 || !cp[0] || !/^\d+$/.test(cp[1])) return null;
        var ci = parseInt(cp[1], 10);
        if (ci < 0 || ci > 254) return null;
        m = { kind: 'capi', board: cp[0], id: ci, invert: inv };
        key = 'capi:' + cp[0] + ':' + ci;
      } else if (tok.indexOf('a:') === 0 && /^\d+$/.test(tok.slice(2))) {
        var ai = parseInt(tok.slice(2), 10);
        if (ai < 0 || ai > 254) return null;
        m = { kind: 'amidala', board: '', id: ai, invert: inv };
        key = 'amidala::' + ai;
      } else if (tok.indexOf('m:') === 0 && /^\d+$/.test(tok.slice(2))) {
        var mi = parseInt(tok.slice(2), 10);
        if (mi < 1 || mi > 65535) return null;
        m = { kind: 'manual', board: '', id: mi, invert: inv };
        key = 'manual::' + mi;
      } else return null;
      if (seen[key]) return null;
      seen[key] = true;
      out.push(m);
    }
    return out.length ? out : null;
  }

  function checkServosTxt(text) {
    var settings = 0, accepted = 0, problemCount = 0, problems = [];
    String(text || '').split(/\r?\n/).forEach(function (raw, idx) {
      var s = raw.trim();
      if (!s || s.charAt(0) === '#' || s.indexOf('//') === 0) return;
      settings++;
      var good = s.indexOf('override=') === 0 || s.indexOf('servo=') === 0;
      if (!good && s.indexOf('group=') === 0) {
        var gp = s.slice(6).split('|');
        good = gp.length === 2 && gp[0].length >= 1 && gp[0].length <= 28 && !!parseMemberList(gp[1]);
      }
      if (good) accepted++;
      else {
        problemCount++;
        if (problems.length < 20) problems.push({ line: idx + 1, why: 'rejected', text: raw.slice(0, 47) });
      }
    });
    return {
      ok: settings > 0 && problemCount === 0, canForce: accepted > 0,
      tooBig: false, outOfMemory: false, settings: settings, accepted: accepted,
      problemCount: problemCount, problems: problems
    };
  }

  function serializeServosTxt(store) {
    var lines = ['# Amidala servos (/servos.txt)'];
    store.overrides.slice().sort(function (a, b) {
      return a.board === b.board ? a.index - b.index : (a.board < b.board ? -1 : 1);
    }).forEach(function (o) {
      lines.push('override=' + o.board + '|' + o.index + '|' + (o.group || '') + '|' + (o.label || ''));
    });
    store.manual.forEach(function (m) {
      var dev = (m.device === null || m.device === undefined) ? '' : String(m.device);
      var ch = (m.kind === 'maestro' || m.kind === 'wcb_maestro' || m.kind === 'bridge_maestro') ? String(m.channel_num) : m.channel;
      lines.push(['servo=' + m.id, m.kind, m.board, dev, ch, m.group, m.label, m.closed, m.open, m.speed].join('|'));
    });
    (store.groups || []).forEach(function (g) {
      lines.push('group=' + g.name + '|' + (g.members || []).map(fmtMember).join(','));
    });
    return lines.join('\n') + '\n';
  }

  function derivePinLists(cfg) {
    cfg.doutPins = [];
    cfg.analogPins = [];
    (cfg.assignablePins || []).forEach(function (pin, i) {
      var r = (cfg.pinRoles || [])[i];
      if (r === 'dout') cfg.doutPins.push(pin);
      else if (r === 'analog') cfg.analogPins.push(pin);
    });
  }

  // ---- Pure Engine ----------------------------------------------------------

  function createDemoEngine(seed, storage, hooks) {
    var initial = clone(seed || {});
    hooks = hooks || {};
    var nowMsFn = hooks.nowMs || function () { return Date.now(); };

    function makeInitialState() {
      var s = clone(initial);
      s.startMs = nowMsFn();
      s.estop = false;
      s.rollcallUntil = 0;
      s.capiFound = true;
      s.seqRun = { running: false, active: '', startMs: 0, totalMs: 0, runId: 0, lastStop: '' };
      s.canUpdate = { image: null, target: 0, startedMs: 0, result: 'none' };
      s.capiServoSeq = 1;
      s.capiServoOp = {};
      s.capture = { active: false, done: false, seq: '', demo: '258A', revealed: 0 };
      s.xbeeBusy = 0;
      s.xbeeState = 'idle';
      s.xbeeCmd = '';
      s.rebootRequired = false;
      s.configFiles = { current: s.configText || '', previous: null };
      s.servosFiles = { current: serializeServosTxt(s.servosStore), previous: null };
      s.sequencesFiles = { current: s.sequencesText || '', previous: null };
      s.sequences = parseSequencesText(s.sequencesText || '');
      s.monitorSeq = (s.monitorLines || []).length;
      return s;
    }

    var state = null;
    if (storage) {
      try {
        var raw = storage.getItem(STORAGE_KEY);
        if (raw) state = JSON.parse(raw);
      } catch (e) { state = null; }
    }
    if (!state || !state.config) state = makeInitialState();

    function persist() {
      if (!storage) return;
      try { storage.setItem(STORAGE_KEY, JSON.stringify(state)); } catch (e) {}
    }

    function reset() {
      if (storage) {
        try { storage.removeItem(STORAGE_KEY); } catch (e) {}
      }
      state = makeInitialState();
      return state;
    }

    function logMonitor(text, cls) {
      state.monitorLines.push({ t: text, c: cls || 'info' });
      if (state.monitorLines.length > 256) state.monitorLines = state.monitorLines.slice(-256);
      state.monitorSeq++;
    }

    function jsonRes(obj, status) {
      return { status: status || 200, contentType: 'application/json', body: JSON.stringify(obj) };
    }
    function textRes(txt, status) {
      return { status: status || 200, contentType: 'text/plain', body: String(txt) };
    }

    function dpsAlert(c) {
      var f = c.flags, n = c.id;
      if (!c.online) return { level: 'warn', circuit: n, text: 'Circuit ' + n + ': power board offline' };
      if (f & 4) return { level: 'danger', circuit: n, text: 'Circuit ' + n + ': LM5060 fault, load is off' };
      if (f & 2) return { level: 'danger', circuit: n, text: 'Circuit ' + n + ': load cut off (' + c.reason + ')' };
      if (f & 64) {
        var s = Math.floor((c.countdown_ms || 0) / 1000);
        return { level: 'danger', circuit: n, text: 'Circuit ' + n + ': battery critical, cutoff in ' + s + ' s' };
      }
      if (f & 128) return { level: 'warn', circuit: n, text: 'Circuit ' + n + ': no battery chosen, no low-battery protection' };
      if (f & 32) return { level: 'warn', circuit: n, text: 'Circuit ' + n + ': battery low' };
      return null;
    }

    function dpsEvent(c, name, code, arg) {
      c.events.unshift({ age_ms: 0, code: code, arg: arg, name: name });
      if (c.events.length > 16) c.events.length = 16;
    }

    function dpsStop(trigger, cid) {
      state.dps.powerstop = {
        active: true, trigger: trigger, circuit: cid,
        drive_stopped: true, dome: trigger === 'cutoff' ? 'stopped' : 'parking'
      };
    }

    function dpsSnapshot() {
      state.dps.circuits.forEach(function (c) {
        c.powers = parseInt(state.config['dps' + c.id + 'powers'], 10) || 15;
        c.alert = dpsAlert(c);
        var peaks = state.dpsPeaks[String(c.id)] || [];
        c.peak_ma = peaks.length ? peaks[0].ma : null;
        if (c.op && c.op.state === 'running') c.op.state = 'done';
      });
      var busOn = state.config.can === 'y';
      var dpsCanOn = state.config.dpscan === 'y';
      state.dps.can_available = true;
      state.dps.can = {
        enabled: dpsCanOn,
        bus_on: busOn,
        node: parseInt(state.config.cannode, 10) || 10,
        state: busOn ? 'running' : 'off',
        boards: dpsCanOn ? state.dps.circuits.filter(function (c) {
          return c.can_node !== null && c.can_node !== undefined;
        }).length : 0
      };
      return state.dps;
    }

    function dpsWorstAlert() {
      var worst = null;
      dpsSnapshot().circuits.forEach(function (c) {
        var a = c.alert;
        if (a && (!worst || (a.level === 'danger' && worst.level !== 'danger'))) worst = a;
      });
      return worst;
    }

    function dpsHistoryJson(cid, rangeS) {
      var pts = [];
      var base = cid === 1 ? 1800 : 5200;
      for (var i = 0; i < 360; i++) {
        var age = (359 - i) * 5000;
        if (age > rangeS * 1000) continue;
        if (age >= 600000 && age < 660000) continue;
        var t = i / 12.0;
        var avg = Math.round(base + 900 * Math.sin(t / 3.0) + 250 * Math.sin(t * 2.1));
        var spike = (i === 80 || i === 200 || i === 330 || (cid === 2 && (i === 150 || i === 290)))
          ? (cid === 2 ? 11000 : 4200) : 0;
        var lo = avg - 500 - ((i * 37) % 400);
        var hi = avg + 600 + ((i * 53) % 700) + spike;
        var vbat = (cid === 2 ? 24100 : 19700) - i * 2;
        pts.push([age, lo, avg, hi, vbat, cid === 2 ? null : 64 - Math.floor(i / 60)]);
      }
      return { circuit: cid, bucket_ms: 5000, points: pts, peaks: state.dpsPeaks[String(cid)] || [] };
    }

    function configJson() {
      var out = clone(state.config);
      var binds = state.config.snips_bindings || [];
      out.snips_bindings = binds.map(function (b, i) {
        var copyB = clone(b);
        copyB.x = bindingConflict(binds, i, b);
        copyB.sh = sharesInput(binds, i) ? 1 : 0;
        return copyB;
      });
      var owners = { 0: 'Drive right', 1: 'Drive left', 2: 'Drive throttle' };
      out.servos = (out.servos || []).map(function (sv, i) {
        var s2 = clone(sv);
        if (owners[i]) s2.o = owners[i];
        return s2;
      });
      out.btpctclash = clashingCommand(out.btl2pct, out.btl2altpct, out.btr2pct, out.btr2altpct, true) || '';
      return out;
    }

    function infoJson() {
      var d = clone(state.info);
      d.uptime_s = Math.floor((nowMsFn() - state.startMs) / 1000) + 120;
      d.debugmode = state.config.debugmode === 'y';
      d.audio = state.config.audiohw;
      d.wifi_ssid = state.config.wifissid;
      d.sstr_used = state.config.sstr.length;
      d.estop = !!state.estop;
      if (Number(state.config.controllertype) !== 1) {
        d.snips_right_batt = null;
        d.snips_left_batt = null;
        d.snips_right_charging = false;
        d.snips_left_charging = false;
      }
      d.power_seen = true;
      d.powerstop = !!state.dps.powerstop.active;
      d.poweralert = dpsWorstAlert();
      d.main_serial_role = state.config.maestroport === 'main' ? 'maestro' : 'wcb';
      ['1', '2'].forEach(function (n) {
        if (state.config.dpsport1 === 'serial' + n || state.config.dpsport2 === 'serial' + n) {
          d['serial' + n + '_role'] = 'power';
        }
        if (state.config.maestroport === 'serial' + n) {
          d['serial' + n + '_role'] = 'maestro';
        }
      });
      return d;
    }

    function canUpdateJson() {
      var u = state.canUpdate;
      var st = 'idle', busy = false, sent = 0;
      var size = u.image ? u.image.size : 0;
      if (u.startedMs) {
        var t = (nowMsFn() - u.startedMs) / 1000;
        var steps = [[0.8, 'starting'], [5.0, 'sending'], [6.5, 'restarting'], [7.5, 'checking version'], [9.0, 'confirming']];
        st = 'done';
        for (var i = 0; i < steps.length; i++) {
          if (t < steps[i][0]) { st = steps[i][1]; break; }
        }
        busy = st !== 'done';
        sent = t >= 5.0 ? size : (t > 0.8 ? Math.floor(size * (t - 0.8) / 4.2) : 0);
        if (st === 'done') u.result = 'updated';
      }
      return {
        busy: busy, state: st, result: busy ? 'none' : u.result,
        target: u.target, sent: sent, size: size, handed_off: false, refusal: '',
        image: u.image
      };
    }

    // What the air is doing (wireless_can_plan.h): running once CAN is on and
    // the network ID and key are set, else why it waits.
    function wirelessLive(w, canOn) {
      w.state = 'off'; w.hold = ''; w.error = '';
      if (!w.enabled) return;
      w.hold = !canOn ? 'CAN is off' : !w.net ? 'no network ID' : !w.key_set ? 'no network key' : '';
      if (w.hold) return;
      w.state = 'running';
      w.mac = '7C:DF:A1:0B:22:5E';
      w.stats = { to_air: 812, from_air: 1290, tx_failed: 3, rejected: 0, dropped: 0, refused: 0, loop_suspect: 0, stack_free: 2680 };
      w.peers = [
        { mac: '34:85:18:6A:01:C4', role: 'node', node: 42, rssi: -58, online: true, heard_ms: 40, lost: 0 },
        { mac: '34:85:18:6A:0F:10', role: 'node', node: 43, rssi: -71, online: true, heard_ms: 210, lost: 12 },
        { mac: 'F4:12:FA:30:9B:02', role: 'monitor', node: 0, rssi: -83, online: false, heard_ms: 65535, lost: 0 }
      ];
    }

    function networkJson() {
      var on = state.config.can === 'y';
      var node = parseInt(state.config.cannode, 10) || 10;
      var d = {
        available: true, enabled: on, node: node,
        self: { state: on ? 'online' : 'off', id: on ? node : 0 },
        bus: { state: on ? 'running' : 'off' }, nodes: [],
        wireless: { enabled: state.config.wcanenable === 'y', mode: state.config.wcanmode || 'gateway',
                    net: state.config.wcannet || '', key_set: !!state.wcanKeySet,
                    wcb: state.config.wcbenable === 'y', wcb_running: false }
      };
      wirelessLive(d.wireless, on);
      if (on) {
        d.bus.tx = 1834; d.bus.rx = 5210; d.bus.tx_failed = 0; d.bus.bus_off = 0; d.bus.tec = 0; d.bus.rec = 0;
        d.nodes = [
          { id: 30, online: true, health: 'ok', mode: 'operational', uptime_s: 7380,
            info: 'known', name: 'com.punderworks.body', sw: '0.3', vcs: '9f2c11ab', hw: '1.0' },
          { id: 61, online: true, health: 'warning', mode: 'operational', uptime_s: 7395,
            info: 'known', name: 'com.punderworks.droidpowersense', sw: '1.2', vcs: '1a2b3c4d', hw: '1.1' },
          { id: 62, online: false, health: 'ok', mode: 'operational', uptime_s: 120, info: 'none' }
        ];
      }
      var img = state.canUpdate.image;
      d.nodes.forEach(function (n) {
        n.fits = !!(img && n.name === img.board && n.hw && n.hw.indexOf('1.') === 0);
      });
      d.update = canUpdateJson();
      d.routes = [];
      for (var i = 1; i <= 8; i++) d.routes.push(state.config['canroute' + i] || '');
      if (on) {
        var stopped = state.estop ? ['drive', 'dome', 'body', 'other'] : [];
        d.safety = { stopped: stopped, reason: stopped.length ? 'e-stop' : 'none', timeout_ms: 500, sent: 7380, failed: 0 };
      }
      return d;
    }

    function capiJson() {
      var running = nowMsFn() < state.rollcallUntil;
      if (!running && state.rollcallUntil) {
        state.capiFound = true;
        state.rollcallUntil = 0;
      }
      var regSet = {};
      state.capiRegistered.forEach(function (id) { regSet[id] = true; });
      var boards = [];
      state.capiBoards.forEach(function (b) {
        var reg = !!regSet[b.id];
        if (!reg && !state.capiFound) return;
        if (b.link === 'can' && state.config.can !== 'y') return;
        var d = clone(b);
        d.registered = reg;
        d.capsRead = reg;
        if (!reg) { d.type = ''; d.caps = []; d.prefixes = []; d.unsaved = false; d.wifiAp = null; d.telemFaults = 0; d.telemWarnings = 0; }
        else {
          var tl = (state.capiTelem && state.capiTelem[b.id]) || [];
          d.telemFaults = tl.filter(function (c) { return !!c.fault; }).length;
          d.telemWarnings = tl.filter(function (c) { return !!c.warn; }).length;
        }
        boards.push(d);
      });
      var byPfx = {};
      boards.forEach(function (b) {
        if (!(b.registered && b.capsRead)) return;
        b.prefixes.forEach(function (px) {
          if (!byPfx[px]) byPfx[px] = [];
          byPfx[px].push(b.id);
        });
      });
      var clashes = Object.keys(byPfx).filter(function (px) { return byPfx[px].length > 1; })
        .map(function (px) { return { prefix: px, boards: byPfx[px] }; });
      return { rollcall: running, boards: boards, clashes: clashes };
    }

    function capiCommandsJson() {
      var regSet = {};
      state.capiRegistered.forEach(function (id) { regSet[id] = true; });
      var boards = [];
      state.capiBoards.forEach(function (b) {
        if (!regSet[b.id]) return;
        if (b.link === 'can' && state.config.can !== 'y') return;
        if (!b.caps.some(function (c) { return c.name === 'CMD'; })) return;
        boards.push({
          id: b.id, name: b.name, status: b.status, link: b.link, node: b.node,
          loaded: true, loading: false, truncated: false,
          commands: clone(state.capiCommands[b.id] || [])
        });
      });
      return { boards: boards };
    }

    function axesJson() {
      var stopped = !!(state.estop || (state.dps && state.dps.powerstop && state.dps.powerstop.active));
      var reason = state.estop ? 'Emergency stop is active' : (stopped ? 'Power stop is active' : '');
      var regSet = {};
      state.capiRegistered.forEach(function (id) { regSet[id] = true; });
      var boards = [];
      state.capiBoards.forEach(function (b) {
        if (!regSet[b.id]) return;
        if (b.link === 'can' && state.config.can !== 'y') return;
        if (!b.caps.some(function (c) { return c.name === 'AXIS'; })) return;
        var list = (state.capiAxes && state.capiAxes[b.id]) || [];
        boards.push({
          id: b.id, name: b.name, status: b.status, link: b.link, node: b.node,
          loaded: true, loading: false,
          lastOp: (state.capiAxisOp && state.capiAxisOp[b.id]) || { seq: 0, ok: true, reason: '', error: '' },
          axes: clone(list)
        });
      });
      return { stopped: stopped, stop_reason: reason, boards: boards };
    }

    function handleAxesPost(path, params, query) {
      var op = path.split('/').pop();
      var arg = function (k, d) {
        if (params && params[k] !== undefined) return String(params[k]);
        if (query && query[k] !== undefined) return String(query[k]);
        return d === undefined ? '' : d;
      };
      var bid = arg('board');
      if (!state.capiAxes || !state.capiAxes[bid] || state.capiRegistered.indexOf(bid) < 0) {
        return textRes('board isn’t ready', 409);
      }
      if (op === 'refresh') return jsonRes({ ok: true });
      var stopped = !!(state.estop || (state.dps && state.dps.powerstop && state.dps.powerstop.active));
      if ((op === 'move' || op === 'rel' || op === 'home') && stopped) {
        return textRes('Emergency stop is active', 409);
      }
      if (op === 'vel' && (parseInt(arg('speed', '0'), 10) || 0) !== 0 && stopped) {
        return textRes('Emergency stop is active', 409);
      }
      state.capiAxisSeq = (state.capiAxisSeq || 1);
      var seq = state.capiAxisSeq++;
      var list = state.capiAxes[bid];
      var idxStr = arg('index', '*');
      var targets = idxStr === '*' ? list : list.filter(function (a) { return a.index === parseInt(idxStr, 10); });
      if (!targets.length) return textRes('invalid axis index', 400);
      targets.forEach(function (a) {
        if (op === 'move') {
          var v = parseInt(arg('target', '0'), 10) || 0;
          a.pos = Math.max(a.min, Math.min(a.max, v));
          a.state = 'moving';
        } else if (op === 'rel') {
          var n = (a.pos || 0) + (parseInt(arg('delta', '0'), 10) || 0);
          if (a.wraps && a.max > a.min) {
            var span = a.max - a.min;
            n = a.min + (((n - a.min) % span + span) % span);
          } else {
            n = Math.max(a.min, Math.min(a.max, n));
          }
          a.pos = n;
          a.state = 'moving';
        } else if (op === 'vel') {
          a.state = (parseInt(arg('speed', '0'), 10) || 0) === 0 ? 'idle' : 'spinning';
        } else if (op === 'home' && a.canHome && !a.managed) {
          a.pos = a.min;
          a.state = 'homing';
        } else if (op === 'stop') {
          a.state = 'idle';
        }
      });
      if (!state.capiAxisOp) state.capiAxisOp = {};
      state.capiAxisOp[bid] = { seq: seq, ok: true, reason: '', error: '' };
      return jsonRes({ ok: true, seq: seq });
    }

    function lightsJson() {
      var regSet = {};
      state.capiRegistered.forEach(function (id) { regSet[id] = true; });
      var boards = [];
      state.capiBoards.forEach(function (b) {
        if (!regSet[b.id]) return;
        if (b.link === 'can' && state.config.can !== 'y') return;
        if (!b.caps.some(function (c) { return c.name === 'LIGHT'; })) return;
        var list = (state.capiLights && state.capiLights[b.id]) || [];
        boards.push({
          id: b.id, name: b.name, status: b.status, link: b.link, node: b.node,
          loaded: true, loading: false,
          lastOp: (state.capiLightOp && state.capiLightOp[b.id]) || { seq: 0, ok: true, reason: '', error: '' },
          zones: clone(list)
        });
      });
      return { boards: boards };
    }

    function handleLightsPost(path, params, query) {
      var op = path.split('/').pop();
      var arg = function (k, d) {
        if (params && params[k] !== undefined) return String(params[k]);
        if (query && query[k] !== undefined) return String(query[k]);
        return d === undefined ? '' : d;
      };
      var bid = arg('board');
      if (!state.capiLights || !state.capiLights[bid] || state.capiRegistered.indexOf(bid) < 0) {
        return textRes('board isn’t ready', 409);
      }
      if (op === 'refresh') return jsonRes({ ok: true });
      state.capiLightSeq = (state.capiLightSeq || 1);
      var seq = state.capiLightSeq++;
      var list = state.capiLights[bid];
      var idxStr = arg('index', '*');
      var targets = idxStr === '*' ? list : list.filter(function (z) { return z.index === parseInt(idxStr, 10); });
      if (!targets.length) return textRes('invalid zone index', 400);
      targets.forEach(function (z) {
        if (op === 'power') {
          z.state = parseInt(arg('on', '1'), 10) ? 'on' : 'off';
        } else if (op === 'bright') {
          z.brightness = Math.max(0, Math.min(100, parseInt(arg('value', '100'), 10) || 0));
          if (z.brightness > 0 && z.state === 'off') z.state = 'on';
        } else if (op === 'color') {
          z.color = arg('color', 'FFFFFF').replace(/^#/, '').toUpperCase().slice(0, 6);
        } else if (op === 'mode') {
          var ms = arg('mode', '0');
          if (String(ms).toUpperCase() === 'R') {
            z.mode = ((z.mode || 0) + 1) % Math.max(1, z.modeCount || 1);
          } else {
            z.mode = parseInt(ms, 10) || 0;
          }
          if (z.state === 'off') z.state = 'on';
        }
      });
      if (!state.capiLightOp) state.capiLightOp = {};
      state.capiLightOp[bid] = { seq: seq, ok: true, reason: '', error: '' };
      return jsonRes({ ok: true, seq: seq });
    }

    function telemJson() {
      var regSet = {};
      state.capiRegistered.forEach(function (id) { regSet[id] = true; });
      var boards = [];
      state.capiBoards.forEach(function (b) {
        if (!regSet[b.id]) return;
        if (b.link === 'can' && state.config.can !== 'y') return;
        if (!b.caps.some(function (c) { return c.name === 'TELEM'; })) return;
        var chs = (state.capiTelem && state.capiTelem[b.id]) || [];
        boards.push({
          id: b.id, name: b.name, status: b.status, link: b.link, node: b.node,
          loaded: true, loading: false,
          faults: chs.filter(function (c) { return !!c.fault; }).length,
          warnings: chs.filter(function (c) { return !!c.warn; }).length,
          channels: clone(chs)
        });
      });
      return { boards: boards };
    }

    function paramsJson() {
      var regSet = {};
      state.capiRegistered.forEach(function (id) { regSet[id] = true; });
      var boards = [];
      state.capiBoards.forEach(function (b) {
        if (!regSet[b.id]) return;
        if (b.link === 'can' && state.config.can !== 'y') return;
        if (!b.caps.some(function (c) { return c.name === 'PARAM'; })) return;
        boards.push({
          id: b.id, name: b.name, status: b.status, unsaved: !!b.unsaved,
          link: b.link, node: b.node, loaded: true, loading: false,
          lastOp: (state.capiParamOp && state.capiParamOp[b.id]) || { seq: 0, ok: true, reason: '', error: '' },
          params: clone((state.capiParams && state.capiParams[b.id]) || [])
        });
      });
      return { boards: boards };
    }

    function handleParamsPost(path, params, query) {
      var op = path.split('/').pop();
      var arg = function (k, d) {
        if (params && params[k] !== undefined) return String(params[k]);
        if (query && query[k] !== undefined) return String(query[k]);
        return d === undefined ? '' : d;
      };
      var bid = arg('board');
      if (!state.capiParams || !state.capiParams[bid] || state.capiRegistered.indexOf(bid) < 0) {
        return textRes('board isn’t ready', 409);
      }
      if (op === 'refresh') return jsonRes({ ok: true });
      state.capiParamSeq = (state.capiParamSeq || 1);
      var seq = state.capiParamSeq++;
      var bobj = state.capiBoards.filter(function (x) { return x.id === bid; })[0];
      if (op === 'set') {
        var idx = parseInt(arg('index', '0'), 10) || 0;
        var p = state.capiParams[bid].filter(function (x) { return x.index === idx; })[0];
        if (!p || p.readonly) return textRes('parameter is read-only', 409);
        p.value = arg('value', '').slice(0, 16);
        if (bobj) bobj.unsaved = true;
      } else if (op === 'save') {
        if (bobj) bobj.unsaved = false;
      } else if (op === 'reset') {
        if (bobj) bobj.unsaved = true;
      }
      if (!state.capiParamOp) state.capiParamOp = {};
      state.capiParamOp[bid] = { seq: seq, ok: true, reason: '', error: '' };
      return jsonRes({ ok: true, seq: seq });
    }

    function servosJson() {
      var stopped = !!(state.estop || state.dps.powerstop.active);
      var why = state.estop ? 'Emergency stop is active' : (state.dps.powerstop.active ? 'A power stop is active' : '');
      var owners = { 0: 'Drive right', 1: 'Drive left', 2: 'Drive throttle' };
      var ovMap = {};
      state.servosStore.overrides.forEach(function (o) { ovMap[o.board + ':' + o.index] = o; });
      var amidala = (state.config.servos || []).map(function (sv, i) {
        var chLbl = 'Servo ' + (i + 1);
        var ov = ovMap['AMIDALA:' + i];
        var lOv = !!(ov && ov.label), gOv = !!(ov && ov.group);
        return {
          index: i, channel: chLbl,
          label: lOv ? ov.label : chLbl, group: gOv ? ov.group : 'Amidala/Outputs',
          orig_label: chLbl, orig_group: 'Amidala/Outputs',
          label_override: lOv, group_override: gOv,
          owner: owners[i] || '',
          min: sv.min, max: sv.max, n: sv.n, d: sv.d, t: sv.t, sp: sv.sp, r: !!sv.r
        };
      });
      var regSet = {};
      state.capiRegistered.forEach(function (id) { regSet[id] = true; });
      var boards = [];
      state.capiBoards.forEach(function (b) {
        if (!regSet[b.id]) return;
        if (b.link === 'can' && state.config.can !== 'y') return;
        if (!b.caps.some(function (c) { return c.name === 'SERVO'; })) return;
        var bSv = (state.capiServos[b.id] || []).map(function (s) {
          var row = clone(s);
          var ov = ovMap[b.id + ':' + s.index];
          row.orig_label = s.label; row.orig_group = s.group;
          row.label_override = !!(ov && ov.label);
          row.group_override = !!(ov && ov.group);
          if (row.label_override) row.label = ov.label;
          if (row.group_override) row.group = ov.group;
          return row;
        });
        boards.push({
          id: b.id, name: b.name, status: b.status, link: b.link, node: b.node,
          unsaved: b.unsaved, loaded: true, loading: false,
          lastOp: state.capiServoOp[b.id] || { seq: 0, ok: true, reason: '', error: '' },
          servos: bSv
        });
      });
      return {
        stopped: stopped, stop_reason: why,
        minpulse: parseInt(state.config.minpulse, 10) || 1000,
        maxpulse: parseInt(state.config.maxpulse, 10) || 2000,
        maestro_ready: state.config.maestroport !== 'none',
        maestro_dev: parseInt(state.config.maestrodev, 10) || 12,
        wcb_ready: state.config.wcbenable === 'y',
        // The demo's CAN bus has no DroidCANBridge boards on it.
        has_can: true,
        can_ready: state.config.can === 'y',
        bridges: [],
        amidala: amidala, boards: boards, manual: clone(state.servosStore.manual),
        groups: clone(state.servosStore.groups || [])
      };
    }

    function soundsJson() {
      var avail = state.config.audiohw === 'native';
      if (!avail) return { available: false, root: '/sounds', folders: [], sounds: [], skipped: 0, count: 0 };
      return {
        available: true,
        root: '/sounds',
        folders: clone(state.folders),
        sounds: state.sounds.map(function (s) { return clone(s); }),
        skipped: 0,
        count: state.sounds.length
      };
    }

    function hcrWavsJson() {
      if (state.config.audiohw !== 'hcr') {
        return { available: false, state: 'idle', truncated: false, count: 0, wavs: [] };
      }
      return { available: true, state: 'done', truncated: false, count: state.hcrWavs.length, wavs: clone(state.hcrWavs) };
    }

    function sequencesStatusJson() {
      var sr = state.seqRun;
      var elapsed = 0;
      if (sr.running) {
        elapsed = nowMsFn() - sr.startMs;
        if (elapsed >= sr.totalMs) {
          sr.running = false; sr.lastStop = 'completed'; elapsed = 0;
        }
      }
      var stopped = !!(state.estop || state.dps.powerstop.active);
      var why = state.estop ? 'Emergency stop is active' : (state.dps.powerstop.active ? 'A power stop is active' : '');
      if (stopped && sr.running) { sr.running = false; sr.lastStop = 'estop'; elapsed = 0; }
      var total = sr.running ? sr.totalMs : 0;
      var pct = sr.running ? (total > 0 ? Math.min(100, Math.floor((elapsed * 100) / total)) : 100) : -1;
      return {
        running: sr.running, active: sr.running ? sr.active : '', run_id: sr.runId,
        elapsed_ms: elapsed, total_ms: total, progress_pct: pct,
        last_stop: sr.lastStop, stopped: stopped, stop_reason: why
      };
    }

    function soundUploadRefusal(folder, filename, replace) {
      var badName = function (n) { return !n || n.charAt(0) === '.' || /[\x00-\x1f/\\:*?"<>|]/.test(n) || /[ .]$/.test(n); };
      if (folder && (badName(folder) || folder.length > 31)) return 'Give the folder a name a card can hold.';
      var m = /^(.*)\.(mp3|wav)$/i.exec(filename || '');
      if (!m) return 'Only MP3 and WAV files can be sounds.';
      if (badName(m[1]) || m[1].length > 47) return 'That name can’t be a sound’s name.';
      var dup = state.sounds.some(function (s) {
        return s.folder.toLowerCase() === folder.toLowerCase() && s.name.toLowerCase() === m[1].toLowerCase();
      });
      if (!replace && dup) return 'There’s already a sound by that name.';
      return '';
    }

    function handleSoundOrganize(path, params) {
      if (path === '/api/sounds/folder') {
        var name = params.name || '';
        if (!name || name.charAt(0) === '.' || /[\x00-\x1f/\\:*?"<>|]/.test(name) || /[ .]$/.test(name) || name.length > 31) {
          return 'That can’t be a folder’s name.';
        }
        if (state.folders.some(function (f) { return f.toLowerCase() === name.toLowerCase(); })) {
          return 'There’s already a folder by that name.';
        }
        state.folders.push(name);
        return '';
      }
      if (path === '/api/sounds/folder/delete') {
        var fMatch = state.folders.find(function (f) { return f.toLowerCase() === (params.name || '').toLowerCase(); });
        if (!fMatch) return 'No folder by that name: rescan the card?';
        if (state.sounds.some(function (s) { return s.folder.toLowerCase() === fMatch.toLowerCase(); })) {
          return 'Move the folder’s sounds out first.';
        }
        state.folders = state.folders.filter(function (f) { return f !== fMatch; });
        return '';
      }
      var ref = params.ref || '', to = params.to || '';
      var sl = ref.lastIndexOf('/');
      var fld = sl >= 0 ? ref.slice(0, sl) : '', sname = sl >= 0 ? ref.slice(sl + 1) : ref;
      var hit = state.sounds.find(function (s) {
        return s.folder.toLowerCase() === fld.toLowerCase() && s.name.toLowerCase() === sname.toLowerCase();
      });
      if (!hit) return 'No sound by that name: rescan the card?';
      if (to) {
        var tf = state.folders.find(function (f) { return f.toLowerCase() === to.toLowerCase(); });
        if (!tf) return 'No folder by that name: rescan the card?';
        to = tf;
      }
      if (fld.toLowerCase() === to.toLowerCase()) return '';
      var conflict = state.sounds.some(function (s) {
        return s.folder.toLowerCase() === to.toLowerCase() && s.name.toLowerCase() === hit.name.toLowerCase();
      });
      if (conflict) return 'Destination already has a sound called ' + hit.name + '.';
      hit.folder = to;
      return '';
    }

    function handleConfigPost(params) {
      var key = params.key || '';
      var value = params.value !== undefined ? String(params.value) : '';
      var cfg = state.config;

      // WirelessCAN (wireless_can_settings.h): the key is kept apart from the
      // config (on the droid it's in flash) and never sent back.
      if (key === 'wcankey') {
        if (value === '') { state.wcanKeySet = false; return textRes('OK'); }
        if (!/^[0-9A-Fa-f]{32}$/.test(value) || /^0+$/.test(value)) return textRes('the key is exactly 32 hex digits, not all zeros', 400);
        state.wcanKeySet = true;
        return textRes('OK');
      }
      if (key === 'wcannet') {
        var hex = /^0x/i.test(value) ? value.slice(2) : value;
        if (!/^[0-9A-Fa-f]{1,8}$/.test(hex) || parseInt(hex, 16) === 0) return textRes('the network ID is 1-8 hex digits, not 0 (e.g. 0x1A2B3C4D)', 400);
        cfg.wcannet = '0x' + ('00000000' + parseInt(hex, 16).toString(16).toUpperCase()).slice(-8);
        return textRes('OK');
      }
      if ((key === 'wcanenable' || key === 'wcbenable') && value === 'y') {
        cfg[key === 'wcanenable' ? 'wcbenable' : 'wcanenable'] = 'n';
      }

      if (key === 'audiohw' && value === 'hcr' && cfg.maestroport === 'main') {
        return textRes('the main serial port is the Maestro’s: move the Maestro first', 400);
      }
      if (key === 'maestroport') {
        if (['none', 'serial1', 'serial2', 'main'].indexOf(value) < 0) return textRes('unrecognized port', 400);
        if (value === 'main') {
          if (cfg.audiohw === 'hcr') return textRes('the main serial port is the HCR’s: set audio to none first', 400);
          if (cfg.dpsport1 === 'wcb' || cfg.dpsport2 === 'wcb') return textRes('a power board behind a WCB uses the main serial port', 400);
        } else if (value !== 'none') {
          var da = cfg.domehw === 'roboclaw' || cfg.domehw === 'saber';
          var dra = ['sabertooth', 'roboteq-serial', 'roboteq-pwm-serial'].indexOf(cfg.drivehw) >= 0;
          if ((da && cfg.domeserialport === value) || (dra && cfg.driveserialport === value)) {
            return textRes('port already used by the dome or drive', 400);
          }
          if (value === cfg.dpsport1 || value === cfg.dpsport2) return textRes('port already used by a power board', 400);
        }
        cfg.maestroport = value;
        return textRes('OK');
      }
      if (key === 'domeserialport' || key === 'driveserialport') {
        if (value === 'serial1' || value === 'serial2') {
          var dActive = cfg.domehw === 'roboclaw' || cfg.domehw === 'saber';
          var drActive = ['sabertooth', 'roboteq-serial', 'roboteq-pwm-serial'].indexOf(cfg.drivehw) >= 0;
          var other = key === 'domeserialport' ? 'driveserialport' : 'domeserialport';
          if (value === cfg.dpsport1 || value === cfg.dpsport2) return textRes('port already used by a power board', 400);
          if (value === cfg.maestroport) return textRes('port already used by the Maestro', 400);
          if (dActive && drActive && cfg[other] === value && cfg[key] !== value) cfg[other] = cfg[key];
        }
        cfg[key] = value;
        return textRes('OK');
      }
      if (key === 'dpsport1' || key === 'dpsport2') {
        if (['none', 'serial1', 'serial2', 'wcb'].indexOf(value) < 0) return textRes('unrecognized port', 400);
        if (value === 'wcb' && cfg.maestroport === 'main' && cfg[key] !== 'wcb') {
          return textRes('the main serial port is the Maestro’s', 400);
        }
        if (value !== 'none' && value !== 'wcb') {
          var dAct = cfg.domehw === 'roboclaw' || cfg.domehw === 'saber';
          var drAct = ['sabertooth', 'roboteq-serial', 'roboteq-pwm-serial'].indexOf(cfg.drivehw) >= 0;
          if ((dAct && cfg.domeserialport === value) || (drAct && cfg.driveserialport === value)) {
            return textRes('port already used by the dome or drive', 400);
          }
          var oDps = key === 'dpsport1' ? 'dpsport2' : 'dpsport1';
          if (cfg[oDps] === value) return textRes('port already used by the other power board', 400);
          if (cfg.maestroport === value) return textRes('port already used by the Maestro', 400);
        }
        cfg[key] = value;
        return textRes('OK');
      }
      if (key === 'dpswcb1' || key === 'dpswcb2') {
        var wm = /^(?:[Ww](\d{1,3}))?[Ss]([1-5])$/.exec(value);
        if (value && (!wm || (wm[1] && (parseInt(wm[1], 10) < 1 || parseInt(wm[1], 10) > 20)))) {
          return textRes('rejected', 400);
        }
        cfg[key] = value.toUpperCase();
        return textRes('OK');
      }
      if (['btl2pct', 'btr2pct', 'btl2altpct', 'btr2altpct'].indexOf(key) >= 0) {
        if (!validPrefix(value)) return textRes('up to 15 characters, no spaces, commas, quotes or backslashes', 400);
        var mine = key.indexOf('l2') >= 0 ? 'l2' : 'r2';
        var oth = mine === 'l2' ? 'r2' : 'l2';
        var norm = key.indexOf('alt') < 0 ? value : cfg['bt' + mine + 'pct'];
        var alt = key.indexOf('alt') >= 0 ? value : cfg['bt' + mine + 'altpct'];
        var clash = clashingCommand(norm, alt, cfg['bt' + oth + 'pct'], cfg['bt' + oth + 'altpct'], true);
        if (clash) return textRes('The other trigger already sends ' + clash, 409);
        cfg[key] = value;
        return textRes('OK');
      }
      if (key === 'liboff') {
        if (!/^[a-z0-9,-]{0,127}$/.test(value)) return textRes('invalid liboff value', 400);
        cfg.liboff = value;
        return textRes('OK');
      }
      if (/^gadget_\d+_type$/.test(key)) {
        var gi = parseInt(key.slice(7, -5), 10);
        if (cfg.gadgets_cfg[gi]) cfg.gadgets_cfg[gi].type = parseInt(value, 10) || 0;
        return textRes('OK');
      }
      if (/^gadget_\d+_sstr$/.test(key)) {
        var gsi = parseInt(key.slice(7, -5), 10);
        if (cfg.gadgets_cfg[gsi]) {
          cfg.gadgets_cfg[gsi].sstr = value.split(',').filter(function (x) { return parseInt(x, 10) > 0; }).map(function (x) { return parseInt(x, 10); });
        }
        return textRes('OK');
      }
      var pinM = /^pin(\d+)role$/.exec(key);
      if (pinM) {
        var pin = parseInt(pinM[1], 10);
        var pIdx = cfg.assignablePins.indexOf(pin);
        if (pIdx >= 0) {
          if (cfg.pinAllowedRoles[pIdx].indexOf(value) < 0) return textRes('not supported by this header’s circuit', 400);
          if (value === 'hall') {
            cfg.pinRoles.forEach(function (r, j) { if (j !== pIdx && r === 'hall') cfg.pinRoles[j] = 'dout'; });
          }
          cfg.pinRoles[pIdx] = value;
          derivePinLists(cfg);
        }
        return textRes('OK');
      }
      if (/^drivemode[1-3]$/.test(key)) {
        var dm = value.split(',');
        var okDm = dm.length === 4 && dm[0].length >= 1 && dm[0].length <= 12 && !/["\\]/.test(dm[0]) &&
          dm.slice(1).every(function (x) { return /^\d+$/.test(x) && parseInt(x, 10) >= 1 && parseInt(x, 10) <= 100; });
        if (!okDm) return textRes('use name,top speed %,speed-up smoothing,slow-down smoothing', 400);
      }
      if (key === 's') {
        var sp = value.split(',');
        var sidx = (parseInt(sp[0], 10) || 0) - 1;
        if (sp.length >= 2 && cfg.servos[sidx]) {
          var sv = cfg.servos[sidx];
          if (sp.length > 1) sv.min = parseInt(sp[1], 10);
          if (sp.length > 2) sv.max = parseInt(sp[2], 10);
          if (sp.length > 3) sv.n = parseInt(sp[3], 10);
          if (sp.length > 4) sv.d = parseInt(sp[4], 10);
          if (sp.length > 5) sv.t = parseInt(sp[5], 10);
          if (sp.length > 6) sv.sp = parseInt(sp[6], 10);
          if (sp.length > 7) sv.r = parseInt(sp[7], 10);
        }
        return textRes('OK');
      }
      if (key.indexOf('btn_') === 0) {
        var bp = key.split('_');
        if (bp.length === 3) {
          var bn = parseInt(bp[1], 10) - 1;
          var lyr = { press: 'p', long: 'l', alt: 'a', double: 'd' }[bp[2]];
          if (cfg.buttons[bn] && lyr) {
            if (value === 'altbtn') { cfg.altbtn = bn + 1; cfg.buttons[bn].p = { t: 0 }; }
            else if (value === 'mutebutton') { cfg.mutebutton = bn + 1; cfg.buttons[bn].p = { t: 0 }; }
            else {
              var bAct = webAction(value);
              if (!bAct) return textRes('That isn’t a sound a button can play.', 409);
              cfg.buttons[bn][lyr] = bAct;
            }
          }
        }
        return textRes('OK');
      }
      if (key.indexOf('gesture_del_') === 0) {
        var gd = parseInt(key.slice(12), 10);
        if (gd >= 0 && gd < cfg.gestures.length) cfg.gestures.splice(gd, 1);
        return textRes('OK');
      }
      if (key === 'gesture_add' || /^gesture_\d+$/.test(key)) {
        var gc = value.indexOf(',');
        var gSeq = gc >= 0 ? value.slice(0, gc) : value;
        var gAct = webAction(gc >= 0 ? value.slice(gc + 1) : '0');
        if (!gAct) return textRes('That isn’t a sound a button can play.', 409);
        var entryG = Object.assign({ x: 0, y: 0 }, gAct, { seq: gSeq });
        if (key === 'gesture_add') cfg.gestures.push(entryG);
        else {
          var gi2 = parseInt(key.slice(8), 10);
          if (gi2 >= 0 && gi2 < cfg.gestures.length) cfg.gestures[gi2] = entryG;
        }
        return textRes('OK');
      }
      if (key.indexOf('sbind_') === 0) {
        var bi = parseInt(key.slice(6), 10);
        if (bi >= 0 && bi < 6) {
          var parsedB = value ? parseBinding(value) : { u: 0, s: 0, src: 0, t: 0, a: 0, min: 0, max: 100, inv: 0, p: '', ap: '' };
          if (!parsedB) return textRes('invalid binding', 400);
          var reason = bindingConflict(cfg.snips_bindings, bi, parsedB);
          if (reason) return textRes(reason, 409);
          cfg.snips_bindings[bi] = parsedB;
        }
        return textRes('OK');
      }
      if (key.indexOf('rcaux') === 0) {
        if (!/^rcaux[1-6]$/.test(key)) return textRes('invalid RC aux index', 400);
        var rca = parseRcAux(value);
        if (!rca) return textRes('invalid RC aux switch config', 400);
        cfg.rc_aux[parseInt(key.charAt(5), 10) - 1] = rca;
        return textRes('OK');
      }
      if (key === 'rcchn') {
        var rcN = parseInt(value, 10);
        if (isNaN(rcN) || rcN < 6 || rcN > 12) return textRes('rcchn must be 6-12', 400);
        cfg.rcchn = rcN;
        return textRes('OK');
      }
      if (key.indexOf('sstr_del_') === 0) {
        var sd = parseInt(key.slice(9), 10);
        if (sd >= 0 && sd < cfg.sstr.length) {
          cfg.sstr.splice(sd, 1);
          cfg.sstr_user_cnt = cfg.sstr.length;
        }
        return textRes('OK');
      }
      if (key === 'sstr_favs' || key === 'sstr_hidden' || key === 'sstr_util') {
        cfg[key] = value.split(',').filter(function (x) { return /^\d+$/.test(x.trim()); }).map(function (x) { return parseInt(x.trim(), 10); });
        return textRes('OK');
      }
      if (key.indexOf('sstr_cat_del_') === 0) {
        var scd = parseInt(key.slice(13), 10);
        if (scd >= 0 && scd < cfg.sstr_cats.length) cfg.sstr_cats.splice(scd, 1);
        return textRes('OK');
      }
      if (key === 'sstr_cat_add' || /^sstr_cat_\d+$/.test(key)) {
        var cp = value.indexOf('|');
        if (cp >= 0) {
          var cEntry = {
            name: value.slice(0, cp),
            idx: value.slice(cp + 1).split(',').filter(function (x) { return /^\d+$/.test(x.trim()); }).map(function (x) { return parseInt(x.trim(), 10); })
          };
          if (key === 'sstr_cat_add') cfg.sstr_cats.push(cEntry);
          else {
            var sci = parseInt(key.slice(9), 10);
            if (sci === cfg.sstr_cats.length) cfg.sstr_cats.push(cEntry);
            else if (sci >= 0 && sci < cfg.sstr_cats.length) cfg.sstr_cats[sci] = cEntry;
          }
        }
        return textRes('OK');
      }
      if (key === 'sstr_add' || /^sstr_\d+$/.test(key)) {
        var sp2 = value.indexOf('|');
        var sName = sp2 >= 0 ? value.slice(0, sp2) : '';
        var sCmd = sp2 >= 0 ? value.slice(sp2 + 1) : value;
        var sObj = { n: sName, s: sCmd };
        if (key !== 'sstr_add') {
          var si2 = parseInt(key.slice(5), 10);
          if (si2 < cfg.sstr.length) {
            sObj.id = cfg.sstr[si2].id || 0;
            cfg.sstr[si2] = sObj;
          } else {
            cfg.sstr.push(sObj);
          }
        } else {
          cfg.sstr.push(sObj);
        }
        assignSstrIds(cfg.sstr);
        cfg.sstr_user_cnt = cfg.sstr.length;
        return textRes('OK');
      }
      if (key.indexOf('estopstr_') === 0 || key.indexOf('resumestr_') === 0) {
        var isRes = key.indexOf('resumestr_') === 0;
        var listName = isRes ? 'resume_cmds' : 'estop_cmds';
        var restK = isRes ? key.slice(10) : key.slice(9);
        if (!cfg[listName]) cfg[listName] = [];
        if (restK === 'add') {
          if (value && cfg[listName].length < 16) cfg[listName].push(value);
        } else if (restK.indexOf('del_') === 0) {
          var di = parseInt(restK.slice(4), 10);
          if (di >= 0 && di < cfg[listName].length) cfg[listName].splice(di, 1);
        } else if (/^\d+$/.test(restK)) {
          var ui = parseInt(restK, 10);
          if (ui >= 0 && ui < cfg[listName].length && value) cfg[listName][ui] = value;
        }
        return textRes('OK');
      }
      if (key in cfg) {
        if (['xbr', 'xbl', 'wcboct2', 'wcboct3'].indexOf(key) >= 0) cfg[key] = value;
        else if (/^-?\d+$/.test(value)) cfg[key] = parseInt(value, 10);
        else cfg[key] = value;
        logMonitor('cfg: ' + key + '=' + value, 'info');
      }
      return textRes('OK');
    }

    function handleServosPost(path, params, query) {
      var op = path.split('/').pop();
      function arg(k, d) {
        if (params[k] !== undefined) return params[k];
        if (query[k] !== undefined) return query[k];
        return d === undefined ? '' : d;
      }
      if ((op === 'move' || op === 'home') && (state.estop || state.dps.powerstop.active)) {
        return textRes('Emergency stop is active', 409);
      }
      if (path === '/api/servos/group/delete') {
        var dgName = arg('name').trim();
        var gList = state.servosStore.groups || [];
        var kept = gList.filter(function (g) { return g.name.toLowerCase() !== dgName.toLowerCase(); });
        if (kept.length === gList.length) return textRes('servo group not found', 404);
        state.servosStore.groups = kept;
        state.servosFiles.current = serializeServosTxt(state.servosStore);
        return jsonRes({ ok: true });
      }
      if (op === 'group') {
        var gName = arg('name').trim();
        var gRep = arg('replace').trim();
        var ml = parseMemberList(arg('members').trim());
        if (!gName || gName.length > 28 || /[|,"\\]/.test(gName)) return textRes('invalid group name', 400);
        if (!ml) return textRes('invalid member list', 400);
        if (!state.servosStore.groups) state.servosStore.groups = [];
        var groups = state.servosStore.groups;
        if (gRep && gRep.toLowerCase() !== gName.toLowerCase()) {
          if (groups.some(function (g) { return g.name.toLowerCase() === gName.toLowerCase(); })) {
            return textRes('group name already exists', 409);
          }
          var oldI = groups.findIndex(function (g) { return g.name.toLowerCase() === gRep.toLowerCase(); });
          if (oldI >= 0) groups[oldI] = { name: gName, members: ml };
          else groups.push({ name: gName, members: ml });
        } else {
          var exI = groups.findIndex(function (g) { return g.name.toLowerCase() === gName.toLowerCase(); });
          if (exI >= 0) groups[exI] = { name: gName, members: ml };
          else {
            if (groups.length >= 32) return textRes('group limit reached', 409);
            groups.push({ name: gName, members: ml });
          }
        }
        state.servosFiles.current = serializeServosTxt(state.servosStore);
        return jsonRes({ ok: true });
      }
      if (op === 'move' && arg('source') === 'group') {
        var mvName = arg('name').trim();
        var gHit = (state.servosStore.groups || []).find(function (g) { return g.name.toLowerCase() === mvName.toLowerCase(); });
        if (!gHit) return textRes('servo group not found', 404);
        return jsonRes({ ok: true });
      }
      if (path === '/api/servos/manual/delete') {
        var delId = parseInt(arg('id', '0'), 10) || 0;
        var prevLen = state.servosStore.manual.length;
        state.servosStore.manual = state.servosStore.manual.filter(function (x) { return x.id !== delId; });
        if (state.servosStore.manual.length === prevLen) return textRes('manual servo not found', 404);
        state.servosFiles.current = serializeServosTxt(state.servosStore);
        return jsonRes({ ok: true });
      }
      if (op === 'override') {
        var bd = arg('board').trim();
        var idx = parseInt(arg('index', '-1'), 10);
        if (!bd || idx < 0 || idx > 254) return textRes('invalid board or servo index', 400);
        var arr = state.servosStore.overrides;
        var existing = arr.findIndex(function (o) { return o.board === bd && o.index === idx; });
        if (arg('clear') === '1') {
          if (existing >= 0) arr.splice(existing, 1);
        } else {
          var cur = existing >= 0 ? arr[existing] : { board: bd, index: idx, group: '', label: '' };
          var grp = params.group !== undefined ? arg('group').trim() : cur.group;
          var lbl = params.label !== undefined ? arg('label').trim() : cur.label;
          if (!grp && !lbl) {
            if (existing >= 0) arr.splice(existing, 1);
          } else {
            var next = { board: bd, index: idx, group: grp, label: lbl };
            if (existing >= 0) arr[existing] = next; else arr.push(next);
          }
        }
        state.servosFiles.current = serializeServosTxt(state.servosStore);
        return jsonRes({ ok: true });
      }
      if (op === 'manual') {
        var sid = parseInt(arg('id', '0'), 10) || 0;
        var kind = arg('kind').trim();
        var mBoard = arg('board').trim() || (kind === 'maestro' ? 'Maestro' : kind === 'wcb_maestro' ? 'WCB Maestro' : '');
        var devRaw = arg('device').trim();
        var chRaw = arg('channel').trim();
        if (['maestro', 'wcb_maestro', 'bridge_maestro', 'other'].indexOf(kind) < 0) {
          return textRes('kind must be maestro, wcb_maestro, bridge_maestro, or other', 400);
        }
        if (mBoard.length > (kind === 'bridge_maestro' ? 32 : 16)) {
          return textRes(kind === 'bridge_maestro' ? 'bridge label too long (32 characters at most)' : 'board name too long', 400);
        }
        var isM = kind === 'maestro' || kind === 'wcb_maestro' || kind === 'bridge_maestro';
        var chNum = (isM && /^\d+$/.test(chRaw)) ? parseInt(chRaw, 10) : 0;
        var chTxt = isM ? ('CH' + chNum) : chRaw;
        var mObj = {
          id: sid, kind: kind, board: mBoard, device: devRaw ? parseInt(devRaw, 10) : null,
          channel_num: chNum, channel: chTxt, group: arg('group').trim(), label: arg('label').trim(),
          closed: parseInt(arg('closed', '1000'), 10), open: parseInt(arg('open', '2000'), 10),
          speed: parseInt(arg('speed', '500'), 10)
        };
        if (!mObj.label || !mObj.board || !chTxt) return textRes('invalid servo values', 400);
        if (!sid) {
          mObj.id = state.servosStore.next_id++;
          state.servosStore.manual.push(mObj);
        } else {
          var mi = state.servosStore.manual.findIndex(function (x) { return x.id === sid; });
          if (mi < 0) return textRes('manual servo not found', 404);
          state.servosStore.manual[mi] = mObj;
        }
        state.servosFiles.current = serializeServosTxt(state.servosStore);
        return jsonRes({ ok: true, id: mObj.id });
      }
      if (op === 'move' && arg('source') === 'manual') {
        var msid = parseInt(arg('id', '0'), 10);
        var mHit = state.servosStore.manual.find(function (x) { return x.id === msid; });
        if (!mHit) return textRes('manual servo not found', 404);
        if (mHit.kind === 'other') return textRes('no live link for this manual servo', 409);
        if (mHit.kind === 'maestro' && state.config.maestroport === 'none') return textRes('Maestro serial port is not configured or ready', 409);
        if (mHit.kind === 'wcb_maestro' && state.config.wcbenable !== 'y') return textRes('WCB mesh is not enabled or ready', 409);
        if (mHit.kind === 'bridge_maestro') {
          return textRes(state.config.can === 'y' ? 'not sent: no bridge on the bus has that label' : 'not sent: CAN is off', 409);
        }
        return jsonRes({ ok: true });
      }
      if (op === 'move' && arg('source') === 'amidala') {
        var aIdx = parseInt(arg('index', '-1'), 10);
        if (aIdx >= 0 && aIdx <= 2) return textRes('channel is reserved by drive or dome', 409);
        return jsonRes({ ok: true });
      }
      var bid = arg('board');
      var b = state.capiBoards.find(function (x) { return x.id === bid && state.capiRegistered.indexOf(bid) >= 0; });
      if (!b) return textRes('board isn’t ready', 409);
      if (op === 'refresh') return jsonRes({ ok: true });
      var seq = state.capiServoSeq++;
      var list = state.capiServos[bid] || [];
      if (op === 'move') {
        var svIdx = parseInt(arg('index', '-1'), 10);
        var sv = list.find(function (s) { return s.index === svIdx; });
        if (sv && sv.managed) return textRes('managed servos can’t be moved from here', 409);
        state.capiServoOp[bid] = { seq: seq, ok: true, reason: '', error: '' };
      } else if (op === 'set') {
        var sIdx = parseInt(arg('index', '-1'), 10);
        var fld = arg('field').toUpperCase();
        var sVal = arg('value');
        var sv2 = list.find(function (s) { return s.index === sIdx; });
        if (!sv2) state.capiServoOp[bid] = { seq: seq, ok: false, reason: 'index', error: 'invalid servo index' };
        else if ((sv2.readonly || []).indexOf(fld) >= 0) state.capiServoOp[bid] = { seq: seq, ok: false, reason: 'readonly', error: 'read-only on this board' };
        else {
          if (fld === 'CLOSED') sv2.closed = parseInt(sVal, 10);
          else if (fld === 'OPEN') sv2.open = parseInt(sVal, 10);
          else if (fld === 'SPEED') sv2.speed = parseInt(sVal, 10);
          else if (fld === 'ACCEL') sv2.accel = sVal === '' ? null : parseInt(sVal, 10);
          else if (fld === 'LABEL') sv2.label = sVal;
          else if (fld === 'GROUP') sv2.group = sVal;
          b.unsaved = true;
          state.capiServoOp[bid] = { seq: seq, ok: true, reason: '', error: '' };
        }
      } else if (op === 'save') {
        b.unsaved = false;
        state.capiServoOp[bid] = { seq: seq, ok: true, reason: '', error: '' };
      } else {
        state.capiServoOp[bid] = { seq: seq, ok: true, reason: '', error: '' };
      }
      return jsonRes({ ok: true, seq: seq });
    }

    function handlePowerPost(params) {
      var cid = parseInt(params.circuit || '0', 10) || 0;
      var op = params.op || '';
      var c = state.dps.circuits.find(function (x) { return x.id === cid; });
      if (!c) return textRes('bad circuit', 400);
      if (!c.online) {
        c.op = { kind: op, state: 'failed', detail: 'board offline' };
        return textRes('board offline', 503);
      }
      if (op === 'refresh') return textRes('OK');
      if (op === 'save') {
        var pid = parseInt(params.preset || '0', 10);
        var pr = state.dpsPresets.find(function (p) { return p.id === pid; });
        c.preset_id = pid; c.preset_name = pr ? pr.name : '';
        c.flags = (c.flags & ~0x80) | (pid ? 0 : 0x80);
        c.soc = pid ? 71 : null;
        if (params.capacity !== undefined && params.capacity !== '') {
          c.capacity_mah = parseInt(params.capacity, 10) || 0;
          c.capacity_learned = false;
          c.flags &= ~0x0200;
        }
        dpsEvent(c, 'PRESET_CHANGED', 11, pid);
        c.op = { kind: 'save', state: 'running', detail: 'saved and confirmed' };
      } else if (op === 'setparam') {
        if ((params.name || '').toUpperCase() === 'SERIAL_BAUD' && state.config['dpsport' + cid] === 'wcb') {
          return textRes('this board is behind a WCB, whose port Amidala can’t move to a new baud', 409);
        }
        if (params.name === 'CAN_NODE_ID') {
          var v = parseInt(parseFloat(params.value || '0'), 10) || (60 + cid);
          if (state.config.can === 'y' && v === parseInt(state.config.cannode, 10)) {
            return textRes('Amidala uses that node ID', 409);
          }
          var other = state.dps.circuits.find(function (x) { return x.id !== cid; });
          if (other && other.can_node === v) return textRes('the other power board uses that node ID', 409);
        }
        c.params.forEach(function (p) {
          if (p.name === params.name) p.value = parseFloat(params.value || '0') || 0;
        });
        c.op = { kind: 'setparam', state: 'running', detail: 'saved' };
      } else if (op === 'cutoff') {
        c.flags = (c.flags & ~0xF001) | 0x3002;
        c.reason = 'command';
        dpsEvent(c, 'COMMAND_CUTOFF', 7, 0);
        dpsStop('cutoff', cid);
        c.op = { kind: 'cutoff', state: 'running', detail: 'ok' };
      } else if (op === 'defaults') {
        c.params.forEach(function (p) { p.value = p.def; });
        c.preset_id = 0; c.preset_name = ''; c.capacity_mah = 0; c.soc = null;
        c.capacity_learned = false; c.flags = (c.flags & ~0x0200) | 0x80;
        c.op = { kind: 'defaults', state: 'running', detail: 'defaults restored' };
      } else if (op === 'reboot') {
        dpsEvent(c, 'BOOT', 1, 1);
        c.op = { kind: 'restart', state: 'running', detail: 'restarting' };
      } else if (op === 'restore') {
        c.flags = (c.flags & ~0xF006) | 0x0001;
        dpsEvent(c, 'RESTORED', 10, 3);
        c.reason = 'none';
        c.op = { kind: 'restore', state: 'running', detail: 'ok' };
      } else {
        return textRes('unknown op', 400);
      }
      return textRes('OK');
    }

    function dispatch(method, path, query, bodyStr, meta) {
      var m = String(method || 'GET').toUpperCase();
      var params = typeof bodyStr === 'string' ? parseQueryStr(bodyStr) : {};

      if (m === 'GET') {
        if (path === '/api/info') return jsonRes(infoJson());
        if (path === '/api/config') return jsonRes(configJson());
        if (path === '/api/restartcheck') {
          return canUpdateJson().busy ? textRes('a board on CAN is being updated; wait until it finishes', 409) : textRes('OK');
        }
        if (path === '/api/whatsnew') {
          return jsonRes({
            version: state.info.version,
            from: state.whatsnew.pending ? state.whatsnew.from : '',
            pending: !!state.whatsnew.pending,
            notes: state.whatsnew.notes
          });
        }
        if (path === '/api/sounds') return jsonRes(soundsJson());
        if (path === '/api/sounds/file') {
          var ref = query.ref || '';
          var hit = state.sounds.find(function (s) {
            return (s.folder ? (s.folder + '/' + s.name) : s.name).toLowerCase() === ref.toLowerCase();
          });
          if (!hit) return textRes('sound not found', 404);
          return { status: 200, contentType: 'audio/wav', body: makeWavBytes(hit.duration_ms || 900, ref), isBinary: true };
        }
        if (path === '/api/hcr/wavs') return jsonRes(hcrWavsJson());
        if (path === '/api/network') return jsonRes(networkJson());
        if (path === '/api/capi') return jsonRes(capiJson());
        if (path === '/api/capi/commands') return jsonRes(capiCommandsJson());
        if (path === '/api/servos') return jsonRes(servosJson());
        if (path === '/api/axes') return jsonRes(axesJson());
        if (path === '/api/lights') return jsonRes(lightsJson());
        if (path === '/api/telem') return jsonRes(telemJson());
        if (path === '/api/params') return jsonRes(paramsJson());
        if (path === '/api/power') return jsonRes(dpsSnapshot());
        if (path === '/api/power/history') {
          return jsonRes(dpsHistoryJson(parseInt(query.c || '1', 10) || 1, parseInt(query.range || '1800', 10) || 1800));
        }
        if (path === '/api/powerlog') {
          if (query.file) {
            if (!state.powerLogs[query.file]) return textRes('not found', 404);
            return textRes('kind,time,uptime_s,circuit,ma_min,ma_avg,ma_max,vbat_mv,soc_pct,mw,context\ns,2026-12-09T16:40:10Z,10.0,1,1200,1800,2600,19700,64,,\n');
          }
          var files = Object.keys(state.powerLogs).sort().reverse().map(function (n) { return { name: n, size: state.powerLogs[n] }; });
          var used = files.reduce(function (a, f) { return a + f.size; }, 0);
          return jsonRes({
            enabled: state.config.powerlog === 'y',
            interval_s: parseInt(state.config.powerloginterval, 10) || 10,
            capped: false, clock: true, current: state.config.powerlog === 'y' ? 'power_00004.csv' : '',
            max_bytes: (parseInt(state.config.powerlogmaxkb, 10) || 4096) * 1024,
            used_bytes: used, files: files
          });
        }
        if (path === '/api/pins') {
          return jsonRes({
            dout: (state.config.doutPins || []).map(function (_, i) { return i % 2; }),
            ain: (state.config.analogPins || []).map(function (_, i) { return 480 + i * 120; })
          });
        }
        if (path === '/api/logs') {
          if (query.file) {
            return state.logFiles[query.file] ? textRes(state.logFiles[query.file]) : textRes('not found', 404);
          }
          var lFiles = Object.keys(state.logFiles).sort().map(function (n) {
            return { name: n, size: state.logFiles[n].length };
          });
          return jsonRes({
            active: state.config.debugmode === 'y',
            current: state.config.debugmode === 'y' ? 'debug_00002.log' : '',
            files: lFiles
          });
        }
        if (path === '/api/configfile') return state.configFiles.current ? textRes(state.configFiles.current) : textRes('config.txt not found', 404);
        if (path === '/api/configfile/info') return jsonRes({ current: !!state.configFiles.current, previous: !!state.configFiles.previous });
        if (path === '/api/servosfile') return state.servosFiles.current ? textRes(state.servosFiles.current) : textRes('servos.txt not found', 404);
        if (path === '/api/servosfile/info') return jsonRes({ current: !!state.servosFiles.current, previous: !!state.servosFiles.previous });
        if (path === '/api/sequencesfile') return state.sequencesFiles.current ? textRes(state.sequencesFiles.current) : textRes('sequences.txt not found', 404);
        if (path === '/api/sequencesfile/info') return jsonRes({ current: !!state.sequencesFiles.current, previous: !!state.sequencesFiles.previous });
        if (path === '/api/sequences/status') return jsonRes(sequencesStatusJson());
        if (path === '/api/sequences') {
          var sqSt = sequencesStatusJson();
          return jsonRes({
            running: sqSt.running, active: sqSt.active, elapsed_ms: sqSt.elapsed_ms, total_ms: sqSt.total_ms,
            stopped: sqSt.stopped, stop_reason: sqSt.stop_reason,
            sequences: state.sequences.map(function (s) {
              return {
                name: s.name, duration_ms: s.duration_ms || 0,
                track_count: (s.tracks || []).length,
                loop_count: (s.loops || []).length,
                event_count: (s.events || []).length,
                home_on_stop: !!s.home_on_stop,
                relax_on_end: !!s.relax_on_end
              };
            })
          });
        }
        if (path === '/api/sequences/one') {
          var oneName = query.name || '';
          var oneHit = state.sequences.find(function (s) { return s.name.toLowerCase() === oneName.toLowerCase(); });
          return oneHit ? jsonRes(clone(oneHit)) : textRes('sequence not found', 404);
        }
        if (path === '/api/monitor') {
          var since = parseInt(query.since || '0', 10) || 0;
          var keep = Math.max(0, state.monitorSeq - since);
          var slice = keep ? state.monitorLines.slice(-keep) : [];
          return jsonRes({ seq: state.monitorSeq, lines: slice });
        }
        if (path === '/api/bt/status') {
          return jsonRes({ on: state.config.btcontrolleron === 'y', connected: false, addr: state.bt.addr || '', scanning: false });
        }
        if (path === '/api/bt/results') return jsonRes(state.bt.results || []);
        if (path === '/api/gesture/capture/status') {
          var cs = state.capture;
          if (cs.active && cs.revealed < cs.demo.length) {
            cs.revealed++;
            cs.seq = cs.demo.slice(0, cs.revealed);
          }
          return jsonRes({ active: cs.active, done: cs.done, seq: cs.seq });
        }
        if (path === '/api/xbee/linkkey') {
          var k = state.xbee.keyhex || '';
          return jsonRes({ set: !!k, key: linkKeyTextFromHex(k), text: linkKeyTextFromHex(k) });
        }
        if (path === '/api/xbee/status') {
          if (state.xbeeBusy > 0) {
            state.xbeeBusy--;
            if (state.xbeeBusy === 0) state.xbeeState = 'done';
          }
          return jsonRes({
            state: state.xbeeState, cmd: state.xbeeCmd,
            panid: state.xbee.panid, coordinator: state.xbee.coordinator,
            encrypted: state.xbee.encrypted, joinwindow: state.xbee.joinwindow
          });
        }
        if (path === '/api/periscope/seqs') return jsonRes(clone(state.config.periscope_seqs || {}));
        if (path === '/api/wcb/status') {
          var wOn = state.config.wcbenable === 'y';
          return jsonRes({
            enabled: wOn, configured: wOn && state.config.wcbid > 0, running: wOn,
            joined: wOn && state.config.wcbid > 0, state: wOn ? 'joined' : 'disabled',
            device_id: state.config.wcbid || 0, quantity: state.config.wcbquantity || 0,
            reboot_required: !!state.rebootRequired
          });
        }
        if (path === '/api/rc/channels') {
          var cnt = Math.max(6, Math.min(12, parseInt(state.config.rcchn, 10) || 6));
          var active = parseInt(state.config.controllertype, 10) === 3;
          var presets = [500, 500, 500, 500, 720, 640, 120, 500, 880, 140, 500, 840];
          var chs = [];
          for (var i = 0; i < cnt; i++) {
            var v = i < presets.length ? presets[i] : 500;
            chs.push({ ch: i + 1, val: v, us: 600 + v });
          }
          return jsonRes({ active: active, signal: active, count: cnt, channels: chs });
        }
        return textRes('Not found', 404);
      }

      if (m === 'POST') {
        if (path === '/update') {
          return textRes('firmware uploads are disabled in the live demo (no hardware connected).', 409);
        }
        if (path === '/api/whatsnew/seen') { state.whatsnew.pending = false; return textRes('OK'); }
        if (path === '/api/config') return handleConfigPost(params);
        if (path === '/api/reboot') {
          if (canUpdateJson().busy) return textRes('a board on CAN is being updated; wait until it finishes', 409);
          state.rebootRequired = false;
          logMonitor('RESTART requested via web UI (simulated in demo)', 'info');
          return textRes('OK');
        }
        if (path === '/api/estop') {
          state.estop = true;
          state.seqRun.running = false;
          state.seqRun.lastStop = 'estop';
          state.dps.powerstop = { active: true, trigger: 'estop', circuit: 0, drive_stopped: true, dome: 'stopped' };
          logMonitor('! EMERGENCY STOP', 'info');
          (state.config.estop_cmds || []).forEach(function (cmd) { logMonitor(cmd, 'tx'); });
          return textRes('OK');
        }
        if (path === '/api/resume') {
          state.estop = false;
          state.dps.powerstop = { active: false, trigger: 'none', circuit: 0, drive_stopped: false, dome: 'running' };
          logMonitor('RESUME', 'info');
          (state.config.resume_cmds || []).forEach(function (cmd) { logMonitor(cmd, 'tx'); });
          return textRes('OK');
        }
        if (path === '/api/monitor') {
          var cmd = params.cmd || '';
          logMonitor('> ' + cmd, 'tx');
          var uCmd = cmd.trim().toUpperCase();
          if (uCmd.indexOf('DOME=') === 0 || uCmd.indexOf('AM,DOME,') === 0) {
            var sub = uCmd.indexOf('DOME=') === 0 ? uCmd.slice(5) : uCmd.slice(8);
            if (sub === 'STATUS') {
              logMonitor('LOG: Dome: ' + (state.info.dome_degrees || 0) + 'deg state=' + (state.info.dome_state || 'manual') + ' cal=yes tpr=5280', 'info');
            } else if (sub === 'HOME') {
              state.info.dome_homed = true;
              state.info.dome_state = 'homed';
              state.info.dome_homing_failed = false;
              state.info.dome_degrees = 0;
              logMonitor('LOG: DOME: Homing complete', 'info');
            } else if (sub === 'FRONT') {
              state.info.dome_degrees = 0;
              logMonitor('LOG: DOME: Go to 0 deg', 'info');
            } else if (sub === 'STOP') {
              state.info.dome_state = state.info.dome_homed ? 'homed' : 'manual';
              logMonitor('LOG: DOME: Stopped', 'info');
            } else if (sub === 'RAND' || sub === 'RANDOM,ON' || sub === 'RANDOM,OFF') {
              var rnd = sub === 'RAND' ? state.info.dome_state !== 'random' : sub === 'RANDOM,ON';
              state.info.dome_state = rnd ? 'random' : (state.info.dome_homed ? 'homed' : 'manual');
              logMonitor('LOG: DOME: Random mode ' + (rnd ? 'ON' : 'OFF'), 'info');
            } else if (/^[+-]?\d+$/.test(sub)) {
              var deg = parseInt(sub, 10);
              var cur = state.info.dome_degrees || 0;
              var next = (sub[0] === '+' || sub[0] === '-') ? (((cur + deg) % 360) + 360) % 360 : (((deg % 360) + 360) % 360);
              state.info.dome_degrees = next;
              logMonitor('LOG: DOME: Go to ' + next + ' deg', 'info');
            } else {
              logMonitor('  (simulated dome command: ' + sub.toLowerCase() + ')', 'info');
            }
            persist();
          } else {
            logMonitor('  (simulated by live demo)', 'info');
          }
          return textRes('OK');
        }
        if (path === '/api/sounds') return jsonRes(soundsJson());
        if (path === '/api/sounds/upload') {
          if (state.config.audiohw !== 'native') return textRes('This board has no audio output of its own.', 409);
          var fld = query.folder || '';
          var rep = query.replace === '1';
          var fname = (meta && meta.filename) || 'demo-clip.wav';
          var fsize = (meta && meta.size) || 24576;
          var sErr = soundUploadRefusal(fld, fname, rep);
          if (sErr) return textRes(sErr, 409);
          var dot = fname.lastIndexOf('.');
          var bName = fname.slice(0, dot), ext = fname.slice(dot + 1).toLowerCase();
          state.sounds = state.sounds.filter(function (s) {
            return !(s.folder.toLowerCase() === fld.toLowerCase() && s.name.toLowerCase() === bName.toLowerCase());
          });
          state.sounds.push({ folder: fld, name: bName, format: ext, bytes: fsize, duration_ms: 1400 });
          state.sounds.sort(function (a, b) {
            return (a.folder + '/' + a.name).toLowerCase().localeCompare((b.folder + '/' + b.name).toLowerCase());
          });
          return jsonRes(soundsJson());
        }
        if (path === '/api/sounds/folder' || path === '/api/sounds/folder/delete' || path === '/api/sounds/move') {
          var oErr = handleSoundOrganize(path, params);
          return oErr ? textRes(oErr, 409) : jsonRes(soundsJson());
        }
        if (path === '/api/sounds/play' || path === '/api/sounds/stop') {
          if (state.config.audiohw !== 'native') return textRes('Choose Amidala’s own player as the audio board first.', 409);
          if (path === '/api/sounds/stop') {
            if (hooks.onStopAudio) hooks.onStopAudio();
            return textRes('OK');
          }
          var sRef = params.ref || '';
          var okRef = state.sounds.some(function (s) {
            return (s.folder ? (s.folder + '/' + s.name) : s.name) === sRef || s.folder === sRef;
          });
          if (!okRef) return textRes('No sound by that name: rescan the card?', 404);
          logMonitor('sound: play ' + sRef, 'info');
          if (hooks.onPlayAudio) hooks.onPlayAudio(sRef);
          return textRes('OK');
        }
        if (path === '/api/hcr/wavs') return jsonRes(hcrWavsJson());
        if (path === '/api/hcr') {
          logMonitor('HCR: ' + (params.cmd || 'cmd'), 'tx');
          return textRes('OK');
        }
        if (path === '/api/volume') {
          logMonitor('vol: ch=' + (params.ch || 0) + ' ' + (params.vol || 50) + '%', 'info');
          return textRes('OK');
        }
        if (path === '/api/sequences/one') {
          var oneParsed = parseSequencesText(bodyStr || '');
          if (oneParsed.length !== 1) return textRes('invalid sequence', 400);
          var oneSeq = oneParsed[0];
          var repName = query.replace || '';
          var tIdx = -1;
          if (repName) {
            var oIdx = state.sequences.findIndex(function (s) { return s.name.toLowerCase() === repName.toLowerCase(); });
            var nIdx = state.sequences.findIndex(function (s) { return s.name.toLowerCase() === oneSeq.name.toLowerCase(); });
            if (oIdx >= 0) {
              if (nIdx >= 0 && nIdx !== oIdx) return textRes('name already exists', 409);
              tIdx = oIdx;
            }
          }
          if (tIdx < 0) {
            var eIdx = state.sequences.findIndex(function (s) { return s.name.toLowerCase() === oneSeq.name.toLowerCase(); });
            if (eIdx >= 0) tIdx = eIdx;
            else if (state.sequences.length < 100) { state.sequences.push(oneSeq); tIdx = state.sequences.length - 1; }
            else return textRes('maximum sequences reached', 409);
          }
          state.sequences[tIdx] = oneSeq;
          state.sequencesFiles.current = serializeSequencesAll(state.sequences);
          return jsonRes({ ok: true });
        }
        if (path === '/api/sequences/delete') {
          var dName = query.name || params.name || '';
          var dIdx = state.sequences.findIndex(function (s) { return s.name.toLowerCase() === dName.toLowerCase(); });
          if (dIdx < 0) return textRes('sequence not found', 404);
          state.sequences.splice(dIdx, 1);
          state.sequencesFiles.current = state.sequences.length ? serializeSequencesAll(state.sequences) : null;
          return jsonRes({ ok: true });
        }
        if (path === '/api/sequences') {
          var sRep = checkSequencesTxt(bodyStr || '');
          if (sRep.tooBig || sRep.problemCount > 0) return jsonRes(sRep, sRep.tooBig ? 413 : 400);
          if (sRep.settings === 0) {
            state.sequencesFiles.current = null;
            state.sequences = [];
          } else {
            state.sequencesFiles.previous = state.sequencesFiles.current;
            state.sequencesFiles.current = bodyStr;
            state.sequences = parseSequencesText(bodyStr);
          }
          return jsonRes({ ok: true });
        }
        if (path === '/api/sequences/preview') {
          if (state.estop || state.dps.powerstop.active) return textRes('Emergency stop is active', 409);
          var prevSeqs = parseSequencesText(bodyStr || '');
          if (prevSeqs.length !== 1 || !prevSeqs[0].events.length) return textRes('invalid or empty preview sequence', 400);
          state.seqRun = {
            running: true, active: prevSeqs[0].name, startMs: nowMsFn(),
            totalMs: prevSeqs[0].duration_ms || 1000, runId: ((state.seqRun.runId + 1) & 255) || 1, lastStop: ''
          };
          logMonitor('sequence preview: ' + prevSeqs[0].name, 'info');
          return jsonRes({ ok: true });
        }
        if (path === '/api/sequences/run') {
          if (state.estop || state.dps.powerstop.active) return textRes('Emergency stop is active', 409);
          var seqName = params.name || query.name || '';
          var sHit = state.sequences.find(function (s) { return s.name.toLowerCase() === seqName.toLowerCase(); });
          if (!sHit) return textRes('sequence not found', 404);
          state.seqRun = {
            running: true, active: sHit.name, startMs: nowMsFn(),
            totalMs: sHit.duration_ms || 1000, runId: ((state.seqRun.runId + 1) & 255) || 1, lastStop: ''
          };
          logMonitor('sequence run: ' + sHit.name, 'info');
          return jsonRes({ ok: true });
        }
        if (path === '/api/sequences/stop') {
          state.seqRun.running = false; state.seqRun.lastStop = 'stopped';
          logMonitor('sequence stop', 'info');
          return jsonRes({ ok: true });
        }
        if (path === '/api/capi/find') {
          if (nowMsFn() < state.rollcallUntil) return textRes('already looking', 409);
          state.rollcallUntil = nowMsFn() + 1200;
          return textRes('OK');
        }
        if (path === '/api/capi/register' || path === '/api/capi/forget' || path === '/api/capi/reread' || path === '/api/capi/ping') {
          var cid = query.id || '';
          var known = capiJson().boards.map(function (b) { return b.id; });
          var cOp = path.split('/').pop();
          if (cOp === 'register') {
            if (known.indexOf(cid) < 0) return textRes('no board with that id', 404);
            if (state.capiRegistered.indexOf(cid) < 0) state.capiRegistered.push(cid);
          } else {
            if (state.capiRegistered.indexOf(cid) < 0) return textRes('that board isn’t registered', 404);
            if (cOp === 'forget') state.capiRegistered = state.capiRegistered.filter(function (x) { return x !== cid; });
            if (cOp === 'ping') {
              var pb = state.capiBoards.find(function (x) { return x.id === cid; });
              if (pb) pb.status = 'reporting';
            }
          }
          return textRes('OK');
        }
        if (path === '/api/capi/wifiap') {
          var wid = query.id || '';
          var onStr = query.on || '';
          if (onStr !== '1' && onStr !== '0' && onStr !== 'true' && onStr !== 'false') {
            return textRes('on must be 1 or 0', 400);
          }
          var wOn = (onStr === '1' || onStr === 'true');
          var wb = state.capiBoards.find(function (x) {
            return x.id === wid && state.capiRegistered.indexOf(wid) >= 0;
          });
          if (!wb || !wb.wifiAp || !wb.wifiAp.controllable || wb.status !== 'reporting') {
            return textRes('board doesn’t support Wi-Fi AP control or isn’t reporting', 409);
          }
          wb.wifiAp.known = true;
          wb.wifiAp.state = wOn ? 'on' : 'off';
          wb.wifiAp.ip = wOn ? '192.168.4.1' : '';
          wb.wifiAp.error = '';
          return textRes('OK');
        }
        if (path === '/api/capi/sys') {
          var sid = query.id || '';
          var sop = query.op || '';
          if (sop !== 'save' && sop !== 'reset' && sop !== 'reboot' && sop !== 'stop') {
            return textRes('unknown system command', 400);
          }
          var sb = state.capiBoards.find(function (x) {
            return x.id === sid && state.capiRegistered.indexOf(sid) >= 0;
          });
          var hasSys = sb && sb.caps.some(function (c) { return c.name === 'SYS'; });
          if (!sb || !hasSys || sb.status !== 'reporting') {
            return textRes('board doesn’t support system commands or isn’t reporting', 409);
          }
          if (sop === 'save') sb.unsaved = false;
          else if (sop === 'reset') sb.unsaved = true;
          else if (sop === 'reboot' && sb.wifiAp) { sb.wifiAp.state = 'off'; sb.wifiAp.ip = ''; }
          return textRes('OK');
        }
        if (path.indexOf('/api/servos/') === 0) return handleServosPost(path, params, query);
        if (path.indexOf('/api/axes/') === 0) return handleAxesPost(path, params, query);
        if (path.indexOf('/api/lights/') === 0) return handleLightsPost(path, params, query);
        if (path === '/api/telem/poll') return jsonRes({ ok: true });
        if (path.indexOf('/api/params/') === 0) return handleParamsPost(path, params, query);
        if (path === '/api/network/image') {
          if (canUpdateJson().busy) return textRes('an update is running', 409);
          var imgSize = (meta && meta.size) || String(bodyStr || '').length || 320000;
          state.canUpdate.image = {
            board: 'com.punderworks.droidpowersense', hw: '1.0-1.99', sw: '1.3.0', vcs: '5e6f7a8b', size: imgSize
          };
          return textRes('OK');
        }
        if (path === '/api/network/clear') {
          if (canUpdateJson().busy) return textRes('an update is running', 409);
          state.canUpdate.image = null;
          return textRes('OK');
        }
        if (path === '/api/network/wireless/generate') {
          var rnd = function (n) { var s = ''; while (s.length < n) s += Math.floor(Math.random() * 16).toString(16); return s.toUpperCase(); };
          if (params.what === 'net') {
            var id = rnd(8);
            if (/^0+$/.test(id)) id = '00000001';
            state.config.wcannet = '0x' + id;
            return jsonRes({ net: state.config.wcannet });
          }
          if (params.what === 'key') { state.wcanKeySet = true; return jsonRes({ key: rnd(32) }); }
          return textRes('what=net or what=key', 400);
        }
        if (path === '/api/network/bridge/send') {
          // The demo's bus has no DroidCANBridge boards (can_bridge_sender.h's refusals).
          if (state.config.can !== 'y') return textRes('not sent: CAN is off', 409);
          return textRes('not sent: no bridge on the bus has that label', 409);
        }
        if (path === '/api/network/update') {
          if (canUpdateJson().busy) return textRes('another update is running', 409);
          if (!state.canUpdate.image) return textRes('no app descriptor in the image', 409);
          state.canUpdate = {
            image: state.canUpdate.image, target: parseInt(query.node || '0', 10) || 0,
            startedMs: nowMsFn(), result: 'none'
          };
          return textRes('OK');
        }
        if (path === '/api/power') return handlePowerPost(params);
        if (path === '/api/powerlog') {
          var pop = params.op || '';
          if (pop === 'enable' || pop === 'disable') {
            state.config.powerlog = pop === 'enable' ? 'y' : 'n';
          } else if (pop === 'deleteall') {
            state.powerLogs = {};
          } else if (pop !== 'resetpeaks') {
            return textRes('unknown op', 400);
          }
          return textRes('OK');
        }
        if (path === '/api/configfile/previous') {
          if (!state.configFiles.previous) return textRes('there’s no previous config to restore', 404);
          var tmpC = state.configFiles.current;
          state.configFiles.current = state.configFiles.previous;
          state.configFiles.previous = tmpC;
          return textRes('OK');
        }
        if (path === '/api/configfile') {
          var cRep = checkConfigTxt(bodyStr || '');
          var cForce = query.force === '1';
          if (!(cRep.ok || (cForce && cRep.canForce))) return jsonRes(cRep, cRep.tooBig ? 413 : 400);
          state.configFiles.previous = state.configFiles.current;
          state.configFiles.current = bodyStr;
          return jsonRes(cRep);
        }
        if (path === '/api/servosfile/previous') {
          if (!state.servosFiles.previous) return textRes('there’s no previous servos.txt to restore', 404);
          var tmpSv = state.servosFiles.current;
          state.servosFiles.current = state.servosFiles.previous;
          state.servosFiles.previous = tmpSv;
          return textRes('OK');
        }
        if (path === '/api/servosfile') {
          var svRep = checkServosTxt(bodyStr || '');
          var svForce = query.force === '1';
          if (!(svRep.ok || (svForce && svRep.canForce))) return jsonRes(svRep, svRep.tooBig ? 413 : 400);
          state.servosFiles.previous = state.servosFiles.current;
          state.servosFiles.current = bodyStr;
          return jsonRes(svRep);
        }
        if (path === '/api/sequencesfile/previous') {
          if (!state.sequencesFiles.previous) return textRes('there’s no previous sequences.txt to restore', 404);
          var tmpSq = state.sequencesFiles.current;
          state.sequencesFiles.current = state.sequencesFiles.previous;
          state.sequencesFiles.previous = tmpSq;
          state.sequences = parseSequencesText(state.sequencesFiles.current);
          return textRes('OK');
        }
        if (path === '/api/sequencesfile') {
          var sqRep = checkSequencesTxt(bodyStr || '');
          var sqForce = query.force === '1';
          if (!(sqRep.ok || (sqForce && sqRep.canForce))) return jsonRes(sqRep, sqRep.tooBig ? 413 : 400);
          state.sequencesFiles.previous = state.sequencesFiles.current;
          state.sequencesFiles.current = bodyStr;
          state.sequences = parseSequencesText(bodyStr);
          return jsonRes(sqRep);
        }
        if (path === '/api/bt/scan') {
          state.bt.results = [
            { addr: 'AA:BB:CC:DD:EE:01', name: 'Xbox Wireless Controller', rssi: -62 },
            { addr: 'AA:BB:CC:DD:EE:02', name: '8BitDo Pro 2', rssi: -74 },
            { addr: 'AA:BB:CC:DD:EE:03', name: '', rssi: -81 }
          ];
          return jsonRes({ ok: true });
        }
        if (path === '/api/bt/pair') {
          state.bt.addr = params.addr || '';
          state.config.btaddr = state.bt.addr;
          logMonitor('BT: pairing with ' + state.bt.addr, 'info');
          return jsonRes({ ok: true });
        }
        if (path === '/api/bt/forget') {
          state.bt.addr = '';
          state.config.btaddr = '';
          logMonitor('BT: cleared pairing', 'info');
          return jsonRes({ ok: true });
        }
        if (path === '/api/gesture/capture/start') {
          if (state.capture.active) return textRes('capture already in progress', 409);
          state.capture = { active: true, done: false, seq: '', demo: '258A', revealed: 0 };
          return jsonRes({ ok: true });
        }
        if (path === '/api/gesture/capture/stop') {
          state.capture.active = false;
          state.capture.done = true;
          return jsonRes({ ok: true });
        }
        if (path === '/api/xbee/query') {
          if (state.xbeeState === 'busy') return textRes('an XBee AT command is already in progress', 409);
          state.xbeeCmd = params.cmd || '';
          state.xbeeState = 'busy';
          state.xbeeBusy = 2;
          return jsonRes({ ok: true });
        }
        if (path === '/api/xbee/set') {
          if (state.xbeeState === 'busy') return textRes('an XBee AT command is already in progress', 409);
          var xCmd = params.cmd || '', xVal = params.value || '';
          if (xCmd === 'KY') {
            if (params.value === undefined) {
              xVal = linkKeyHexFromText(params.text || '');
              if (!xVal) return textRes('link key must be 1-16 characters: A-Z, 0-9, space or dash', 400);
            } else if (!/^[0-9A-Fa-f]{1,32}$/.test(xVal) || /^0+$/.test(xVal)) {
              return textRes('link key must be 1-32 hex digits, not all zeros', 400);
            }
            state.xbee.keyhex = xVal.toUpperCase();
          } else if (xCmd === 'ID') state.xbee.panid = xVal.replace(/^0+/, '') || '0';
          else if (xCmd === 'CE') state.xbee.coordinator = xVal === '1';
          else if (xCmd === 'EE') state.xbee.encrypted = xVal === '1';
          else if (xCmd === 'NJ') state.xbee.joinwindow = xVal.toUpperCase().replace(/^0+/, '') || '0';
          state.xbeeCmd = xCmd; state.xbeeState = 'busy'; state.xbeeBusy = 3;
          return jsonRes({ ok: true });
        }
        if (path === '/api/dome') {
          logMonitor('dome=' + (params.cmd || ''), 'info');
          return textRes('OK');
        }
        if (path === '/api/gadget-cmd') {
          if (state.estop || state.dps.powerstop.active) return textRes('Emergency stop is active', 409);
          logMonitor('gadget command: ' + (params.sstr || params.cmd || 'sent'), 'tx');
          return textRes('OK');
        }
        if (path === '/api/serial') {
          var sIdx = parseInt(params.idx || '0', 10);
          if (sIdx >= 1 && sIdx <= state.config.sstr.length) {
            logMonitor('> ' + state.config.sstr[sIdx - 1].s, 'tx');
            return textRes('OK');
          }
          return textRes('idx out of range', 400);
        }
        if (path === '/api/periscope/seqs') return jsonRes({ ok: true });
        if (path === '/api/periscope/seq') {
          var slt = parseInt(params.slot || '', 10);
          if (isNaN(slt) || slt < 0 || slt > 100 || !params.seq) return textRes('slot and seq required', 400);
          state.config.periscope_seqs[String(slt)] = { name: params.name || '', seq: params.seq };
          logMonitor('> #PS' + slt + ':' + params.seq, 'tx');
          return jsonRes({ ok: true });
        }
        if (path === '/api/periscope/seq/delete') {
          var dslt = parseInt(params.slot || '', 10);
          if (isNaN(dslt)) return textRes('slot required', 400);
          delete state.config.periscope_seqs[String(dslt)];
          logMonitor('> #PD' + dslt, 'tx');
          return jsonRes({ ok: true });
        }
      }

      return textRes('Not found', 404);
    }

    function handleRequest(method, rawUrl, bodyStr, meta) {
      var parts = extractUrlParts(rawUrl);
      var res = dispatch(method, parts.path, parts.query, bodyStr, meta);
      if (String(method || 'GET').toUpperCase() !== 'GET') persist();
      return res;
    }

    return {
      handleRequest: handleRequest,
      reset: reset,
      getState: function () { return state; }
    };
  }

  // ---- Browser Sandbox, Audio & Demo Banner --------------------------------

  function resolveDemoHref(rawHref, rootPrefix) {
    var href = String(rawHref || '');
    if (!href || href.charAt(0) !== '/') return href;
    if (href.indexOf('//') === 0 || href.indexOf('/api/') === 0) return href;
    var qIdx = href.indexOf('?'), hIdx = href.indexOf('#');
    var cut = href.length;
    if (qIdx >= 0 && qIdx < cut) cut = qIdx;
    if (hIdx >= 0 && hIdx < cut) cut = hIdx;
    var pathPart = href.slice(0, cut).replace(/^\/+|\/+$/g, '');
    var suffix = href.slice(cut);
    var pfx = rootPrefix || '';
    if (!pathPart) return (pfx || './') + suffix;
    return pfx + pathPart + '/' + suffix;
  }

  function isExternalUrl(rawUrl, curOrigin) {
    var u = String(rawUrl || '').trim();
    if (!u || u.indexOf('blob:') === 0 || u.indexOf('data:') === 0) return false;
    if (u.charAt(0) === '/' && u.indexOf('//') !== 0) return false;
    if (u.indexOf('http://') === 0 || u.indexOf('https://') === 0 || u.indexOf('//') === 0) {
      try {
        var parsed = new URL(u, curOrigin);
        if (parsed.origin !== curOrigin) return true;
        if (/^(amidala\.local|192\.168\.|10\.|172\.(1[6-9]|2\d|3[01])\.)/.test(parsed.hostname)) return true;
        return false;
      } catch (e) {
        return true;
      }
    }
    return false;
  }

  function installBrowserDemo() {
    if (typeof window === 'undefined' || typeof document === 'undefined') return;
    if (!window.AMIDALA_DEMO_SEED || window.__amidalaDemoInstalled) return;
    window.__amidalaDemoInstalled = true;

    var curScript = document.currentScript;
    var rootPrefix = (curScript && curScript.getAttribute('data-demo-root')) || '';

    var blobCache = {};
    var activeAudio = null;
    var audioCtxHooks = {
      onPlayAudio: function (ref) {
        try {
          var url = audioUrlFor(ref);
          if (!activeAudio) activeAudio = new NativeAudio();
          activeAudio.src = url;
          activeAudio.play().catch(function () {});
        } catch (e) {}
      },
      onStopAudio: function () {
        if (activeAudio) {
          try { activeAudio.pause(); activeAudio.currentTime = 0; } catch (e) {}
        }
      }
    };

    var storage = null;
    try { storage = window.sessionStorage; } catch (e) { storage = null; }
    var engine = createDemoEngine(window.AMIDALA_DEMO_SEED, storage, audioCtxHooks);

    function audioUrlFor(ref) {
      if (blobCache[ref]) return blobCache[ref];
      var res = engine.handleRequest('GET', '/api/sounds/file?ref=' + encodeURIComponent(ref));
      if (res.status === 200 && res.body) {
        var url = URL.createObjectURL(new Blob([res.body], { type: 'audio/wav' }));
        blobCache[ref] = url;
        return url;
      }
      return '';
    }

    var NativeFetch = window.fetch ? window.fetch.bind(window) : null;
    var NativeAudio = window.Audio;

    function toResponse(res) {
      if (typeof Response !== 'undefined') {
        return new Response(res.body, {
          status: res.status,
          headers: { 'Content-Type': res.contentType }
        });
      }
      return {
        ok: res.status >= 200 && res.status < 300,
        status: res.status,
        json: function () { return Promise.resolve(JSON.parse(res.body)); },
        text: function () { return Promise.resolve(String(res.body)); }
      };
    }

    function readBody(init) {
      if (!init || init.body === undefined || init.body === null) return Promise.resolve({ str: '', meta: {} });
      var b = init.body;
      if (typeof b === 'string') return Promise.resolve({ str: b, meta: {} });
      if (typeof URLSearchParams !== 'undefined' && b instanceof URLSearchParams) return Promise.resolve({ str: b.toString(), meta: {} });
      if (typeof Blob !== 'undefined' && b instanceof Blob) {
        return Promise.resolve({ str: '', meta: { size: b.size || 0, filename: b.name || '' } });
      }
      return Promise.resolve({ str: String(b), meta: {} });
    }

    window.fetch = function (input, init) {
      var rawUrl = (typeof input === 'string') ? input : (input && input.url) || '';
      var method = (init && init.method) || (typeof input !== 'string' && input && input.method) || 'GET';
      if (isExternalUrl(rawUrl, location.origin)) {
        return Promise.reject(new TypeError('Blocked by Amidala Live Demo sandbox: external/device requests are disabled.'));
      }
      var parts = extractUrlParts(rawUrl);
      if (parts.path.indexOf('/api/') === 0 || parts.path === '/api/' || parts.path === '/update') {
        return readBody(init).then(function (info) {
          var res = engine.handleRequest(method, rawUrl, info.str, info.meta);
          return toResponse(res);
        });
      }
      return NativeFetch ? NativeFetch(input, init) : Promise.reject(new TypeError('No native fetch'));
    };

    // Mock XMLHttpRequest for file uploads (Sounds upload, CAN FW, OTA, Backup restore)
    function DemoXHR() {
      this._method = 'GET';
      this._url = '';
      this._listeners = {};
      this.upload = { _listeners: {}, addEventListener: function (t, fn) { (this._listeners[t] = this._listeners[t] || []).push(fn); } };
      this.readyState = 0;
      this.status = 0;
      this.statusText = '';
      this.responseText = '';
      this.response = '';
      this._resContentType = 'text/plain';
    }
    DemoXHR.prototype.open = function (method, url) {
      this._method = method || 'GET';
      this._url = url || '';
      this.readyState = 1;
    };
    DemoXHR.prototype.setRequestHeader = function () {};
    DemoXHR.prototype.getResponseHeader = function (k) {
      return String(k || '').toLowerCase() === 'content-type' ? this._resContentType : null;
    };
    DemoXHR.prototype.addEventListener = function (t, fn) { (this._listeners[t] = this._listeners[t] || []).push(fn); };
    DemoXHR.prototype.abort = function () { this._aborted = true; };
    DemoXHR.prototype._emit = function (target, type, ev) {
      var h = target['on' + type];
      if (typeof h === 'function') h.call(target, ev);
      (target._listeners[type] || []).forEach(function (fn) { fn.call(target, ev); });
    };
    DemoXHR.prototype.send = function (body) {
      var self = this;
      if (isExternalUrl(self._url, location.origin)) {
        setTimeout(function () { if (!self._aborted) self._emit(self, 'error', new Event('error')); }, 10);
        return;
      }
      var meta = {}, bodyStr = '';
      if (typeof FormData !== 'undefined' && body instanceof FormData && body.forEach) {
        body.forEach(function (val) {
          if (val && typeof val === 'object' && 'name' in val) {
            meta.filename = val.name;
            meta.size = val.size || 24576;
          }
        });
      } else if (typeof body === 'string') {
        bodyStr = body;
      } else if (body && typeof body.size === 'number') {
        meta.size = body.size;
      }
      setTimeout(function () {
        if (self._aborted) return;
        self._emit(self.upload, 'progress', { lengthComputable: true, loaded: 50, total: 100 });
        setTimeout(function () {
          if (self._aborted) return;
          self._emit(self.upload, 'progress', { lengthComputable: true, loaded: 100, total: 100 });
          var res = engine.handleRequest(self._method, self._url, bodyStr, meta);
          self.readyState = 4;
          self.status = res.status;
          self.statusText = res.status === 200 ? 'OK' : 'Error';
          self._resContentType = res.contentType;
          self.responseText = typeof res.body === 'string' ? res.body : '';
          self.response = res.body;
          self._emit(self, 'readystatechange', {});
          self._emit(self, 'load', {});
        }, 120);
      }, 60);
    };
    window.XMLHttpRequest = DemoXHR;

    // Intercept Audio so /api/sounds/file?ref=... resolves to synthesized chirp Blobs.
    if (NativeAudio) {
      window.Audio = function (src) {
        var el = new NativeAudio();
        try {
          var origDesc = Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, 'src');
          if (origDesc && origDesc.set) {
            Object.defineProperty(el, 'src', {
              get: function () { return origDesc.get.call(el); },
              set: function (val) {
                var p = extractUrlParts(val);
                if (p.path === '/api/sounds/file' && p.query.ref) {
                  origDesc.set.call(el, audioUrlFor(p.query.ref));
                } else if (isExternalUrl(val, location.origin)) {
                  origDesc.set.call(el, '');
                } else {
                  origDesc.set.call(el, val);
                }
              }
            });
          }
        } catch (e) {}
        if (src) el.src = src;
        return el;
      };
    }

    // Subpath-safe navigation & simulated file downloads for dynamic links.
    document.addEventListener('click', function (ev) {
      var a = ev.target && ev.target.closest ? ev.target.closest('a[href]') : null;
      if (!a) return;
      var href = a.getAttribute('href');
      if (!href) return;
      if (href.indexOf('/api/') === 0) {
        ev.preventDefault();
        var res = engine.handleRequest('GET', href);
        if (res.status === 200) {
          var b = new Blob([res.body], { type: res.contentType || 'text/plain' });
          var dl = document.createElement('a');
          dl.href = URL.createObjectURL(b);
          var parts = extractUrlParts(href);
          dl.download = parts.query.file || 'amidala-demo.txt';
          document.body.appendChild(dl);
          dl.click();
          dl.remove();
        }
        return;
      }
      if (href.charAt(0) === '/' && href.indexOf('//') !== 0) {
        ev.preventDefault();
        location.href = resolveDemoHref(href, rootPrefix);
      }
    }, true);

    function injectBanners() {
      if (!document.body) return;
      var BANNER_KEY = 'amidala-demo-banner-hidden';
      var bannerHidden = false;
      try { bannerHidden = window.sessionStorage.getItem(BANNER_KEY) === '1'; } catch (e) { /* no storage: show it */ }
      if (!bannerHidden && !document.getElementById('amidala-demo-banner')) {
        var bar = document.createElement('div');
        bar.id = 'amidala-demo-banner';
        bar.setAttribute('role', 'region');
        bar.setAttribute('aria-label', 'Live Demo Notice');
        // Above the page, below its modals (z-index 200), which it used to cover.
        bar.style.cssText = 'position:sticky;top:0;z-index:100;display:flex;flex-wrap:wrap;align-items:center;' +
          'justify-content:space-between;gap:8px 14px;padding:8px 48px 8px 14px;margin:0 0 14px;' +
          'background:var(--surface, #16181f);border:1px solid var(--accent, #cf6470);border-radius:8px;' +
          'color:var(--text, #e5e7eb);font:500 12px/1.35 system-ui,-apple-system,sans-serif;' +
          'box-shadow:0 4px 14px rgba(0,0,0,.22)';

        var left = document.createElement('div');
        left.style.cssText = 'display:flex;align-items:center;gap:8px;flex-wrap:wrap';
        var pill = document.createElement('span');
        pill.style.cssText = 'display:inline-flex;align-items:center;gap:6px;padding:2px 8px;border-radius:999px;' +
          'background:var(--accent, #cf6470);color:#fff;font:700 10px/1.2 ui-monospace,Menlo,monospace;letter-spacing:.08em';
        pill.textContent = 'LIVE DEMO';
        var msg = document.createElement('span');
        msg.style.cssText = 'color:var(--muted, #9aa0ad)';
        msg.textContent = 'Simulated Amidala V2 — edits stay in your browser; no hardware is contacted.';
        left.appendChild(pill);
        left.appendChild(msg);

        var right = document.createElement('div');
        right.style.cssText = 'display:flex;align-items:center;gap:8px;flex-shrink:0';

        var resetBtn = document.createElement('button');
        resetBtn.type = 'button';
        resetBtn.id = 'amidala-demo-reset';
        resetBtn.textContent = 'Reset Demo';
        resetBtn.style.cssText = 'background:transparent;color:var(--text, #e5e7eb);border:1px solid var(--border, #2c313f);' +
          'border-radius:6px;padding:4px 10px;font:600 11px/1.2 system-ui,-apple-system,sans-serif;cursor:pointer';
        resetBtn.addEventListener('click', function () {
          engine.reset();
          location.reload();
        });

        var pwLink = document.createElement('a');
        pwLink.href = 'https://punderworks.com';
        pwLink.target = '_blank';
        pwLink.rel = 'noopener';
        pwLink.textContent = 'punderworks.com \u2197';
        pwLink.style.cssText = 'color:var(--accent, #cf6470);text-decoration:none;font:600 11px/1.2 system-ui,-apple-system,sans-serif;padding:4px 4px';

        right.appendChild(resetBtn);
        right.appendChild(pwLink);

        // Hidden until the tab is closed: a new visit says it's a demo again.
        var closeBtn = document.createElement('button');
        closeBtn.type = 'button';
        closeBtn.id = 'amidala-demo-close';
        closeBtn.textContent = '\u2715';
        closeBtn.setAttribute('aria-label', 'Hide demo notice');
        closeBtn.style.cssText = 'background:transparent;color:var(--muted, #9aa0ad);border:1px solid var(--border, #2c313f);' +
          'border-radius:6px;width:28px;height:28px;position:absolute;top:8px;right:8px;font-size:13px;line-height:1;cursor:pointer';
        closeBtn.addEventListener('click', function () {
          try { window.sessionStorage.setItem(BANNER_KEY, '1'); } catch (e) { /* hidden on this page only */ }
          bar.remove();
        });
        bar.appendChild(left);
        bar.appendChild(right);
        bar.appendChild(closeBtn);
        document.body.insertBefore(bar, document.body.firstChild);
      }

      // Debug-mode and Power Alert overlays matching scripts/embed_web.py
      if (location.pathname.indexOf('/power') < 0) {
        var checkBanners = function () {
          var info = engine.handleRequest('GET', '/api/info');
          if (info.status !== 200) return;
          var d = JSON.parse(info.body);
          var dbg = document.getElementById('debugmode-badge');
          if (d.debugmode && !dbg) {
            dbg = document.createElement('div');
            dbg.id = 'debugmode-badge';
            dbg.style.cssText = 'position:fixed;bottom:14px;right:14px;z-index:9999;background:#8f2d3b;color:#fff;' +
              'padding:.5rem .9rem;border-radius:6px;font:600 10px/1.3 ui-monospace,"SF Mono",Menlo,monospace;' +
              'letter-spacing:.08em;box-shadow:0 2px 8px rgba(0,0,0,.35);pointer-events:none';
            dbg.textContent = '\u26a0 DEBUG MODE ACTIVE \u2014 LOGGING TO SD';
            document.body.appendChild(dbg);
          } else if (!d.debugmode && dbg) {
            dbg.remove();
          }
          var a = d.poweralert, pb = document.getElementById('power-banner');
          if (!a && !d.powerstop) { if (pb) pb.remove(); return; }
          if (!pb) {
            pb = document.createElement('a');
            pb.id = 'power-banner';
            pb.href = resolveDemoHref('/power', rootPrefix);
            var demoBanner = document.getElementById('amidala-demo-banner');
            if (demoBanner && demoBanner.parentNode === document.body) {
              document.body.insertBefore(pb, demoBanner.nextSibling);
            } else {
              document.body.insertBefore(pb, document.body.firstChild);
            }
          }
          var danger = d.powerstop || (a && a.level === 'danger');
          pb.style.cssText = 'display:block;position:sticky;top:0;z-index:9998;margin:0 0 12px;padding:.6rem 1rem;' +
            'font:600 12px/1.4 "Helvetica Neue",Helvetica,Arial,sans-serif;letter-spacing:.03em;' +
            'text-decoration:none;color:#fff;border-radius:6px;background:' + (danger ? '#a8323a' : '#b7791f');
          var t = a ? a.text : 'Power';
          if (d.powerstop) t += ' \u2014 motors stopped until you resume';
          pb.textContent = '\u26a1 ' + t + '  \u203a Power';
        };
        checkBanners();
        setInterval(checkBanners, 3000);
      }
    }

    if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', injectBanners);
    else injectBanners();

    root.DemoMockInstance = engine;
  }

  var api = {
    ROUTES: ROUTES,
    STORAGE_KEY: STORAGE_KEY,
    createDemoEngine: createDemoEngine,
    extractUrlParts: extractUrlParts,
    resolveDemoHref: resolveDemoHref,
    isExternalUrl: isExternalUrl,
    makeWavBytes: makeWavBytes,
    installBrowserDemo: installBrowserDemo
  };

  root.DemoMock = api;
  installBrowserDemo();
})(typeof globalThis !== 'undefined' ? globalThis : window);
