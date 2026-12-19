// capi-action.js -- the "Board Commands" button and gesture action on the
// Controllers page.
//
// The action is type 18 (include/button_capi.h). In /api/config it reads
// {t:18, x:SLOT[, b:BOARD, c:CMD]}: b is the board ID and c is the command
// string. It saves as "18,0,<board>,<cmd>".
//
// Plain functions with no DOM, so scripts/test_capi_action.mjs runs them
// under Node. The page wires them to its selects.
var CapiAction = (function () {
  'use strict';

  var TYPE = 18;
  var PREFIX = 'capi:';

  function esc(s) {
    return String(s === undefined || s === null ? '' : s)
      .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }

  function isCapi(act) { return !!act && act.t === TYPE; }
  function boardOf(act) { return isCapi(act) && act.b ? String(act.b) : ''; }
  function cmdOf(act) { return isCapi(act) && act.c ? String(act.c) : ''; }

  function selectVal(act) {
    var b = boardOf(act);
    return b ? PREFIX + b : '';
  }

  function isSelectVal(val) {
    return typeof val === 'string' && val.indexOf(PREFIX) === 0 && val.length > PREFIX.length;
  }

  function boardFromSelectVal(val) {
    return isSelectVal(val) ? val.slice(PREFIX.length) : '';
  }

  function value(boardId, cmd) {
    return TYPE + ',0,' + boardId + ',' + cmd;
  }

  function formatDuration(ms) {
    if (ms < 1000) return ms + ' ms';
    return (ms % 1000 === 0 ? String(ms / 1000) : (ms / 1000).toFixed(1)) + ' s';
  }

  function findBoard(boards, boardId) {
    var list = boards || [];
    for (var i = 0; i < list.length; i++) {
      if (list[i] && list[i].id === boardId) return list[i];
    }
    return null;
  }

  function findCommand(board, cmd) {
    var cmds = (board && board.commands) || [];
    for (var i = 0; i < cmds.length; i++) {
      if (cmds[i] && cmds[i].cmd === cmd) return cmds[i];
    }
    return null;
  }

  function linkText(b) {
    if (!b) return '';
    if (b.link === 'main') return 'main serial port';
    if (b.link === 'mesh') return b.node != null ? 'WCB mesh, node ' + b.node : 'WCB mesh';
    if (b.link === 'can') return b.node != null ? 'CAN node ' + b.node : 'CAN bus';
    return '';
  }

  function opt(v, label, sel) {
    return '<option value="' + esc(v) + '"' + (String(sel) === String(v) ? ' selected' : '') + '>' + esc(label) + '</option>';
  }

  // Builds <optgroup label="Board Commands"> with one option per registered
  // board that declares commands, plus an offline entry if `sel` still points
  // at a board that isn't present right now.
  function boardOptions(boards, sel) {
    var h = '';
    var seen = {};
    (boards || []).forEach(function (b) {
      if (!b || !b.id || !(b.commands || []).length) return;
      seen[b.id] = true;
      var label = (b.name && b.name !== b.id) ? (b.id + ' \u2014 ' + b.name + '\u2026') : (b.id + '\u2026');
      h += opt(PREFIX + b.id, label, sel);
    });
    if (isSelectVal(sel)) {
      var missing = boardFromSelectVal(sel);
      if (!seen[missing]) {
        var mb = findBoard(boards, missing);
        var mlabel = mb && mb.name && mb.name !== mb.id
          ? (missing + ' \u2014 ' + mb.name + ' (offline)\u2026')
          : (missing + ' (offline)\u2026');
        h += opt(sel, mlabel, sel);
      }
    }
    return h ? '<optgroup label="Board Commands">' + h + '</optgroup>' : '';
  }

  function fillTemplate(cmdObj, vals) {
    if (!cmdObj || !cmdObj.cmd) return '';
    var args = Array.isArray(cmdObj.args) ? cmdObj.args : [];
    if (!args.length) return cmdObj.cmd;
    var byName = {};
    args.forEach(function (a) { if (a && a.name) byName[a.name] = a; });
    return String(cmdObj.cmd).replace(/\{([A-Za-z0-9_-]+)\}/g, function (_, k) {
      if (vals && vals[k] !== undefined && vals[k] !== null && vals[k] !== '') return String(vals[k]);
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

  function flagTags(c) {
    var tags = [];
    if (c && c.admin) tags.push('[Admin]');
    if (c && c.destructive) tags.push('[Destructive]');
    if (c && (c.template || (c.args && c.args.length))) tags.push('[Template]');
    return tags.length ? (' ' + tags.join(' ')) : '';
  }

  // Options for the board's command sub-select. Keeps a saved command even if
  // the board is offline or no longer lists it.
  function commandOptions(boards, boardId, curCmd) {
    var sel = curCmd || '';
    var h = opt('', 'Choose a command\u2026', sel);
    var b = findBoard(boards, boardId);
    if (sel && !findCommand(b, sel)) {
      h += opt(sel, sel + ' (not in current list)', sel);
    }
    var cmds = (b && b.commands) || [];
    function renderOpt(c) {
      var d = String(c.desc || '').trim();
      var dur = (c.duration_ms != null && c.duration_ms > 0) ? ' (' + formatDuration(c.duration_ms) + ')' : '';
      var tags = flagTags(c);
      var label = d ? (c.cmd + tags + ' \u2014 ' + d + dur) : (c.cmd + tags + dur);
      return opt(c.cmd, label, sel);
    }
    var hasGroups = cmds.some(function (c) { return !!c.group; });
    if (hasGroups) {
      var order = [], map = {};
      cmds.forEach(function (c) {
        var g = c.group || 'Other';
        if (!map[g]) { map[g] = []; order.push(g); }
        map[g].push(c);
      });
      order.forEach(function (g) {
        h += '<optgroup label="' + esc(g) + '">';
        map[g].forEach(function (c) { h += renderOpt(c); });
        h += '</optgroup>';
      });
    } else {
      cmds.forEach(function (c) { h += renderOpt(c); });
    }
    return h;
  }

  // Helper note beneath the command picker when everything looks healthy.
  function note(boards, boardId, curCmd) {
    if (!curCmd) return '';
    var b = findBoard(boards, boardId);
    if (!b || b.status === 'not reporting') return '';
    var c = findCommand(b, curCmd);
    if (!c) return '';
    var parts = [];
    if (c.destructive) parts.push('Destructive');
    else if (c.admin) parts.push('Admin');
    if (c.group) parts.push(c.group);
    if (c.desc) parts.push(String(c.desc).trim());
    if (c.duration_ms != null && c.duration_ms > 0) parts.push(formatDuration(c.duration_ms));
    var link = linkText(b);
    if (link) parts.push('via ' + link);
    return parts.join(' \u00b7 ');
  }

  // Warning why a saved CAPI board command might not run, or ''.
  function why(boards, boardId, curCmd) {
    if (!boardId) return '';
    var b = findBoard(boards, boardId);
    if (!b) {
      return boardId + ' isn\u2019t registered or hasn\u2019t loaded yet' +
        (curCmd ? ' \u2014 pressing this will still try to send ' + curCmd + '.' : '.');
    }
    if (b.status === 'not reporting') {
      return boardId + ' isn\u2019t reporting right now' +
        (curCmd ? ' \u2014 pressing this will still try to send ' + curCmd + '.' : '.');
    }
    if (b.loading && !b.loaded) return 'Reading ' + boardId + '\u2019s command list\u2026';
    if (curCmd && b.loaded && !findCommand(b, curCmd)) {
      return boardId + ' didn\u2019t list \u201c' + curCmd + '\u201d \u2014 pressing this will still send it.';
    }
    return '';
  }

  return {
    TYPE: TYPE,
    isCapi: isCapi,
    boardOf: boardOf,
    cmdOf: cmdOf,
    selectVal: selectVal,
    isSelectVal: isSelectVal,
    boardFromSelectVal: boardFromSelectVal,
    fillTemplate: fillTemplate,
    value: value,
    formatDuration: formatDuration,
    findBoard: findBoard,
    findCommand: findCommand,
    boardOptions: boardOptions,
    commandOptions: commandOptions,
    note: note,
    why: why
  };
})();
