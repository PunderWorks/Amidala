// capi-boards.js -- the "Daughter boards" section of the Network page (#361):
// boards that speak the Capabilities API (PunderWorks/CapabilitiesAPI), found
// by a roll call on the main serial port and the WCB mesh, from GET /api/capi
// (include/capi_hub.h writes it).
//
// Plain functions with no DOM, so scripts/test_capi_boards.mjs runs them
// under Node. The page puts the HTML they return in place.
var CapiBoards = (function () {
  'use strict';

  function esc(s) {
    return String(s == null ? '' : s).replace(/[&<>"']/g, function (c) {
      return {'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[c];
    });
  }

  // A board's status: [css class, text].
  function status(b) {
    switch (b.status) {
      case 'reporting': return ['st-ok', 'reporting'];
      case 'not reporting': return ['st-bad', 'not reporting'];
      case 'duplicate': return ['st-bad', 'two boards use this ID'];
      default: return ['st-warn', 'not heard yet'];
    }
  }

  // Which of Amidala's links the board answered on.
  function link(b) {
    if (b.link === 'mesh') return b.node != null ? 'WCB mesh, node ' + b.node : 'WCB mesh';
    if (b.link === 'main') return 'main serial port';
    if (b.link === 'can') return b.node != null ? 'CAN node ' + b.node : 'CAN bus';
    return '—';
  }

  // Names for the capabilities the spec defines; anything else as it's named.
  var CAP_NAMES = {
    SERVO: 'servos',
    CMD: 'commands',
    SYS: 'system',
    LIGHT: 'lights',
    AXIS: 'axes',
    TELEM: 'telemetry',
    PARAM: 'settings',
    OTA: 'Wi-Fi update',
    CANFW: 'CAN update',
    WIFIAP: 'Wi-Fi AP'
  };

  function hasCap(b, name) {
    return !!(b.caps && b.caps.some(function (c) { return c.name === name; }));
  }

  function capText(c) {
    var n = CAP_NAMES[c.name] || c.name;
    return c.count != null ? c.count + ' ' + n : n;
  }

  // What the board can do, or why that isn't known.
  function caps(b) {
    if (!b.registered) return '';
    if (!b.capsRead) return b.status === 'reporting' ? 'reading…' : '—';
    if (!b.caps.length) return 'nothing yet';
    return b.caps.map(capText).join(', ');
  }

  // Registered boards first, then the ones a roll call found; by ID.
  function sorted(boards) {
    return boards.slice().sort(function (a, b) {
      if (a.registered !== b.registered) return a.registered ? -1 : 1;
      return a.id < b.id ? -1 : a.id > b.id ? 1 : 0;
    });
  }

  function buttons(b) {
    var id = esc(b.id);
    if (!b.registered)
      return '<button onclick="capiPost(\'register\',\'' + id + '\')">Register</button>';
    var out = [];
    if (b.wifiAp && b.wifiAp.controllable) {
      var dis = b.status === 'duplicate' ? ' disabled' : '';
      if (b.wifiAp.busy)
        out.push('<button disabled>Wi-Fi…</button>');
      else if (b.wifiAp.known && b.wifiAp.state === 'on')
        out.push('<button class="wifi-on"' + dis + ' onclick="capiWifiAp(\'' + id + '\',0)">Wi-Fi Off</button>');
      else
        out.push('<button' + dis + ' onclick="capiWifiAp(\'' + id + '\',1)">Wi-Fi On</button>');
    }
    if (hasCap(b, 'SYS') && b.status !== 'duplicate') {
      if (b.unsaved) out.push('<button onclick="capiSys(\'' + id + '\',\'save\')">Save</button>');
      out.push('<button onclick="capiSys(\'' + id + '\',\'reboot\')">Reboot</button>');
    }
    out.push('<button' + (b.status === 'duplicate' ? ' disabled' : '') + ' onclick="capiPost(\'ping\',\'' + id + '\')">Ping</button>');
    out.push('<button onclick="capiPost(\'reread\',\'' + id + '\')">Re-read</button>');
    out.push('<button onclick="capiForget(\'' + id + '\')">Forget</button>');
    return '<div class="c-acts">' + out.join('') + '</div>';
  }

  function wifiApHtml(b) {
    if (!b.registered || !b.wifiAp || !b.wifiAp.controllable) return '';
    var h = '';
    if (b.wifiAp.known && b.wifiAp.state === 'on') {
      var txt = 'Wi-Fi AP on';
      if (b.wifiAp.ssid) txt += ': ' + b.wifiAp.ssid;
      if (b.wifiAp.ip) txt += ' (' + b.wifiAp.ip + ')';
      h += '<span class="full st-ok">' + esc(txt) + '</span>';
    } else if (b.wifiAp.known && b.wifiAp.state === 'off') {
      h += '<span class="full">Wi-Fi AP off</span>';
    }
    if (b.wifiAp.error) {
      h += '<span class="full st-bad">Wi-Fi AP: ' + esc(b.wifiAp.error) + '</span>';
    }
    return h;
  }

  function rowHtml(b) {
    var st = status(b);
    var name = b.name ? esc(b.name) : '';
    var badges = '';
    if (b.telemFaults > 0) badges += ' <span class="tp-pill tp-bad">' + b.telemFaults + 'F</span>';
    if (b.telemWarnings > 0) badges += ' <span class="tp-pill tp-warn">' + b.telemWarnings + 'W</span>';
    var sub = [];
    if (b.type) sub.push(esc(b.type));
    if (b.unsaved) sub.push('unsaved changes on the board');
    var fw = b.firmware ? esc(b.firmware) + (b.date ? '<span class="full">' + esc(b.date) + '</span>' : '') : '—';
    var off = b.status === 'not reporting' || b.status === 'duplicate';
    // data-l labels each cell when a phone stacks them (network.html's CSS).
    return '<tr' + (off ? ' class="off"' : '') + '>'
      + '<td class="c-id">' + esc(b.id) + badges + '</td>'
      + '<td data-l="Board">' + name + (sub.length ? '<span class="full">' + sub.join(' · ') + '</span>' : '')
      + (b.registered ? '<span class="full">' + esc(caps(b)) + '</span>' : '')
      + wifiApHtml(b) + '</td>'
      + '<td data-l="Firmware">' + fw + '</td>'
      + '<td data-l="Link">' + esc(link(b)) + '</td>'
      + '<td data-l="Status"><span class="' + st[0] + '">' + esc(st[1]) + '</span></td>'
      + '<td class="c-act">' + buttons(b) + '</td></tr>';
  }

  // The whole section's table, or what to say when it's empty.
  function tableHtml(d) {
    if (!d.boards.length) {
      return '<div class="empty">' + (d.rollcall ? 'Looking…'
        : 'No boards yet. Press Find boards to ask every board on the main serial port and the WCB mesh to answer.') + '</div>';
    }
    return '<table class="nodes capi-t"><tr class="hd"><th>ID</th><th>Board</th><th>Firmware</th><th>Link</th><th>Status</th><th></th></tr>'
      + sorted(d.boards).map(rowHtml).join('') + '</table>';
  }

  // Warnings above the table: a duplicate ID or a prefix clash stops Amidala using it.
  function joinList(items) {
    if (!items || !items.length) return '';
    if (items.length === 1) return items[0];
    return items.slice(0, -1).join(', ') + ' and ' + items[items.length - 1];
  }

  function warnings(d) {
    var list = (d.boards || []).filter(function (b) { return b.status === 'duplicate'; }).map(function (b) {
      return 'Two boards answer as ' + b.id + '. Amidala sends it nothing until one of them gets a different ID.';
    });
    (d.clashes || []).forEach(function (c) {
      list.push('Prefix "' + c.prefix + '" is declared by ' + joinList(c.boards)
        + '. Amidala routes it to neither until one board stops declaring it.');
    });
    return list;
  }

  // Active command routes declared by registered boards, skipping clashed prefixes.
  function routes(d) {
    var clashed = Object.create(null);
    (d.clashes || []).forEach(function (c) { clashed[c.prefix] = true; });
    var list = [];
    (d.boards || []).forEach(function (b) {
      if (!b.registered || !b.capsRead) return;
      var off = b.status !== 'reporting';
      var lnk = link(b);
      (b.prefixes || []).forEach(function (px) {
        if (clashed[px]) return;
        list.push({prefix: px, id: b.id, name: b.name || '', link: lnk, off: off});
      });
    });
    list.sort(function (a, b) {
      return a.prefix < b.prefix ? -1 : a.prefix > b.prefix ? 1 : 0;
    });
    return list;
  }

  function routesTableHtml(d) {
    var list = routes(d);
    if (!list.length) {
      if ((d.clashes || []).length) return '<div class="empty">No active command routes.</div>';
      return '<div class="empty">No command routes yet. Register a board that declares command prefixes to route its commands automatically.</div>';
    }
    var rows = list.map(function (r) {
      var sub = r.name ? '<span class="full">' + esc(r.name) + '</span>' : '';
      var lnk = esc(r.link) + (r.off ? '<span class="full">not reporting</span>' : '');
      return '<tr' + (r.off ? ' class="off"' : '') + '>'
        + '<td class="rt-px"><code>' + esc(r.prefix) + '</code></td>'
        + '<td>' + esc(r.id) + sub + '</td>'
        + '<td>' + lnk + '</td></tr>';
    }).join('');
    return '<table class="nodes routes-t"><thead><tr class="hd"><th>Prefix</th><th>Board</th><th>Link</th></tr></thead><tbody>'
      + rows + '</tbody></table>';
  }

  // A line under the table once a roll call has found boards to register.
  function hint(d) {
    if (d.rollcall) return '';
    var found = d.boards.filter(function (b) { return !b.registered; }).length;
    if (!found) return '';
    return 'Register the board' + (found === 1 ? '' : 's') + ' you want Amidala to remember. '
      + 'Amidala caches registered boards and their commands locally and assumes they stay present without periodic pings. '
      + 'Use Re-read after firmware or settings changes, or Find boards to run a roll call. '
      + 'The others are forgotten when Amidala restarts.';
  }

  return {status: status, link: link, caps: caps, sorted: sorted, rowHtml: rowHtml,
          tableHtml: tableHtml, warnings: warnings, hint: hint, routes: routes,
          routesTableHtml: routesTableHtml};
})();
