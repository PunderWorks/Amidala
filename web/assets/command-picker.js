// command-picker.js -- builds a command from the command library
// (#338). Needs command-library.js first.
//
// Two halves:
//   - Plain functions (fill, match, parse, problems, ...) that know the
//     library's format. No DOM, so scripts/test_command_picker.mjs runs them
//     under Node.
//   - A small form (attach/open/close) that a page mounts in an element of
//     its own. The Commands page uses it in its edit row; keep it
//     self-contained so other pages (sequences, a redesign) can rehouse it.
//
// A value in `vals` is the text that goes in the template, before any
// pre/post: a choice's value, text as typed, a number as plain digits (fill
// adds the zero padding). '' leaves an optional parameter out.
var CommandPicker = (function () {
  'use strict';

  var LIB = (typeof COMMAND_LIBRARY !== 'undefined') ? COMMAND_LIBRARY : {devices: []};
  var MAX_LEN = 99;  // SerialString.str is char[100]
  var capiDevices = [];

  // ---- the library -------------------------------------------------------

  function devices() { return capiDevices.concat(LIB.devices); }

  function device(id) {
    var all = devices();
    for (var i = 0; i < all.length; i++) if (all[i].id === id) return all[i];
    return null;
  }

  function formatDuration(ms) {
    if (ms < 1000) return ms + ' ms';
    return (ms % 1000 === 0 ? String(ms / 1000) : (ms / 1000).toFixed(1)) + ' s';
  }

  function shortLabel(desc, cmd) {
    var d = String(desc || '').trim();
    if (!d) return cmd;
    var sep = d.search(/[:.]/);
    var head = (sep > 0 ? d.slice(0, sep) : d).trim();
    if (!head) return cmd;
    return head.length > 32 ? head.slice(0, 31) + '\u2026' : head;
  }

  function boardLinkText(b) {
    if (b.link === 'mesh') return b.node != null ? 'WCB mesh, node ' + b.node : 'WCB mesh';
    if (b.link === 'main') return 'main serial port';
    if (b.link === 'can') return b.node != null ? 'CAN node ' + b.node : 'CAN bus';
    return '';
  }

  function setCapiBoards(boards) {
    capiDevices = [];
    (boards || []).forEach(function (b) {
      var list = b.commands || [];
      if (!list.length) return;
      var linkStr = boardLinkText(b);
      var title = (b.name && b.name !== b.id) ? (b.id + ' \u2014 ' + b.name) : b.id;
      var cmds = list.map(function (c) {
        var d = String(c.desc || '').trim();
        var tags = [];
        if (c.admin) tags.push('[Admin]');
        if (c.destructive) tags.push('[Destructive]');
        var tagStr = tags.length ? (' ' + tags.join(' ')) : '';
        var opt = d ? (c.cmd + tagStr + ' \u2014 ' + (d.length > 44 ? d.slice(0, 43) + '\u2026' : d)) : (c.cmd + tagStr);
        var fullDesc = (d || c.cmd) +
          (c.duration_ms != null && c.duration_ms > 0 ? ' (' + formatDuration(c.duration_ms) + ')' : '');
        var mappedParams = (c.args || []).map(function (a) {
          var lbl = a.name.replace(/[_-]+/g, ' ').replace(/\b\w/g, function (ch) { return ch.toUpperCase(); });
          var optArg = !!a.optional;
          var defVal = (a.default !== undefined && a.default !== null && a.default !== '') ? String(a.default) : undefined;
          if (a.type === 'bool') {
            return { k: a.name, n: lbl, c: [['0', 'Off'], ['1', 'On']], d: defVal || '1', o: optArg };
          }
          if (a.type === 'enum') {
            var choices = String(a.detail || '').split('|').filter(Boolean).map(function (v) { return [v, v]; });
            if (!choices.length) choices = [[defVal || '', defVal || 'value']];
            return { k: a.name, n: lbl, c: choices, d: defVal, o: optArg };
          }
          if (a.type === 'rgb') {
            return { k: a.name, n: lbl, ml: 6, len: 6, chars: '0-9A-Fa-f', rgb: true, d: defVal || 'FFFFFF', o: optArg };
          }
          if (a.type === 'str') {
            return { k: a.name, n: lbl, ml: 1, len: 24, chars: ' -~', d: defVal, o: optArg };
          }
          // int (or fallback)
          return {
            k: a.name, n: lbl,
            min: (a.min !== undefined && a.min !== null) ? Number(a.min) : -2147483648,
            max: (a.max !== undefined && a.max !== null) ? Number(a.max) : 2147483647,
            d: defVal, o: optArg, unit: a.detail || ''
          };
        });
        return {
          id: 'cmd-' + c.index,
          name: shortLabel(d, c.cmd),
          option: opt,
          desc: fullDesc,
          group: c.group || '',
          admin: !!c.admin,
          destructive: !!c.destructive,
          template: !!(c.template || mappedParams.length),
          t: c.cmd,
          p: mappedParams
        };
      });
      capiDevices.push({
        id: 'capi:' + b.id,
        name: title,
        capi: true,
        note: 'Declared by ' + b.id + (linkStr ? ' (' + linkStr + ')' : '') + '. Amidala routes its commands automatically.',
        cmds: cmds
      });
    });
    return capiDeviceIds();
  }

  function capiDeviceIds() {
    return capiDevices.map(function (d) { return d.id; });
  }

  function command(dev, id) {
    var cs = (dev && dev.cmds) || [];
    for (var i = 0; i < cs.length; i++) if (cs[i].id === id) return cs[i];
    return null;
  }

  // The command's parameters, each {k, use} swapped for the device's def.
  function params(dev, cmd) {
    return (cmd.p || []).map(function (p) {
      if (!p.use) return p;
      var d = (dev.defs || {})[p.use] || {}, r = {}, k;
      for (k in d) r[k] = d[k];
      for (k in p) if (k !== 'use') r[k] = p[k];
      return r;
    });
  }

  function isChoice(p) { return !!p.c; }
  function isText(p) { return p.len !== undefined; }

  // The value a fresh form starts on.
  function defaultValue(p) {
    if (p.d !== undefined) return String(p.d);
    if (p.o) return '';
    if (isChoice(p)) return p.c[0][0];
    if (isText(p)) return '';
    return String(p.min);
  }

  function defaults(dev, cmd) {
    var v = {};
    params(dev, cmd).forEach(function (p) { v[p.k] = defaultValue(p); });
    return v;
  }

  function describeChars(chars) {
    var known = {
      'A-Za-z0-9 ': 'letters, digits and spaces',
      'A-Za-z0-9': 'letters and digits',
      '0-9A-Fa-f': 'hex digits (0-9, A-F)',
      ' -~': 'plain printable characters',
      "A-Za-z0-9 _/().,'&!#+=@~-": 'letters, digits, spaces, / and common punctuation (a sound’s name)'
    };
    return known[chars] || ('only ' + chars);
  }

  // '' when `v` is a good value for `p`, otherwise what's wrong with it.
  function check(p, v) {
    v = (v === undefined || v === null) ? '' : String(v);
    if (v === '') return p.o ? '' : p.n + ' is needed';
    if (isChoice(p)) {
      for (var i = 0; i < p.c.length; i++) if (p.c[i][0] === v) return '';
      return p.n + ': pick one from the list';
    }
    if (isText(p)) {
      var ml = p.ml || 1;
      if (v.length < ml || v.length > p.len)
        return p.n + ': ' + (ml === p.len ? ml : ml + ' to ' + p.len) + ' characters';
      if (!new RegExp('^[' + p.chars + ']+$').test(v)) return p.n + ': ' + describeChars(p.chars);
      return '';
    }
    if (!(p.min < 0 ? /^-?\d+$/ : /^\d+$/).test(v)) return p.n + ': a whole number';
    var n = parseInt(v, 10);
    if (n < p.min || n > p.max) return p.n + ': ' + p.min + ' to ' + p.max;
    return '';
  }

  // ['lit', 'key', 'lit', 'key', 'lit'...]: literals at even indexes.
  function tokens(t) { return t.split(/\{([A-Za-z0-9_-]+)\}/); }

  function piece(p, v) {
    v = (v === undefined || v === null) ? '' : String(v);
    if (v === '') return '';
    if (!isChoice(p) && !isText(p)) {
      v = String(parseInt(v, 10));
      while (p.w && v.length < p.w) v = '0' + v;
    }
    return (p.pre || '') + v + (p.post || '');
  }

  // The command text for these values (not checked: see problems()).
  function fill(dev, cmd, vals) {
    if (!cmd.p || !cmd.p.length) return cmd.t;
    var byKey = {};
    params(dev, cmd).forEach(function (p) { byKey[p.k] = p; });
    return tokens(cmd.t).map(function (tk, i) {
      return (i % 2 === 0) ? tk : piece(byKey[tk], vals[tk]);
    }).join('');
  }

  // A number as written in a command back to plain digits, or null when
  // fill() would never have written it that way.
  function canonNumber(p, raw) {
    if (!(p.min < 0 ? /^-?\d+$/ : /^\d+$/).test(raw)) return null;
    var digits = raw.charAt(0) === '-' ? raw.slice(1) : raw;
    if (p.w ? raw.length !== p.w : (digits.length > 1 && digits.charAt(0) === '0')) return null;
    if (raw === '-0') return null;
    return String(parseInt(raw, 10));
  }

  // Ways parameter `p` can be read from s at pos: [{v, end}], longest first.
  function candidates(p, s, pos) {
    var out = [], pre = p.pre || '', post = p.post || '';
    if (s.substr(pos, pre.length) === pre) {
      var at = pos + pre.length, raws = [], L;
      if (isChoice(p)) {
        p.c.forEach(function (c) { if (s.substr(at, c[0].length) === c[0]) raws.push(c[0]); });
        raws.sort(function (a, b) { return b.length - a.length; });
      } else if (isText(p)) {
        for (L = Math.min(p.len, s.length - at); L >= (p.ml || 1); L--) raws.push(s.substr(at, L));
      } else {
        var maxLen = p.w || Math.max(String(p.max).length, String(p.min).length);
        for (L = maxLen; L >= (p.w || 1); L--)
          if (at + L <= s.length) raws.push(s.substr(at, L));
      }
      raws.forEach(function (raw) {
        var v = (isChoice(p) || isText(p)) ? raw : canonNumber(p, raw);
        if (v === null || v === '' || check(p, v) !== '') return;
        var end = at + raw.length;
        if (s.substr(end, post.length) !== post) return;
        out.push({v: v, end: end + post.length});
      });
    }
    if (p.o) out.push({v: '', end: pos});
    return out;
  }

  // The values that make `cmd` produce exactly s, or null.
  function match(dev, cmd, s) {
    if (!cmd.p || !cmd.p.length) return s === cmd.t ? {} : null;
    var tk = tokens(cmd.t), byKey = {}, vals = {};
    params(dev, cmd).forEach(function (p) { byKey[p.k] = p; });
    function go(i, pos) {
      if (i === tk.length) return pos === s.length;
      if (i % 2 === 0) {
        if (s.substr(pos, tk[i].length) !== tk[i]) return false;
        return go(i + 1, pos + tk[i].length);
      }
      var p = byKey[tk[i]], cs = candidates(p, s, pos);
      for (var j = 0; j < cs.length; j++) {
        vals[p.k] = cs[j].v;
        if (go(i + 1, cs[j].end)) return true;
      }
      delete vals[p.k];
      return false;
    }
    return go(0, 0) ? vals : null;
  }

  // ---- sending through a WCB serial port -----------------------------------
  // An accessory board is often wired to a WCB, not to Amidala: then the
  // command goes inside the WCB's "send to a serial port" command.

  function viaCommand() {
    var wcb = device('wcb');
    return wcb ? {dev: wcb, cmd: command(wcb, 'serial')} : null;
  }

  // Whether a device's commands can be sent through a WCB serial port.
  // Not Amidala's own (they run on Amidala), the WCB's, or CAPI boards
  // (which Amidala routes automatically by declared prefix).
  function routable(dev) {
    return !!viaCommand() && !dev.capi && dev.id !== 'wcb' && dev.id !== 'amidala' && dev.id !== 'dome' && dev.id !== 'sounds' && dev.id !== 'sequences' && dev.id !== 'i2c';
  }

  // sel: {dev, cmd, vals, via} (dev/cmd as ids; via null or {w, port}).
  function build(sel) {
    var dev = device(sel.dev), cmd = command(dev, sel.cmd);
    var inner = fill(dev, cmd, sel.vals);
    if (!sel.via) return inner;
    var v = viaCommand();
    return fill(v.dev, v.cmd, {w: sel.via.w, port: sel.via.port, s: inner});
  }

  // What stops sel from being saved, as a list of messages ([] when none).
  function problems(sel) {
    var dev = device(sel.dev), cmd = dev && command(dev, sel.cmd);
    if (!cmd) return ['Pick an action'];
    var out = [];
    params(dev, cmd).forEach(function (p) {
      var e = check(p, sel.vals[p.k]);
      if (e) out.push(e);
    });
    if (sel.via) {
      var v = viaCommand(), inner = fill(dev, cmd, sel.vals);
      params(v.dev, v.cmd).forEach(function (p) {
        var e = check(p, p.k === 's' ? inner : sel.via[p.k]);
        if (e) out.push(p.k === 's' ? 'Too long to send through a WCB: ' + inner.length + ' characters, ' + p.len + ' at most' : e);
      });
    }
    if (!out.length) {
      var s = build(sel);
      if (s.length > MAX_LEN) out.push('Too long: ' + s.length + ' characters, ' + MAX_LEN + ' at most');
    }
    return out;
  }

  // The library command s was made from, or null. ids: the device ids to try,
  // in order of preference (a few templates are the same on two devices).
  // A command inside a WCB serial port command counts as that device's.
  function parse(s, ids) {
    ids = ids || devices().map(function (d) { return d.id; });
    var v = viaCommand(), outer = v ? match(v.dev, v.cmd, s) : null;
    if (outer) {
      var inner = find(outer.s, ids, true);
      if (inner) { inner.via = {w: outer.w, port: outer.port}; return inner; }
    }
    return find(s, ids, false);
  }

  function find(s, ids, routedOnly) {
    for (var i = 0; i < ids.length; i++) {
      var dev = device(ids[i]);
      if (!dev || (routedOnly && !routable(dev))) continue;
      for (var j = 0; j < dev.cmds.length; j++) {
        var vals = match(dev, dev.cmds[j], s);
        if (vals) return {dev: dev.id, cmd: dev.cmds[j].id, vals: vals, via: null};
      }
    }
    return null;
  }

  // Disabled Command Library device IDs from cfg.liboff (comma-separated).
  function disabledDevices(cfg) {
    var raw = (cfg && typeof cfg.liboff === 'string') ? cfg.liboff : '';
    if (!raw) return [];
    var out = [], seen = {};
    raw.split(',').forEach(function (part) {
      var id = part.trim().toLowerCase();
      if (!id || seen[id]) return;
      seen[id] = true;
      out.push(id);
    });
    return out;
  }

  function isDeviceEnabled(cfg, id) {
    return disabledDevices(cfg).indexOf(id) < 0;
  }

  function formatDisabledDevices(ids) {
    var out = [], seen = {};
    (ids || []).forEach(function (raw) {
      var id = String(raw || '').trim().toLowerCase();
      if (!id || seen[id] || !/^[a-z0-9-]+$/.test(id)) return;
      seen[id] = true;
      out.push(id);
    });
    return out.join(',');
  }

  // The devices this droid's own settings point at (cfg: /api/config).
  function configured(cfg) {
    var ids = [];
    var off = disabledDevices(cfg);
    function add(id) { if (off.indexOf(id) < 0) ids.push(id); }
    // Dome commands need a RoboClaw dome; sound commands work when audio hardware is set.
    if (cfg.domehw === 'roboclaw') add('dome');
    if (cfg.audiohw && cfg.audiohw !== 'none') add('sounds');
    if (cfg.maestroport && cfg.maestroport !== 'none') add('amidala');
    if (cfg.i2cenable === 'y') add('i2c');
    // The main serial port goes to a WCB unless the Maestro has it.
    if (cfg.maestroport !== 'main' || cfg.wcbenable === 'y') add('wcb');
    return ids;
  }

  // The devices already used by these command strings.
  function inUse(strings) {
    var ids = [];
    strings.forEach(function (s) {
      var m = parse(s);
      if (m && ids.indexOf(m.dev) < 0) ids.push(m.dev);
    });
    return ids;
  }

  // The lines a command goes out as when it holds the droid's delimiter
  // (serial_output.h ends a line at every one), or null when it doesn't.
  function delimiterSplit(s, delim) {
    if (!delim || s.indexOf(delim) < 0) return null;
    return s.split(delim);
  }

  // ---- the form ------------------------------------------------------------

  var ui = {host: null, ctx: null, open: false, showAll: false, sel: null, note: ''};

  function esc(s) {
    return String(s === undefined || s === null ? '' : s)
      .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }

  // Devices in the order the form offers them: this droid's first.
  function order(includeHidden) {
    var mine = ui.ctx.mine || [], hidden = includeHidden ? [] : (ui.ctx.hidden || []), ids = [], all = devices();
    function visible(id) { return hidden.indexOf(id) < 0 || (ui.sel && ui.sel.dev === id); }
    all.forEach(function (d) { if (mine.indexOf(d.id) >= 0 && visible(d.id)) ids.push(d.id); });
    all.forEach(function (d) { if (mine.indexOf(d.id) < 0 && visible(d.id)) ids.push(d.id); });
    return ids;
  }

  function listed() {
    var mine = ui.ctx.mine || [];
    if (ui.showAll || !mine.length) return order();
    return order().filter(function (id) { return mine.indexOf(id) >= 0; });
  }

  // Mounts the form in element `hostId`. ctx: {mine: [device ids], hidden?: [device ids], delim,
  // onString(s, name)}. Opens filled in when s came from the library.
  function attach(hostId, ctx, s) {
    ui.host = hostId; ui.ctx = ctx; ui.note = ''; ui.sel = null;
    var m = s ? parse(s, order(true)) : null;
    if (m) { ui.sel = m; ui.open = true; ui.showAll = (ctx.mine || []).indexOf(m.dev) < 0; }
    else { ui.sel = null; ui.open = false; ui.showAll = false; }
    draw();
  }

  function open() {
    var ids = listed();
    ui.open = true; ui.note = '';
    if (!ids.length) {
      ui.sel = null;
      draw();
      return;
    }
    var dev = device(ids[0]);
    ui.sel = {dev: dev.id, cmd: dev.cmds[0].id, vals: defaults(dev, dev.cmds[0]), via: null};
    draw(); emit();
  }

  function close() { ui.open = false; ui.sel = null; draw(); }

  // The text field was edited by hand: follow it while it still matches a
  // library command, and let go when it doesn't.
  function rawEdited(s) {
    if (!ui.open) return;
    var m = parse(s, order());
    if (m) { ui.sel = m; if ((ui.ctx.mine || []).indexOf(m.dev) < 0) ui.showAll = true; draw(); return; }
    ui.open = false; ui.sel = null;
    ui.note = 'Not a library command any more, so it\'s edited as text.';
    draw();
  }

  // What stops the form's command being saved, or '' (always '' when closed).
  function problem() { return ui.open && ui.sel ? problems(ui.sel).join('; ') : ''; }

  function setShowAll(on) {
    ui.showAll = on;
    var ids = listed();
    if (!ids.length) { ui.sel = null; draw(); return; }
    if (!ui.sel || ids.indexOf(ui.sel.dev) < 0) { setDevice(ids[0]); return; }
    draw();
  }

  function setDevice(id) {
    var dev = device(id);
    ui.sel = {dev: id, cmd: dev.cmds[0].id, vals: defaults(dev, dev.cmds[0]), via: null};
    draw(); emit();
  }

  function setCommand(id) {
    var dev = device(ui.sel.dev), cmd = command(dev, id);
    ui.sel.cmd = id; ui.sel.vals = defaults(dev, cmd);
    draw(); emit();
  }

  function setVia(on) {
    ui.sel.via = on ? defaults(viaCommand().dev, viaCommand().cmd) : null;
    if (ui.sel.via) delete ui.sel.via.s;
    draw(); emit();
  }

  // A parameter field changed: update the values, then only the preview, so
  // the field being typed in keeps its focus.
  function changed() {
    var root = document.getElementById(ui.host);
    root.querySelectorAll('[data-pk]').forEach(function (el) {
      var k = el.getAttribute('data-pk');
      if (k.indexOf('via.') === 0) ui.sel.via[k.slice(4)] = el.value.trim();
      else ui.sel.vals[k] = isTextField(el) ? el.value : el.value.trim();
    });
    drawOutput(); emit();
  }

  function isTextField(el) { return el.getAttribute('data-text') === '1'; }

  function emit() {
    if (!ui.sel || problems(ui.sel).length) return;
    ui.ctx.onString(build(ui.sel), command(device(ui.sel.dev), ui.sel.cmd).name);
  }

  function field(p, key, val) {
    var attrs = ' data-pk="' + esc(key) + '" id="pk-f-' + esc(key) + '"';
    if (isChoice(p)) {
      var h = '<select' + attrs + ' onchange="CommandPicker.changed()">';
      if (p.o) h += '<option value="">(leave out)</option>';
      p.c.forEach(function (c) {
        h += '<option value="' + esc(c[0]) + '"' + (c[0] === val ? ' selected' : '') + '>' + esc(c[1]) + '</option>';
      });
      return h + '</select>';
    }
    if (p.rgb) {
      var col = /^[0-9A-Fa-f]{6}$/.test(val) ? val.toUpperCase() : 'FFFFFF';
      return '<span class="pk-rgb-wrap"><input type="color" class="pk-rgb-pick" value="#' + esc(col) +
        '" oninput="var t=document.getElementById(\'pk-f-' + esc(key) + '\');if(t){t.value=this.value.slice(1).toUpperCase();CommandPicker.changed();}">' +
        '<input type="text" data-text="1"' + attrs + ' maxlength="6" value="' + esc(val) +
        '" autocomplete="off" spellcheck="false" oninput="CommandPicker.changed()"></span>';
    }
    if (isText(p))
      return '<input type="text" data-text="1"' + attrs + ' maxlength="' + p.len + '" value="' + esc(val) +
        '" autocomplete="off" spellcheck="false" oninput="CommandPicker.changed()">';
    return '<input type="number" inputmode="' + (p.min < 0 ? 'text' : 'numeric') + '"' + attrs + ' min="' + p.min + '" max="' + p.max +
      '" value="' + esc(val) + '"' + (p.o ? ' placeholder="leave out"' : '') + ' oninput="CommandPicker.changed()">';
  }

  function hint(p) {
    if (isChoice(p)) return '';
    if (p.rgb) return 'RRGGBB hex' + (p.o ? ', optional' : '');
    if (isText(p)) return 'up to ' + p.len + ', ' + describeChars(p.chars);
    return p.min + '\u2013' + p.max + (p.unit ? ' ' + p.unit : '') + (p.o ? ', optional' : '');
  }

  function row(p, key, val) {
    return '<label class="pk-row" for="pk-f-' + esc(key) + '"><span class="pk-lbl">' + esc(p.n) +
      (hint(p) ? '<span class="pk-hint">' + esc(hint(p)) + '</span>' : '') + '</span>' + field(p, key, val) + '</label>';
  }

  function draw() {
    var root = document.getElementById(ui.host);
    if (!root) return;
    if (!ui.open) {
      root.innerHTML = '<button type="button" class="pk-open" onclick="CommandPicker.open()">&#9776; Build from library</button>' +
        (ui.note ? '<div class="pk-note">' + esc(ui.note) + '</div>' : '');
      return;
    }
    if (!ui.sel) {
      root.innerHTML = '<div class="pk"><div class="pk-head"><span class="pk-title">Build from library</span>' +
        '<button type="button" class="pk-x" onclick="CommandPicker.close()" title="Edit as text">Edit as text</button></div>' +
        '<div class="pk-desc">No command library devices are enabled. Enable devices in <a href="/config/library" style="color:var(--accent);text-decoration:underline">Command Library</a>.</div></div>';
      return;
    }
    var dev = device(ui.sel.dev), cmd = command(dev, ui.sel.cmd), mine = ui.ctx.mine || [];
    var h = '<div class="pk"><div class="pk-head"><span class="pk-title">Build from library</span>' +
      '<button type="button" class="pk-x" onclick="CommandPicker.close()" title="Edit as text">Edit as text</button></div>';
    h += '<label class="pk-row" for="pk-dev"><span class="pk-lbl">Device</span><select id="pk-dev" onchange="CommandPicker.setDevice(this.value)">';
    listed().forEach(function (id) {
      h += '<option value="' + id + '"' + (id === dev.id ? ' selected' : '') + '>' + esc(device(id).name) + '</option>';
    });
    h += '</select></label>';
    if (mine.length && mine.length < order().length)
      h += '<div class="pk-row"><span></span><label class="pk-all"><input type="checkbox"' + (ui.showAll ? ' checked' : '') +
        ' onchange="CommandPicker.setShowAll(this.checked)">Show all devices</label></div>';
    h += '<label class="pk-row" for="pk-cmd"><span class="pk-lbl">Action</span><select id="pk-cmd" onchange="CommandPicker.setCommand(this.value)">';
    var hasGroups = dev.cmds.some(function (c) { return !!c.group; });
    if (hasGroups) {
      var gOrder = [], gMap = {};
      dev.cmds.forEach(function (c) {
        var g = c.group || 'Other';
        if (!gMap[g]) { gMap[g] = []; gOrder.push(g); }
        gMap[g].push(c);
      });
      gOrder.forEach(function (g) {
        h += '<optgroup label="' + esc(g) + '">';
        gMap[g].forEach(function (c) {
          h += '<option value="' + c.id + '"' + (c.id === cmd.id ? ' selected' : '') + '>' + esc(c.option || c.name) + '</option>';
        });
        h += '</optgroup>';
      });
    } else {
      dev.cmds.forEach(function (c) {
        h += '<option value="' + c.id + '"' + (c.id === cmd.id ? ' selected' : '') + '>' + esc(c.option || c.name) + '</option>';
      });
    }
    h += '</select></label>';
    if (cmd.destructive) {
      h += '<div class="pk-flag pk-flag-d">Destructive command &mdash; affects saved state or safety.</div>';
    } else if (cmd.admin) {
      h += '<div class="pk-flag pk-flag-a">Admin / expert command.</div>';
    }
    h += '<div class="pk-desc">' + esc(cmd.desc) + '</div>';
    params(dev, cmd).forEach(function (p) { h += row(p, p.k, ui.sel.vals[p.k]); });
    if (routable(dev) && (ui.sel.via || (ui.ctx.hidden || []).indexOf('wcb') < 0)) {
      h += '<label class="pk-row" for="pk-via"><span class="pk-lbl">Sent</span><select id="pk-via" onchange="CommandPicker.setVia(this.value===\'wcb\')">' +
        '<option value="direct"' + (ui.sel.via ? '' : ' selected') + '>As is</option>' +
        '<option value="wcb"' + (ui.sel.via ? ' selected' : '') + '>Through a WCB serial port</option></select></label>';
      if (ui.sel.via) {
        var v = viaCommand();
        params(v.dev, v.cmd).forEach(function (p) {
          if (p.k !== 's') h += row(p, 'via.' + p.k, ui.sel.via[p.k]);
        });
      }
    }
    h += '<div id="pk-out"></div>';
    if (dev.note) h += '<div class="pk-src">' + esc(dev.note) + '</div>';
    root.innerHTML = h + '</div>';
    drawOutput();
  }

  function drawOutput() {
    var out = document.getElementById('pk-out');
    if (!out) return;
    var errs = problems(ui.sel), h = '';
    if (errs.length) {
      h = errs.map(function (e) { return '<div class="pk-err">' + esc(e) + '</div>'; }).join('');
    } else {
      var s = build(ui.sel), lines = delimiterSplit(s, ui.ctx.delim);
      if (lines) {
        h = '<div class="pk-warn">This droid ends a command at every <code>' + esc(ui.ctx.delim) +
          '</code> (General &rarr; Delimiter), so this goes out as ' + lines.length + ' lines: ' +
          lines.map(function (l) { return '<code>' + (l ? esc(l) : '(empty)') + '</code>'; }).join(' ') +
          '. Change the delimiter to a character this device doesn\'t use.</div>';
      }
    }
    out.innerHTML = h;
  }

  return {
    // logic
    devices: devices, device: device, command: command, params: params,
    defaults: defaults, check: check, fill: fill, match: match, build: build,
    problems: problems, parse: parse, routable: routable, configured: configured,
    disabledDevices: disabledDevices, isDeviceEnabled: isDeviceEnabled,
    formatDisabledDevices: formatDisabledDevices,
    inUse: inUse, delimiterSplit: delimiterSplit, MAX_LEN: MAX_LEN,
    formatDuration: formatDuration, setCapiBoards: setCapiBoards, capiDeviceIds: capiDeviceIds,
    // form
    attach: attach, open: open, close: close, rawEdited: rawEdited, problem: problem,
    setShowAll: setShowAll, setDevice: setDevice, setCommand: setCommand, setVia: setVia,
    changed: changed
  };
})();
