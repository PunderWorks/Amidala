// axes-ui.js -- Pure HTML/formatting helpers for the Droid Control "Axes" tab
// (Capabilities API AXIS v1). Zero DOM dependencies so scripts/test_axes_ui.mjs
// runs directly under Node.
var AxesUI = (function () {
  'use strict';

  function esc(s) {
    return String(s == null ? '' : s).replace(/[&<>"']/g, function (c) {
      return {'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[c];
    });
  }

  function hasAxes(data) {
    var boards = (data && data.boards) || [];
    return boards.some(function (b) { return b && Array.isArray(b.axes) && b.axes.length > 0; });
  }

  function unitSuffix(unit) {
    if (!unit || unit === 'unknown') return '';
    if (unit === 'pct') return '%';
    if (unit === 'deg') return '\u00b0';
    return ' ' + unit;
  }

  function nudgeStep(unit, min, max) {
    if (unit === 'deg') return 15;
    if (unit === 'pct') return 10;
    var span = Math.abs((Number(max) || 0) - (Number(min) || 0));
    if (span >= 1000) return Math.round(span / 20);
    if (span >= 20) return Math.max(1, Math.round(span / 10));
    return 1;
  }

  function stateClass(state) {
    if (state === 'fault') return 'ax-bad';
    if (state === 'moving' || state === 'homing' || state === 'spinning') return 'ax-run';
    if (state === 'unhomed') return 'ax-warn';
    return 'ax-ok';
  }

  function formatPos(a) {
    if (a.pos == null) return '\u2014';
    return String(a.pos) + unitSuffix(a.unit);
  }

  function renderAxisCard(boardId, a, stopped) {
    var bid = esc(boardId);
    var name = esc(a.label || ('Axis #' + a.index));
    var st = esc(a.state || 'unknown');
    var u = unitSuffix(a.unit);
    var min = Number(a.min) || 0;
    var max = Number(a.max) || 0;
    var mid = Math.round((min + max) / 2);
    var cur = a.pos != null ? Number(a.pos) : min;
    var disabledMove = (a.managed || stopped) ? ' disabled' : '';
    var step = nudgeStep(a.unit, min, max);
    var metaParts = [];
    if (a.group) metaParts.push(esc(a.group));
    metaParts.push(min + '\u2013' + max + esc(u));
    if (a.managed) metaParts.push('managed by board');

    var h = '<div class="ax-card">';
    h += '<div class="ax-head"><div><div class="ax-name">' + name + '</div>';
    h += '<div class="ax-meta">' + metaParts.join(' · ') + '</div></div>';
    h += '<div class="ax-pos-wrap"><span class="ax-pos">' + esc(formatPos(a)) + '</span>';
    h += '<span class="ax-badge ' + stateClass(a.state) + '">' + st + '</span></div></div>';

    if (!a.managed) {
      h += '<div class="ax-slider-row">';
      h += '<input type="range" class="ax-slider" min="' + min + '" max="' + max + '" value="' + cur + '"' + disabledMove
        + ' oninput="axisSlideVal(this,\'' + bid + '\',' + a.index + ',\'' + esc(u) + '\')"'
        + ' onchange="axisMove(\'' + bid + '\',' + a.index + ',this.value)">';
      h += '<span class="ax-sval" id="ax-sv-' + bid + '-' + a.index + '">' + cur + esc(u) + '</span>';
      h += '</div>';

      h += '<div class="ax-btn-row">';
      h += '<button class="grid-btn ax-btn"' + disabledMove + ' onclick="axisMove(\'' + bid + '\',' + a.index + ',' + min + ')">Min (' + min + esc(u) + ')</button>';
      h += '<button class="grid-btn ax-btn"' + disabledMove + ' onclick="axisMove(\'' + bid + '\',' + a.index + ',' + mid + ')">Mid</button>';
      h += '<button class="grid-btn ax-btn"' + disabledMove + ' onclick="axisMove(\'' + bid + '\',' + a.index + ',' + max + ')">Max (' + max + esc(u) + ')</button>';
      h += '</div>';

      if (a.canRel || a.canVel || a.canHome) {
        h += '<div class="ax-btn-row">';
        if (a.canRel) {
          h += '<button class="grid-btn ax-btn"' + disabledMove + ' onclick="axisRel(\'' + bid + '\',' + a.index + ',-' + step + ')">-' + step + esc(u) + '</button>';
          h += '<button class="grid-btn ax-btn"' + disabledMove + ' onclick="axisRel(\'' + bid + '\',' + a.index + ',' + step + ')">+' + step + esc(u) + '</button>';
        }
        if (a.canVel) {
          h += '<button class="grid-btn ax-btn"' + disabledMove + ' onclick="axisVel(\'' + bid + '\',' + a.index + ',-50)">Rev</button>';
          h += '<button class="grid-btn ax-btn" onclick="axisVel(\'' + bid + '\',' + a.index + ',0)">0</button>';
          h += '<button class="grid-btn ax-btn"' + disabledMove + ' onclick="axisVel(\'' + bid + '\',' + a.index + ',50)">Fwd</button>';
        }
        if (a.canHome) {
          h += '<button class="grid-btn ax-btn"' + disabledMove + ' onclick="axisHome(\'' + bid + '\',\'' + a.index + '\')">Home</button>';
        }
        h += '<button class="grid-btn ax-btn ax-stop" onclick="axisStop(\'' + bid + '\',\'' + a.index + '\')">Stop</button>';
        h += '</div>';
      } else {
        h += '<div class="ax-btn-row"><button class="grid-btn ax-btn ax-stop" onclick="axisStop(\'' + bid + '\',\'' + a.index + '\')">Stop</button></div>';
      }
    } else {
      h += '<div class="ax-btn-row"><button class="grid-btn ax-btn ax-stop" onclick="axisStop(\'' + bid + '\',\'' + a.index + '\')">Stop</button></div>';
    }

    h += '</div>';
    return h;
  }

  function renderAxesHtml(data) {
    var boards = (data && data.boards) || [];
    var stopped = !!(data && data.stopped);
    var h = '<div class="ctrl-section">';
    if (stopped) {
      h += '<div class="ax-alert">Motion stopped' + (data.stop_reason ? ': ' + esc(data.stop_reason) : '') + '. Only Stop commands are allowed until resumed.</div>';
    }
    if (!hasAxes(data)) {
      h += '<div class="empty-note">No registered daughter boards report axes. Register an AXIS-capable board on the <a href="/network">Network</a> page.</div></div>';
      return h;
    }
    boards.forEach(function (b) {
      if (!b || !b.id) return;
      var axes = b.axes || [];
      if (!axes.length) return;
      var bid = esc(b.id);
      var off = b.status !== 'reporting';
      h += '<div class="cat-hdr ax-board-hdr"><span>' + esc(b.name ? (b.id + ' — ' + b.name) : b.id)
        + (off ? ' (offline)' : '') + '</span>';
      h += '<span class="ax-hdr-btns">';
      h += '<button class="grid-btn ax-btn"' + (stopped || off ? ' disabled' : '') + ' onclick="axisHome(\'' + bid + '\',\'*\')">Home All</button>';
      h += '<button class="grid-btn ax-btn ax-stop" onclick="axisStop(\'' + bid + '\',\'*\')">Stop All</button>';
      h += '</span></div>';
      if (b.lastOp && !b.lastOp.ok && b.lastOp.error) {
        h += '<div class="ax-alert">' + esc(b.lastOp.error) + '</div>';
      }
      axes.forEach(function (a) {
        h += renderAxisCard(b.id, a, stopped || off);
      });
    });
    h += '</div>';
    return h;
  }

  return {
    hasAxes: hasAxes,
    unitSuffix: unitSuffix,
    nudgeStep: nudgeStep,
    formatPos: formatPos,
    renderAxisCard: renderAxisCard,
    renderAxesHtml: renderAxesHtml
  };
})();
