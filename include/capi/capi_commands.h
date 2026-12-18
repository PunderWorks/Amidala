// capi_commands.h
// Amidala's per-board cache for the Capabilities API CMD capability (#368):
// stores commands returned by CMD,LIST? (index, command text, optional duration,
// and optional DESC description) and formats them as JSON for the command
// picker.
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

struct CommandItem {
  uint8_t index;
  bool hasDuration;
  uint16_t durationMs;
  char command[cap::kMaxCommandLength + 1];
  char description[cap::kMaxDescriptionLength + 1];
};

class BoardCommands {
public:
  BoardCommands() { clear(); }

  void clear() {
    fLoaded = false;
    fLoading = false;
    fTruncated = false;
    fCount = 0;
    memset(fItems, 0, sizeof(fItems));
  }

  void beginList() {
    fCount = 0;
    fTruncated = false;
    memset(fItems, 0, sizeof(fItems));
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
    copySpan(item.command, sizeof(item.command), rec.command);
    item.description[0] = '\0';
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
  const CommandItem &item(uint8_t i) const { return fItems[i]; }

  const CommandItem *findByIndex(uint8_t index) const {
    for (uint8_t i = 0; i < fCount; i++) {
      if (fItems[i].index == index) return &fItems[i];
    }
    return nullptr;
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
      json += '}';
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
  CommandItem fItems[kMaxCommandsPerBoard];
};

}  // namespace capi_commands
