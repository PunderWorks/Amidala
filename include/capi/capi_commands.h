// capi_commands.h
// Amidala's per-board cache for the Capabilities API CMD capability (#368,
// extended for v0.5.0): stores commands returned by CMD,LIST? (index, command
// text, optional duration, group path, flags A/D/T, CMD,ARG template parameter
// descriptors, and optional DESC description) and formats them as JSON for the
// command picker.
//
// Pure, heap-free, no Arduino/CAN dependencies.
#pragma once

#include <stdint.h>
#include <string.h>

#include <CapabilitiesAPI.h>

#include "core/json_text.h"

namespace capi_commands {

namespace cap = capabilities;

constexpr uint8_t kMaxCommandsPerBoard = 64;
constexpr uint8_t kMaxArgsPerBoard = 64;

struct CommandItem {
  uint8_t index;
  bool hasDuration;
  uint16_t durationMs;
  bool isAdmin;
  bool isDestructive;
  bool isTemplate;
  char group[cap::kMaxGroupLength + 1];
  char command[cap::kMaxCommandLength + 1];
  char description[cap::kMaxDescriptionLength + 1];
};

struct CommandArgItem {
  uint8_t commandIndex;
  uint8_t argIndex;
  cap::ArgType type;
  bool optional;
  bool hasMin;
  bool hasMax;
  int32_t min;
  int32_t max;
  char name[cap::kMaxKeyLength + 1];
  char defaultValue[cap::kMaxArgDefaultLength + 1];
  char detail[cap::kMaxArgDetailLength + 1];
};

class BoardCommands {
public:
  BoardCommands() { clear(); }

  void clear() {
    fLoaded = false;
    fLoading = false;
    fTruncated = false;
    fCount = 0;
    fArgCount = 0;
    memset(fItems, 0, sizeof(fItems));
    memset(fArgs, 0, sizeof(fArgs));
  }

  void beginList() {
    fCount = 0;
    fArgCount = 0;
    fTruncated = false;
    memset(fItems, 0, sizeof(fItems));
    memset(fArgs, 0, sizeof(fArgs));
    fLoading = true;
  }

  void addRecord(const cap::CommandRecord &rec) {
    if (!fLoading || rec.command.empty()) return;
    if (fCount >= kMaxCommandsPerBoard) {
      fTruncated = true;
      return;
    }
    CommandItem &item = fItems[fCount++];
    item.index = rec.index;
    item.hasDuration = rec.hasDuration;
    item.durationMs = rec.durationMs;
    item.isAdmin = rec.flags.contains('A');
    item.isDestructive = rec.flags.contains('D');
    item.isTemplate = rec.flags.contains('T');
    copySpan(item.group, sizeof(item.group), rec.group);
    copySpan(item.command, sizeof(item.command), rec.command);
    item.description[0] = '\0';
  }

  void addArg(const cap::CommandArgRecord &arg) {
    if (!fLoading || arg.name.empty() || fArgCount >= kMaxArgsPerBoard) return;
    CommandArgItem &a = fArgs[fArgCount++];
    a.commandIndex = arg.commandIndex;
    a.argIndex = arg.argIndex;
    a.type = arg.type;
    a.optional = arg.flags.contains('O');
    a.hasMin = arg.hasMin;
    a.hasMax = arg.hasMax;
    a.min = arg.min;
    a.max = arg.max;
    copySpan(a.name, sizeof(a.name), arg.name);
    copySpan(a.defaultValue, sizeof(a.defaultValue), arg.defaultValue);
    copySpan(a.detail, sizeof(a.detail), arg.detail);
  }

  void setDescription(uint8_t index, cap::Span text) {
    if (!fLoading) return;
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) {
        copySpan(fItems[i].description, sizeof(fItems[i].description), text);
        return;
      }
    }
  }

  void finishList(bool ok) {
    fLoading = false;
    if (ok) fLoaded = true;
  }

  bool loaded() const { return fLoaded; }
  bool loading() const { return fLoading; }
  bool truncated() const { return fTruncated; }
  uint8_t count() const { return fCount; }
  uint8_t argCount() const { return fArgCount; }
  const CommandItem &item(uint8_t i) const { return fItems[i]; }
  const CommandArgItem &argItem(uint8_t i) const { return fArgs[i]; }

  const CommandItem *findByIndex(uint8_t index) const {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
  }

  static const char *argTypeName(cap::ArgType t) {
    const char *n = cap::argTypeName(t);
    return (n && *n) ? n : "unknown";
  }

  // Appends: "loaded":bool,"loading":bool,"truncated":bool,"commands":[...]
  void appendJsonFields(String &json) const {
    json += "\"loaded\":";
    json += fLoaded ? "true" : "false";
    json += ",\"loading\":";
    json += fLoading ? "true" : "false";
    json += ",\"truncated\":";
    json += fTruncated ? "true" : "false";
    json += ",\"commands\":[";
    for (uint8_t i = 0; i < fCount; i++) {
      const CommandItem &c = fItems[i];
      if (i) json += ',';
      json += "{\"index\":";
      json += String((unsigned)c.index);
      json += ",\"cmd\":";
      json_text::appendString(json, c.command);
      json += ",\"desc\":";
      json_text::appendString(json, c.description);
      json += ",\"duration_ms\":";
      json += c.hasDuration ? String((unsigned)c.durationMs) : String("null");
      json += ",\"group\":";
      json_text::appendString(json, c.group);
      json += ",\"admin\":";
      json += c.isAdmin ? "true" : "false";
      json += ",\"destructive\":";
      json += c.isDestructive ? "true" : "false";
      json += ",\"template\":";
      json += c.isTemplate ? "true" : "false";
      json += ",\"args\":[";
      bool firstArg = true;
      for (uint8_t ai = 0; ai < fArgCount; ai++) {
        const CommandArgItem &a = fArgs[ai];
        if (a.commandIndex != c.index) continue;
        if (!firstArg) json += ',';
        firstArg = false;
        json += "{\"index\":";
        json += String((unsigned)a.argIndex);
        json += ",\"name\":";
        json_text::appendString(json, a.name);
        json += ",\"type\":\"";
        json += argTypeName(a.type);
        json += "\",\"optional\":";
        json += a.optional ? "true" : "false";
        json += ",\"min\":";
        json += a.hasMin ? String((long)a.min) : String("null");
        json += ",\"max\":";
        json += a.hasMax ? String((long)a.max) : String("null");
        json += ",\"default\":";
        json_text::appendString(json, a.defaultValue);
        json += ",\"detail\":";
        json_text::appendString(json, a.detail);
        json += '}';
      }
      json += "]}";
    }
    json += ']';
  }

private:
  static void copySpan(char *out, size_t size, cap::Span s) {
    size_t n = s.size < size - 1 ? s.size : size - 1;
    if (n) memcpy(out, s.data, n);
    out[n] = '\0';
  }

  bool fLoaded;
  bool fLoading;
  bool fTruncated;
  uint8_t fCount;
  uint8_t fArgCount;
  CommandItem fItems[kMaxCommandsPerBoard];
  CommandArgItem fArgs[kMaxArgsPerBoard];
};

}  // namespace capi_commands
