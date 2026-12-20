// lights-ui.js — pure, DOM-free rendering helpers for the Droid Control Lights tab.
// Works both as a browser global (window.LightsUI) and in Node tests (module.exports).
(function (root) {
  'use strict';

  var SWATCHES = [
    { hex: 'FFFFFF', label: 'White' },
    { hex: 'FF2D2D', label: 'Red' },
    { hex: 'FF9500', label: 'Amber' },
    { hex: '30D158', label: 'Green' },
    { hex: '0A84FF', label: 'Blue' },
    { hex: '64D2FF', label: 'Cyan' },
    { hex: 'BF5AF2', label: 'Violet' }
  ];

  function esc(s) {
    return String(s == null ? '' : s)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;');
  }

  function hasLights(data) {
    if (!data || !Array.isArray(data.boards)) return false;
    return data.boards.length > 0;
  }

  function formatColor(hex) {
    if (hex == null || hex === '') return null;
    var s = String(hex).replace(/^#/, '').toUpperCase();
    return /^[0-9A-F]{6}$/.test(s) ? s : null;
  }

  function stateBadgeClass(state) {
    if (state === 'on') return 'lt-badge lt-on';
    if (state === 'fault') return 'lt-badge lt-bad';
    return 'lt-badge';
  }

  function renderZoneCard(boardId, online, z) {
    var idx = Number(z.index);
    var label = z.label || ('Zone ' + idx);
    var meta = [];
    if (z.group) meta.push(z.group);
    if (z.canColor) meta.push('RGB');
    if (z.canBright) meta.push('Dim');
    if (z.canMode && z.modeCount > 0) meta.push(z.modeCount + ' modes');
    var state = z.state || 'unknown';
    var isOn = (state === 'on');
    var bright = z.brightness != null ? Math.max(0, Math.min(100, Number(z.brightness))) : 100;
    var hex = formatColor(z.color) || 'FFFFFF';
    var dis = online ? '' : ' disabled';
    var bidJs = esc(JSON.stringify(String(boardId)));

    var h = '<div class="lt-card">';
    h += '<div class="lt-head">';
    h += '<div><div class="lt-name">' + esc(label) + '</div>';
    if (meta.length) h += '<div class="lt-meta">' + esc(meta.join(' \u00b7 ')) + '</div>';
    h += '</div>';
    h += '<div class="lt-state-wrap">';
    if (z.canColor && z.color) {
      h += '<span class="lt-dot" style="background:#' + esc(hex) + '" title="#' + esc(hex) + '"></span>';
    }
    h += '<span class="' + stateBadgeClass(state) + '">' + esc(state) + '</span>';
    h += '</div></div>';

    if (z.canPower) {
      h += '<div class="lt-btn-row">';
      h += '<button class="grid-btn lt-btn' + (isOn ? ' lt-active' : '') + '"' + dis +
           ' onclick="lightPower(' + bidJs + ',' + idx + ',1)">On</button>';
      h += '<button class="grid-btn lt-btn' + (state === 'off' ? ' lt-active' : '') + '"' + dis +
           ' onclick="lightPower(' + bidJs + ',' + idx + ',0)">Off</button>';
      h += '</div>';
    }

    if (z.canBright) {
      var valId = 'lt-bval-' + esc(boardId) + '-' + idx;
      h += '<div class="lt-slider-row">';
      h += '<span class="lt-lbl">Bright</span>';
      h += '<input class="lt-slider" type="range" min="0" max="100" value="' + bright + '"' + dis +
           ' oninput="document.getElementById(\'' + valId + '\').textContent=this.value+\'%\'"' +
           ' onchange="lightBright(' + bidJs + ',' + idx + ',this.value)">';
      h += '<span class="lt-sval" id="' + valId + '">' + bright + '%</span>';
      h += '</div>';
    }

    if (z.canColor) {
      var cId = 'lt-col-' + esc(boardId) + '-' + idx;
      h += '<div class="lt-color-row">';
      h += '<span class="lt-lbl">Color</span>';
      h += '<input class="lt-picker" type="color" id="' + cId + '" value="#' + esc(hex) + '"' + dis +
           ' onchange="lightColor(' + bidJs + ',' + idx + ',this.value)">';
      h += '<span class="lt-hex">#' + esc(hex) + '</span>';
      h += '<div class="lt-swatches">';
      SWATCHES.forEach(function (sw) {
        h += '<button class="lt-swatch" type="button" title="' + esc(sw.label) + '" style="background:#' +
             sw.hex + '"' + dis + ' onclick="lightColor(' + bidJs + ',' + idx + ',\'' + sw.hex + '\')"></button>';
      });
      h += '</div></div>';
    }

    if (z.canMode) {
      var modes = Array.isArray(z.modes) ? z.modes : [];
      h += '<div class="lt-btn-row">';
      modes.forEach(function (m) {
        var active = (z.mode != null && Number(z.mode) === Number(m.index)) ? ' lt-active' : '';
        h += '<button class="grid-btn lt-btn' + active + '"' + dis +
             ' onclick="lightMode(' + bidJs + ',' + idx + ',' + Number(m.index) + ')">' +
             esc(m.label || ('Mode ' + m.index)) + '</button>';
      });
      if (z.canRandom) {
        h += '<button class="grid-btn lt-btn"' + dis +
             ' onclick="lightMode(' + bidJs + ',' + idx + ',\'R\')">Random</button>';
      }
      h += '</div>';
    }

    h += '</div>';
    return h;
  }

  function renderLightsHtml(data) {
    // .ctrl-section is Droid Control's centred column; every tab's HTML sits in it.
    if (!hasLights(data)) {
      return '<div class="ctrl-section"><div class="empty-note">No lighting boards detected yet. Boards reporting the <code>LIGHT</code> capability will appear here automatically.</div></div>';
    }
    var h = '<div class="ctrl-section">';
    data.boards.forEach(function (b) {
      var online = (b.status === 'reporting' || b.status === 'ok');
      var title = b.id + (b.name && b.name !== b.id ? ' \u2014 ' + b.name : '');
      var bidJs = esc(JSON.stringify(String(b.id)));
      h += '<div class="cat-hdr lt-board-hdr"><span>' + esc(title) + (online ? '' : ' (offline)') + '</span>';
      h += '<div class="lt-hdr-btns">';
      h += '<button class="grid-btn lt-btn"' + (online ? '' : ' disabled') +
           ' onclick="lightPower(' + bidJs + ',\'*\',1)">All On</button>';
      h += '<button class="grid-btn lt-btn lt-blackout"' + (online ? '' : ' disabled') +
           ' onclick="lightPower(' + bidJs + ',\'*\',0)">Blackout</button>';
      h += '</div></div>';
      if (b.lastOp && b.lastOp.ok === false && b.lastOp.error) {
        h += '<div class="lt-alert">' + esc(b.lastOp.error) + '</div>';
      }
      var zones = Array.isArray(b.zones) ? b.zones : [];
      if (!zones.length) {
        h += '<div class="empty-note">' + (b.loading ? 'Loading lighting zones\u2026' : 'No lighting zones reported.') + '</div>';
      } else {
        zones.forEach(function (z) {
          h += renderZoneCard(b.id, online, z);
        });
      }
    });
    return h + '</div>';
  }

  var api = {
    SWATCHES: SWATCHES,
    hasLights: hasLights,
    formatColor: formatColor,
    renderLightsHtml: renderLightsHtml
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  if (root) root.LightsUI = api;
})(typeof window !== 'undefined' ? window : null);
