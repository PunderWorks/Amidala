/* Pure logic helpers for the Droid Status (/diagnostics) page.
   Loaded directly in Node tests and inlined into diagnostics.html by
   embed_web.py / build_demo.py. No DOM references allowed here. */
(function (root) {
  'use strict';

  function formatFreeHeap(bytes) {
    var n = Number(bytes);
    if (!isFinite(n) || n <= 0) return '—';
    return Math.round(n / 1024) + ' KB';
  }

  function formatDomePosition(info) {
    if (!info) return '—';
    if (info.dome_state === 'obstructed') return 'Obstructed';
    if (info.dome_state === 'homing') return 'Homing…';
    if (info.dome_state === 'calibrating') return 'Calibrating…';
    if (info.dome_homed) return info.dome_degrees + '°';
    return 'Not homed';
  }

  // How often the sensor has seen the magnet since startup, so a sensor that
  // never fires can be told from one the dome just isn't passing.
  function hallSeen(info) {
    var n = info.dome_hall_count || 0;
    if (!n) return 'magnet never seen since startup';
    return 'magnet seen ' + (n === 1 ? 'once' : n + ' times') + ' since startup';
  }

  function describeHallSensor(info) {
    if (!info || (!info.dome_state && info.dome !== 'roboclaw')) {
      return { level: 'low', badge: 'NOT USED', note: 'Only used with RoboClaw dome drive' };
    }
    if (info.dome_state === 'obstructed') {
      return { level: 'danger', badge: 'OBSTRUCTION DETECTED', note: 'Dome stalled — move dome stick to clear' };
    }
    if (info.dome_hall_active) {
      return {
        level: 'high',
        badge: 'DETECTED',
        note: (info.dome_homed ? 'Magnet at sensor (homed)' : 'Magnet at sensor') + ', ' + hallSeen(info)
      };
    }
    if (info.dome_homing_failed) {
      return { level: 'warn', badge: 'NOT DETECTED', note: 'Homing timed out, ' + hallSeen(info) };
    }
    if (info.dome_state === 'homing') {
      return { level: 'warn', badge: 'HOMING', note: 'Waiting for the magnet, ' + hallSeen(info) };
    }
    if (info.dome_state === 'calibrating') {
      return { level: 'high', badge: 'CALIBRATING', note: 'Counting revolutions' };
    }
    if (info.dome_homed) {
      return { level: 'high', badge: 'CLEAR', note: 'Homed, ' + hallSeen(info) };
    }
    return { level: 'low', badge: 'CLEAR', note: 'Not homed, ' + hallSeen(info) };
  }

  function collectErrors(info, power, network, capi) {
    var out = [];
    if (info && info.estop) {
      out.push({
        level: 'danger',
        title: 'Emergency Stop Active',
        detail: 'All motors halted. Resume from Home or Droid Control.',
        href: '/'
      });
    }
    if (info && info.powerstop) {
      out.push({
        level: 'danger',
        title: 'Power Stop Active',
        detail: 'Motors halted by power safety policy.',
        href: '/power'
      });
    }

    var circuitAlertsAdded = false;
    if (power && Array.isArray(power.circuits)) {
      power.circuits.forEach(function (c) {
        if (!c || !c.alert) return;
        circuitAlertsAdded = true;
        out.push({
          level: c.alert.level === 'danger' ? 'danger' : 'warn',
          title: 'Power — Circuit ' + c.id,
          detail: c.alert.text || 'Power alert active',
          href: '/power/circuit?c=' + c.id
        });
      });
    }
    if (!circuitAlertsAdded && info && info.poweralert) {
      out.push({
        level: info.poweralert.level === 'danger' ? 'danger' : 'warn',
        title: 'Power Alert',
        detail: info.poweralert.text || 'Check power page',
        href: '/power'
      });
    }

    if (info && info.dome_state === 'obstructed') {
      out.push({
        level: 'danger',
        title: 'Dome Obstruction Detected',
        detail: 'Dome motor stopped due to stall. Move the dome stick to clear.',
        href: '/config/drive#dome'
      });
    }
    if (info && info.dome_homing_failed) {
      out.push({
        level: 'warn',
        title: 'Dome Homing Failed',
        detail: info.dome_hall_count
          ? 'The hall sensor works, but didn\u2019t see the magnet during homing. Check that the dome turns.'
          : 'The hall sensor hasn\u2019t seen the magnet since startup. Check that the dome turns, and the sensor\u2019s wiring and 5 V supply.',
        href: '/config/drive#dome'
      });
    }
    if (info && info.dome_error) {
      out.push({
        level: 'warn',
        title: 'Dome Controller Fault',
        detail: String(info.dome_error),
        href: '/config/drive#dome'
      });
    }
    if (info && info.reset_unexpected) {
      out.push({
        level: 'warn',
        title: 'Unexpected Restart',
        detail: 'Last start reason: ' + (info.reset_reason || 'unknown'),
        href: '/debugging'
      });
    }

    if (network && network.enabled && network.bus &&
        (network.bus.bus_off > 0 || network.bus.state === 'bus_off')) {
      out.push({
        level: 'danger',
        title: 'CAN Bus Fault',
        detail: 'CAN bus entered bus-off state — check wiring and termination.',
        href: '/network'
      });
    }

    if (capi && Array.isArray(capi.clashes) && capi.clashes.length > 0) {
      out.push({
        level: 'warn',
        title: 'Command Prefix Clash',
        detail: capi.clashes.length + ' prefix clash(es) between registered daughter boards.',
        href: '/network'
      });
    }

    if (capi && Array.isArray(capi.boards)) {
      capi.boards.forEach(function (b) {
        if (!b || !b.registered) return;
        if (b.telemFaults > 0) {
          out.push({
            level: 'danger',
            title: b.id + ' Telemetry Fault',
            detail: b.telemFaults + ' active fault channel(s) reported.',
            href: '/network#capi-telem-sec'
          });
        } else if (b.telemWarnings > 0) {
          out.push({
            level: 'warn',
            title: b.id + ' Telemetry Warning',
            detail: b.telemWarnings + ' active warning channel(s) reported.',
            href: '/network#capi-telem-sec'
          });
        }
      });
    }

    return out;
  }

  function summarizePower(info, power) {
    var circuits = (power && Array.isArray(power.circuits)) ? power.circuits : [];
    var seen = circuits.filter(function (c) { return c && c.seen !== false; });
    if (!seen.length) {
      return {
        available: !!(info && info.power_seen),
        rows: [],
        emptyText: 'No power boards detected'
      };
    }
    var rows = seen.map(function (c) {
      if (!c.online) {
        return { id: c.id, label: 'Circuit ' + c.id, level: 'danger', value: 'Offline' };
      }
      var parts = [];
      if (typeof c.vbat_mv === 'number') parts.push((c.vbat_mv / 1000).toFixed(1) + ' V');
      if (typeof c.soc === 'number') parts.push(c.soc + '%');
      if (typeof c.ma === 'number') parts.push((c.ma / 1000).toFixed(1) + ' A');
      var level = 'high';
      if (c.alert) level = c.alert.level === 'danger' ? 'danger' : 'warn';
      return {
        id: c.id,
        label: 'Circuit ' + c.id,
        level: level,
        value: parts.length ? parts.join(', ') : 'Online'
      };
    });
    return { available: true, rows: rows, emptyText: '' };
  }

  function summarizeNetwork(info, network, capi) {
    var canState = 'Unavailable';
    var canLevel = 'low';

    if ((network && network.available === false) || (!network && info && info.can_available === false)) {
      canState = 'Not on this board';
      canLevel = 'low';
    } else if (network) {
      if (!network.enabled) {
        canState = 'Turned off in Network settings';
        canLevel = 'low';
      } else {
        var nodes = Array.isArray(network.nodes) ? network.nodes : [];
        var online = nodes.filter(function (n) { return n && n.online; }).length;
        var busOff = !!(network.bus && (network.bus.bus_off > 0 || network.bus.state === 'bus_off'));
        var label = 'Node ' + (network.node || 0);
        if (busOff) {
          canState = 'Bus-off (' + label + ')';
          canLevel = 'danger';
        } else if (nodes.length > 0) {
          canState = 'Running — ' + label + ', ' + online + '/' + nodes.length + ' nodes online';
          canLevel = online < nodes.length ? 'warn' : 'high';
        } else {
          canState = 'On, no boards found';
          canLevel = 'low';
        }
      }
    }

    var boardsState = 'None registered';
    var boardsLevel = 'low';
    var boards = (capi && Array.isArray(capi.boards)) ? capi.boards : [];
    var registered = boards.filter(function (b) { return b && b.registered; });
    if (registered.length > 0) {
      var reporting = registered.filter(function (b) { return b.status === 'reporting'; }).length;
      boardsState = registered.length + ' registered, ' + reporting + ' reporting';
      boardsLevel = reporting < registered.length ? 'warn' : 'high';
    }

    return {
      canLabel: 'CAN Bus',
      canState: canState,
      canLevel: canLevel,
      boardsState: boardsState,
      boardsLevel: boardsLevel
    };
  }

  function formatControllerConn(connected, isSnips, battPct, charging) {
    if (!connected) return { level: 'low', text: 'OFFLINE' };
    if (!isSnips) return { level: 'high', text: 'CONNECTED' };
    if (typeof battPct === 'number' && isFinite(battPct) && battPct >= 0 && battPct <= 100) {
      var pct = Math.round(battPct);
      var level = (!charging && pct <= 10) ? 'danger' : (!charging && pct <= 20) ? 'warn' : 'high';
      return {
        level: level,
        text: 'CONNECTED — ' + pct + '%' + (charging ? ' (CHARGING)' : '')
      };
    }
    return { level: 'high', text: 'CONNECTED' };
  }

  var api = {
    formatFreeHeap: formatFreeHeap,
    formatDomePosition: formatDomePosition,
    describeHallSensor: describeHallSensor,
    formatControllerConn: formatControllerConn,
    collectErrors: collectErrors,
    summarizePower: summarizePower,
    summarizeNetwork: summarizeNetwork
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  root.DiagnosticsLogic = api;
})(typeof window !== 'undefined' ? window : globalThis);
