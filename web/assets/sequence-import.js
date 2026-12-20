// Importing sequences.txt files without losing the ones already on the droid.
//
// mergeText() adds an imported file's sequences to the current sequences.txt,
// as text: each sequence's lines are copied as they are. A sequence whose name
// is already taken (names match ignoring case, as SequenceStore::findIndex
// does) either replaces the one there, in its place, or comes in under a new
// name: "Leia" becomes "Leia 2" (then "Leia 3", ...). The page posts the result
// to /api/sequencesfile, so the board checks it, keeps the file it replaces
// for "Restore Previous", and reloads it.
//
// pickOne() reads a file for the Sequences editor's Import button, which opens
// one sequence. No DOM here: scripts/test_sequence_import.mjs tests it in Node.
var SequenceImport = (function () {
  // sequence_store::kMaxSequences, kMaxSeqNameLen and kMaxFileBytes; the
  // test checks them against include/sequences/sequence_store.h.
  var MAX_SEQUENCES = 100;
  var MAX_NAME = 35;
  var MAX_FILE_BYTES = 512 * 1024;

  function isContent(line) {
    var t = line.replace(/^[ \t]+/, '');
    return t !== '' && t.charAt(0) !== '#';
  }

  function seqName(line) {
    var t = line.replace(/^[ \t]+/, '');
    return t.indexOf('seq=') === 0 ? t.slice(4) : null;
  }

  // Splits a file into what comes before its first seq= line (preamble) and
  // one block per sequence. Each line keeps its 1-based line number.
  function splitBlocks(text) {
    var lines = String(text || '').split(/\r?\n/);
    if (lines.length && lines[lines.length - 1] === '') lines.pop();
    var preamble = [];
    var blocks = [];
    var cur = null;
    for (var i = 0; i < lines.length; i++) {
      var name = seqName(lines[i]);
      var entry = { text: lines[i], line: i + 1 };
      if (name !== null) {
        cur = { name: name, lines: [entry] };
        blocks.push(cur);
      } else if (cur) {
        cur.lines.push(entry);
      } else {
        preamble.push(entry);
      }
    }
    return { preamble: preamble, blocks: blocks };
  }

  function key(name) { return String(name).toLowerCase(); }

  // "Leia" -> "Leia 2"; "Leia 2" -> "Leia 3" (a number of one or two digits,
  // so "Theme 1977" becomes "Theme 1977 2"). Skips names in `taken` (a set of
  // lower-cased names) and keeps the result within MAX_NAME characters.
  function freeName(name, taken) {
    var m = /^(.*\S) (\d{1,2})$/.exec(name);
    var base = m ? m[1] : name;
    var n = m ? parseInt(m[2], 10) + 1 : 2;
    for (;; n++) {
      var suffix = ' ' + n;
      var b = base.slice(0, Math.max(1, MAX_NAME - suffix.length)).replace(/\s+$/, '');
      var candidate = b + suffix;
      if (!taken[key(candidate)]) return candidate;
    }
  }

  // Returns {ok:true, text, lineMap, added, replaced, renamed} or
  // {ok:false, error, ...}. lineMap[i] says where line i+1 of `text` came from:
  // {from:'current'|'import', line}. Errors: 'empty' (no sequences in the
  // file), 'stray' (a line before the file's first seq=, at `line`),
  // 'tooMany' (more than MAX_SEQUENCES in all; `count`), 'tooBig' (`bytes`).
  function mergeText(currentText, importText, opts) {
    var overwrite = !opts || opts.overwrite !== false;
    var cur = splitBlocks(currentText);
    var imp = splitBlocks(importText);
    for (var p = 0; p < imp.preamble.length; p++) {
      if (isContent(imp.preamble[p].text)) return { ok: false, error: 'stray', line: imp.preamble[p].line };
    }
    if (!imp.blocks.length) return { ok: false, error: 'empty' };

    // Sequences in the result, in order; index by lower-cased name.
    var out = cur.blocks.map(function (b) { return { name: b.name, lines: b.lines, from: 'current' }; });
    var byName = {};
    out.forEach(function (b, i) { byName[key(b.name)] = i; });
    var added = [], replaced = [], renamed = [];

    imp.blocks.forEach(function (b) {
      var entry = { name: b.name, lines: b.lines, from: 'import' };
      var at = byName[key(b.name)];
      if (at !== undefined && overwrite) {
        // A second copy in the same file replaces the first, as loading would.
        if (out[at].from === 'current') replaced.push(b.name);
        out[at] = entry;
        return;
      }
      if (at !== undefined) {
        var newName = freeName(b.name, byName);
        renamed.push({ from: b.name, to: newName });
        entry.name = newName;
        entry.renamedLine = 'seq=' + newName;
      } else {
        added.push(b.name);
      }
      byName[key(entry.name)] = out.length;
      out.push(entry);
    });

    if (out.length > MAX_SEQUENCES) return { ok: false, error: 'tooMany', count: out.length };

    var lines = [], lineMap = [];
    cur.preamble.forEach(function (l) {
      lines.push(l.text);
      lineMap.push({ from: 'current', line: l.line });
    });
    out.forEach(function (b) {
      b.lines.forEach(function (l, i) {
        lines.push(i === 0 && b.renamedLine ? b.renamedLine : l.text);
        lineMap.push({ from: b.from, line: l.line });
      });
    });
    var text = lines.join('\n') + '\n';
    var bytes = utf8Length(text);
    if (bytes > MAX_FILE_BYTES) return { ok: false, error: 'tooBig', bytes: bytes };
    return { ok: true, text: text, lineMap: lineMap, added: added, replaced: replaced, renamed: renamed };
  }

  function utf8Length(s) {
    var n = 0;
    for (var i = 0; i < s.length; i++) {
      var c = s.charCodeAt(i);
      if (c < 0x80) n += 1;
      else if (c < 0x800) n += 2;
      else if (c >= 0xD800 && c <= 0xDBFF) { n += 4; i++; }
      else n += 3;
    }
    return n;
  }

  // A one-line description of a merge, for the page's toast.
  function summary(res) {
    var total = res.added.length + res.replaced.length + res.renamed.length;
    var parts = [];
    if (res.added.length) parts.push(res.added.length + ' added');
    if (res.replaced.length) parts.push(res.replaced.length + ' replaced');
    if (res.renamed.length) parts.push(res.renamed.length + ' renamed');
    return 'Imported ' + total + ' sequence' + (total === 1 ? '' : 's') + ': ' + parts.join(', ');
  }

  // For the editor: the one sequence in `text`. Returns {ok:true, text}
  // (that sequence's lines) or {ok:false, error:'empty'|'several'|'stray',
  // count}.
  function pickOne(text) {
    var f = splitBlocks(text);
    for (var p = 0; p < f.preamble.length; p++) {
      if (isContent(f.preamble[p].text)) return { ok: false, error: 'stray', line: f.preamble[p].line };
    }
    if (!f.blocks.length) return { ok: false, error: 'empty' };
    if (f.blocks.length > 1) return { ok: false, error: 'several', count: f.blocks.length };
    return { ok: true, name: f.blocks[0].name, text: f.blocks[0].lines.map(function (l) { return l.text; }).join('\n') + '\n' };
  }

  // How many ev= lines a sequence's text has, to tell whether the editor
  // understood every one.
  function eventLineCount(text) {
    return String(text || '').split(/\r?\n/).filter(function (l) {
      return l.replace(/^[ \t]+/, '').indexOf('ev=') === 0;
    }).length;
  }

  // A file name for a sequence's export: "Leia Full" -> "Leia-Full.txt".
  function exportFileName(name) {
    var base = String(name || '').replace(/[^A-Za-z0-9_-]+/g, '-').replace(/^-+|-+$/g, '');
    return (base || 'sequence') + '.txt';
  }

  return {
    MAX_SEQUENCES: MAX_SEQUENCES,
    MAX_NAME: MAX_NAME,
    MAX_FILE_BYTES: MAX_FILE_BYTES,
    splitBlocks: splitBlocks,
    freeName: freeName,
    mergeText: mergeText,
    summary: summary,
    pickOne: pickOne,
    eventLineCount: eventLineCount,
    exportFileName: exportFileName
  };
})();
