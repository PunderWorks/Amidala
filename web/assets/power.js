// Shared by the Power page (power.html) and each circuit's detail page
// (power-circuit.html). DroidPowerSense boards, one per droid power circuit:
// GET /api/power every second; operations go to POST /api/power and their
// progress comes back in each circuit's "op". The board owns its preset
// catalog and parameters, so nothing here hard-codes them. See
// include/power_json.h and include/power_recorder.h for the JSON.
//
// A page sets PW_RENDER (called with each /api/power reply) and calls
// pwStart().

var FLAG = {LOAD_ON:1, CUTOFF:2, HW_FAULT:4, REGEN:8, PENDING_REGEN:16,
            LOW_WARN:32, LOW_CRIT:64, UNCONFIGURED:128, SENSOR_FAULT:256};
var POWERS = [
  {bit:1, label:'Amidala itself'},
  {bit:2, label:'Foot motors'},
  {bit:4, label:'Dome motor'},
  {bit:8, label:'Other electronics'}
];
// Shown on the preset form, not in Advanced.
var PRESET_PARAMS = {BATT_PRESET:1, BATT_CAPACITY_MAH:1};

var EVENTS = {
  BOOT:               {t:'Board started', lvl:'', a:function(v){return 'reset reason '+v;}},
  OVERCURRENT_CUTOFF: {t:'Overcurrent cutoff', lvl:'danger', a:function(v){return 'peak '+v+' A';}},
  LOW_BATT_WARNING:   {t:'Battery low', lvl:'warn', a:function(v){return v+'%';}},
  LOW_BATT_CRITICAL:  {t:'Battery critical', lvl:'danger', a:function(v){return 'cutoff in '+v+' s';}},
  LOW_BATT_RECOVERED: {t:'Battery recovered', lvl:'', a:function(v){return v+'%';}},
  LOW_BATT_CUTOFF:    {t:'Low-battery cutoff', lvl:'danger', a:function(v){return v+'%';}},
  COMMAND_CUTOFF:     {t:'Cut off by command', lvl:'warn'},
  CUTOFF_HELD_REGEN:  {t:'Cutoff waiting for regen', lvl:'warn', a:function(v){return reasonName(v);}},
  HW_FAULT:           {t:'LM5060 fault', lvl:'danger'},
  RESTORED:           {t:'Load restored', lvl:'', a:function(v){return 'was '+reasonName(v);}},
  PRESET_CHANGED:     {t:'Battery preset changed', lvl:'', a:function(v){return 'preset '+v;}}
};

function reasonName(code) {
  return ['none','overcurrent','low battery','command','LM5060 fault'][code] || ('reason '+code);
}

function esc(s) {
  return String(s == null ? '' : s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;');
}

function volts(mv) { return mv == null ? '—' : (mv/1000).toFixed(2); }
function amps(ma) { return ma == null ? '—' : (ma/1000).toFixed(1); }
// Droid packs are sold in Ah; the board stores mAh. Up to two decimals, no trailing zeros.
function ah(mah) { return mah == null ? '—' : String(+(mah/1000).toFixed(2)); }
function ago(ms) {
  var s = Math.round(ms/1000);
  if (s < 60) return s+' s';
  if (s < 3600) return Math.floor(s/60)+' min';
  return Math.floor(s/3600)+' h';
}

// What a low battery or cutoff on a circuit does, from its powers mask (the
// same rule as include/power_safety_policy.h).
function reaction(mask) {
  var drive = (mask & 3) !== 0, dome = (mask & 5) !== 0;
  if (!drive && !dome) return {warn:true, t:'A low battery or cutoff here won’t stop the motors (alerts only).'};
  var parts = [];
  if (drive) parts.push('stops the drive');
  if (dome) parts.push('parks and stops the dome');
  var t = 'A low battery or cutoff here ' + parts.join(' and ') + '.';
  if (mask & 1) t += ' Amidala is on this circuit, so it stops the motors before it loses power.';
  return {warn:false, t:t};
}

var _data = null;
var _built = {};        // per circuit: signature of the controls last built
var _confirmCut = {};   // per circuit: confirm-cutoff deadline
var _powersSaving = {}; // per circuit: a powers change in flight

// The physical port a serial slot (power board 1/2) is on, e.g. "Serial 2".
function serialPortLabel(slot) {
  var p = _data && _data.serial_ports ? _data.serial_ports[slot-1] : null;
  return p || 'serial '+slot;
}

// Where the boards are expected: which ports are set up, and CAN.
function linksLine(d) {
  var ports = (d.serial_ports || []).map(function(p, i) {
    return p ? 'power board '+(i+1)+' on '+p : null;
  }).filter(Boolean);
  var t = 'Serial: ' + (ports.length ? esc(ports.join(', ')) : 'no port set up for a power board')
    + ' (<a href="/config/serial-ports">Serial &amp; I&#178;C</a>). CAN: '
    + (!d.can_available ? 'not on this board' : d.can && d.can.enabled ? esc(d.can.state) : 'off') + '.';
  return t;
}

// Whether circuit `id`'s power board is behind a WCB (its serial slot is
// the circuit there).
function viaWcb(id) {
  return !!(_data && _data.serial_wcb && _data.serial_wcb[id-1]);
}

// A board behind a WCB that answered as the other circuit: it gets no
// commands until that's fixed.
function wcbProblem(id) {
  var p = _data && _data.serial_problems ? _data.serial_problems[id-1] : null;
  return p ? '<div class="alert warn">Power board '+id+': '+esc(p)+'. Amidala won’t send it commands until then '
    + '(<a href="/config/serial-ports">Serial &amp; I&#178;C</a>).</div>' : '';
}

function linkText(c) {
  if (!c.seen) return {t:'not found', off:true};
  if (!c.online) return {t:'offline · last seen '+ago(c.age_ms)+' ago', off:true};
  var l = [];
  if (c.can_node != null) l.push('CAN node '+c.can_node);
  if (c.serial_slot != null) l.push(serialPortLabel(c.serial_slot));
  return {t:l.join(' + '), off:false};
}

function badges(c) {
  var f = c.flags || 0, b = [];
  if (!c.seen) return '';
  b.push((f & FLAG.LOAD_ON) ? '<span class="badge ok">Load on</span>' : '<span class="badge danger">Load off</span>');
  if (f & FLAG.REGEN) b.push('<span class="badge">Regen</span>');
  if (f & FLAG.PENDING_REGEN) b.push('<span class="badge danger">Cutoff pending regen</span>');
  if (f & FLAG.LOW_CRIT) b.push('<span class="badge danger">Critical'+(c.countdown_ms != null ? ' · '+Math.ceil(c.countdown_ms/1000)+' s' : '')+'</span>');
  else if (f & FLAG.LOW_WARN) b.push('<span class="badge warn">Low battery</span>');
  if (f & FLAG.HW_FAULT) b.push('<span class="badge danger">LM5060 fault</span>');
  if (f & FLAG.SENSOR_FAULT) b.push('<span class="badge danger">Sensor fault</span>');
  if (f & FLAG.UNCONFIGURED) b.push('<span class="badge warn">Unconfigured</span>');
  if (c.conflict) b.push('<span class="badge warn">Two boards on this circuit</span>');
  return '<div class="badges">'+b.join('')+'</div>';
}

function readouts(c) {
  var f = c.flags || 0;
  var soc = (f & FLAG.UNCONFIGURED) ? 'unconf.' : (c.soc == null ? '—' : c.soc+'%');
  var h = '<div class="pw-stats">'
    + '<div class="pw-stat"><div class="l">Battery</div><div class="v">'+volts(c.vbat_mv)+'</div><div class="s">volts</div></div>'
    + '<div class="pw-stat"><div class="l">Output</div><div class="v">'+volts(c.vout_mv)+'</div><div class="s">volts</div></div>'
    + '<div class="pw-stat"><div class="l">Current</div><div class="v">'+amps(c.ma)+'</div><div class="s">amps</div></div>'
    + '<div class="pw-stat"><div class="l">Charge</div><div class="v">'+soc+'</div><div class="s">'+(c.preset_name ? esc(c.preset_name) : 'no preset')+'</div></div>'
    + '</div>';
  var d = [];
  if (f & (FLAG.CUTOFF | FLAG.HW_FAULT)) d.push('Cutoff reason: <b>'+esc(c.reason)+'</b>');
  if (c.rest_mv != null) d.push('Rest '+volts(c.rest_mv)+' V');
  if (c.capacity_mah) d.push('Used '+ah(c.used_mah)+' / '+(c.capacity_learned ? 'about '+ah(c.capacity_mah)+' Ah (learned)' : ah(c.capacity_mah)+' Ah'));
  if (c.r_mohm != null) d.push('Pack R '+c.r_mohm+' mΩ');
  if (c.temp_c != null) d.push('Board '+c.temp_c+' °C');
  if (d.length) h += '<div class="pw-detail">'+d.join(' · ')+'</div>';
  return h;
}

function alertBox(c) {
  var f = c.flags || 0, h = '';
  if (c.alert) h += '<div class="alert '+c.alert.level+'">'+esc(c.alert.text)+'</div>';
  // The unconfigured warning stays even under a more serious alert: with no
  // preset there's no low-battery protection at all.
  if (c.online && (f & FLAG.UNCONFIGURED) && !(c.alert && c.alert.text.indexOf('no battery') >= 0))
    h += '<div class="alert warn">No battery preset chosen: this circuit has <b>no low-battery protection</b>. '
      + (typeof PW_DETAIL !== 'undefined' ? 'Pick the battery below.' : 'Pick the battery on <a href="/power/circuit?c='+c.id+'">its page</a>.')
      + '</div>';
  return h;
}

function events(c) {
  if (!c.events.length) return '<div class="empty">No events yet.</div>';
  return c.events.map(function(e) {
    var info = EVENTS[e.name] || {t:(e.name || 'Event '+e.code), lvl:''};
    var arg = info.a ? info.a(e.arg) : (e.arg ? String(e.arg) : '');
    return '<div class="ev '+info.lvl+'"><span class="t">'+ago(e.age_ms)+' ago</span><span class="n">'
      + esc(info.t)+(arg ? ' · '+esc(arg) : '')+'</span></div>';
  }).join('');
}

function opLine(c) {
  var op = c.op;
  if (!op || op.state === 'idle') return '';
  var what = {save:'Save', setparam:'Set parameter', cutoff:'Cut off', restore:'Restore',
              defaults:'Restore defaults', restart:'Restart board'}[op.kind] || op.kind;
  var txt = op.state === 'running' ? what+'…' : what+': '+op.detail;
  return '<div class="op '+op.state+'">'+esc(txt)+'</div>';
}

function presetForm(c) {
  var opts = '<option value="0">Unconfigured (no protection)</option>';
  c.presets.forEach(function(p) {
    opts += '<option value="'+p.id+'"'+(p.id === c.preset_id ? ' selected' : '')+'>'
      + esc(p.name)+' — '+esc(p.chemistry)+' '+p.cells+'S, '+volts(p.empty_mv)+'–'+volts(p.full_mv)+' V</option>';
  });
  // A learned capacity isn't a setting: offering it back would save it as one
  // and stop the board learning.
  var cap = c.capacity_mah == null || c.capacity_learned ? '' : ah(c.capacity_mah);
  var loading = c.catalog_complete ? '' : '<div class="empty">Reading the board’s battery list… <button class="btn" onclick="refresh('+c.id+')">Reload</button></div>';
  return '<div class="pw-sec">Battery</div>' + loading
    + '<div class="pw-row"><label for="preset'+c.id+'">Battery preset</label><select id="preset'+c.id+'">'+opts+'</select></div>'
    + '<div class="pw-row"><label for="cap'+c.id+'">Capacity (Ah)' + helpTip(
        'Leave it at 0 and the board learns the pack’s capacity, so swapping packs of different sizes needs no change here.<br><br>'
      + 'It learns once the pack has rested twice, at least 20% apart, and forgets at power-off; until then it reads the charge from voltage alone.<br><br>'
      + 'Li-ion and LiPo only: set a capacity for a LiFePO4 pack. A capacity you set always wins, so set one only for a pack that never changes.',
        'How capacity is learned') + '</label><input type="number" min="0" max="100" step="0.1" id="cap'+c.id+'" value="'+cap+'" placeholder="0 = learn it"></div>'
    + '<div class="pw-btns"><button class="btn primary" id="save'+c.id+'" onclick="savePreset('+c.id+')">Save to board</button></div>';
}

// What a parameter does beyond the board's own description, when it isn't
// immediate: the board applies everything at once except these.
var PARAM_NOTES = {
  CAN_NODE_ID: 'Applies after the board restarts.',
  SERIAL_BAUD: 'The board switches as soon as it replies; Amidala switches its port with it.'
};
// Behind a WCB, the WCB port's baud is set on the WCB, so Amidala refuses it.
var WCB_PARAM_NOTES = {
  SERIAL_BAUD: 'Behind a WCB: Amidala can’t move the WCB port with it, so it can’t be set here.'
};

function advanced(c) {
  var rows = c.params.filter(function(p){ return !PRESET_PARAMS[p.name]; }).map(function(p) {
    var step = p.real ? 'any' : '1';
    var n = (viaWcb(c.id) && WCB_PARAM_NOTES[p.name]) || PARAM_NOTES[p.name];
    var note = n ? ' · '+n : '';
    return '<div class="prm"><span class="nm">'+esc(p.name)+'</span>'
      + '<input type="number" step="'+step+'" min="'+p.min+'" max="'+p.max+'" value="'+p.value+'" data-name="'+esc(p.name)+'">'
      + '<button class="btn" onclick="setParam('+c.id+',this)">Set</button>'
      + '<span class="rng">Default '+p.def+' · range '+p.min+'–'+p.max+esc(note)+'</span></div>';
  }).join('');
  var reading = c.params_complete ? '' : '<div class="empty">Reading the board’s parameters… <button class="btn" onclick="refresh('+c.id+')">Reload</button></div>';
  if (!rows && c.params_complete) rows = '<div class="empty">The board has no other parameters.</div>';
  var maint = '<div class="pw-btns"><button class="btn" onclick="restartBoard('+c.id+')">Restart board</button>'
    + '<button class="btn danger" onclick="restoreDefaults('+c.id+')">Restore defaults</button></div>';
  return '<details id="adv'+c.id+'"><summary>Advanced</summary>'+reading+rows+maint+'</details>';
}

function powersForm(c) {
  var chk = POWERS.map(function(p) {
    return '<label><input type="checkbox" data-bit="'+p.bit+'"'+((c.powers & p.bit) ? ' checked' : '')
      + ' onchange="savePowers('+c.id+')">'+p.label+'</label>';
  }).join('');
  var r = reaction(c.powers);
  return '<div class="pw-sec">This circuit powers</div><div class="chk" id="pw'+c.id+'">'+chk+'</div>'
    + '<div class="react'+(r.warn ? ' warn' : '')+'" id="react'+c.id+'">'+esc(r.t)+'</div>';
}

function controlsSignature(c) {
  return JSON.stringify([c.online, c.preset_id, c.capacity_mah, c.capacity_learned, c.presets, c.params, c.catalog_complete, c.params_complete]);
}


var PW_RENDER = null;

// The browser's clock goes along (t=), so the power log can carry real times.
function poll() {
  fetch('/api/power?t='+Date.now(), {cache:'no-store'}).then(function(r){ return r.json(); })
    .then(function(d) {
      _data = d;
      document.getElementById('status').classList.add('hidden');
      document.getElementById('stop').innerHTML = stopCard(d);
      if (PW_RENDER) PW_RENDER(d);
    })
    .catch(function() {
      var s = document.getElementById('status');
      s.textContent = 'Lost contact with Amidala.';
      s.classList.remove('hidden');
    });
}

function pwStart() {
  poll();
  setInterval(poll, 1000);
}

function stopCard(d) {
  var ps = d.powerstop;
  if (!ps.active) return '';
  var why = ps.trigger === 'cutoff' ? 'a cutoff on circuit '+ps.circuit : 'critical low battery on circuit '+ps.circuit;
  var what = [];
  if (ps.drive_stopped) what.push('drive stopped');
  if (ps.dome === 'parking') what.push('dome parking');
  if (ps.dome === 'stopped') what.push('dome stopped');
  return '<div class="stopcard"><div class="txt"><b>Motors stopped</b>Because of '+esc(why)
    + (what.length ? ': '+esc(what.join(', ')) : '')+'. They stay off until you resume.</div>'
    + '<button class="btn danger" onclick="resumeMotors(this)">Resume motors</button></div>';
}

// Live readouts and alerts for a circuit, or the not-found note.
function liveHtml(c) {
  if (!c.seen) return wcbProblem(c.id) + '<div class="empty">No power board found on circuit '+c.id+'. Connect a DroidPowerSense board over CAN or serial (choose its port on <a href="/config/serial-ports">Serial &amp; I&#178;C</a>) and it appears here.</div>';
  return wcbProblem(c.id) + alertBox(c) + badges(c) + readouts(c);
}

// The cut off / restore buttons (ids cut<N>, cancel<N>, restore<N>).
function cutButtonsHtml(id) {
  return '<div class="pw-btns"><button class="btn danger" id="cut'+id+'" onclick="cutoff('+id+')">Cut off load</button>'
    + '<button class="btn hidden" id="cancel'+id+'" onclick="cancelCut('+id+')">Cancel</button>'
    + '<button class="btn" id="restore'+id+'" onclick="restore('+id+')">Restore load</button></div>';
}

function updateCutButtons(c) {
  var busy = c.op && c.op.state === 'running';
  var f = c.flags || 0;
  var cut = document.getElementById('cut'+c.id);
  var confirming = _confirmCut[c.id] && Date.now() < _confirmCut[c.id];
  cut.disabled = !c.online || busy || (f & FLAG.CUTOFF) !== 0;
  cut.textContent = confirming ? 'Confirm: cut off circuit '+c.id : 'Cut off load';
  cut.classList.toggle('confirm', !!confirming);
  document.getElementById('cancel'+c.id).classList.toggle('hidden', !confirming);
  document.getElementById('restore'+c.id).disabled = !c.online || busy || !(f & (FLAG.CUTOFF | FLAG.HW_FAULT));
}

function rerender() { if (_data && PW_RENDER) PW_RENDER(_data); }

// ---- Graph -------------------------------------------------------------------

function fmtAgo(ms) {
  var s = Math.round(ms/1000);
  if (s < 60) return s+' s ago';
  return Math.floor(s/60)+':'+('0'+(s%60)).slice(-2)+' ago';
}

// What was going on at a peak, in words.
function peakWhat(p) {
  var cmds = p.cmds.map(function(k){ return k.name+' ('+(k.before_ms/1000).toFixed(1)+' s before)'; });
  var t = cmds.length ? cmds.join(', ') : 'no command in the 10 s before';
  var m = [];
  if (p.driving) m.push('drive stick in use');
  if (p.dome_moving) m.push('dome moving');
  return t + (m.length ? ' · '+m.join(', ') : ' · motors idle');
}

// An SVG graph of /api/power/history points ([age_ms, min, avg, max, vbat,
// soc], oldest first) over the last rangeMs: the min-max band shaded behind
// the average current, the battery voltage dashed on its own scale (unless
// compact), and the session peaks marked. Gaps (the board offline) stay gaps.
function chartSvg(h, rangeMs, compact) {
  var W = 600, H = compact ? 70 : 230;
  var L = compact ? 0 : 44, R = compact ? 0 : 46, T = compact ? 4 : 10, B = compact ? 4 : 24;
  var pts = h.points.filter(function(p){ return p[0] <= rangeMs; });
  var maxMa = 1000, minMa = 0;
  pts.forEach(function(p){ maxMa = Math.max(maxMa, p[3]); minMa = Math.min(minMa, p[1]); });
  h.peaks.forEach(function(p){ if (p.age_ms <= rangeMs) maxMa = Math.max(maxMa, p.ma); });
  // A round top: 1, 2, 5 x 10^n amps.
  var step = Math.pow(10, Math.floor(Math.log10(maxMa)));
  var top = [1,2,5,10].map(function(k){ return k*step; }).find(function(v){ return v >= maxMa; });
  var bottom = minMa < 0 ? -Math.ceil(-minMa/step)*step : 0;
  var x = function(age){ return L + (W-L-R) * (1 - age/rangeMs); };
  var y = function(ma){ return T + (H-T-B) * (top - ma)/(top - bottom); };
  var vs = pts.map(function(p){ return p[4]; }).filter(function(v){ return v != null; });
  var vMin = Math.min.apply(null, vs), vMax = Math.max.apply(null, vs);
  if (vs.length && vMax - vMin < 1000) { var mid = (vMax+vMin)/2; vMin = mid-500; vMax = mid+500; }
  var yv = function(mv){ return T + (H-T-B) * (vMax - mv)/(vMax - vMin); };

  // Split into runs where the board kept reporting.
  var runs = [], run = [];
  pts.forEach(function(p, i) {
    if (i && pts[i-1][0] - p[0] > 2.5*h.bucket_ms) { runs.push(run); run = []; }
    run.push(p);
  });
  if (run.length) runs.push(run);

  var g = '';
  if (!compact) {
    for (var k = 0; k <= 4; k++) {
      var v = bottom + (top-bottom)*k/4, yy = y(v);
      g += '<line class="ch-grid" x1="'+L+'" x2="'+(W-R)+'" y1="'+yy+'" y2="'+yy+'"/>'
        + '<text class="ch-ax" x="'+(L-6)+'" y="'+(yy+3)+'" text-anchor="end">'+(v/1000).toFixed(v % 1000 ? 1 : 0)+' A</text>';
      if (vs.length) g += '<text class="ch-ax" x="'+(W-R+6)+'" y="'+(yy+3)+'">'+((vMin+(vMax-vMin)*k/4)/1000).toFixed(1)+' V</text>';
    }
    var mins = rangeMs/60000;
    [mins, mins/2, 0].forEach(function(m) {
      g += '<text class="ch-ax" x="'+x(m*60000)+'" y="'+(H-6)+'" text-anchor="'+(m === mins ? 'start' : m === 0 ? 'end' : 'middle')+'">'
        + (m ? '−'+m+' min' : 'now')+'</text>';
    });
    if (bottom < 0) g += '<line class="ch-zero" x1="'+L+'" x2="'+(W-R)+'" y1="'+y(0)+'" y2="'+y(0)+'"/>';
  }
  runs.forEach(function(r) {
    var band = r.map(function(p){ return x(p[0])+','+y(p[3]); })
      .concat(r.slice().reverse().map(function(p){ return x(p[0])+','+y(p[1]); }));
    if (r.length === 1) band = [x(r[0][0])-1+','+y(r[0][3]), x(r[0][0])+1+','+y(r[0][3]), x(r[0][0])+1+','+y(r[0][1]), x(r[0][0])-1+','+y(r[0][1])];
    g += '<polygon class="ch-band" points="'+band.join(' ')+'"/>';
    g += '<polyline class="ch-avg" points="'+r.map(function(p){ return x(p[0])+','+y(p[2]); }).join(' ')+'"/>';
    if (!compact && vs.length) {
      var vr = r.filter(function(p){ return p[4] != null; });
      if (vr.length > 1) g += '<polyline class="ch-volt" points="'+vr.map(function(p){ return x(p[0])+','+yv(p[4]); }).join(' ')+'"/>';
    }
  });
  h.peaks.forEach(function(p, i) {
    if (p.age_ms > rangeMs) return;
    g += '<circle class="ch-peak" cx="'+x(p.age_ms)+'" cy="'+y(p.ma)+'" r="'+(compact ? 2.5 : 4)+'">'
      + '<title>'+esc('#'+(i+1)+': '+amps(p.ma)+' A, '+fmtAgo(p.age_ms)+' — '+peakWhat(p))+'</title></circle>';
  });
  if (!pts.length) g += '<text class="ch-ax" x="'+(W/2)+'" y="'+(H/2)+'" text-anchor="middle">No readings in this range yet</text>';
  return '<svg class="chart'+(compact ? ' compact' : '')+'" viewBox="0 0 '+W+' '+H+'" role="img" aria-label="Current over time">'+g+'</svg>';
}

function peaksHtml(h) {
  if (!h.peaks.length) return '<div class="empty">No draw recorded yet this session.</div>';
  return h.peaks.map(function(p, i) {
    return '<div class="pk"><span class="r">#'+(i+1)+'</span><span class="a">'+amps(p.ma)+' A</span>'
      + '<span class="w">'+(p.mw/1000).toFixed(0)+' W</span><span class="t">'+fmtAgo(p.age_ms)+'</span>'
      + '<span class="what">'+esc(peakWhat(p))+'</span></div>';
  }).join('');
}

function fetchHistory(id, rangeS) {
  return fetch('/api/power/history?c='+id+'&range_s='+rangeS, {cache:'no-store'})
    .then(function(r){ return r.ok ? r.json() : null; });
}

// ---- Operations ---------------------------------------------------------------

function post(params) {
  var body = Object.keys(params).map(function(k){ return k+'='+encodeURIComponent(params[k]); }).join('&');
  return fetch('/api/power', {method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'}, body:body})
    .then(function(r) {
      return r.text().then(function(t) {
        if (!r.ok) showToast(t || 'Failed', true);
        poll();
        return r.ok;
      });
    }).catch(function(){ showToast('Couldn’t reach Amidala', true); });
}

function savePreset(id) {
  var preset = document.getElementById('preset'+id).value;
  var cap = document.getElementById('cap'+id).value.trim();
  if (cap !== '') {
    var v = Number(cap);
    if (!(v >= 0 && v <= 100)) { showToast('Capacity must be 0–100 Ah', true); return; }
    cap = String(Math.round(v * 1000));
  }
  post({circuit:id, op:'save', preset:preset, capacity:cap});
}

function setParam(id, btn) {
  var inp = btn.parentNode.querySelector('input');
  post({circuit:id, op:'setparam', name:inp.dataset.name, value:inp.value});
}

function refresh(id) { post({circuit:id, op:'refresh'}); }

function restartBoard(id) {
  if (confirm('Restart this power board? It goes offline for a moment; the load stays on while it restarts.'))
    post({circuit:id, op:'reboot'});
}

function restoreDefaults(id) {
  var wcb = viaWcb(id) ? ' Its SERIAL_BAUD goes back to 115200 too, so the WCB port it’s on must be at 115200 for Amidala to reach it.' : '';
  if (confirm('Restore this power board to its factory defaults? Every parameter resets, including the battery preset and capacity, so the board will be unconfigured (no battery protection) until you set them again.' + wcb))
    post({circuit:id, op:'defaults'});
}

function cutoff(id) {
  if (_confirmCut[id] && Date.now() < _confirmCut[id]) {
    _confirmCut[id] = 0;
    post({circuit:id, op:'cutoff'});
  } else {
    _confirmCut[id] = Date.now() + 5000;
    rerender();
  }
}

function cancelCut(id) {
  _confirmCut[id] = 0;
  rerender();
}

function restore(id) { post({circuit:id, op:'restore'}); }

function savePowers(id) {
  var mask = 0;
  document.querySelectorAll('#pw'+id+' input').forEach(function(b){ if (b.checked) mask |= +b.dataset.bit; });
  var r = reaction(mask);
  var react = document.getElementById('react'+id);
  react.textContent = r.t;
  react.className = 'react' + (r.warn ? ' warn' : '');
  _powersSaving[id] = true;
  fetch('/api/config', {method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'},
                        body:'key=dps'+id+'powers&value='+mask})
    .then(function(r){ if (!r.ok) showToast('Couldn’t save', true); else showToast('Saved'); })
    .catch(function(){ showToast('Couldn’t reach Amidala', true); })
    .then(function(){ setTimeout(function(){ _powersSaving[id] = false; poll(); }, 300); });
}

function resumeMotors(btn) {
  btn.disabled = true;
  fetch('/api/resume', {method:'POST'}).then(poll).catch(function(){ btn.disabled = false; });
}