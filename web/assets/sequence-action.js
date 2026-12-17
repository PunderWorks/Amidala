// sequence-action.js -- the "Run a Sequence" button and gesture action on the
// Controllers page.
//
// Action type 19 (include/button_sequence.h). In /api/config it reads
// {t:19, x:SLOT[, n:NAME]} and saves as "19,0,<name>".
//
// Plain functions with no DOM so scripts/test_sequence_action.mjs runs cleanly
// under Node.
var SequenceAction = (function () {
  'use strict';

  var TYPE = 19;
  var SELECT_VAL = 'seq';

  function esc(s) {
    return String(s === undefined || s === null ? '' : s)
      .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }

  function isSequence(act) {
    return !!act && act.t === TYPE;
  }

  function nameOf(act) {
    return isSequence(act) && act.n ? String(act.n) : '';
  }

  function value(name) {
    return TYPE + ',0,' + name;
  }

  function formatDuration(ms) {
    if (ms < 1000) return ms + ' ms';
    return (ms % 1000 === 0 ? String(ms / 1000) : (ms / 1000).toFixed(1)) + ' s';
  }

  function findSequence(sequences, name) {
    if (!name) return null;
    var target = String(name).toLowerCase();
    var list = sequences || [];
    for (var i = 0; i < list.length; i++) {
      if (list[i] && String(list[i].name || '').toLowerCase() === target) return list[i];
    }
    return null;
  }

  function optionLabel() {
    return 'Run a Sequence\u2026';
  }

  function opt(v, label, sel) {
    return '<option value="' + esc(v) + '"' + (String(sel) === String(v) ? ' selected' : '') + '>' + esc(label) + '</option>';
  }

  function sequenceOptions(sequences, curName) {
    var sel = curName || '';
    var h = opt('', 'Choose a sequence\u2026', sel);
    if (sel && !findSequence(sequences, sel)) {
      h += opt(sel, sel + ' (not saved)', sel);
    }
    (sequences || []).forEach(function (s) {
      if (!s || !s.name) return;
      var dur = (s.duration_ms != null && s.duration_ms > 0) ? ' (' + formatDuration(s.duration_ms) + ')' : '';
      var selected = String(sel).toLowerCase() === String(s.name).toLowerCase();
      h += '<option value="' + esc(s.name) + '"' + (selected ? ' selected' : '') + '>' + esc(s.name + dur) + '</option>';
    });
    return h;
  }

  function note(sequences, curName) {
    if (!curName) return '';
    var s = findSequence(sequences, curName);
    if (!s) return '';
    var parts = [];
    if (s.events && s.events.length) parts.push(s.events.length + (s.events.length === 1 ? ' event' : ' events'));
    if (s.duration_ms != null && s.duration_ms > 0) parts.push(formatDuration(s.duration_ms));
    return parts.join(' \u00b7 ');
  }

  function why(sequences, curName, loaded) {
    if (!curName) return '';
    if (!loaded) return '';
    var s = findSequence(sequences, curName);
    if (!s) return '\u201c' + curName + '\u201d isn\u2019t saved on /sequences.txt yet.';
    if (s.events && s.events.length === 0) return '\u201c' + s.name + '\u201d has no events yet.';
    return '';
  }

  return {
    TYPE: TYPE,
    SELECT_VAL: SELECT_VAL,
    isSequence: isSequence,
    nameOf: nameOf,
    value: value,
    formatDuration: formatDuration,
    findSequence: findSequence,
    optionLabel: optionLabel,
    sequenceOptions: sequenceOptions,
    note: note,
    why: why
  };
})();
