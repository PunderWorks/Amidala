// commands-model.js -- pure state, filtering, category, and usage-map helpers
// for the revamped Commands page (#356).
//
// Zero DOM dependencies so scripts/test_commands_model.mjs runs cleanly under
// Node. Preserves exact 1-based sstr_favs / sstr_hidden / sstr_util /
// sstr_cat_* storage conventions used by web_api.h and config.cpp.
var CommandsModel = (function () {
  'use strict';

  var LAYER_LABELS = [
    ['p', 'Press'],
    ['l', 'Long'],
    ['d', 'Double'],
    ['a', 'Alt']
  ];

  var SNIPS_NAMES = {
    1: 'Macro 1', 2: 'Macro 2', 3: 'Macro 3', 4: 'Macro 4', 5: 'Macro 5', 6: 'Macro 6',
    7: 'Bumper', 8: 'Stick Click',
    9: 'Macro 1', 10: 'Macro 2', 11: 'Macro 3', 12: 'Macro 4', 13: 'Macro 5', 14: 'Macro 6',
    15: 'Bumper',
    17: 'Left Up', 18: 'Left Down', 19: 'Right Up', 20: 'Right Down',
    21: 'Left Up', 22: 'Left Down', 23: 'Right Up', 24: 'Right Down'
  };
  var BT_NAMES = {
    1: 'A / Cross', 2: 'B / Circle', 3: 'X / Square', 4: 'Y / Triangle',
    5: 'L3', 10: 'LB', 11: 'LT', 12: 'RB', 13: 'RT'
  };
  var XBEE_NAMES = {
    1: 'Trigger Right', 2: 'Trigger Left', 3: 'Top', 4: 'Bottom', 5: 'Stick Press',
    6: 'Trigger Right', 7: 'Trigger Left', 8: 'Top', 9: 'Bottom'
  };

  function cloneCats(cats) {
    return (cats || []).map(function (c) {
      return { name: String(c.name || ''), idx: (c.idx || []).slice() };
    });
  }

  function catForIdx(cats, ob) {
    var list = cats || [];
    for (var i = 0; i < list.length; i++) {
      if (list[i].idx && list[i].idx.indexOf(ob) >= 0) return list[i].name;
    }
    return '';
  }

  function allCategories(cats) {
    return (cats || []).map(function (c) {
      return { name: c.name, count: (c.idx || []).length, idx: (c.idx || []).slice() };
    });
  }

  function uncategorizedCount(cats, totalCount) {
    var tagged = {};
    (cats || []).forEach(function (c) {
      (c.idx || []).forEach(function (ob) { tagged[ob] = true; });
    });
    var cnt = 0;
    for (var ob = 1; ob <= totalCount; ob++) {
      if (!tagged[ob]) cnt++;
    }
    return cnt;
  }

  var RC_SW_NAMES = ['', 'SA', 'SB', 'SC', 'SD', 'SE', 'SF', 'SG', 'SH'];

  function activeButtonList(cfg) {
    var t = Number((cfg && cfg.controllertype) || 0);
    if (t === 1) {
      var list = [1, 2, 3, 4, 5, 6, 7, 8, 21, 22, 23, 24, 9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20];
      var sb = (cfg && cfg.snips_bindings) || [];
      sb.forEach(function (b, i) {
        if (b && b.u && Number(b.t) === 5) list.push(25 + i);
      });
      return list;
    }
    if (t === 2) {
      var bt = [10, 12, 1, 2, 3, 4, 5];
      if (!cfg.btl2pct) bt.push(11);
      if (!cfg.btr2pct) bt.push(13);
      return bt;
    }
    if (t === 3) {
      var rc = [];
      var auxList = (cfg && cfg.rc_aux) || [];
      var maxAux = Math.min(6, Math.max(0, Number((cfg && cfg.rcchn) || 6) - 6));
      for (var s = 0; s < maxAux; s++) {
        var m = Number((auxList[s] && auxList[s].m) || 0);
        var b0 = 1 + s * 3;
        if (m === 1) rc.push(b0);
        else if (m === 2) rc.push(b0, b0 + 1);
        else if (m === 3) rc.push(b0, b0 + 1, b0 + 2);
      }
      return rc;
    }
    return [1, 2, 3, 4, 5, 6, 7, 8, 9];
  }

  function buttonLabel(cfg, n) {
    var t = Number((cfg && cfg.controllertype) || 0);
    if (t === 1) {
      if (n >= 25 && n <= 30) {
        var b = (cfg.snips_bindings || [])[n - 25];
        var side = (b && Number(b.s) === 1) ? 'Left' : 'Right';
        return side + ' Snips · Trigger (Analog ' + (n - 24) + ')';
      }
      var s = ((n >= 1 && n <= 8) || (n >= 21 && n <= 24)) ? 'Right Snips' : 'Left Snips';
      return s + ' · ' + (SNIPS_NAMES[n] || ('Btn ' + n));
    }
    if (t === 2) return 'Gamepad · ' + (BT_NAMES[n] || ('Btn ' + n));
    if (t === 3) {
      var slot = Math.floor((n - 1) / 3);
      var pos  = (n - 1) % 3;
      var aux  = (cfg && cfg.rc_aux && cfg.rc_aux[slot]) || {};
      var m    = Number(aux.m || 0);
      var swN  = RC_SW_NAMES[Number(aux.sw || 0)] || '';
      var hdr  = swN ? (swN + ' (Ch ' + (7 + slot) + ')') : ('RC Ch ' + (7 + slot));
      if (m === 1) return hdr;
      if (m === 2) return hdr + ' · ' + (pos === 0 ? 'Low' : 'High');
      if (m === 3) return hdr + ' · ' + (pos === 0 ? 'Low' : pos === 1 ? 'Mid' : 'High');
      return hdr + ' · Pos ' + (pos + 1);
    }
    var xs = n <= 5 ? 'Right XBee' : 'Left XBee';
    return xs + ' · ' + (XBEE_NAMES[n] || ('Btn ' + n));
  }

  // Maps command ID -> ['Right Snips · Macro 1 (Press)', 'Gesture 456', ...].
  function buildUsageMap(cfg) {
    var map = {};
    if (!cfg) return map;
    function add(id, text) {
      if (!id) return;
      if (!map[id]) map[id] = [];
      if (map[id].indexOf(text) < 0) map[id].push(text);
    }

    var t = Number(cfg.controllertype || 0);
    var buttons = cfg.buttons || [];
    var alt = t === 3 ? 0 : Number(cfg.altbtn || 0);
    var mute = Number(cfg.mutebutton || 0);
    activeButtonList(cfg).forEach(function (n) {
      var b = buttons[n - 1];
      if (!b) return;
      var multiPos = t === 3 && Number((((cfg.rc_aux || [])[Math.floor((n - 1) / 3)] || {}).m) || 0) >= 2;
      LAYER_LABELS.forEach(function (ly) {
        if (multiPos && ly[0] !== 'p') return;
        if (t === 3 && ly[0] === 'a') return;
        if (ly[0] === 'p' && (n === alt || n === mute)) return;
        var act = b[ly[0]];
        if (act && act.t === 5 && act.x > 0) {
          add(act.x, buttonLabel(cfg, n) + (multiPos ? '' : (' (' + ly[1] + ')')));
        }
      });
    });

    (cfg.gestures || []).forEach(function (g) {
      if (g && g.t === 5 && g.x > 0) {
        add(g.x, 'Gesture ' + g.seq);
      }
    });
    return map;
  }

  function filterCommands(rows, meta, query, view, usedMap) {
    var list   = rows || [];
    var cats   = (meta && meta.cats)   || [];
    var favs   = (meta && meta.favs)   || [];
    var hidden = (meta && meta.hidden) || [];
    var util   = (meta && meta.util)   || [];
    var uMap   = usedMap || {};
    var q      = String(query || '').trim().toLowerCase();
    var counts = { all: 0, fav: 0, mapped: 0, hid: 0, util: 0, uncat: 0 };
    var items  = [];

    list.forEach(function (row, idx) {
      var ob  = idx + 1;
      var cat = catForIdx(cats, ob);
      var fav = favs.indexOf(ob) >= 0;
      var hid = hidden.indexOf(ob) >= 0;
      var u   = util.indexOf(ob) >= 0;
      var used = (row && row.id && uMap[row.id]) ? uMap[row.id] : [];

      if (q) {
        var nameHit = String(row.n || '').toLowerCase().indexOf(q) >= 0;
        var strHit  = String(row.s || '').toLowerCase().indexOf(q) >= 0;
        var catHit  = cat.toLowerCase().indexOf(q) >= 0;
        if (!nameHit && !strHit && !catHit) return;
      }

      counts.all++;
      if (fav) counts.fav++;
      if (used.length) counts.mapped++;
      if (hid) counts.hid++;
      if (u) counts.util++;
      if (!cat) counts.uncat++;

      if (view === 'fav' && !fav) return;
      if (view === 'mapped' && !used.length) return;
      if (view === 'hid' && !hid) return;
      if (view === 'util' && !u) return;
      if (view === 'uncat' && cat) return;
      if (view && view.indexOf('cat:') === 0 && cat !== view.slice(4)) return;

      items.push({ row: row, idx: idx, ob: ob, cat: cat, fav: fav, hid: hid, util: u, used: used });
    });

    return { items: items, counts: counts };
  }

  function groupByCategory(items) {
    var map = {}, order = [];
    (items || []).forEach(function (it) {
      var key = it.cat || 'Uncategorized';
      if (!map[key]) { map[key] = []; order.push(key); }
      map[key].push(it);
    });
    // Put Uncategorized last if both named categories and uncategorized rows exist.
    var uPos = order.indexOf('Uncategorized');
    if (uPos >= 0 && order.length > 1) {
      order.splice(uPos, 1);
      order.push('Uncategorized');
    }
    return order.map(function (name) { return { name: name, items: map[name] }; });
  }

  function applyFlag(arr, ob, enabled) {
    var out = (arr || []).filter(function (x) { return x !== ob; });
    if (enabled) out.push(ob);
    return out;
  }

  function applyCat(cats, ob, newName) {
    var next = cloneCats(cats);
    next.forEach(function (cat) {
      var p = cat.idx.indexOf(ob);
      if (p >= 0) cat.idx.splice(p, 1);
    });
    next = next.filter(function (cat) { return cat.idx.length > 0; });
    var trimmed = String(newName || '').trim();
    if (trimmed) {
      var ex = null;
      next.forEach(function (c) { if (c.name === trimmed) ex = c; });
      if (ex) ex.idx.push(ob);
      else next.push({ name: trimmed, idx: [ob] });
    }
    return next;
  }

  function renameCategory(cats, oldName, newName) {
    var nextName = String(newName || '').trim();
    if (!nextName || nextName.indexOf('|') >= 0) return { ok: false, cats: cloneCats(cats), reason: !nextName ? 'Category name required' : 'Name cannot contain |' };
    var next = cloneCats(cats);
    var srcIdx = -1, dstIdx = -1;
    for (var i = 0; i < next.length; i++) {
      if (next[i].name === oldName) srcIdx = i;
      if (next[i].name === nextName && next[i].name !== oldName) dstIdx = i;
    }
    if (srcIdx < 0) return { ok: false, cats: next, reason: 'Category not found' };
    if (dstIdx >= 0) {
      next[srcIdx].idx.forEach(function (ob) {
        if (next[dstIdx].idx.indexOf(ob) < 0) next[dstIdx].idx.push(ob);
      });
      next.splice(srcIdx, 1);
    } else {
      next[srcIdx].name = nextName;
    }
    return { ok: true, cats: next };
  }

  function shiftMetaAfterDelete(meta, deletedOb) {
    function shift(arr) {
      return (arr || []).filter(function (x) { return x !== deletedOb; })
                        .map(function (x) { return x > deletedOb ? x - 1 : x; });
    }
    var cats = cloneCats(meta && meta.cats).map(function (cat) {
      cat.idx = shift(cat.idx);
      return cat;
    }).filter(function (cat) { return cat.idx.length > 0; });
    return {
      favs:   shift(meta && meta.favs),
      hidden: shift(meta && meta.hidden),
      util:   shift(meta && meta.util),
      cats:   cats
    };
  }

  return {
    catForIdx: catForIdx,
    allCategories: allCategories,
    uncategorizedCount: uncategorizedCount,
    buildUsageMap: buildUsageMap,
    filterCommands: filterCommands,
    groupByCategory: groupByCategory,
    applyFlag: applyFlag,
    applyCat: applyCat,
    renameCategory: renameCategory,
    shiftMetaAfterDelete: shiftMetaAfterDelete
  };
})();
