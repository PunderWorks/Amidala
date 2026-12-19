// capi-telem-params-ui.js — pure, DOM-free HTML helpers for CapabilitiesAPI
// TELEM v1 (live telemetry & F/W badges) and PARAM v1 (typed board settings).
(function (root) {
  'use strict';

  function esc(s) {
    return String(s == null ? '' : s)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;');
  }

  function groupItems(list) {
    var order = [];
    var map = {};
    (list || []).forEach(function (it) {
      var g = it.group || 'General';
      if (!map[g]) { map[g] = []; order.push(g); }
      map[g].push(it);
    });
    return { order: order, map: map };
  }

  function renderTelemHtml(telemData) {
    var boards = (telemData && Array.isArray(telemData.boards)) ? telemData.boards : [];
    if (!boards.length) {
      return '<div class="empty">No boards reporting telemetry yet.</div>';
    }
    var h = '';
    boards.forEach(function (b) {
      var online = (b.status === 'reporting' || b.status === 'ok');
      var title = b.id + (b.name && b.name !== b.id ? ' \u2014 ' + b.name : '');
      var bidJs = esc(JSON.stringify(String(b.id)));
      h += '<div class="tp-board">';
      h += '<div class="tp-head"><span><strong>' + esc(title) + '</strong>' +
           (b.faults ? ' <span class="tp-pill tp-bad">' + b.faults + ' fault' + (b.faults === 1 ? '' : 's') + '</span>' : '') +
           (b.warnings ? ' <span class="tp-pill tp-warn">' + b.warnings + ' warn</span>' : '') +
           '</span><button class="tp-btn"' + (online ? '' : ' disabled') +
           ' onclick="telemPoll(' + bidJs + ')">Poll</button></div>';
      var chs = Array.isArray(b.channels) ? b.channels : [];
      if (!chs.length) {
        h += '<div class="empty">' + (b.loading ? 'Reading telemetry\u2026' : 'No telemetry channels.') + '</div>';
      } else {
        var g = groupItems(chs);
        g.order.forEach(function (gn) {
          h += '<div class="tp-grp">' + esc(gn) + '</div><div class="tp-grid">';
          g.map[gn].forEach(function (c) {
            var cls = c.fault ? 'tp-cell tp-fault' : (c.warn ? 'tp-cell tp-warning' : 'tp-cell');
            var val = c.type === 'bool' ? (c.value === '1' || c.value === 'true' ? 'Yes' : 'No')
                    : (c.value + (c.unit ? ' ' + c.unit : ''));
            h += '<div class="' + cls + '"><div class="tp-lbl">' + esc(c.label || c.key) +
                 (c.fault ? ' <span class="tp-pill tp-bad">F</span>' : '') +
                 (c.warn ? ' <span class="tp-pill tp-warn">W</span>' : '') +
                 '</div><div class="tp-val">' + esc(val) + '</div></div>';
          });
          h += '</div>';
        });
      }
      h += '</div>';
    });
    return h;
  }

  function renderParamInput(boardId, online, p) {
    var bidJs = esc(JSON.stringify(String(boardId)));
    var idx = Number(p.index);
    var dis = (!online || p.readonly) ? ' disabled' : '';
    if (p.type === 'bool') {
      var on = (p.value === '1' || p.value === 'true');
      return '<select class="tp-inp"' + dis + ' onchange="paramSet(' + bidJs + ',' + idx + ',this.value)">' +
             '<option value="0"' + (!on ? ' selected' : '') + '>Off</option>' +
             '<option value="1"' + (on ? ' selected' : '') + '>On</option></select>';
    }
    if (p.type === 'enum') {
      var opts = Array.isArray(p.options) ? p.options : [];
      var s = '<select class="tp-inp"' + dis + ' onchange="paramSet(' + bidJs + ',' + idx + ',this.value)">';
      opts.forEach(function (o) {
        s += '<option value="' + esc(o) + '"' + (String(o) === String(p.value) ? ' selected' : '') + '>' + esc(o) + '</option>';
      });
      if (!opts.length || opts.indexOf(p.value) < 0) {
        s += '<option value="' + esc(p.value) + '" selected>' + esc(p.value) + '</option>';
      }
      return s + '</select>';
    }
    if (p.type === 'int') {
      var mm = (p.min != null ? ' min="' + p.min + '"' : '') + (p.max != null ? ' max="' + p.max + '"' : '');
      return '<input class="tp-inp" type="number"' + mm + ' value="' + esc(p.value) + '"' + dis +
             ' onchange="paramSet(' + bidJs + ',' + idx + ',this.value)">';
    }
    return '<input class="tp-inp" type="text" maxlength="16" value="' + esc(p.value) + '"' + dis +
           ' onchange="paramSet(' + bidJs + ',' + idx + ',this.value)">';
  }

  function renderParamsHtml(paramsData, showAdmin) {
    var boards = (paramsData && Array.isArray(paramsData.boards)) ? paramsData.boards : [];
    if (!boards.length) {
      return '<div class="empty">No boards expose configurable parameters yet.</div>';
    }
    var h = '';
    boards.forEach(function (b) {
      var online = (b.status === 'reporting' || b.status === 'ok');
      var title = b.id + (b.name && b.name !== b.id ? ' \u2014 ' + b.name : '');
      var bidJs = esc(JSON.stringify(String(b.id)));
      h += '<div class="tp-board">';
      h += '<div class="tp-head"><span><strong>' + esc(title) + '</strong>' +
           (b.unsaved ? ' <span class="tp-pill tp-warn">unsaved</span>' : '') +
           '</span><span class="c-acts">' +
           '<button class="tp-btn"' + (online ? '' : ' disabled') + ' onclick="paramSave(' + bidJs + ')">Save</button>' +
           '<button class="tp-btn"' + (online ? '' : ' disabled') + ' onclick="paramReset(' + bidJs + ',\'*\')">Reset All</button>' +
           '<button class="tp-btn"' + (online ? '' : ' disabled') + ' onclick="paramRefresh(' + bidJs + ')">Refresh</button>' +
           '</span></div>';
      if (b.lastOp && b.lastOp.ok === false && b.lastOp.error) {
        h += '<div class="alert warn">' + esc(b.lastOp.error) + '</div>';
      }
      var list = (Array.isArray(b.params) ? b.params : []).filter(function (p) {
        return showAdmin || !p.admin;
      });
      if (!list.length) {
        h += '<div class="empty">' + (b.loading ? 'Reading settings\u2026' : 'No visible parameters.') + '</div>';
      } else {
        var g = groupItems(list);
        g.order.forEach(function (gn) {
          h += '<div class="tp-grp">' + esc(gn) + '</div>';
          g.map[gn].forEach(function (p) {
            var badges = [];
            if (p.readonly) badges.push('<span class="tp-pill">RO</span>');
            if (p.admin) badges.push('<span class="tp-pill tp-warn">Admin</span>');
            if (p.rebootRequired) badges.push('<span class="tp-pill tp-warn">Reboot</span>');
            var range = (p.type === 'int' && (p.min != null || p.max != null))
              ? (' (' + (p.min != null ? p.min : '') + '\u2013' + (p.max != null ? p.max : '') + ')') : '';
            h += '<div class="tp-prow"><label class="tp-plbl">' + esc(p.label || p.key) + esc(range) +
                 (badges.length ? ' ' + badges.join(' ') : '') + '</label>' +
                 '<span class="tp-pctl">' + renderParamInput(b.id, online, p) +
                 (!p.readonly ? '<button class="tp-btn"' + (online ? '' : ' disabled') +
                   ' onclick="paramReset(' + bidJs + ',' + Number(p.index) + ')">Reset</button>' : '') +
                 '</span></div>';
          });
        });
      }
      h += '</div>';
    });
    return h;
  }

  var api = {
    renderTelemHtml: renderTelemHtml,
    renderParamsHtml: renderParamsHtml
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  if (root) root.CapiTelemParamsUI = api;
})(typeof window !== 'undefined' ? window : null);
