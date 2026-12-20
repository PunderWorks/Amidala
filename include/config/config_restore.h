// config_restore.h
// Restoring config.txt from a backup, from the web UI (P2.1).
//
//   - check(): runs every line of an uploaded file through the config
//     parser -- AmidalaConfig::checkConfigText() passes one bound to a
//     scratch copy of the params, so nothing live changes -- and reports
//     the lines it didn't accept (readElsewhere() lines count as
//     accepted). Blank lines and # comments are skipped,
//     as loading skips them. A line longer than the boot loader's line
//     buffer would be cut short at boot, so it's a problem too.
//   - install(): puts a checked file in place: written to /config.new
//     first, the current /config.txt kept as /config.bak, then /config.new
//     renamed to /config.txt. A failure part way puts the old file back.
//   - restorePrevious(): swaps /config.bak and /config.txt, so a restore
//     can be undone (and that undone).
//
// The filesystem is behind ConfigFs so this is unit-testable natively; the
// SD card adapter is in src/wifi_ap.cpp. Pure: no Arduino dependency.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace config_restore {

constexpr size_t kMaxBytes = 64 * 1024;  // bigger than any real config.txt
constexpr int kMaxProblems = 20;         // reported; the rest are only counted
constexpr size_t kProblemTextLen = 48;   // of each line, for the report

constexpr const char *kConfigPath = "/config.txt";
constexpr const char *kNewPath = "/config.new";
constexpr const char *kBackupPath = "/config.bak";
constexpr const char *kSwapPath = "/config.swp";

struct FilePaths {
  const char *live;
  const char *staged;
  const char *backup;
  const char *swap;
};

constexpr FilePaths kConfigPaths = {kConfigPath, kNewPath, kBackupPath, kSwapPath};
constexpr FilePaths kServosPaths = {"/servos.txt", "/servos.new", "/servos.bak", "/servos.swp"};
constexpr FilePaths kSequencesPaths = {"/sequences.txt", "/sequences.new", "/sequences.bak", "/sequences.swp"};
constexpr FilePaths kCapiCachePaths = {"/capi_cache.txt", "/capi_cache.new", "/capi_cache.bak", "/capi_cache.swp"};

enum class Why : uint8_t {
  kRejected,  // the parser didn't accept it: unknown setting or bad value
  kTooLong,   // longer than a config line can be
};

struct Problem {
  uint32_t line = 0;  // 1-based
  Why why = Why::kRejected;
  char text[kProblemTextLen] = {};
};

struct Report {
  bool tooBig = false;
  bool outOfMemory = false;  // no room to check it: try again
  uint32_t settings = 0;  // lines that weren't blank or comments
  uint32_t accepted = 0;
  uint32_t problemCount = 0;
  int shown = 0;  // problems[] in use, up to kMaxProblems
  Problem problems[kMaxProblems];

  // A file to restore: not too big, has settings, and every one accepted.
  bool ok() const { return !tooBig && !outOfMemory && settings > 0 && problemCount == 0; }
  // One that can be restored anyway, when asked: loading skips lines it
  // doesn't accept (an old backup can have keys this firmware dropped), but
  // a file with no setting accepted isn't a config.txt at all.
  bool canForce() const { return !tooBig && !outOfMemory && accepted > 0; }
};

// Lines config.txt holds that something other than the config parser reads
// (the gadget settings and the registered CAPI boards, read by the web
// server), so the parser never accepts them but they aren't problems.
inline bool readElsewhere(const char *line) {
  return strncmp(line, "gadget=", 7) == 0 || strncmp(line, "capiboard=", 10) == 0;
}

// Calls accept(line) -- a NUL-terminated line, no line ending -- for every
// line that isn't blank or a comment, and reports the ones it returned false
// for. maxLine: the longest line loading keeps whole (the console buffer
// size, less its NUL). A line too long for the scratch buffer is a problem
// without being parsed.
template <typename Accept>
void checkInto(const char *text, size_t len, size_t maxLine, Accept accept, Report &r,
               size_t maxBytes = kMaxBytes) {
  r = Report();
  if (len > maxBytes) {
    r.tooBig = true;
    return;
  }
  char buf[512];
  if (maxLine >= sizeof(buf)) maxLine = sizeof(buf) - 1;
  uint32_t lineNo = 0;
  size_t i = 0;
  while (i < len) {
    const size_t start = i;
    while (i < len && text[i] != '\n' && text[i] != '\r') i++;
    const size_t n = i - start;
    // One line ending: \n, \r or \r\n.
    if (i < len && text[i] == '\r') {
      i++;
      if (i < len && text[i] == '\n') i++;
    } else if (i < len) {
      i++;
    }
    lineNo++;
    // Leading whitespace doesn't make a line a comment or blank.
    size_t s = start;
    while (s < start + n && (text[s] == ' ' || text[s] == '\t')) s++;
    if (s == start + n || text[s] == '#') continue;
    r.settings++;
    Why why = Why::kRejected;
    bool good = false;
    if (n > maxLine) {
      why = Why::kTooLong;
    } else {
      memcpy(buf, text + start, n);
      buf[n] = '\0';
      good = readElsewhere(buf) || accept(buf);
    }
    if (good) {
      r.accepted++;
      continue;
    }
    r.problemCount++;
    if (r.shown < kMaxProblems) {
      Problem &p = r.problems[r.shown++];
      p.line = lineNo;
      p.why = why;
      size_t copy = n < kProblemTextLen - 1 ? n : kProblemTextLen - 1;
      memcpy(p.text, text + start, copy);
      p.text[copy] = '\0';
    }
  }
}

template <typename Accept>
Report check(const char *text, size_t len, size_t maxLine, Accept accept) {
  Report r;
  checkInto(text, len, maxLine, accept, r);
  return r;
}

// What install()/restorePrevious() need from the filesystem.
class ConfigFs {
public:
  virtual ~ConfigFs() {}
  virtual bool exists(const char *path) = 0;
  virtual bool remove(const char *path) = 0;
  virtual bool rename(const char *from, const char *to) = 0;
  // Creates or replaces `path` with `len` bytes; true if all were written.
  virtual bool write(const char *path, const char *data, size_t len) = 0;
};

enum class Result : uint8_t {
  kOk,
  kWriteFailed,   // couldn't write the new file: nothing changed
  kBackupFailed,  // couldn't keep the current file as the backup: nothing changed
  kSwapFailed,    // couldn't put the new file in place: the old one is back
  kNoBackup,      // restorePrevious(): there's no /config.bak
};

inline Result install(ConfigFs &fs, const FilePaths &paths, const char *text, size_t len) {
  if (fs.exists(paths.staged)) fs.remove(paths.staged);
  if (!fs.write(paths.staged, text, len)) {
    fs.remove(paths.staged);
    return Result::kWriteFailed;
  }
  const bool hadConfig = fs.exists(paths.live);
  if (hadConfig) {
    if (fs.exists(paths.backup) && !fs.remove(paths.backup)) {
      fs.remove(paths.staged);
      return Result::kBackupFailed;
    }
    if (!fs.rename(paths.live, paths.backup)) {
      fs.remove(paths.staged);
      return Result::kBackupFailed;
    }
  }
  if (!fs.rename(paths.staged, paths.live)) {
    if (hadConfig) fs.rename(paths.backup, paths.live);
    fs.remove(paths.staged);
    return Result::kSwapFailed;
  }
  return Result::kOk;
}

inline Result install(ConfigFs &fs, const char *text, size_t len) {
  return install(fs, kConfigPaths, text, len);
}

inline Result restorePrevious(ConfigFs &fs, const FilePaths &paths) {
  if (!fs.exists(paths.backup)) return Result::kNoBackup;
  if (fs.exists(paths.swap)) fs.remove(paths.swap);
  const bool hadConfig = fs.exists(paths.live);
  if (hadConfig && !fs.rename(paths.live, paths.swap)) return Result::kBackupFailed;
  if (!fs.rename(paths.backup, paths.live)) {
    if (hadConfig) fs.rename(paths.swap, paths.live);
    return Result::kSwapFailed;
  }
  // The file just replaced becomes the backup, so this can be undone too.
  if (hadConfig) fs.rename(paths.swap, paths.backup);
  return Result::kOk;
}

inline Result restorePrevious(ConfigFs &fs) {
  return restorePrevious(fs, kConfigPaths);
}

inline const char *resultText(Result r) {
  switch (r) {
    case Result::kOk: return "OK";
    case Result::kWriteFailed: return "couldn't write the new config to the SD card; nothing changed";
    case Result::kBackupFailed: return "couldn't keep the current config as the backup; nothing changed";
    case Result::kSwapFailed: return "couldn't put the new config in place; the old one is back";
    case Result::kNoBackup: return "there's no previous config to restore";
  }
  return "?";
}

}  // namespace config_restore
