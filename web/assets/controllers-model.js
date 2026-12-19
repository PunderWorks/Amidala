// controllers-model.js -- pure state, catalog, and summary helpers for the
// redesigned Controllers page (#356).
//
// Zero DOM dependencies so scripts/test_controllers_model.mjs runs every rule
// directly under Node. Shares action codecs with SoundAction, CapiAction, and
// SequenceAction.
var ControllersModel = (function () {
  'use strict';

  var CONTROLLER_TYPE_XBEE      = 0;
  var CONTROLLER_TYPE_SNIPS     = 1;
  var CONTROLLER_TYPE_BLUETOOTH = 2;
  var CONTROLLER_TYPE_RC        = 3;

  var SNIPS_RIGHT_BUTTONS = [1, 2, 3, 4, 5, 6, 7, 8, 21, 22, 23, 24];
  var SNIPS_LEFT_BUTTONS  = [9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20];
  var BT_BUTTONS          = [10, 11, 12, 13, 1, 2, 3, 4, 5];

  var BT_BTN_NAMES = {
    1: 'A / Cross', 2: 'B / Circle', 3: 'X / Square', 4: 'Y / Triangle',
    5: 'Left Stick Click (L3)',
    10: 'Left Bumper', 11: 'Left Trigger', 12: 'Right Bumper', 13: 'Right Trigger'
  };

  var BT_TRIGGER_KEYS     = {11: 'btl2pct', 13: 'btr2pct'};
  var BT_TRIGGER_ALT_KEYS = {11: 'btl2altpct', 13: 'btr2altpct'};
  var LAYER_NAMES         = {p: 'press', l: 'long', a: 'alt', d: 'double'};
  var DRIVE_MODE_DEFAULTS = ['Crowd,35,60,30', 'Normal,100,1,1', 'Smooth,100,30,15'];

  var BIND_SOURCES = ['Trigger', 'Tilt (pitch)', 'Tilt (roll)', 'Rotation X', 'Rotation Y', 'Rotation Z (turn)'];
  var BIND_TARGETS = ['— None —', 'Drive accelerator', 'Dome speed', 'Dome position', 'Servo', 'Button', 'Send percent', 'Dome flick', 'Servo group', 'CAPI servo'];
  var BIND_TARGET_DOMEPOS     = 3;
  var BIND_TARGET_SERVO       = 4;
  var BIND_TARGET_BUTTON      = 5;
  var BIND_TARGET_PERCENT     = 6;
  var BIND_TARGET_FLICK       = 7;
  var BIND_TARGET_SERVO_GROUP = 8;
  var BIND_TARGET_CAPI_SERVO  = 9;
  var TYPE_SERVO_TOGGLE       = 21;
  var TYPE_SEQ_TOGGLE         = 22;
  var TYPE_AXIS_CMD           = 23;
  var TYPE_LIGHT_CMD          = 24;
  var BIND_SOURCE_RATE_Z      = 5;
  var BIND_UNITS = ['%', '°', '°', '°/s', '°/s', '°/s'];

  var SNIPS_ITEMS = {
    right: [
      { id: 7,  ctl: 'bumper',     name: 'Bumper',      pos: 'Top front edge' },
      { id: 'trigger', kind: 'snips-trigger', side: 0, ctl: 'trigger-under', name: 'Trigger (under)', pos: 'Underside analog finger trigger' },
      { id: 1,  ctl: 'macro1',     name: 'Macro 1',     pos: 'Face top-left' },
      { id: 2,  ctl: 'macro2',     name: 'Macro 2',     pos: 'Face top-center' },
      { id: 3,  ctl: 'macro3',     name: 'Macro 3',     pos: 'Face top-right' },
      { id: 4,  ctl: 'macro4',     name: 'Macro 4',     pos: 'Face bottom-left' },
      { id: 5,  ctl: 'macro5',     name: 'Macro 5',     pos: 'Face bottom-center' },
      { id: 6,  ctl: 'macro6',     name: 'Macro 6',     pos: 'Face bottom-right' },
      { id: 8,  ctl: 'stick',      name: 'Stick Click', pos: 'Press center thumbstick' },
      { id: 21, ctl: 'left-up',    name: 'Left Up',     pos: 'Upper-left edge rocker' },
      { id: 22, ctl: 'left-down',  name: 'Left Down',   pos: 'Lower-left edge rocker' },
      { id: 23, ctl: 'right-up',   name: 'Right Up',    pos: 'Upper-right edge rocker' },
      { id: 24, ctl: 'right-down', name: 'Right Down',  pos: 'Lower-right edge rocker' }
    ],
    left: [
      { id: 15, ctl: 'bumper',     name: 'Bumper',      pos: 'Top front edge' },
      { id: 'trigger', kind: 'snips-trigger', side: 1, ctl: 'trigger-under', name: 'Trigger (under)', pos: 'Underside analog finger trigger' },
      { id: 9,  ctl: 'macro1',     name: 'Macro 1',     pos: 'Face top-left' },
      { id: 10, ctl: 'macro2',     name: 'Macro 2',     pos: 'Face top-center' },
      { id: 11, ctl: 'macro3',     name: 'Macro 3',     pos: 'Face top-right' },
      { id: 12, ctl: 'macro4',     name: 'Macro 4',     pos: 'Face bottom-left' },
      { id: 13, ctl: 'macro5',     name: 'Macro 5',     pos: 'Face bottom-center' },
      { id: 14, ctl: 'macro6',     name: 'Macro 6',     pos: 'Face bottom-right' },
      { id: 17, ctl: 'left-up',    name: 'Left Up',     pos: 'Upper-left edge rocker' },
      { id: 18, ctl: 'left-down',  name: 'Left Down',   pos: 'Lower-left edge rocker' },
      { id: 19, ctl: 'right-up',   name: 'Right Up',    pos: 'Upper-right edge rocker' },
      { id: 20, ctl: 'right-down', name: 'Right Down',  pos: 'Lower-right edge rocker' },
      { id: 'reserved-snips-l3', kind: 'reserved', ctl: 'stick', name: 'Stick Click', pos: 'Reserved for Gesture Drawing' }
    ]
  };

  var XBEE_ITEMS = {
    right: [
      { id: 1, ctl: 'trigger-right', name: 'Trigger Right', pos: 'Top-right shoulder trigger' },
      { id: 2, ctl: 'trigger-left',  name: 'Trigger Left',  pos: 'Top-left shoulder trigger' },
      { id: 3, ctl: 'top',           name: 'Top',           pos: 'Upper face button' },
      { id: 4, ctl: 'bottom',        name: 'Bottom',        pos: 'Lower face button' },
      { id: 5, ctl: 'stick',         name: 'Stick Press',   pos: 'Press center thumbstick' }
    ],
    left: [
      { id: 6, ctl: 'trigger-right', name: 'Trigger Right', pos: 'Top-right shoulder trigger' },
      { id: 7, ctl: 'trigger-left',  name: 'Trigger Left',  pos: 'Top-left shoulder trigger' },
      { id: 8, ctl: 'top',           name: 'Top',           pos: 'Upper face button' },
      { id: 9, ctl: 'bottom',        name: 'Bottom',        pos: 'Lower face button' },
      { id: 'reserved-xbee-l3', kind: 'reserved', ctl: 'stick', name: 'Stick Press', pos: 'Reserved for Gesture Drawing' }
    ]
  };

  var GAMEPAD_ITEMS = [
    { id: 10, ctl: 'lb', name: 'Left Bumper',           pos: 'Left top shoulder bumper (LB / L1)' },
    { id: 11, ctl: 'lt', name: 'Left Trigger',          pos: 'Left analog shoulder trigger (LT / L2)', kind: 'bt-trigger' },
    { id: 12, ctl: 'rb', name: 'Right Bumper',          pos: 'Right top shoulder bumper (RB / R1)' },
    { id: 13, ctl: 'rt', name: 'Right Trigger',         pos: 'Right analog shoulder trigger (RT / R2)', kind: 'bt-trigger' },
    { id: 1,  ctl: 'a',  name: 'A / Cross',             pos: 'Bottom face button' },
    { id: 2,  ctl: 'b',  name: 'B / Circle',            pos: 'Right face button' },
    { id: 3,  ctl: 'x',  name: 'X / Square',            pos: 'Left face button' },
    { id: 4,  ctl: 'y',  name: 'Y / Triangle',          pos: 'Top face button' },
    { id: 5,  ctl: 'l3', name: 'Left Stick Click (L3)', pos: 'Press left thumbstick' },
    { id: 'reserved-r3', kind: 'reserved', ctl: 'r3', name: 'Right Stick Click (R3)', pos: 'Reserved for Gesture Drawing' }
  ];

  var RC_AUX_COUNT = 6;
  var RC_MODES     = ['Off', 'Momentary', '2-Position', '3-Position'];
  var RC_SWITCHES  = [
    ['0', 'None (Aux channel only)'],
    ['1', 'SA (Top-left 3-pos)'], ['2', 'SB (Top-left 3-pos)'],
    ['3', 'SC (Top-right 3-pos)'], ['4', 'SD (Top-right 2-pos)'],
    ['5', 'SE (Shoulder 3-pos)'], ['6', 'SF (Shoulder 2-pos)'],
    ['7', 'SG (Shoulder 3-pos)'], ['8', 'SH (Shoulder momentary)']
  ];
  var RC_SW_CTLS   = ['', 'sa', 'sb', 'sc', 'sd', 'se', 'sf', 'sg', 'sh'];
  var RC_SW_NAMES  = ['', 'SA', 'SB', 'SC', 'SD', 'SE', 'SF', 'SG', 'SH'];

  var RC_FIXED_ITEMS = [
    { id: 'rc-rstick', kind: 'rc-info', ctl: 'right-stick', name: 'Right Gimbal (Ch 1–2)', pos: 'Drive Steering & Throttle',
      note: 'Mapped automatically to Foot Drive when Controller Type is RC (PPM).' },
    { id: 'rc-lstick', kind: 'rc-info', ctl: 'left-stick',  name: 'Left Gimbal (Ch 3–4)',  pos: 'Dome Rotation & Pitch',
      note: 'Mapped automatically to Dome Control when Controller Type is RC (PPM).' },
    { id: 'rc-s1',     kind: 'rc-info', ctl: 's1',          name: 'Left Pot S1 (Ch 5)',     pos: 'Foot Drive Throttle Trim',
      note: 'Decoded on PPM channel 5. Calibrate channels on the RC Radio page.' },
    { id: 'rc-s2',     kind: 'rc-info', ctl: 's2',          name: 'Right Pot S2 (Ch 6)',    pos: 'Dome Speed Scale',
      note: 'Decoded on PPM channel 6. Calibrate channels on the RC Radio page.' }
  ];

  function rcBtnNum(slotIdx, pos) {
    return 1 + slotIdx * 3 + pos;
  }

  function rcAuxCfg(cfg, slotIdx) {
    var list = (cfg && cfg.rc_aux) || [];
    return list[slotIdx] || { m: 0, sw: 0, inv: 0, t1: 0, t2: 0 };
  }

  function rcAuxCsv(a) {
    return [Number(a.m || 0), Number(a.sw || 0), a.inv ? 1 : 0, Number(a.t1 || 0), Number(a.t2 || 0)].join(',');
  }

  function buildRcItems(cfg) {
    var items = RC_FIXED_ITEMS.slice();
    var chCount = Math.max(6, Math.min(12, Number((cfg && cfg.rcchn) || 6)));
    var auxCount = Math.min(RC_AUX_COUNT, Math.max(0, chCount - 6));
    if (auxCount === 0) {
      items.push({
        id: 'rc-expand', kind: 'rc-expand', ctl: '',
        name: 'Aux Switch Channels (Ch 7–12)', pos: 'Channel Count is currently 6',
        note: 'Set Channel Count to 7–12 above (or on RC Radio) to unlock aux channels for momentary, 2-position, and 3-position switches.'
      });
      return items;
    }
    for (var i = 0; i < auxCount; i++) {
      var a = rcAuxCfg(cfg, i);
      var swIdx = Number(a.sw || 0);
      var swName = RC_SW_NAMES[swIdx] || '';
      items.push({
        id: 'rc-aux-' + i,
        kind: 'rc-aux',
        slot: i,
        ch: 7 + i,
        ctl: RC_SW_CTLS[swIdx] || '',
        name: (swName ? swName + ' — ' : '') + 'Aux Ch ' + (7 + i),
        pos: 'PPM Channel ' + (7 + i) + (swName ? ' (Switch ' + swName + ')' : '')
      });
    }
    return items;
  }

  function resolveDeps(deps) {
    deps = deps || {};
    return {
      SoundAction:    deps.SoundAction    || (typeof SoundAction    !== 'undefined' ? SoundAction    : null),
      CapiAction:     deps.CapiAction     || (typeof CapiAction     !== 'undefined' ? CapiAction     : null),
      SequenceAction: deps.SequenceAction || (typeof SequenceAction !== 'undefined' ? SequenceAction : null)
    };
  }

  function driveMode(cfg, n) {
    var val = (cfg && cfg['drivemode' + n]) || DRIVE_MODE_DEFAULTS[n - 1] || '';
    var parts = String(val).split(',');
    return { name: parts[0] || '', max: +parts[1], up: +parts[2], down: +parts[3] };
  }

  function btTriggerAnalog(cfg, n, btPctPicked) {
    var key = BT_TRIGGER_KEYS[n];
    return !!(key && ((cfg && cfg[key]) || (btPctPicked && btPctPicked[n])));
  }

  function activeAltButton(cfg, btPctPicked) {
    if (!cfg) return 0;
    var t = Number(cfg.controllertype);
    var isSnips = t === CONTROLLER_TYPE_SNIPS;
    var isBT    = t === CONTROLLER_TYPE_BLUETOOTH;
    if (t === CONTROLLER_TYPE_RC) return 0;
    var all = isSnips ? SNIPS_RIGHT_BUTTONS.concat(SNIPS_LEFT_BUTTONS)
            : isBT    ? BT_BUTTONS.filter(function (i) { return !btTriggerAnalog(cfg, i, btPctPicked); })
            : [1, 2, 3, 4, 5, 6, 7, 8, 9];
    var a = Number(cfg.altbtn || 0);
    return a > 0 && all.indexOf(a) >= 0 ? a : 0;
  }

  function allPhysicalButtons(cfg, btPctPicked) {
    var t = Number((cfg && cfg.controllertype) || 0);
    if (t === CONTROLLER_TYPE_SNIPS) return SNIPS_RIGHT_BUTTONS.concat(SNIPS_LEFT_BUTTONS);
    if (t === CONTROLLER_TYPE_BLUETOOTH) {
      return BT_BUTTONS.filter(function (i) { return !btTriggerAnalog(cfg, i, btPctPicked); });
    }
    if (t === CONTROLLER_TYPE_RC) return [];
    return [1, 2, 3, 4, 5, 6, 7, 8, 9];
  }

  function findSnipsTriggerSlot(bindings, sideIdx) {
    var list = bindings || [];
    for (var i = 0; i < list.length; i++) {
      var b = list[i];
      if (b && b.u && Number(b.s) === sideIdx && Number(b.src) === 0) return i;
    }
    return -1;
  }

  function validPercentPrefix(p) {
    return /^[!#-+\--\[\]-~]{1,15}$/.test(String(p || ''));
  }

  function bindDefaultRange(src) {
    if (src === 0) return [0, 100];
    if (src === 1 || src === 2) return [-45, 45];
    return [-180, 180];
  }

  function bindCsv(b) {
    var csv = [b.s, b.src, b.t, b.a, b.min, b.max, b.inv].join(',');
    if (b.ap) return csv + ',' + (b.p || '') + ',' + b.ap;
    return b.p ? csv + ',' + b.p : csv;
  }

  function itemsForController(cfg, side) {
    var t = Number((cfg && cfg.controllertype) || 0);
    var s = side === 'left' ? 'left' : 'right';
    if (t === CONTROLLER_TYPE_SNIPS) return SNIPS_ITEMS[s];
    if (t === CONTROLLER_TYPE_XBEE)  return XBEE_ITEMS[s];
    if (t === CONTROLLER_TYPE_BLUETOOTH) return GAMEPAD_ITEMS;
    return buildRcItems(cfg);
  }

  function btnNameByNum(cfg, n) {
    var t = Number((cfg && cfg.controllertype) || 0);
    var num = Number(n);
    if (t === CONTROLLER_TYPE_SNIPS) {
      if (num >= 25 && num <= 30) return 'Analog ' + (num - 24);
      var snipsPool = SNIPS_ITEMS.right.concat(SNIPS_ITEMS.left);
      for (var i = 0; i < snipsPool.length; i++) {
        if (snipsPool[i].id === num) {
          var sSide = (SNIPS_RIGHT_BUTTONS.indexOf(num) >= 0) ? 'Right — ' : 'Left — ';
          return sSide + snipsPool[i].name;
        }
      }
    } else if (t === CONTROLLER_TYPE_BLUETOOTH) {
      if (BT_BTN_NAMES[num]) return BT_BTN_NAMES[num];
    } else if (t === CONTROLLER_TYPE_XBEE) {
      var xPool = XBEE_ITEMS.right.concat(XBEE_ITEMS.left);
      for (var j = 0; j < xPool.length; j++) {
        if (xPool[j].id === num) {
          return (num <= 5 ? 'Right — ' : 'Left — ') + xPool[j].name;
        }
      }
    } else if (t === CONTROLLER_TYPE_RC && num >= 1 && num <= RC_AUX_COUNT * 3) {
      var slot = Math.floor((num - 1) / 3);
      var pos  = (num - 1) % 3;
      var a = rcAuxCfg(cfg, slot);
      var m = Number(a.m || 0);
      var swName = RC_SW_NAMES[Number(a.sw || 0)] || '';
      var prefix = swName ? (swName + ' (Ch ' + (7 + slot) + ')') : ('RC Ch ' + (7 + slot));
      if (m === 1) return prefix;
      if (m === 2) return prefix + ' — ' + (pos === 0 ? 'Low' : 'High');
      if (m === 3) return prefix + ' — ' + (pos === 0 ? 'Low' : pos === 1 ? 'Mid' : 'High');
      return prefix + ' — Pos ' + (pos + 1);
    }
    return 'Button ' + num;
  }

  function servoGroupNames(servosData) {
    var groups = (servosData && servosData.groups) || [];
    return groups.filter(function (g) { return g && g.name; }).map(function (g) { return g.name; });
  }

  function capiServoOptions(servosData) {
    var out = [];
    var boards = (servosData && servosData.boards) || [];
    boards.forEach(function (b) {
      if (!b || !b.id) return;
      (b.servos || []).forEach(function (s) {
        if (!s || s.managed) return;
        var idx = s.index !== undefined ? s.index : s.id;
        if (idx === undefined) return;
        var key = b.id + ':' + idx;
        var lbl = (s.label || s.channel || ('Servo ' + idx));
        out.push({ key: key, board: b.id, index: idx, label: b.id + ' — ' + lbl, group: s.group || b.id });
      });
    });
    return out;
  }

  function describeServoTarget(tg, servosData) {
    var s = String(tg || '');
    if (!s || s.charAt(1) !== ':') return { label: 'Servo ' + s, why: 'Invalid servo toggle target.' };
    var kind = s.charAt(0);
    var rest = s.slice(2);
    var loaded = !!(servosData && typeof servosData === 'object');
    if (kind === 'g') {
      var groups = (servosData && servosData.groups) || [];
      var found = null;
      for (var i = 0; i < groups.length; i++) {
        if (groups[i] && String(groups[i].name || '').toLowerCase() === rest.toLowerCase()) {
          found = groups[i];
          break;
        }
      }
      var count = found && found.members ? found.members.length : 0;
      return {
        label: 'Group: ' + (found ? found.name : rest),
        note: found ? (count + (count === 1 ? ' servo' : ' servos')) : 'Servo Group',
        why: loaded && !found ? ('Servo group "' + rest + '" no longer exists.') : ''
      };
    }
    if (kind === 'c') {
      var ci = rest.indexOf(':');
      var bid = ci > 0 ? rest.slice(0, ci) : rest;
      var sIdx = ci > 0 ? Number(rest.slice(ci + 1)) : -1;
      var boards = (servosData && servosData.boards) || [];
      var hit = null;
      for (var bi = 0; bi < boards.length; bi++) {
        if (!boards[bi] || boards[bi].id !== bid) continue;
        var svs = boards[bi].servos || [];
        for (var si = 0; si < svs.length; si++) {
          var sv = svs[si];
          var idx = sv && (sv.index !== undefined ? sv.index : sv.id);
          if (idx === sIdx) { hit = sv; break; }
        }
      }
      var sName = hit ? (hit.label || hit.channel || ('Servo ' + sIdx)) : rest;
      var why = '';
      if (loaded) {
        if (!hit) why = 'CAPI servo ' + rest + ' is not currently available.';
        else if (hit.managed) why = 'CAPI servo ' + rest + ' is managed by its board and cannot be toggled directly.';
      }
      return {
        label: bid + ': ' + sName,
        note: 'CAPI Servo',
        why: why
      };
    }
    if (kind === 'a') {
      var aIdx = Number(rest);
      var aList = (servosData && servosData.amidala) || [];
      var aHit = null;
      for (var ai = 0; ai < aList.length; ai++) {
        if (aList[ai] && Number(aList[ai].index) === aIdx) { aHit = aList[ai]; break; }
      }
      var aWhy = '';
      if (loaded) {
        if (!aHit) aWhy = 'Amidala servo #' + (aIdx + 1) + ' is not configured.';
        else if (aHit.owner) aWhy = 'Amidala servo ' + (aHit.label || ('#' + (aIdx + 1))) + ' is owned by ' + aHit.owner + '.';
      }
      return {
        label: aHit ? (aHit.label || aHit.channel || ('Servo ' + (aIdx + 1))) : ('Amidala Servo ' + (aIdx + 1)),
        note: 'Amidala',
        why: aWhy
      };
    }
    if (kind === 'm') {
      var mId = Number(rest);
      var mList = (servosData && servosData.manual) || [];
      var mHit = null;
      for (var mi = 0; mi < mList.length; mi++) {
        if (mList[mi] && Number(mList[mi].id) === mId) { mHit = mList[mi]; break; }
      }
      var mWhy = '';
      if (loaded && !mHit) mWhy = 'Manual servo #' + mId + ' was not found.';
      else if (loaded && mHit && mHit.kind === 'other') mWhy = 'Manual servo "' + (mHit.label || mId) + '" has no live control link.';
      return {
        label: mHit ? (mHit.label || mHit.channel || ('Manual #' + mId)) : ('Manual Servo #' + mId),
        note: mHit ? mHit.kind : 'Manual',
        why: mWhy
      };
    }
    return { label: 'Servo ' + s, note: 'Servo', why: 'Invalid servo toggle target.' };
  }

  function actToVal(act, deps) {
    var d = resolveDeps(deps);
    if (!act || act.t === 0) return '0';
    if (act.t === 5)  return '5,' + (act.x || 0);
    if (act.t === 7)  return '7,' + (act.x || 0) + ',' + (act.y || 0);
    if (act.t === 8)  return '8';
    if (act.t === 9)  return '9,' + (act.x || 0);
    if (act.t === 10) return '10,' + (act.x || 0) + ',' + (act.y || 0);
    if (act.t === 11) return '11,' + (act.x || 0);
    if (act.t === 12) return '12';
    if (act.t === 13) return '13';
    if (act.t === 14) return '14';
    if (act.t === 15) return '15';
    if (act.t === 16) return '16,' + (act.x || 0);
    if (act.t === 20) return '20';
    if (act.t === TYPE_SERVO_TOGGLE && act.tg) return '21,0,' + act.tg;
    if (act.t === TYPE_SEQ_TOGGLE && act.o && act.cl) return '22,0,' + act.o + '|' + act.cl;
    if (act.t === TYPE_AXIS_CMD && act.ax) return '23,0,' + act.ax;
    if (act.t === TYPE_LIGHT_CMD && act.lt) return '24,0,' + act.lt;
    if (d.SoundAction && act.t === d.SoundAction.TYPE) {
      var src = d.SoundAction.source(act);
      if (src === d.SoundAction.NATIVE) return d.SoundAction.nativeValue(act.r || '');
      return d.SoundAction.hcrValue(src, act.y || 0);
    }
    if (d.CapiAction && d.CapiAction.isCapi(act) && act.b && act.c) {
      return d.CapiAction.value(act.b, act.c);
    }
    if (d.SequenceAction && d.SequenceAction.isSequence(act) && act.n) {
      return d.SequenceAction.value(act.n);
    }
    return '0';
  }

  function groupedUserCommands(cfg) {
    var sstr    = (cfg && cfg.sstr) || [];
    var cats    = (cfg && cfg.sstr_cats) || [];
    var userCnt = (cfg && cfg.sstr_user_cnt !== undefined) ? cfg.sstr_user_cnt : sstr.length;
    var catOf = {};
    cats.forEach(function (c) {
      (c.idx || []).forEach(function (idx) { catOf[idx] = c.name; });
    });
    var groups = {};
    var order  = [];
    for (var i = 0; i < userCnt; i++) {
      var s = sstr[i];
      if (!s) continue;
      var idx = i + 1;
      var cat = catOf[idx] || '';
      if (!groups[cat]) { groups[cat] = []; order.push(cat); }
      groups[cat].push({ idx: idx, id: s.id, name: s.n, cat: cat });
    }
    var seen = {};
    order = order.filter(function (c) { return seen[c] ? false : (seen[c] = true); });
    return { order: order, groups: groups };
  }

  function findSstrById(cfg, id) {
    var sstr = (cfg && cfg.sstr) || [];
    var userCnt = (cfg && cfg.sstr_user_cnt !== undefined) ? cfg.sstr_user_cnt : sstr.length;
    for (var i = 0; i < userCnt; i++) {
      if (sstr[i] && Number(sstr[i].id) === Number(id)) return { entry: sstr[i], idx: i + 1 };
    }
    for (var j = userCnt; j < sstr.length; j++) {
      if (sstr[j] && Number(sstr[j].id) === Number(id)) return { entry: sstr[j], idx: j + 1 };
    }
    return null;
  }

  function describeAxisSpec(spec, axesData) {
    var s = String(spec || '');
    var parts = s.split(':');
    if (parts.length < 3) return { label: 'Axis ' + s, note: 'Axis', why: 'Invalid axis action.' };
    var bid = parts[0], idxRaw = parts[1], op = parts[2];
    var val = parts.length >= 4 ? parts[3] : '';
    var axName = idxRaw === '*' ? 'All Axes' : ('Axis #' + idxRaw);
    var unit = '';
    var why = '';
    var boards = (axesData && axesData.boards) || [];
    var board = null;
    for (var bi = 0; bi < boards.length; bi++) {
      if (boards[bi] && boards[bi].id === bid) { board = boards[bi]; break; }
    }
    if (axesData && boards.length && !board) why = 'Board ' + bid + ' has no AXIS capability or is offline.';
    if (board && idxRaw !== '*') {
      var idx = Number(idxRaw);
      var ax = null;
      (board.axes || []).forEach(function (a) { if (a && a.index === idx) ax = a; });
      if (ax) {
        axName = ax.label || axName;
        unit = ax.unit && ax.unit !== 'unknown' ? (' ' + ax.unit) : '';
        if (ax.managed && op !== 'stop') why = axName + ' is managed by ' + bid + '.';
      } else {
        why = 'Axis #' + idxRaw + ' not found on ' + bid + '.';
      }
    }
    var lbl;
    if (op === 'toggle') lbl = 'Toggle ' + bid + ' ' + axName;
    else if (op === 'move') lbl = 'Move ' + bid + ' ' + axName + ' → ' + val + unit;
    else if (op === 'rel') lbl = 'Step ' + bid + ' ' + axName + ' ' + (Number(val) >= 0 ? '+' : '') + val + unit;
    else if (op === 'vel') lbl = 'Spin ' + bid + ' ' + axName + ' (' + val + '%)';
    else if (op === 'home') lbl = 'Home ' + bid + ' ' + axName;
    else lbl = 'Stop ' + bid + ' ' + axName;
    return { label: lbl, note: 'AXIS v1', why: why };
  }

  function describeLightSpec(spec, lightsData) {
    var s = String(spec || '');
    var parts = s.split(':');
    if (parts.length < 3) return { label: 'Light ' + s, note: 'Light', why: 'Invalid light action.' };
    var bid = parts[0];
    var idxRaw = parts[1];
    var op = parts[2];
    var zName = idxRaw === '*' ? 'All Zones' : ('Zone #' + idxRaw);
    var why = '';
    var board = null;
    var boards = (lightsData && lightsData.boards) || [];
    boards.forEach(function (b) { if (b && b.id === bid) board = b; });
    if (lightsData && boards.length && !board) why = 'Board ' + bid + ' has no LIGHT capability or is offline.';
    var zone = null;
    if (board && idxRaw !== '*') {
      var idx = parseInt(idxRaw, 10);
      (board.zones || []).forEach(function (z) { if (z && z.index === idx) zone = z; });
      if (zone && zone.label) zName = zone.label;
      else if (board.loaded && !zone) why = 'Zone #' + idxRaw + ' not found on ' + bid + '.';
    }
    var lbl = bid + ' ' + zName;
    if (op === 'toggle') lbl = 'Toggle ' + bid + ' ' + zName;
    else if (op === 'power') lbl = bid + ' ' + zName + ' ' + (parts[3] === '1' ? 'On' : 'Off');
    else if (op === 'bright') lbl = bid + ' ' + zName + ' ' + (parts[3] || 0) + '%';
    else if (op === 'color') lbl = bid + ' ' + zName + ' #' + String(parts[3] || '').toUpperCase();
    else if (op === 'mode') lbl = bid + ' ' + zName + ' ' + (String(parts[3]).toUpperCase() === 'R' ? 'Random Mode' : ('Mode ' + parts[3]));
    return { label: lbl, note: 'LIGHT v1', why: why };
  }

  function describeAction(act, cfg, sndLib, sndWavs, capiBoards, seqList, seqLoaded, deps, servosData, axesData, lightsData) {
    var d = resolveDeps(deps);
    if (!act || !act.t) return { val: '0', label: '— None —', cat: '', note: '', why: '' };
    var val = actToVal(act, d);
    var hw  = (cfg && cfg.audiohw) || 'none';

    if (act.t === 5) {
      var hit = findSstrById(cfg, act.x);
      return {
        val: val,
        label: hit ? hit.entry.n : ('Command #' + (act.x || 0)),
        cat: 'Commands',
        note: '',
        why: hit ? '' : 'Command #' + (act.x || 0) + ' is not in the Commands list.'
      };
    }
    if (act.t === 7) {
      var emos = ['Happy', 'Sad', 'Mad', 'Scared', 'Overload'];
      var lvls = ['Moderate', 'Strong'];
      var lbl = (emos[act.x | 0] || 'Emote') + ' (' + (lvls[act.y | 0] || '') + ')';
      return {
        val: val, label: lbl, cat: 'Sounds', note: 'HCR Emote',
        why: hw !== 'hcr' ? 'Audio hardware isn’t set to HCR, so this emote won’t play.' : ''
      };
    }
    if (act.t === 8) {
      return hw === 'hcr'
        ? { val: '8', label: 'Musing Toggle', cat: 'Sounds', note: 'HCR audio', why: '' }
        : { val: '8', label: 'Random Sounds On/Off', cat: 'Sounds', note: 'Muse toggle', why: '' };
    }
    if (act.t === 9) {
      var dLbl = (act.x === 8) ? 'Abs-Stick Toggle' : 'Random Mode Toggle';
      return { val: val, label: dLbl, cat: 'Droid', note: 'Dome', why: '' };
    }
    if (act.t === 10) {
      var vMap = { '10,1,0': 'Volume Up', '10,0,0': 'Volume Down', '10,1,1': 'Alt Volume Up', '10,0,1': 'Alt Volume Down' };
      return { val: val, label: vMap[val] || 'Volume Step', cat: 'Droid', note: 'Value Adjust', why: '' };
    }
    if (act.t === 11) {
      return { val: val, label: act.x ? 'Drive Throttle Up' : 'Drive Throttle Down', cat: 'Droid', note: 'Value Adjust', why: '' };
    }
    if (act.t === 12) return { val: '12', label: 'E-stop / Resume',    cat: 'Droid', note: 'Safety', why: '' };
    if (act.t === 13) return { val: '13', label: 'All Motors On/Off',  cat: 'Droid', note: 'Safety', why: '' };
    if (act.t === 14) return { val: '14', label: 'Foot Motors On/Off', cat: 'Droid', note: 'Safety', why: '' };
    if (act.t === 15) return { val: '15', label: 'Dome Motor On/Off',  cat: 'Droid', note: 'Safety', why: '' };
    if (act.t === 16) {
      var mode = act.x ? ('Drive Mode: ' + driveMode(cfg, act.x).name) : 'Next Drive Mode';
      return { val: val, label: mode, cat: 'Droid', note: 'Drive Modes', why: '' };
    }
    if (act.t === 20) return { val: '20', label: 'Toggle Mute', cat: 'Droid', note: 'Audio mute', why: '' };
    if (act.t === TYPE_SERVO_TOGGLE) {
      var st = describeServoTarget(act.tg || '', servosData);
      return { val: val, label: 'Toggle ' + st.label, cat: 'Servos', note: st.note || 'Toggle 0↔100%', why: st.why || '' };
    }
    if (act.t === TYPE_AXIS_CMD) {
      var axd = describeAxisSpec(act.ax || '', axesData);
      return { val: val, label: axd.label, cat: 'Axes', note: axd.note, why: axd.why };
    }
    if (act.t === TYPE_LIGHT_CMD) {
      var ltd = describeLightSpec(act.lt || '', lightsData);
      return { val: val, label: ltd.label, cat: 'Lights', note: ltd.note, why: ltd.why };
    }
    if (act.t === TYPE_SEQ_TOGGLE) {
      var openName = act.o || '';
      var closeName = act.cl || '';
      var seqWhy = '';
      if (seqLoaded && d.SequenceAction) {
        var miss = [];
        if (d.SequenceAction.why(seqList, openName, seqLoaded)) miss.push(openName);
        if (d.SequenceAction.why(seqList, closeName, seqLoaded)) miss.push(closeName);
        if (miss.length) seqWhy = 'Sequence not found: ' + miss.join(', ') + '.';
      }
      return {
        val: val,
        label: openName + ' ↔ ' + closeName,
        cat: 'Sequences',
        note: 'Open / Close Toggle',
        why: seqWhy
      };
    }
    if (d.SoundAction && d.SoundAction.isSound(act)) {
      var src = d.SoundAction.source(act);
      var sLabel;
      if (src === d.SoundAction.NATIVE) {
        var ref = act.r || '?';
        var kind = sndLib ? d.SoundAction.find(sndLib, ref) : '';
        sLabel = kind === 'folder' ? (ref + ' (random)') : ref;
      } else {
        var n = act.y | 0;
        var wObj = null;
        var wList = (sndWavs && sndWavs.wavs) || [];
        for (var wi = 0; wi < wList.length; wi++) {
          if (wList[wi] && wList[wi].n === n) { wObj = wList[wi]; break; }
        }
        var chTag = src === d.SoundAction.HCR_B ? 'Ch B' : 'Ch A';
        var numTag = '#' + ('000' + n).slice(-4);
        sLabel = (wObj ? (numTag + ' ' + d.SoundAction.wavName(wObj)) : ('WAV ' + numTag)) + ' (' + chTag + ')';
      }
      return {
        val: val,
        label: sLabel,
        cat: 'Sounds',
        note: '',
        why: d.SoundAction.why(act, hw, sndLib, sndWavs)
      };
    }
    if (d.CapiAction && d.CapiAction.isCapi(act)) {
      var bid = d.CapiAction.boardOf(act);
      var cmd = d.CapiAction.cmdOf(act);
      var board = d.CapiAction.findBoard(capiBoards, bid);
      var cObj = d.CapiAction.findCommand(board, cmd);
      var desc = cObj && cObj.desc ? String(cObj.desc).trim() : '';
      return {
        val: val,
        label: (bid ? bid + ': ' : '') + (desc ? (cmd + ' — ' + desc) : cmd),
        cat: 'Board Cmds',
        note: d.CapiAction.note(capiBoards, bid, cmd),
        why: d.CapiAction.why(capiBoards, bid, cmd)
      };
    }
    if (d.SequenceAction && d.SequenceAction.isSequence(act)) {
      var name = d.SequenceAction.nameOf(act);
      return {
        val: val,
        label: name || 'Sequence',
        cat: 'Sequences',
        note: d.SequenceAction.note(seqList, name),
        why: d.SequenceAction.why(seqList, name, seqLoaded)
      };
    }
    return { val: '0', label: '— None —', cat: '', note: '', why: '' };
  }

  function formatMs(ms) {
    if (ms == null || ms <= 0) return '';
    if (ms < 1000) return ms + ' ms';
    return (ms % 1000 === 0 ? String(ms / 1000) : (ms / 1000).toFixed(1)) + ' s';
  }

  function buildActionCatalog(cfg, sndLib, sndWavs, capiBoards, seqList, hcrChannel, deps, servosData, axesData, lightsData) {
    var d = resolveDeps(deps);
    var items = [];
    var hw = (cfg && cfg.audiohw) || 'none';

    // 1. Sequences
    if (d.SequenceAction) {
      (seqList || []).forEach(function (s) {
        if (!s || !s.name) return;
        items.push({
          val: d.SequenceAction.value(s.name),
          label: s.name,
          cat: 'Sequences',
          group: 'Sequences',
          meta: d.SequenceAction.note(seqList, s.name) || 'Sequence'
        });
      });
    }

    // 1b. Servos (toggle 0% ↔ 100%)
    if (servosData) {
      (servosData.groups || []).forEach(function (g) {
        if (!g || !g.name) return;
        var cnt = (g.members || []).length;
        items.push({
          val: '21,0,g:' + g.name,
          label: 'Toggle ' + g.name,
          cat: 'Servos',
          group: 'Named Servo Groups',
          meta: cnt + (cnt === 1 ? ' servo' : ' servos')
        });
      });
      capiServoOptions(servosData).forEach(function (sv) {
        items.push({
          val: '21,0,c:' + sv.key,
          label: 'Toggle ' + sv.label,
          cat: 'Servos',
          group: 'CAPI Servos (' + sv.board + ')',
          meta: sv.key
        });
      });
      (servosData.amidala || []).forEach(function (a) {
        if (!a || a.owner) return;
        items.push({
          val: '21,0,a:' + a.index,
          label: 'Toggle ' + (a.label || a.channel || ('Servo ' + (a.index + 1))),
          cat: 'Servos',
          group: 'Amidala Servos',
          meta: a.channel || ('#' + (a.index + 1))
        });
      });
      (servosData.manual || []).forEach(function (m) {
        if (!m || m.kind === 'other') return;
        items.push({
          val: '21,0,m:' + m.id,
          label: 'Toggle ' + (m.label || m.channel || ('Manual #' + m.id)),
          cat: 'Servos',
          group: 'Manual / Maestro Servos',
          meta: m.board || m.kind
        });
      });
    }

    // 1c. Axes (CAPI AXIS v1)
    if (axesData && Array.isArray(axesData.boards)) {
      axesData.boards.forEach(function (b) {
        if (!b || !b.id || !Array.isArray(b.axes) || !b.axes.length) return;
        var grp = b.name ? (b.id + ' — ' + b.name) : b.id;
        b.axes.forEach(function (a) {
          if (!a) return;
          var name = a.label || ('Axis #' + a.index);
          var u = a.unit && a.unit !== 'unknown' ? (' ' + a.unit) : '';
          if (!a.managed) {
            items.push({
              val: '23,0,' + b.id + ':' + a.index + ':toggle',
              label: 'Toggle ' + name + ' (' + a.min + '↔' + a.max + u + ')',
              cat: 'Axes', group: grp, meta: b.id + ' #' + a.index
            });
            items.push({
              val: '23,0,' + b.id + ':' + a.index + ':move:' + a.max,
              label: 'Move ' + name + ' → ' + a.max + u,
              cat: 'Axes', group: grp, meta: b.id + ' #' + a.index
            });
            if (a.canHome) {
              items.push({
                val: '23,0,' + b.id + ':' + a.index + ':home',
                label: 'Home ' + name,
                cat: 'Axes', group: grp, meta: b.id + ' #' + a.index
              });
            }
          }
          items.push({
            val: '23,0,' + b.id + ':' + a.index + ':stop',
            label: 'Stop ' + name,
            cat: 'Axes', group: grp, meta: b.id + ' #' + a.index
          });
        });
        items.push({
          val: '23,0,' + b.id + ':*:home',
          label: 'Home All ' + b.id + ' Axes',
          cat: 'Axes', group: grp, meta: b.id
        });
        items.push({
          val: '23,0,' + b.id + ':*:stop',
          label: 'Stop All ' + b.id + ' Axes',
          cat: 'Axes', group: grp, meta: b.id
        });
      });
    }

    // 1d. Lights (CAPI LIGHT v1)
    if (lightsData && Array.isArray(lightsData.boards)) {
      lightsData.boards.forEach(function (b) {
        if (!b || !b.id || !Array.isArray(b.zones) || !b.zones.length) return;
        var grp = b.name ? (b.id + ' \u2014 ' + b.name) : b.id;
        items.push({
          val: '24,0,' + b.id + ':*:toggle',
          label: 'Toggle All ' + b.id + ' Lights',
          cat: 'Lights', group: grp, meta: b.id
        });
        items.push({
          val: '24,0,' + b.id + ':*:power:0',
          label: 'Blackout ' + b.id,
          cat: 'Lights', group: grp, meta: b.id
        });
        b.zones.forEach(function (z) {
          if (!z) return;
          var name = z.label || ('Zone #' + z.index);
          if (z.canPower) {
            items.push({
              val: '24,0,' + b.id + ':' + z.index + ':toggle',
              label: 'Toggle ' + name,
              cat: 'Lights', group: grp, meta: b.id + ' #' + z.index
            });
          }
          if (z.canMode && z.canRandom) {
            items.push({
              val: '24,0,' + b.id + ':' + z.index + ':mode:R',
              label: name + ' Random Mode',
              cat: 'Lights', group: grp, meta: b.id + ' #' + z.index
            });
          }
        });
      });
    }

    // 2. Commands grouped by sstr_cats
    var cmdGroups = groupedUserCommands(cfg);
    cmdGroups.order.forEach(function (cat) {
      var grpLabel = cat || 'Commands';
      (cmdGroups.groups[cat] || []).forEach(function (it) {
        items.push({
          val: '5,' + it.id,
          label: it.name,
          cat: 'Commands',
          group: grpLabel,
          meta: '#' + it.id
        });
      });
    });

    // 3. Sounds (Native SD / HCR WAVs + Emotes)
    if (d.SoundAction && hw === 'native') {
      var folders = (sndLib && sndLib.folders) || [];
      var sounds  = (sndLib && sndLib.sounds)  || [];
      folders.forEach(function (f) {
        items.push({
          val: d.SoundAction.nativeValue(f),
          label: f + ' (random)',
          cat: 'Sounds',
          group: 'A random sound from a folder',
          meta: 'Random'
        });
      });
      var byF = {}, fOrder = [];
      sounds.forEach(function (s) {
        var f = s.folder || '';
        if (!byF[f]) { byF[f] = []; fOrder.push(f); }
        byF[f].push(s);
      });
      fOrder.sort(function (a, b) {
        return a === '' ? -1 : b === '' ? 1 : a.toLowerCase() < b.toLowerCase() ? -1 : 1;
      });
      fOrder.forEach(function (f) {
        var gName = f ? (f + '/') : 'Sounds';
        byF[f].forEach(function (s) {
          var ref = f ? (f + '/' + s.name) : s.name;
          items.push({
            val: d.SoundAction.nativeValue(ref),
            label: s.name,
            cat: 'Sounds',
            group: gName,
            meta: formatMs(s.duration_ms) || (s.format ? String(s.format).toUpperCase() : '')
          });
        });
      });
      items.push({ val: '8', label: 'Random Sounds On/Off', cat: 'Sounds', group: 'Player Mode', meta: 'Muse' });
    } else if (d.SoundAction && hw === 'hcr') {
      var src = hcrChannel === 'B' ? d.SoundAction.HCR_B : d.SoundAction.HCR_A;
      var chLbl = hcrChannel === 'B' ? 'Ch B' : 'Ch A';
      var wavs = (sndWavs && sndWavs.wavs) || [];
      wavs.forEach(function (w) {
        items.push({
          val: d.SoundAction.hcrValue(src, w.n),
          label: ('000' + w.n).slice(-4) + '  ' + d.SoundAction.wavName(w),
          cat: 'Sounds',
          group: 'HCR WAVs (' + chLbl + ')',
          meta: chLbl
        });
      });
      items.push({ val: '8', label: 'Musing Toggle', cat: 'Sounds', group: 'HCR Audio', meta: 'Muse' });
      var emos = ['Happy', 'Sad', 'Mad', 'Scared', 'Overload'];
      var lvls = ['Moderate', 'Strong'];
      lvls.forEach(function (lvl, li) {
        emos.forEach(function (emo, ei) {
          items.push({
            val: '7,' + ei + ',' + li,
            label: emo + ' (' + lvl + ')',
            cat: 'Sounds',
            group: 'HCR Emotes',
            meta: 'Emote'
          });
        });
      });
    }

    // 4. Board Commands (CAPI)
    if (d.CapiAction) {
      (capiBoards || []).forEach(function (b) {
        if (!b || !b.id || !(b.commands || []).length) return;
        var baseTitle = (b.name && b.name !== b.id) ? (b.id + ' \u2014 ' + b.name) : b.id;
        b.commands.forEach(function (c) {
          var desc = String(c.desc || '').trim();
          var dur = (c.duration_ms != null && c.duration_ms > 0) ? d.CapiAction.formatDuration(c.duration_ms) : '';
          var cmdStr = (typeof d.CapiAction.fillTemplate === 'function') ? d.CapiAction.fillTemplate(c) : c.cmd;
          var tags = [];
          if (c.admin) tags.push('[Admin]');
          if (c.destructive) tags.push('[Destructive]');
          var tagStr = tags.length ? (' ' + tags.join(' ')) : '';
          items.push({
            val: d.CapiAction.value(b.id, cmdStr),
            label: (desc ? (c.cmd + ' \u2014 ' + desc) : c.cmd) + tagStr,
            cat: 'Board Cmds',
            group: c.group ? (baseTitle + ' \u00b7 ' + c.group) : baseTitle,
            meta: dur || cmdStr
          });
        });
      });
    }

    // 5. Droid Built-ins (Safety, Value Adjust, Drive Modes, Dome)
    items.push({ val: '12', label: 'E-stop / Resume',    cat: 'Droid', group: 'Safety', meta: 'E-Stop' });
    items.push({ val: '13', label: 'All Motors On/Off',  cat: 'Droid', group: 'Safety', meta: 'Motors' });
    items.push({ val: '14', label: 'Foot Motors On/Off', cat: 'Droid', group: 'Safety', meta: 'Drive' });
    items.push({ val: '15', label: 'Dome Motor On/Off',  cat: 'Droid', group: 'Safety', meta: 'Dome' });

    var vStep = (cfg && cfg.snipsvolumestep !== undefined) ? cfg.snipsvolumestep : 5;
    var tStep = (cfg && cfg.snipsthrottlestep !== undefined) ? cfg.snipsthrottlestep : 10;
    items.push({ val: '10,1,0', label: 'Volume Up',           cat: 'Droid', group: 'Value Adjust', meta: '+' + vStep + '%' });
    items.push({ val: '10,0,0', label: 'Volume Down',         cat: 'Droid', group: 'Value Adjust', meta: '-' + vStep + '%' });
    items.push({ val: '10,1,1', label: 'Alt Volume Up',       cat: 'Droid', group: 'Value Adjust', meta: 'Alt' });
    items.push({ val: '10,0,1', label: 'Alt Volume Down',     cat: 'Droid', group: 'Value Adjust', meta: 'Alt' });
    items.push({ val: '20',     label: 'Toggle Mute',         cat: 'Droid', group: 'Value Adjust', meta: 'Mute' });
    items.push({ val: '11,1',   label: 'Drive Throttle Up',   cat: 'Droid', group: 'Value Adjust', meta: '+' + tStep + '%' });
    items.push({ val: '11,0',   label: 'Drive Throttle Down', cat: 'Droid', group: 'Value Adjust', meta: '-' + tStep + '%' });

    items.push({ val: '16,0', label: 'Next Drive Mode', cat: 'Droid', group: 'Drive Modes', meta: 'Cycle' });
    for (var dm = 1; dm <= 3; dm++) {
      var mode = driveMode(cfg, dm);
      items.push({ val: '16,' + dm, label: 'Drive Mode: ' + mode.name, cat: 'Droid', group: 'Drive Modes', meta: mode.max + '%' });
    }

    items.push({ val: '9,0', label: 'Random Mode Toggle', cat: 'Droid', group: 'Dome', meta: 'Dome' });
    items.push({ val: '9,8', label: 'Abs-Stick Toggle',   cat: 'Droid', group: 'Dome', meta: 'Dome' });

    return items;
  }

  function filterActionCatalog(items, query, category) {
    var q = String(query || '').trim().toLowerCase();
    var matched = (items || []).filter(function (it) {
      if (!q) return true;
      return it.label.toLowerCase().indexOf(q) >= 0 ||
             it.group.toLowerCase().indexOf(q) >= 0 ||
             (it.meta && it.meta.toLowerCase().indexOf(q) >= 0) ||
             it.cat.toLowerCase().indexOf(q) >= 0;
    });
    var cats = ['All', 'Commands', 'Sequences', 'Servos', 'Axes', 'Lights', 'Sounds', 'Board Cmds', 'Droid'];
    var counts = {};
    cats.forEach(function (c) {
      counts[c] = c === 'All' ? matched.length : matched.filter(function (it) { return it.cat === c; }).length;
    });
    var visible = (!category || category === 'All')
      ? matched
      : matched.filter(function (it) { return it.cat === category; });
    return { items: visible, counts: counts, cats: cats };
  }

  function btnAct(cfg, n, lyr) {
    var btn = cfg && cfg.buttons ? cfg.buttons[n - 1] : null;
    return btn ? btn[lyr] : null;
  }

  function itemSummary(item, cfg, btPctPicked, sndLib, sndWavs, capiBoards, seqList, seqLoaded, deps, servosData, axesData, lightsData) {
    var d = resolveDeps(deps);
    var chips = [];
    if (!item || !cfg) return { mapped: false, chips: chips };

    if (item.kind === 'snips-trigger') {
      var slot = findSnipsTriggerSlot(cfg.snips_bindings, item.side);
      if (slot < 0) return { mapped: false, chips: [] };
      var b = cfg.snips_bindings[slot];
      var t = Number(b.t);
      var tag = t === 4 ? ('Servo ' + b.a)
              : t === 6 ? (b.p || 'Send %')
              : t === BIND_TARGET_SERVO_GROUP ? (b.p ? ('Group: ' + b.p) : 'Servo group')
              : t === BIND_TARGET_CAPI_SERVO  ? (b.p ? ('Servo ' + b.p) : 'CAPI servo')
              : (BIND_TARGETS[t] || 'Analog');
      if (t > 0) chips.push({ tag: 'Analog', label: tag, analog: true });
      if (t === BIND_TARGET_BUTTON) {
        var vp = describeAction(btnAct(cfg, 25 + slot, 'p'), cfg, sndLib, sndWavs, capiBoards, seqList, seqLoaded, d, servosData, axesData, lightsData);
        if (vp.val !== '0') chips.push({ tag: 'Press', label: vp.label, warn: !!vp.why });
      }
      return { mapped: t > 0, chips: chips };
    }

    if (item.kind === 'bt-trigger' && btTriggerAnalog(cfg, item.id, btPctPicked)) {
      var pKey = BT_TRIGGER_KEYS[item.id];
      var prefix = (cfg[pKey] || '').trim();
      chips.push({ tag: 'Send %', label: prefix || 'Command needed', analog: true, warn: !!cfg.btpctclash || !prefix });
      return { mapped: true, chips: chips };
    }

    if (item.kind === 'reserved') {
      return { mapped: false, chips: [] };
    }
    if (item.kind === 'rc-info') {
      return { mapped: true, chips: [{ tag: 'PPM', label: item.pos, analog: true }] };
    }
    if (item.kind === 'rc-expand') {
      return { mapped: false, chips: [] };
    }
    if (item.kind === 'rc-aux') {
      var aux = rcAuxCfg(cfg, item.slot);
      var mode = Number(aux.m || 0);
      if (mode === 0) return { mapped: false, chips: [] };
      var bBase = rcBtnNum(item.slot, 0);
      if (mode === 1) {
        [['p', 'Press'], ['l', 'Long'], ['d', '2×']].forEach(function (ly) {
          if (ly[0] === 'd' && !(cfg.dbtimeout > 0)) return;
          var dc = describeAction(btnAct(cfg, bBase, ly[0]), cfg, sndLib, sndWavs, capiBoards, seqList, seqLoaded, d, servosData, axesData, lightsData);
          if (dc.val !== '0') chips.push({ tag: ly[1], label: dc.label, warn: !!dc.why });
        });
        if (!chips.length) chips.push({ tag: 'Momentary', label: 'No action yet', analog: true });
        return { mapped: true, chips: chips };
      }
      var posTags = mode === 2 ? [['Low', 0], ['High', 1]] : [['Low', 0], ['Mid', 1], ['High', 2]];
      posTags.forEach(function (pt) {
        var dp = describeAction(btnAct(cfg, bBase + pt[1], 'p'), cfg, sndLib, sndWavs, capiBoards, seqList, seqLoaded, d, servosData, axesData, lightsData);
        if (dp.val !== '0') chips.push({ tag: pt[0], label: dp.label, warn: !!dp.why });
      });
      if (!chips.length) {
        chips.push({ tag: RC_MODES[mode], label: mode === 2 ? 'Low / High' : 'Low / Mid / High', analog: true });
      }
      return { mapped: true, chips: chips };
    }

    var n = item.id;
    var alt = activeAltButton(cfg, btPctPicked);
    var mute = Number(cfg.mutebutton || 0);
    if (alt === n)  chips.push({ tag: 'Press', label: 'Holds Alt Layer', analog: true });
    if (mute === n) chips.push({ tag: 'Press', label: 'Toggles Mute', analog: true });

    var layers = [['p', 'Press'], ['l', 'Long'], ['d', '2×'], ['a', 'Alt']];
    layers.forEach(function (ly) {
      if (ly[0] === 'p' && (alt === n || mute === n)) return;
      if (ly[0] === 'd' && !(cfg.dbtimeout > 0)) return;
      if (ly[0] === 'a' && !alt) return;
      var desc = describeAction(btnAct(cfg, n, ly[0]), cfg, sndLib, sndWavs, capiBoards, seqList, seqLoaded, d, servosData, axesData, lightsData);
      if (desc.val !== '0') {
        chips.push({ tag: ly[1], label: desc.label, warn: !!desc.why });
      }
    });

    return { mapped: chips.length > 0, chips: chips };
  }

  return {
    CONTROLLER_TYPE_XBEE: CONTROLLER_TYPE_XBEE,
    CONTROLLER_TYPE_SNIPS: CONTROLLER_TYPE_SNIPS,
    CONTROLLER_TYPE_BLUETOOTH: CONTROLLER_TYPE_BLUETOOTH,
    CONTROLLER_TYPE_RC: CONTROLLER_TYPE_RC,
    SNIPS_RIGHT_BUTTONS: SNIPS_RIGHT_BUTTONS,
    SNIPS_LEFT_BUTTONS: SNIPS_LEFT_BUTTONS,
    BT_BUTTONS: BT_BUTTONS,
    BT_BTN_NAMES: BT_BTN_NAMES,
    BT_TRIGGER_KEYS: BT_TRIGGER_KEYS,
    BT_TRIGGER_ALT_KEYS: BT_TRIGGER_ALT_KEYS,
    LAYER_NAMES: LAYER_NAMES,
    DRIVE_MODE_DEFAULTS: DRIVE_MODE_DEFAULTS,
    BIND_SOURCES: BIND_SOURCES,
    BIND_TARGETS: BIND_TARGETS,
    BIND_TARGET_DOMEPOS: BIND_TARGET_DOMEPOS,
    BIND_TARGET_SERVO: BIND_TARGET_SERVO,
    BIND_TARGET_BUTTON: BIND_TARGET_BUTTON,
    BIND_TARGET_PERCENT: BIND_TARGET_PERCENT,
    BIND_TARGET_FLICK: BIND_TARGET_FLICK,
    BIND_TARGET_SERVO_GROUP: BIND_TARGET_SERVO_GROUP,
    BIND_TARGET_CAPI_SERVO: BIND_TARGET_CAPI_SERVO,
    TYPE_SERVO_TOGGLE: TYPE_SERVO_TOGGLE,
    TYPE_SEQ_TOGGLE: TYPE_SEQ_TOGGLE,
    TYPE_AXIS_CMD: TYPE_AXIS_CMD,
    BIND_SOURCE_RATE_Z: BIND_SOURCE_RATE_Z,
    BIND_UNITS: BIND_UNITS,
    SNIPS_ITEMS: SNIPS_ITEMS,
    XBEE_ITEMS: XBEE_ITEMS,
    GAMEPAD_ITEMS: GAMEPAD_ITEMS,
    RC_FIXED_ITEMS: RC_FIXED_ITEMS,
    RC_AUX_COUNT: RC_AUX_COUNT,
    RC_MODES: RC_MODES,
    RC_SWITCHES: RC_SWITCHES,
    RC_SW_CTLS: RC_SW_CTLS,
    RC_SW_NAMES: RC_SW_NAMES,
    rcBtnNum: rcBtnNum,
    rcAuxCfg: rcAuxCfg,
    rcAuxCsv: rcAuxCsv,
    driveMode: driveMode,
    btTriggerAnalog: btTriggerAnalog,
    activeAltButton: activeAltButton,
    allPhysicalButtons: allPhysicalButtons,
    findSnipsTriggerSlot: findSnipsTriggerSlot,
    servoGroupNames: servoGroupNames,
    capiServoOptions: capiServoOptions,
    describeServoTarget: describeServoTarget,
    validPercentPrefix: validPercentPrefix,
    bindDefaultRange: bindDefaultRange,
    bindCsv: bindCsv,
    itemsForController: itemsForController,
    btnNameByNum: btnNameByNum,
    actToVal: actToVal,
    groupedUserCommands: groupedUserCommands,
    describeAction: describeAction,
    buildActionCatalog: buildActionCatalog,
    filterActionCatalog: filterActionCatalog,
    btnAct: btnAct,
    itemSummary: itemSummary
  };
})();
