// servos.js -- logic and HTML rendering for the redesigned Servos page (#359):
// normalizes N CAPI daughter boards and Amidala's own PWM channels, groups
// them dynamically by Area/Subgroup, sorts alphabetically within subgroups
// using natural alphanumeric order, and formats cards/edit drawers.
//
// Plain functions with no DOM, so scripts/test_servos.mjs runs them under
// Node. web/config/servos.html wires the DOM events and fetches.
var ServosUI = (function () {
  'use strict';

  function esc(s) {
    return String(s == null ? '' : s).replace(/[&<>"']/g, function (c) {
      return {'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[c];
    });
  }

  function natCmp(a, b) {
    var sa = String(a == null ? '' : a).toLowerCase();
    var sb = String(b == null ? '' : b).toLowerCase();
    var re = /(\d+|\D+)/g;
    var pa = sa.match(re) || [];
    var pb = sb.match(re) || [];
    var n = Math.min(pa.length, pb.length);
    for (var i = 0; i < n; i++) {
      if (pa[i] === pb[i]) continue;
      var da = /^\d+$/.test(pa[i]);
      var db = /^\d+$/.test(pb[i]);
      if (da && db) {
        var na = parseInt(pa[i], 10);
        var nb = parseInt(pb[i], 10);
        if (na !== nb) return na - nb;
        return pa[i].length - pb[i].length;
      }
      return pa[i] < pb[i] ? -1 : 1;
    }
    return pa.length - pb.length;
  }

  function areaCmp(a, b) {
    if (a === b) return 0;
    if (a === 'Amidala') return 1;
    if (b === 'Amidala') return -1;
    return natCmp(a, b);
  }

  function splitGroup(group) {
    var g = String(group || '').trim();
    if (!g) return {area: 'Other', subgroup: 'General'};
    var slash = g.indexOf('/');
    if (slash < 0) return {area: g, subgroup: 'General'};
    var area = g.slice(0, slash).trim() || 'Other';
    var sub = g.slice(slash + 1).trim() || 'General';
    return {area: area, subgroup: sub};
  }

  function linkLabel(b) {
    if (b.link === 'mesh') return b.node != null ? 'WCB mesh, node ' + b.node : 'WCB mesh';
    if (b.link === 'main') return 'main serial port';
    if (b.link === 'can') return b.node != null ? 'CAN node ' + b.node : 'CAN bus';
    return '—';
  }

  // The DroidCANBridge on the bus with this label (ignoring case), or null.
  function findBridge(data, label) {
    var l = String(label || '').toLowerCase();
    var list = (data && data.bridges) || [];
    for (var i = 0; i < list.length; i++) {
      if (String(list[i].label || '').toLowerCase() === l) return list[i];
    }
    return null;
  }

  // The highest channel a Maestro can have: 23, or less when it's on a
  // MaestroCAN that's on the bus and has said its Maestro's size.
  function maestroMaxChannel(kind, label, data) {
    var b = kind === 'bridge_maestro' ? findBridge(data, label) : null;
    return b && !b.shared && b.channels ? b.channels - 1 : 23;
  }

  // Why a manual servo can't move right now, or '' when it can.
  function manualLinkNote(m, data) {
    if (!m || !data) return 'No live link';
    if (m.kind === 'maestro') return data.maestro_ready ? '' : 'Configure Maestro on Serial &amp; I&#178;C';
    if (m.kind === 'wcb_maestro') return data.wcb_ready ? '' : 'Enable WCB mesh on Connectivity';
    if (m.kind === 'bridge_maestro') {
      if (!data.has_can) return 'Needs CAN (Amidala V2)';
      if (!data.can_ready) return 'Turn on CAN on the Network page';
      var b = findBridge(data, m.board);
      if (!b) return 'No bridge on the bus is labelled ' + esc(m.board);
      if (b.shared) return 'Two bridges on the bus are labelled ' + esc(m.board);
      if (!b.maestro) return 'Bridge ' + esc(m.board) + ' isn&#8217;t set up for a Maestro';
      var max = maestroMaxChannel(m.kind, m.board, data);
      if (m.channel_num > max) return 'The Maestro on ' + esc(m.board) + ' has channels 0–' + max + ', not ' + esc(m.channel_num);
      return '';
    }
    return 'No live link — stored on Amidala';
  }

  function canMoveManual(m, data) {
    return !!m && !!data && m.kind !== 'other' && manualLinkNote(m, data) === '';
  }

  function isMaestroKind(k) {
    return k === 'maestro' || k === 'wcb_maestro' || k === 'bridge_maestro';
  }

  function kindBadge(k) {
    return k === 'maestro' ? 'Maestro' : k === 'wcb_maestro' ? 'WCB Maestro' : k === 'bridge_maestro' ? 'Bridge Maestro' : 'Manual';
  }

  function normalize(data) {
    var list = [];
    (data.boards || []).forEach(function (b) {
      var reporting = b.status === 'reporting';
      (b.servos || []).forEach(function (s) {
        list.push({
          id: 'capi:' + b.id + ':' + s.index,
          source: 'capi',
          board: b.id,
          boardName: b.name || b.id,
          boardReporting: reporting,
          index: s.index,
          channel: s.channel || String(s.index),
          group: s.group || 'Other/General',
          label: s.label || s.channel || ('Servo ' + s.index),
          origGroup: s.orig_group != null ? s.orig_group : (s.group || 'Other/General'),
          origLabel: s.orig_label != null ? s.orig_label : (s.label || s.channel || ('Servo ' + s.index)),
          groupOverride: !!s.group_override,
          labelOverride: !!s.label_override,
          closed: s.closed,
          open: s.open,
          speed: s.speed,
          accel: s.accel,
          panel: !!s.panel,
          managed: !!s.managed,
          state: s.state || 'unknown',
          readonly: s.readonly || [],
          owner: ''
        });
      });
    });
    (data.amidala || []).forEach(function (a) {
      var ch = a.channel || ('Servo ' + (a.index + 1));
      list.push({
        id: 'amidala:' + a.index,
        source: 'amidala',
        board: 'Amidala',
        boardName: 'Amidala',
        boardReporting: true,
        index: a.index,
        channel: ch,
        group: a.group || 'Amidala/Outputs',
        label: a.label || ch,
        origGroup: a.orig_group || 'Amidala/Outputs',
        origLabel: a.orig_label || ch,
        groupOverride: !!a.group_override,
        labelOverride: !!a.label_override,
        owner: a.owner || '',
        min: a.min,
        max: a.max,
        n: a.n,
        d: a.d,
        t: a.t,
        sp: a.sp,
        r: !!a.r,
        managed: false,
        panel: false,
        readonly: []
      });
    });
    (data.manual || []).forEach(function (m) {
      list.push({
        id: 'manual:' + m.id,
        source: 'manual',
        manualId: m.id,
        kind: m.kind || 'other',
        board: m.board || 'Manual',
        boardName: m.board || 'Manual',
        boardReporting: canMoveManual(m, data),
        linkNote: manualLinkNote(m, data),
        showBridge: !!data.has_can,
        maxChannel: maestroMaxChannel(m.kind, m.board, data),
        device: m.device,
        channelNum: m.channel_num != null ? m.channel_num : 0,
        channel: m.channel || String(m.channel_num != null ? 'CH' + m.channel_num : ''),
        group: m.group || 'Other/General',
        label: m.label || m.channel || ('Servo ' + m.id),
        closed: m.closed,
        open: m.open,
        speed: m.speed,
        managed: false,
        panel: false,
        readonly: [],
        owner: ''
      });
    });
    return list;
  }

  function groupSuggestions(items) {
    var seen = Object.create(null);
    seen['Amidala/Outputs'] = true;
    (items || []).forEach(function (s) {
      if (s.group) seen[s.group] = true;
    });
    return Object.keys(seen).sort(natCmp);
  }

  function isLocked(s) {
    return !!s.managed || !!s.owner;
  }

  function areas(items) {
    var counts = Object.create(null);
    items.forEach(function (s) {
      var a = splitGroup(s.group).area;
      counts[a] = (counts[a] || 0) + 1;
    });
    var keys = Object.keys(counts).sort(areaCmp);
    var out = [{name: 'All', count: items.length}];
    keys.forEach(function (k) { out.push({name: k, count: counts[k]}); });
    return out;
  }

  function filterItems(items, opts) {
    var area = (opts && opts.area) || 'All';
    var q = String((opts && opts.search) || '').trim().toLowerCase();
    var hideLocked = !!(opts && opts.hideLocked);
    return items.filter(function (s) {
      if (area !== 'All' && splitGroup(s.group).area !== area) return false;
      if (hideLocked && isLocked(s)) return false;
      if (q) {
        var hay = (s.label + ' ' + s.board + ' ' + s.boardName + ' ' + s.channel + ' ' + s.group).toLowerCase();
        if (hay.indexOf(q) < 0) return false;
      }
      return true;
    });
  }

  function groupItems(items) {
    var byArea = Object.create(null);
    items.forEach(function (s) {
      var sp = splitGroup(s.group);
      if (!byArea[sp.area]) byArea[sp.area] = Object.create(null);
      if (!byArea[sp.area][sp.subgroup]) byArea[sp.area][sp.subgroup] = [];
      byArea[sp.area][sp.subgroup].push(s);
    });
    return Object.keys(byArea).sort(areaCmp).map(function (area) {
      var subsObj = byArea[area];
      var count = 0;
      var subgroups = Object.keys(subsObj).sort(natCmp).map(function (subName) {
        var sorted = subsObj[subName].slice().sort(function (a, b) {
          var c = natCmp(a.label || a.channel, b.label || b.channel);
          return c !== 0 ? c : natCmp(a.channel, b.channel);
        });
        count += sorted.length;
        return {name: subName, items: sorted};
      });
      return {area: area, count: count, subgroups: subgroups};
    });
  }

  function boardStripHtml(data) {
    var boards = data.boards || [];
    if (!boards.length) {
      return '<div class="sv-note">No registered daughter boards with servos yet. '
        + 'Register boards on the <a href="/network">Network</a> page to manage their servos here.</div>';
    }
    return '<div class="sv-boards">' + boards.map(function (b) {
      var reporting = b.status === 'reporting';
      var count = (b.servos || []).length;
      var statusText = !reporting ? (b.status || 'not reporting')
        : b.loading ? 'loading servos…'
        : !b.loaded ? 'waiting for servo list…'
        : count + (count === 1 ? ' servo' : ' servos');
      var dirty = !!b.unsaved;
      var acts = '';
      if (dirty) {
        acts += '<button class="btn primary" onclick="saveBoard(\'' + esc(b.id) + '\')">Save</button> '
          + '<button class="btn" onclick="resetBoard(\'' + esc(b.id) + '\')">Reset</button> ';
      }
      if (reporting) {
        acts += '<button class="btn" onclick="homeBoard(\'' + esc(b.id) + '\')"'
          + (data.stopped ? ' disabled' : '') + '>Home</button> '
          + '<button class="btn" onclick="refreshBoard(\'' + esc(b.id) + '\')">Refresh</button>';
      }
      return '<div class="sv-board' + (dirty ? ' dirty' : '') + (reporting ? '' : ' off') + '">'
        + '<div class="sv-b-info"><div class="sv-b-title"><b>' + esc(b.id) + '</b> '
        + '<span class="sv-muted">' + esc(b.name || '') + '</span>'
        + (dirty ? ' <span class="badge warn">unsaved</span>' : '')
        + '</div><div class="sv-b-sub">' + esc(statusText) + ' · ' + esc(linkLabel(b)) + '</div></div>'
        + (acts ? '<div class="sv-b-acts">' + acts + '</div>' : '')
        + '</div>';
    }).join('') + '</div>';
  }

  function areaTabsHtml(areaList, activeArea) {
    return areaList.map(function (a) {
      var on = a.name === activeArea;
      return '<button type="button" class="sv-chip' + (on ? ' on' : '') + '" onclick="setArea(\'' + esc(a.name) + '\')">'
        + esc(a.name) + ' <span>(' + a.count + ')</span></button>';
    }).join('');
  }

  function isReadonly(s, fieldName) {
    return (s.readonly || []).indexOf(fieldName) >= 0;
  }

  // v.showBridge offers "Maestro on CAN (MaestroCAN or DroidCANBridge)" (CAN boards only).
  function manualFieldsHtml(v, kindFn) {
    var k = v.kind || 'maestro';
    var isM = isMaestroKind(k);
    var isB = k === 'bridge_maestro';
    var devLabel = k === 'wcb_maestro' ? 'Maestro # (1–9)' : isM ? 'Device (optional)' : 'Device';
    var devAttrs = k === 'wcb_maestro'
      ? 'type="number" min="1" max="9" required value="' + (v.device != null ? esc(v.device) : '1') + '"'
      : isM
        ? 'type="number" min="0" max="127" placeholder="' + (isB ? '12' : 'default') + '" value="' + (v.device != null ? esc(v.device) : '') + '"'
        : 'type="text" disabled placeholder="—" value=""';
    var boardHtml = isB
      ? '<label><span>Bridge label</span><input name="board" oninput="updateChannelRange(this.form)" maxlength="32" required list="sv-bridges-list" placeholder="e.g. body-maestro" value="' + esc(v.board || '') + '"></label>'
      : '<label><span>Board name</span><input name="board" oninput="updateChannelRange(this.form)" maxlength="16" required placeholder="' + (k === 'maestro' ? 'Maestro' : k === 'wcb_maestro' ? 'WCB Maestro' : 'Periscope') + '" value="' + esc(v.board || '') + '"></label>';
    var maxCh = v.maxChannel != null ? v.maxChannel : 23;
    var chLabel = isM ? 'Channel (0–' + maxCh + ')' : 'Channel';
    var chVal = isM ? (v.channelNum != null ? v.channelNum : 0) : (v.channel || '');
    var chAttrs = isM
      ? 'type="number" min="0" max="' + maxCh + '" required value="' + esc(chVal) + '"'
      : 'type="text" maxlength="16" required placeholder="e.g. S1" value="' + esc(chVal) + '"';
    return '<div class="sv-edit-grid">'
      + '<label class="sv-wide"><span>Connection</span>'
      + '<select name="kind" onchange="' + kindFn + '(this)">'
      + '<option value="maestro"' + (k === 'maestro' ? ' selected' : '') + '>Maestro on Amidala port</option>'
      + '<option value="wcb_maestro"' + (k === 'wcb_maestro' ? ' selected' : '') + '>Maestro on WCB mesh</option>'
      + ((v.showBridge || isB) ? '<option value="bridge_maestro"' + (isB ? ' selected' : '') + '>Maestro on CAN (MaestroCAN or DroidCANBridge)</option>' : '')
      + '<option value="other"' + (k === 'other' ? ' selected' : '') + '>Other non-CAPI board</option>'
      + '</select></label>'
      + boardHtml
      + '<label><span>' + devLabel + '</span><input name="device" ' + devAttrs + '></label>'
      + '<label class="sv-wide"><span>Label</span><input name="label" maxlength="24" required placeholder="e.g. Left utility arm" value="' + esc(v.label || '') + '"></label>'
      + '<label class="sv-wide"><span>Group</span><input name="group" maxlength="28" list="sv-groups-list" placeholder="e.g. Body/Arms" value="' + esc(v.group || '') + '"></label>'
      + '<label><span>' + chLabel + '</span><input name="channel" ' + chAttrs + '></label>'
      + '<label><span>Closed (µs)</span><input name="closed" type="number" min="0" max="4095" required value="' + esc(v.closed != null ? v.closed : 1000) + '"></label>'
      + '<label><span>Open (µs)</span><input name="open" type="number" min="0" max="4095" required value="' + esc(v.open != null ? v.open : 2000) + '"></label>'
      + '<label><span>Speed (ms)</span><input name="speed" type="number" min="0" max="65535" required value="' + esc(v.speed != null ? v.speed : 500) + '"></label>'
      + '</div>'
      + (isM ? '<div class="sv-edit-note">Hardware limits are set in Maestro Control Center.'
        + (isB ? ' Set the bridge&#8217;s profile to Maestro in its installer; with no device number, Amidala uses 12, the Maestro&#8217;s default.' : '')
        + '</div>' : '');
  }

  function addFormHtml(opts) {
    var k = (opts && opts.kind) || 'maestro';
    var hint = '';
    if (k === 'maestro' && opts && !opts.maestroReady) {
      hint = '<div class="sv-edit-note warn">Maestro serial port is not configured yet (set it on <a href="/config/serial-ports">Serial &amp; I&#178;C</a> to test live moves).</div>';
    } else if (k === 'wcb_maestro' && opts && !opts.wcbReady) {
      hint = '<div class="sv-edit-note warn">WCB mesh is not enabled yet (enable it on <a href="/config/connectivity">Connectivity</a> to test live moves).</div>';
    } else if (k === 'bridge_maestro' && opts && !opts.canReady) {
      hint = '<div class="sv-edit-note warn">CAN is off (turn it on on the <a href="/network">Network</a> page to test live moves).</div>';
    }
    var defaults = {
      kind: k,
      board: (opts && opts.board) != null ? opts.board : (k === 'maestro' ? 'Maestro' : k === 'wcb_maestro' ? 'WCB Maestro' : ''),
      device: (opts && opts.device) != null ? opts.device : (k === 'wcb_maestro' ? 1 : null),
      showBridge: !!(opts && opts.showBridge),
      maxChannel: opts && opts.maxChannel,
      channelNum: (opts && opts.channelNum) != null ? opts.channelNum : 0,
      channel: (opts && opts.channel) || '',
      label: (opts && opts.label) || '',
      group: (opts && opts.group) || '',
      closed: (opts && opts.closed) != null ? opts.closed : 1000,
      open: (opts && opts.open) != null ? opts.open : 2000,
      speed: (opts && opts.speed) != null ? opts.speed : 500
    };
    return '<form class="sv-add-card" onsubmit="submitAddManual(event)">'
      + '<div class="sv-add-hd"><span>Add non-CAPI / Maestro servo</span>'
      + '<button type="button" class="btn" onclick="toggleAddForm(false)">Cancel</button></div>'
      + hint
      + manualFieldsHtml(defaults, 'onAddKindChange')
      + '<div class="sv-edit-acts"><span></span><div class="sv-edit-right">'
      + '<button type="button" class="btn" onclick="toggleAddForm(false)">Cancel</button>'
      + '<button type="submit" class="btn primary">Add Servo</button>'
      + '</div></div></form>';
  }

  function editDrawerHtml(s) {
    var safeId = esc(s.id);
    if (s.source === 'capi') {
      var roLabel = isReadonly(s, 'LABEL');
      var roGroup = isReadonly(s, 'GROUP');
      var roClosed = isReadonly(s, 'CLOSED');
      var roOpen = isReadonly(s, 'OPEN');
      var roSpeed = isReadonly(s, 'SPEED');
      var roAccel = isReadonly(s, 'ACCEL');
      var dis = !s.boardReporting;
      var hasOv = !!(s.labelOverride || s.groupOverride);
      var lblTag = (roLabel || s.labelOverride) ? ' (saved on Amidala)' : '';
      var grpTag = (roGroup || s.groupOverride) ? ' (saved on Amidala)' : '';
      return '<form class="sv-edit" onsubmit="applyCapiEdit(event,\'' + safeId + '\')">'
        + '<div class="sv-edit-grid">'
        + '<label class="sv-wide"><span>Label' + lblTag + '</span>'
        + '<input name="label" maxlength="24" value="' + esc(s.label) + '"></label>'
        + '<label class="sv-wide"><span>Group' + grpTag + '</span>'
        + '<input name="group" maxlength="28" list="sv-groups-list" value="' + esc(s.group) + '"></label>'
        + '<label class="' + (roClosed ? 'ro' : '') + '"><span>Closed (µs)' + (roClosed ? ' (read-only)' : '') + '</span>'
        + '<input name="closed" type="number" min="0" max="65535" value="' + esc(s.closed) + '"' + (roClosed || dis ? ' disabled' : '') + '></label>'
        + '<label class="' + (roOpen ? 'ro' : '') + '"><span>Open (µs)' + (roOpen ? ' (read-only)' : '') + '</span>'
        + '<input name="open" type="number" min="0" max="65535" value="' + esc(s.open) + '"' + (roOpen || dis ? ' disabled' : '') + '></label>'
        + '<label class="' + (roSpeed ? 'ro' : '') + '"><span>Speed (ms)' + (roSpeed ? ' (read-only)' : '') + '</span>'
        + '<input name="speed" type="number" min="0" max="65535" value="' + esc(s.speed) + '"' + (roSpeed || dis ? ' disabled' : '') + '></label>'
        + '<label class="' + (roAccel ? 'ro' : '') + '"><span>Accel' + (roAccel ? ' (read-only)' : ' (0–255)') + '</span>'
        + '<input name="accel" type="number" min="0" max="255" placeholder="default" value="' + (s.accel == null ? '' : esc(s.accel)) + '"' + (roAccel || dis ? ' disabled' : '') + '></label>'
        + '</div>'
        + '<div class="sv-edit-acts"><div class="sv-edit-left">'
        + '<button type="button" class="btn" onclick="resetSingleServo(\'' + esc(s.board) + '\',' + s.index + ')"' + (dis ? ' disabled' : '') + '>Reset servo</button>'
        + (hasOv ? ' <button type="button" class="btn" onclick="clearOverride(\'' + esc(s.board) + '\',' + s.index + ')">Clear override</button>' : '')
        + '</div><div class="sv-edit-right">'
        + '<button type="button" class="btn" onclick="toggleEdit(\'' + safeId + '\')">Cancel</button>'
        + '<button type="submit" class="btn primary">Apply</button>'
        + '</div></div></form>';
    }

    if (s.source === 'manual') {
      return '<form class="sv-edit" onsubmit="applyManualEdit(event,' + s.manualId + ')">'
        + manualFieldsHtml(s, 'onEditManualKindChange')
        + '<div class="sv-edit-acts"><div class="sv-edit-left">'
        + '<button type="button" class="btn danger" onclick="deleteManual(' + s.manualId + ',\'' + esc(s.label) + '\')">Delete</button>'
        + '</div><div class="sv-edit-right">'
        + '<button type="button" class="btn" onclick="toggleEdit(\'' + safeId + '\')">Cancel</button>'
        + '<button type="submit" class="btn primary">Save</button>'
        + '</div></div></form>';
    }

    var hasAmOv = !!(s.labelOverride || s.groupOverride);
    return '<form class="sv-edit" onsubmit="applyAmidalaEdit(event,' + s.index + ')">'
      + '<div class="sv-edit-grid sv-amidala-grid">'
      + '<label class="sv-wide"><span>Label</span><input name="label" maxlength="24" value="' + esc(s.label) + '"></label>'
      + '<label class="sv-wide"><span>Group</span><input name="group" maxlength="28" list="sv-groups-list" placeholder="Amidala/Outputs" value="' + esc(s.group) + '"></label>'
      + '<label><span>Min (°)</span><input name="min" type="number" min="0" max="180" value="' + esc(s.min) + '"></label>'
      + '<label><span>Max (°)</span><input name="max" type="number" min="0" max="180" value="' + esc(s.max) + '"></label>'
      + '<label><span>Neutral (°)</span><input name="n" type="number" min="0" max="180" value="' + esc(s.n) + '"></label>'
      + '<label><span>Deadzone</span><input name="d" type="number" min="0" max="180" value="' + esc(s.d) + '"></label>'
      + '<label><span>Trim</span><input name="t" type="number" min="-180" max="180" value="' + esc(s.t) + '"></label>'
      + '<label><span>Speed</span><input name="sp" type="number" min="1" max="100" value="' + esc(s.sp) + '"></label>'
      + '<label class="sv-chk"><input name="r" type="checkbox"' + (s.r ? ' checked' : '') + '><span>Reversed</span></label>'
      + '</div>'
      + '<div class="sv-edit-acts"><div class="sv-edit-left">'
      + (hasAmOv ? '<button type="button" class="btn" onclick="clearOverride(\'AMIDALA\',' + s.index + ')">Reset label/group</button>' : '')
      + '</div><div class="sv-edit-right">'
      + '<button type="button" class="btn" onclick="toggleEdit(\'' + safeId + '\')">Cancel</button>'
      + '<button type="submit" class="btn primary">Save</button>'
      + '</div></div></form>';
  }

  function servoRowHtml(s, opts) {
    var locked = isLocked(s);
    var stopped = !!(opts && opts.stopped);
    var disMove = locked || stopped || !s.boardReporting;
    var pctMap = (opts && opts.pctById) || {};
    var pct = pctMap[s.id] != null ? pctMap[s.id] : 0;
    var editing = opts && opts.editingId === s.id;
    var safeId = esc(s.id);

    var badges = [];
    if (s.panel) badges.push('<span class="badge">Panel</span>');
    if (s.managed) badges.push('<span class="badge warn">Managed</span>');
    if (s.owner) badges.push('<span class="badge warn">' + esc(s.owner) + '</span>');
    if (s.source === 'capi' && !s.boardReporting) badges.push('<span class="badge danger">Offline</span>');
    if (s.source === 'capi' && (s.labelOverride || s.groupOverride)) badges.push('<span class="badge">Saved on Amidala</span>');
    if (s.source === 'manual') {
      badges.push('<span class="badge">' + kindBadge(s.kind) + '</span>');
    }

    var rangeText = s.source === 'amidala'
      ? s.min + '° – ' + s.max + '° · spd ' + s.sp + (s.r ? ' · rev' : '')
      : s.source === 'manual'
        ? s.closed + ' – ' + s.open + ' µs · ' + (s.speed ? s.speed + ' ms' : 'max spd')
        : s.closed + ' – ' + s.open + ' µs · ' + s.speed + ' ms';

    var devTag = '';
    if (s.source === 'manual' && s.device != null) {
      devTag = s.kind === 'wcb_maestro' ? (' #M' + s.device) : (' dev ' + s.device);
    }

    var moveHtml;
    if (locked) {
      moveHtml = '<span class="sv-locked">' + (s.owner ? 'Reserved by ' + esc(s.owner.toLowerCase()) : 'Managed by board') + '</span>';
    } else if (s.source === 'manual' && !s.boardReporting) {
      moveHtml = '<span class="sv-locked">' + (s.linkNote || 'No live link') + '</span>';
    } else {
      moveHtml = '<button type="button" class="btn sv-mv" onclick="moveServo(\'' + safeId + '\',0,false)"' + (disMove ? ' disabled' : '') + '>Close</button>'
        + '<div class="sv-slider"><input id="rng-' + safeId + '" type="range" min="0" max="100" value="' + esc(pct) + '"'
        + (disMove ? ' disabled' : '')
        + ' oninput="sliderPreview(\'' + safeId + '\',this.value)" onchange="sliderCommit(\'' + safeId + '\',this.value)">'
        + '<span id="pct-' + safeId + '" class="sv-pct">' + esc(pct) + '%</span></div>'
        + '<button type="button" class="btn sv-mv" onclick="moveServo(\'' + safeId + '\',100,false)"' + (disMove ? ' disabled' : '') + '>Open</button>';
    }

    return '<div class="sv-row' + (locked ? ' locked' : '') + '">'
      + '<div class="sv-main">'
      + '<div class="sv-id"><div class="sv-title-line"><span class="sv-name">' + esc(s.label) + '</span>' + badges.join('') + '</div>'
      + '<div class="sv-meta"><span class="sv-ch">' + esc(s.board + devTag) + ' · ' + esc(s.channel) + '</span>'
      + ' · <span class="sv-range">' + esc(rangeText) + '</span></div></div>'
      + '<div class="sv-ctrl">' + moveHtml
      + '<button type="button" class="btn sv-ed-btn' + (editing ? ' on' : '') + '" onclick="toggleEdit(\'' + safeId + '\')">'
      + (editing ? 'Close' : 'Edit') + '</button></div>'
      + '</div>'
      + (editing ? editDrawerHtml(s) : '')
      + '</div>';
  }

  function groupsHtml(groups, opts) {
    if (!groups.length) {
      return '<div class="empty">No servos match that filter.</div>';
    }
    var collapsed = (opts && opts.collapsedAreas) || {};
    return groups.map(function (g) {
      var openAttr = collapsed[g.area] ? '' : ' open';
      var subsHtml = g.subgroups.map(function (sub) {
        return '<div class="sv-sub"><div class="sv-sub-hd"><span>' + esc(sub.name) + '</span><span>' + sub.items.length + '</span></div>'
          + sub.items.map(function (s) { return servoRowHtml(s, opts); }).join('')
          + '</div>';
      }).join('');
      return '<details class="sv-area" data-area="' + esc(g.area) + '"' + openAttr
        + ' ontoggle="onAreaToggle(this)">'
        + '<summary class="sv-area-hd"><span class="sv-area-name">' + esc(g.area) + '</span>'
        + '<span class="sv-area-cnt">' + g.count + (g.count === 1 ? ' servo' : ' servos') + '</span></summary>'
        + '<div class="sv-area-body">' + subsHtml + '</div></details>';
    }).join('');
  }

  // ---- Named Servo Groups ----

  var MAX_NAMED_GROUPS = 32;
  var MAX_GROUP_MEMBERS = 24;
  var MAX_GROUP_NAME_LEN = 28;

  function itemToMember(s) {
    if (!s) return null;
    if (s.source === 'capi') return {kind: 'capi', board: s.board, id: s.index, invert: false};
    if (s.source === 'amidala') return {kind: 'amidala', board: '', id: s.index, invert: false};
    if (s.source === 'manual' && isMaestroKind(s.kind)) {
      return {kind: 'manual', board: '', id: s.manualId, invert: false};
    }
    return null;
  }

  function memberKey(m) {
    if (!m) return '';
    return m.kind + ':' + (m.kind === 'capi' ? (m.board || '') : '') + ':' + m.id;
  }

  function memberToken(m) {
    var inv = m.invert ? '~' : '';
    if (m.kind === 'capi') return inv + 'c:' + m.board + ':' + m.id;
    if (m.kind === 'amidala') return inv + 'a:' + m.id;
    return inv + 'm:' + m.id;
  }

  function serializeMembers(members) {
    return (members || []).map(memberToken).join(',');
  }

  function isValidGroupName(s) {
    var raw = String(s == null ? '' : s).trim();
    if (!raw || raw.length > MAX_GROUP_NAME_LEN) return false;
    for (var i = 0; i < raw.length; i++) {
      var code = raw.charCodeAt(i);
      var ch = raw.charAt(i);
      if (code < 0x20 || code > 0x7e || ch === '|' || ch === ',' || ch === '"' || ch === '\\') return false;
    }
    return true;
  }

  function resolveMemberLabel(m, items) {
    var key = memberKey(m);
    for (var i = 0; i < (items || []).length; i++) {
      var im = itemToMember(items[i]);
      if (im && memberKey(im) === key) return items[i].label || items[i].channel || key;
    }
    if (m.kind === 'capi') return m.board + ' #' + m.id;
    if (m.kind === 'amidala') return 'Amidala #' + (Number(m.id) + 1);
    return 'Manual #' + m.id;
  }

  function capiTagSuggestions(items, groups) {
    var existing = Object.create(null);
    (groups || []).forEach(function (g) {
      if (g && g.name) existing[g.name.toLowerCase()] = true;
    });
    var byTag = Object.create(null);
    (items || []).forEach(function (s) {
      if (!s || isLocked(s) || !s.group) return;
      var m = itemToMember(s);
      if (!m) return;
      if (!byTag[s.group]) byTag[s.group] = [];
      byTag[s.group].push(m);
    });
    var out = [];
    Object.keys(byTag).sort(natCmp).forEach(function (tag) {
      var members = byTag[tag];
      if (members.length < 2) return;
      var slash = tag.lastIndexOf('/');
      var leaf = (slash >= 0 ? tag.slice(slash + 1) : tag).trim();
      var suggested = leaf.slice(0, MAX_GROUP_NAME_LEN);
      if (!suggested || existing[suggested.toLowerCase()] || existing[tag.toLowerCase()]) return;
      out.push({tag: tag, suggestedName: suggested, members: members.slice(0, MAX_GROUP_MEMBERS)});
    });
    return out;
  }

  function groupEditorHtml(draft, items, suggestions) {
    var isNew = draft.origName === '';
    var members = draft.members || [];
    var chosen = Object.create(null);
    members.forEach(function (m) { chosen[memberKey(m)] = true; });

    var ordHtml = !members.length
      ? '<div class="sv-muted" style="font-size:.72rem;padding:.3rem 0">Pick servos below or add from a tag.</div>'
      : members.map(function (m, idx) {
          var lbl = resolveMemberLabel(m, items);
          return '<div class="sv-ng-mem">'
            + '<span class="sv-ng-mem-idx">' + (idx + 1) + '</span>'
            + '<span class="sv-ng-mem-lbl">' + esc(lbl) + (m.invert ? ' <span class="badge warn">inv</span>' : '') + '</span>'
            + '<div class="sv-ng-mem-acts">'
            + '<label class="sv-ng-inv"><input type="checkbox"' + (m.invert ? ' checked' : '') + ' onchange="toggleGroupMemberInvert(' + idx + ',this.checked)"> Invert</label>'
            + '<button type="button" class="btn sv-mv" onclick="moveGroupMember(' + idx + ',-1)"' + (idx === 0 ? ' disabled' : '') + ' title="Move earlier in wave">\u2191</button>'
            + '<button type="button" class="btn sv-mv" onclick="moveGroupMember(' + idx + ',1)"' + (idx + 1 === members.length ? ' disabled' : '') + ' title="Move later in wave">\u2193</button>'
            + '<button type="button" class="btn sv-mv" onclick="removeGroupMember(' + idx + ')" title="Remove">\u00d7</button>'
            + '</div></div>';
        }).join('');

    var pickGroups = groupItems((items || []).filter(function (s) { return !isLocked(s) && !!itemToMember(s); }));
    var pickHtml = pickGroups.map(function (ag) {
      var rows = ag.subgroups.map(function (sub) {
        return '<div class="sv-ng-pick-sub">' + esc(ag.area + ' / ' + sub.name) + '</div>'
          + '<div class="sv-ng-pick-grid">'
          + sub.items.map(function (s) {
              var m = itemToMember(s);
              var key = memberKey(m);
              var chk = !!chosen[key];
              return '<label class="sv-ng-pick' + (chk ? ' on' : '') + '">'
                + '<input type="checkbox"' + (chk ? ' checked' : '')
                + ' onchange="toggleGroupMember(\'' + esc(key) + '\',this.checked)"> '
                + '<span>' + esc(s.label) + ' <small class="sv-muted">(' + esc(s.board + ' ' + s.channel) + ')</small></span></label>';
            }).join('')
          + '</div>';
      }).join('');
      return rows;
    }).join('');

    var tagOpts = '<option value="">+ Add from tag\u2026</option>';
    var allTags = Object.create(null);
    (items || []).forEach(function (s) {
      if (!s || isLocked(s) || !s.group || !itemToMember(s)) return;
      allTags[s.group] = (allTags[s.group] || 0) + 1;
    });
    Object.keys(allTags).sort(natCmp).forEach(function (t) {
      tagOpts += '<option value="' + esc(t) + '">' + esc(t) + ' (' + allTags[t] + ')</option>';
    });
    void suggestions;

    return '<form class="sv-ng-editor" onsubmit="submitNamedGroup(event)">'
      + '<div class="sv-edit-grid">'
      + '<label class="sv-wide"><span>Group Name</span><input name="gname" maxlength="' + MAX_GROUP_NAME_LEN + '" required placeholder="e.g. Pie Panels" value="' + esc(draft.name || '') + '" oninput="setGroupDraftName(this.value)"></label>'
      + '<label class="sv-wide"><span>Quick-add members by tag</span><select onchange="addTagToGroupDraft(this)">' + tagOpts + '</select></label>'
      + '</div>'
      + '<div class="sv-ng-sec-lbl">Members (' + members.length + '/' + MAX_GROUP_MEMBERS + ' — order used for wave stagger)</div>'
      + '<div class="sv-ng-mem-list">' + ordHtml + '</div>'
      + '<details class="sv-ng-picker"' + (isNew && !members.length ? ' open' : '') + '>'
      + '<summary>Pick individual servos</summary>'
      + '<div class="sv-ng-pick-wrap">' + (pickHtml || '<div class="sv-muted">No unlocked servos available.</div>') + '</div>'
      + '</details>'
      + '<div class="sv-edit-acts"><div class="sv-edit-left">'
      + (!isNew ? '<button type="button" class="btn danger" onclick="deleteNamedGroup(\'' + esc(draft.origName) + '\')">Delete Group</button>' : '')
      + '</div><div class="sv-edit-right">'
      + '<button type="button" class="btn" onclick="cancelGroupEdit()">Cancel</button>'
      + '<button type="submit" class="btn primary">Save Group</button>'
      + '</div></div></form>';
  }

  function namedGroupsHtml(groups, items, opts) {
    var list = Array.isArray(groups) ? groups : [];
    var stopped = !!(opts && opts.stopped);
    var editingKey = opts && opts.editingGroupKey;
    var draft = opts && opts.groupDraft;
    var pctMap = (opts && opts.groupPctByName) || {};
    var suggestions = capiTagSuggestions(items, list);

    var quickHtml = '';
    if (suggestions.length) {
      quickHtml = '<select class="sv-ng-quick" onchange="quickCreateGroup(this)" title="Create a named group from a servo tag">'
        + '<option value="">Quick-create from tag\u2026</option>'
        + suggestions.map(function (sg) {
            return '<option value="' + esc(sg.tag) + '">' + esc(sg.suggestedName) + ' (' + sg.members.length + ' from ' + esc(sg.tag) + ')</option>';
          }).join('')
        + '</select>';
    }

    var bodyHtml = '';
    if (editingKey === '__new__' && draft) {
      bodyHtml += groupEditorHtml(draft, items, suggestions);
    }

    if (!list.length && editingKey !== '__new__') {
      bodyHtml += '<div class="sv-ng-empty">No named groups yet. Group panels or arms (e.g. <b>Pie Panels</b>, <b>Utility Arms</b>) to move them together in Sequences with 0 ms skew.</div>';
    } else {
      bodyHtml += list.map(function (g) {
        var editing = editingKey === g.name && draft;
        var pct = pctMap[g.name] != null ? pctMap[g.name] : 0;
        var safeName = esc(g.name);
        var summary = (g.members || []).map(function (m) {
          return (m.invert ? '~' : '') + resolveMemberLabel(m, items);
        }).join(', ');
        return '<div class="sv-ng-row">'
          + '<div class="sv-main">'
          + '<div class="sv-id"><div class="sv-title-line"><span class="sv-name">' + safeName + '</span>'
          + '<span class="badge">' + (g.members || []).length + ((g.members || []).length === 1 ? ' servo' : ' servos') + '</span></div>'
          + '<div class="sv-meta sv-ng-summary" title="' + esc(summary) + '">' + esc(summary || 'Empty') + '</div></div>'
          + '<div class="sv-ctrl">'
          + '<button type="button" class="btn sv-mv" onclick="moveGroup(\'' + safeName + '\',0)"' + (stopped ? ' disabled' : '') + '>Close</button>'
          + '<div class="sv-slider"><input id="grng-' + safeName + '" type="range" min="0" max="100" value="' + esc(pct) + '"'
          + (stopped ? ' disabled' : '')
          + ' oninput="groupSliderPreview(\'' + safeName + '\',this.value)" onchange="groupSliderCommit(\'' + safeName + '\',this.value)">'
          + '<span id="gpct-' + safeName + '" class="sv-pct">' + esc(pct) + '%</span></div>'
          + '<button type="button" class="btn sv-mv" onclick="moveGroup(\'' + safeName + '\',100)"' + (stopped ? ' disabled' : '') + '>Open</button>'
          + '<button type="button" class="btn sv-ed-btn' + (editing ? ' on' : '') + '" onclick="editNamedGroup(\'' + safeName + '\')">'
          + (editing ? 'Close' : 'Edit') + '</button>'
          + '</div></div>'
          + (editing ? groupEditorHtml(draft, items, suggestions) : '')
          + '</div>';
      }).join('');
    }

    return '<section class="sv-ng-sec">'
      + '<div class="sv-ng-hd">'
      + '<div class="sv-ng-title"><span>Named Servo Groups</span><span class="sv-area-cnt">' + list.length + '/' + MAX_NAMED_GROUPS + '</span></div>'
      + '<div class="sv-ng-acts">' + quickHtml
      + '<button type="button" class="btn primary" onclick="openNewGroup()"' + (list.length >= MAX_NAMED_GROUPS ? ' disabled' : '') + '>+ New Group</button>'
      + '</div></div>'
      + bodyHtml
      + '</section>';
  }

  return {
    esc: esc,
    natCmp: natCmp,
    splitGroup: splitGroup,
    linkLabel: linkLabel,
    canMoveManual: canMoveManual,
    maestroMaxChannel: maestroMaxChannel,
    manualLinkNote: manualLinkNote,
    findBridge: findBridge,
    isMaestroKind: isMaestroKind,
    groupSuggestions: groupSuggestions,
    normalize: normalize,
    areas: areas,
    filterItems: filterItems,
    groupItems: groupItems,
    boardStripHtml: boardStripHtml,
    areaTabsHtml: areaTabsHtml,
    addFormHtml: addFormHtml,
    groupsHtml: groupsHtml,
    MAX_NAMED_GROUPS: MAX_NAMED_GROUPS,
    MAX_GROUP_MEMBERS: MAX_GROUP_MEMBERS,
    MAX_GROUP_NAME_LEN: MAX_GROUP_NAME_LEN,
    itemToMember: itemToMember,
    memberKey: memberKey,
    memberToken: memberToken,
    serializeMembers: serializeMembers,
    isValidGroupName: isValidGroupName,
    resolveMemberLabel: resolveMemberLabel,
    capiTagSuggestions: capiTagSuggestions,
    namedGroupsHtml: namedGroupsHtml
  };
})();
