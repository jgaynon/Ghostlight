// Turning service replies into status. See parsers.h: nothing here may need
// Arduino, the network or the screen, because the tests build it on a PC.
#include "parsers.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

namespace {

// strlcpy and strcasecmp aren't in every PC C library, so these stand in.
void copyText(char* out, const char* text, size_t size) {
  if (!size) return;
  size_t n = strnlen(text, size - 1);
  memcpy(out, text, n);
  out[n] = 0;
}

bool sameTextIgnoringCase(const char* a, const char* b) {
  for (; *a && *b; a++, b++) {
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
  }
  return *a == *b;
}

bool startsWith(const char* text, const char* start) {
  return strncmp(text, start, strlen(start)) == 0;
}

}  // namespace

// =========================================================
// 3D PRINTERS
// =========================================================
bool printerJobActive(const char* state) {
  return strcmp(state, "RUNNING") == 0 || strcmp(state, "PAUSE") == 0 ||
         strcmp(state, "PREPARE") == 0 || strcmp(state, "SLICING") == 0;
}

void jobNameFromFile(const char* file, char* out, size_t size) {
  const char* slash = strrchr(file, '/');
  copyText(out, slash ? slash + 1 : file, size);
  char* dot = strrchr(out, '.');
  if (dot && (sameTextIgnoringCase(dot, ".gcode") || sameTextIgnoringCase(dot, ".gco") ||
              sameTextIgnoringCase(dot, ".g"))) {
    *dot = 0;
  }
}

bool bambuParseReport(const uint8_t* payload, size_t length, JsonDocument& doc) {
  JsonDocument filter;
  JsonObject wanted = filter["print"].to<JsonObject>();
  for (const char* key : {"gcode_state", "mc_percent", "mc_remaining_time", "layer_num",
                          "total_layer_num", "nozzle_temper", "bed_temper", "subtask_name"}) {
    wanted[key] = true;
  }
  if (deserializeJson(doc, payload, length, DeserializationOption::Filter(filter))) return false;
  return doc["print"].is<JsonObjectConst>();
}

void bambuApplyReport(JsonObjectConst p, PrinterStatus& s) {
  if (p["gcode_state"].is<const char*>()) copyText(s.state, p["gcode_state"], sizeof(s.state));
  if (!p["mc_percent"].isNull()) s.percent = p["mc_percent"].as<int>();
  if (!p["mc_remaining_time"].isNull()) s.remainingMin = p["mc_remaining_time"].as<int>();
  if (!p["layer_num"].isNull()) s.layer = p["layer_num"].as<int>();
  if (!p["total_layer_num"].isNull()) s.totalLayers = p["total_layer_num"].as<int>();
  if (!p["nozzle_temper"].isNull()) s.nozzleC = p["nozzle_temper"].as<float>();
  if (!p["bed_temper"].isNull()) s.bedC = p["bed_temper"].as<float>();
  if (p["subtask_name"].is<const char*>()) copyText(s.job, p["subtask_name"], sizeof(s.job));
  s.hasData = true;
}

namespace {
float moonrakerProgress(JsonObjectConst s) {
  return s["display_status"]["progress"] | (s["virtual_sdcard"]["progress"] | 0.0f);
}
}  // namespace

void moonrakerApply(JsonObjectConst s, PrinterStatus& out) {
  const char* state = s["print_stats"]["state"] | "";
  copyText(out.state,
           strcmp(state, "printing") == 0    ? "RUNNING"
           : strcmp(state, "paused") == 0    ? "PAUSE"
           : strcmp(state, "complete") == 0  ? "FINISH"
           : strcmp(state, "cancelled") == 0 ? "CANCELLED"
           : strcmp(state, "error") == 0     ? "FAILED" : "IDLE",
           sizeof(out.state));
  jobNameFromFile(s["print_stats"]["filename"] | "", out.job, sizeof(out.job));
  out.nozzleC = s["extruder"]["temperature"] | NAN;
  out.bedC = s["heater_bed"]["temperature"] | NAN;  // a printer may have no heated bed
  out.percent = std::min(std::max((int)(moonrakerProgress(s) * 100.0f + 0.05f), 0), 100);
}

void moonrakerApplyTiming(JsonObjectConst s, float slicerSeconds, int slicerLayers, PrinterStatus& out) {
  // What the slicer expected, or once that has run out, the pace so far.
  float progress = moonrakerProgress(s);
  float spent = s["print_stats"]["print_duration"] | 0.0f;
  float left = slicerSeconds - spent;
  if (left <= 0 && progress > 0.02f) left = spent / progress - spent;
  out.remainingMin = left > 0 ? (int)ceilf(left / 60.0f) : 0;
  out.layer = s["print_stats"]["info"]["current_layer"] | 0;  // only if the slicer sends it
  if (out.layer > 0) out.totalLayers = s["print_stats"]["info"]["total_layer"] | slicerLayers;
}

bool octoprintApplyJob(JsonVariantConst job, PrinterStatus& out) {
  const char* state = job["state"] | "";
  float completion = job["progress"]["completion"] | 0.0f;  // percent
  bool failed = startsWith(state, "Error") || startsWith(state, "Offline after error");
  const char* file = job["job"]["file"]["display"] | (job["job"]["file"]["name"] | "");
  jobNameFromFile(file, out.job, sizeof(out.job));
  out.percent = std::min(std::max((int)completion, 0), 100);
  out.remainingMin = (int)ceilf((job["progress"]["printTimeLeft"] | 0.0f) / 60.0f);
  const char* mapped;
  if (startsWith(state, "Printing") || startsWith(state, "Finishing") || strcmp(state, "Resuming") == 0) {
    mapped = "RUNNING";
  } else if (strcmp(state, "Paused") == 0 || strcmp(state, "Pausing") == 0) {
    mapped = "PAUSE";
  } else if (startsWith(state, "Starting")) {
    mapped = "PREPARE";
  } else if (strcmp(state, "Cancelling") == 0) {
    mapped = "CANCELLED";
  } else if (failed) {
    mapped = "FAILED";
  } else if (file[0] && completion >= 100.0f) {
    mapped = "FINISH";  // until another file is chosen
  } else {
    mapped = "IDLE";
  }
  copyText(out.state, mapped, sizeof(out.state));
  return failed;
}

// =========================================================
// CUSTOM WIDGETS
// =========================================================
namespace {

// The next part of "a.0.b"; false at the end.
bool nextPart(const char*& path, char* part, size_t size) {
  if (!*path) return false;
  size_t len = strcspn(path, ".");
  copyText(part, path, std::min(len + 1, size));
  path += len;
  if (*path == '.') path++;
  return true;
}

// "0", "12" and "-1" are positions in a list; anything else is a name.
bool isPosition(const char* part) {
  const char* p = *part == '-' ? part + 1 : part;
  if (!*p) return false;
  for (; *p; p++) {
    if (!isdigit((unsigned char)*p)) return false;
  }
  return true;
}

}  // namespace

// A filter that keeps only what the path leads to, so a large reply doesn't
// have to fit in memory. ArduinoJson applies a list's first filter to every item.
void customBuildFilter(const char* path, JsonDocument& filter) {
  JsonVariant node = filter.to<JsonVariant>();
  char part[40];
  while (nextPart(path, part, sizeof(part))) {
    if (isPosition(part)) node = node[0].to<JsonVariant>();
    else node = node[part].to<JsonVariant>();  // a char array is copied
  }
  node.set(true);
}

JsonVariantConst customFollowPath(JsonVariantConst node, const char* path) {
  char part[40];
  while (nextPart(path, part, sizeof(part))) {
    if (isPosition(part)) {
      int index = atoi(part);
      if (index < 0) index += node.size();
      if (index < 0) return JsonVariantConst();
      node = node[index];
    } else {
      node = node[(const char*)part];
    }
  }
  return node;
}

void customNumberText(float v, uint8_t decimals, char* out, size_t size) {
  float magnitude = fabsf(v);
  if (decimals != CUSTOM_DECIMALS_AUTO) snprintf(out, size, "%.*f", (int)decimals, v);
  else if (magnitude >= 10000000.0f) snprintf(out, size, "%.0fM", v / 1000000.0f);
  else if (magnitude >= 1000000.0f) snprintf(out, size, "%.1fM", v / 1000000.0f);
  else if (magnitude >= 1000.0f || fabsf(v - roundf(v)) < 0.005f) snprintf(out, size, "%.0f", v);
  else snprintf(out, size, "%.*f", magnitude < 10.0f ? 2 : 1, v);
}

bool customTakeValue(JsonVariantConst v, const CustomConfig& cfg, CustomStatus& out) {
  out.numeric = false;
  out.number = NAN;
  if (v.is<bool>()) {
    copyText(out.text, v.as<bool>() ? "On" : "Off", sizeof(out.text));
  } else if (v.is<float>()) {
    out.numeric = true;
    out.number = v.as<float>();
  } else if (v.is<const char*>()) {
    const char* text = v.as<const char*>();
    char* end = nullptr;
    float number = strtof(text, &end);
    if (end != text && *end == 0 && isfinite(number)) {
      out.numeric = true;
      out.number = number;
    } else {
      copyText(out.text, text, sizeof(out.text));
    }
  } else {
    return false;
  }
  if (out.numeric) customNumberText(out.number, cfg.decimals, out.text, sizeof(out.text));
  out.percent = out.numeric && cfg.barMax > 0 ? std::min(std::max(out.number / cfg.barMax * 100.0f, 0.0f), 100.0f) : -1;
  return true;
}

// =========================================================
// WEATHER
// =========================================================
namespace {

// Reads a Kp value from one entry of the NOAA feed: either an object such as
// {"time_tag":"...","Kp":2.33} or a row such as ["2024-05-10 00:00","2.33",...].
bool kpFromEntry(JsonVariantConst entry, float& out) {
  JsonVariantConst value;
  if (entry.is<JsonObjectConst>()) {
    for (const char* key : {"Kp", "kp_index", "kp", "estimated_kp"}) {
      value = entry[key];
      if (!value.isNull()) break;
    }
  } else if (entry.is<JsonArrayConst>()) {
    value = entry[1];
  }
  if (value.isNull()) return false;

  float kp;
  if (value.is<const char*>()) {
    const char* text = value.as<const char*>();
    char* end = nullptr;
    kp = strtof(text, &end);
    if (end == text) return false;  // not a number, e.g. the "Kp" header row
  } else if (value.is<float>()) {
    kp = value.as<float>();
  } else {
    return false;
  }
  if (!(kp >= 0.0f && kp <= 9.0f)) return false;
  out = kp;
  return true;
}

}  // namespace

// The feed has been published both as an array of objects and, earlier, as an
// array of string rows with a header row. Accept either and use the newest
// valid entry. Returns false (and leaves kpOut alone) if nothing usable is found.
bool parseKpFeed(JsonVariantConst feed, float& kpOut) {
  JsonArrayConst rows = feed.as<JsonArrayConst>();
  if (rows.isNull()) return false;
  for (int i = (int)rows.size() - 1; i >= 0; i--) {
    if (kpFromEntry(rows[i], kpOut)) return true;
  }
  return false;
}

int parseKpHistory(JsonVariantConst feed, float* out, int max) {
  JsonArrayConst rows = feed.as<JsonArrayConst>();
  int found = 0;
  for (int i = (int)rows.size() - 1; i >= 0 && found < max; i--) {
    if (kpFromEntry(rows[i], out[found])) found++;
  }
  std::reverse(out, out + found);
  return found;
}

// =========================================================
// ENERGY
// =========================================================
time_t utcFromIso(const char* text) {
  int y, mo, d, h, mi, s = 0;
  if (sscanf(text, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s) < 5) return 0;
  // Days from 1970-01-01 (Howard Hinnant's days_from_civil).
  y -= mo <= 2;
  int era = (y >= 0 ? y : y - 399) / 400;
  int yoe = y - era * 400;
  int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long days = (long)era * 146097 + doe - 719468;
  return (time_t)days * 86400 + h * 3600 + mi * 60 + s;
}

int agileParsePrices(JsonArrayConst results, time_t now, AgileStatus& next) {
  next.count = 0;
  for (JsonObjectConst r : results) {
    // Some tariffs list direct debit and other payment prices separately.
    const char* pay = r["payment_method"] | "";
    if (strcmp(pay, "NON_DIRECT_DEBIT") == 0) continue;
    if (next.count >= AGILE_MAX_SLOTS || !r["value_inc_vat"].is<float>()) continue;
    time_t start = utcFromIso(r["valid_from"] | "");
    if (!start || start + 1800 <= now) continue;  // already over
    next.slots[next.count++] = {start, r["value_inc_vat"].as<float>()};
  }
  // The API lists newest first; sort oldest first.
  for (int i = 1; i < next.count; i++) {
    AgileSlot s = next.slots[i];
    int j = i - 1;
    while (j >= 0 && next.slots[j].start > s.start) {
      next.slots[j + 1] = next.slots[j];
      j--;
    }
    next.slots[j + 1] = s;
  }
  return next.count;
}

int agileSlotAt(const AgileStatus& s, time_t t) {
  for (int i = 0; i < s.count; i++) {
    if (t >= s.slots[i].start && t < s.slots[i].start + 1800) return i;
  }
  return -1;
}

// The cheapest run of AGILE_CHEAP_SLOTS back-to-back slots from `from` on. Returns its
// first index (or -1) and the average price.
int agileCheapestWindow(const AgileStatus& s, int from, float& average) {
  int best = -1;
  float bestSum = 0;
  for (int i = std::max(from, 0); i + AGILE_CHEAP_SLOTS <= s.count; i++) {
    float sum = 0;
    bool contiguous = true;
    for (int k = 0; k < AGILE_CHEAP_SLOTS; k++) {
      sum += s.slots[i + k].price;
      if (k > 0 && s.slots[i + k].start != s.slots[i + k - 1].start + 1800) contiguous = false;
    }
    if (contiguous && (best < 0 || sum < bestSum)) {
      best = i;
      bestSum = sum;
    }
  }
  average = best >= 0 ? bestSum / AGILE_CHEAP_SLOTS : 0;
  return best;
}

// =========================================================
// DOWNLOADS
// =========================================================
long parseTimeLeft(const char* text) {
  long parts[4] = {0, 0, 0, 0};
  int n = 0;
  for (const char* p = text; *p && n < 4;) {
    char* end;
    parts[n++] = strtol(p, &end, 10);
    if (*end != ':') break;
    p = end + 1;
  }
  const long unit[4] = {1, 60, 3600, 86400};  // from the right: s, m, h, d
  long total = 0;
  for (int i = 0; i < n; i++) total += parts[n - 1 - i] * unit[i];
  return total;
}
