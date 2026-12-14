// 3D printers that are asked over HTTP: Klipper (through Moonraker, the server
// behind Mainsail and Fluidd) and OctoPrint. printer.cpp decides when to ask and
// what to do with the answer. Runs in the fetch task.
#include "app.h"

namespace {

// The current file's print time and layer count, as worked out by the slicer.
char metaFile[96] = "";
float metaSeconds = 0;
int metaLayers = 0;

void loadMoonrakerMetadata(const char* base, const char* key, const char* file) {
  if (strncmp(file, metaFile, sizeof(metaFile) - 1) == 0) return;
  strlcpy(metaFile, file, sizeof(metaFile));
  metaSeconds = 0;
  metaLayers = 0;
  String url = String(base) + "/server/files/metadata?filename=" + urlEncode(file);
  JsonDocument filter;
  filter["result"]["estimated_time"] = true;
  filter["result"]["layer_count"] = true;
  JsonDocument doc;
  if (httpGetJson(url.c_str(), doc, key, &filter, "X-Api-Key") != HTTP_CODE_OK) return;  // only nice to have
  metaSeconds = doc["result"]["estimated_time"] | 0.0f;
  metaLayers = doc["result"]["layer_count"] | 0;
}

}  // namespace

//   GET /printer/objects/query?print_stats&display_status&...
//   GET /server/files/metadata?filename=...  (once per print)
bool moonrakerPoll(const IntegrationConfig& cfg, PrinterStatus& out, const char*& problem) {
  char base[80];
  httpBaseUrl(cfg.printerHost, base, sizeof(base));
  String url = String(base) + "/printer/objects/query?print_stats&display_status&virtual_sdcard=progress"
                              "&extruder=temperature&heater_bed=temperature";
  JsonDocument filter;
  JsonObject f = filter["result"]["status"].to<JsonObject>();
  for (const char* field : {"state", "filename", "print_duration", "info"}) f["print_stats"][field] = true;
  f["display_status"]["progress"] = true;
  f["virtual_sdcard"]["progress"] = true;
  f["extruder"]["temperature"] = true;
  f["heater_bed"]["temperature"] = true;
  JsonDocument doc;
  int code = httpGetJson(url.c_str(), doc, cfg.printerSecret, &filter, "X-Api-Key");
  JsonObjectConst s = doc["result"]["status"];
  if (code != HTTP_CODE_OK || s["print_stats"]["state"].isNull()) {
    problem = code == 401 || code == 403 ? "API key refused"
            : code == 503                ? "Klipper not ready"
            : code == 404                ? "Not Moonraker"
            : code < 0 && code != HTTP_JSON_BAD_REPLY ? "Printer offline" : "Bad reply";
    return false;
  }

  moonrakerApply(s, out);  // parsers.cpp
  const char* file = s["print_stats"]["filename"] | "";
  if (printerJobActive(out.state) && file[0]) {
    loadMoonrakerMetadata(base, cfg.printerSecret, file);
    moonrakerApplyTiming(s, metaSeconds, metaLayers, out);
  }
  return true;
}

//   GET /api/job      state, file, progress
//   GET /api/printer  temperatures; 409 when OctoPrint isn't connected to the printer
bool octoprintPoll(const IntegrationConfig& cfg, PrinterStatus& out, const char*& problem) {
  char base[80];
  httpBaseUrl(cfg.printerHost, base, sizeof(base));
  JsonDocument filter;
  filter["state"] = true;
  filter["job"]["file"]["display"] = true;
  filter["job"]["file"]["name"] = true;
  filter["progress"]["completion"] = true;
  filter["progress"]["printTimeLeft"] = true;
  JsonDocument job;
  int code = httpGetJson((String(base) + "/api/job").c_str(), job, cfg.printerSecret, &filter, "X-Api-Key");
  if (code != HTTP_CODE_OK) {
    problem = code == 401 || code == 403 ? "API key refused"
            : code == 404                ? "Not OctoPrint"
            : code < 0 && code != HTTP_JSON_BAD_REPLY ? "OctoPrint offline" : "Bad reply";
    return false;
  }

  bool failed = octoprintApplyJob(job, out);  // parsers.cpp

  JsonDocument tempFilter;
  tempFilter["temperature"]["tool0"]["actual"] = true;
  tempFilter["temperature"]["bed"]["actual"] = true;
  JsonDocument temps;
  code = httpGetJson((String(base) + "/api/printer?exclude=sd,state").c_str(), temps, cfg.printerSecret, &tempFilter, "X-Api-Key");
  if (code == 409 && !failed) {
    problem = "Printer offline";
    return false;
  }
  out.nozzleC = temps["temperature"]["tool0"]["actual"] | NAN;
  out.bedC = temps["temperature"]["bed"]["actual"] | NAN;
  return true;
}
