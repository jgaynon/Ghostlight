// 3D printer status, and the pop-up when a print finishes or fails.
//
// Klipper and OctoPrint are asked every few seconds (printer_http.cpp). A Bambu
// Lab printer (A1, P1, X1) reports by itself over its local MQTT server,
// on port 8883 (TLS, self-signed certificate).
// Log in as "bblp" with the LAN access code from the printer's screen,
// subscribe to device/<serial>/report and ask for a full status once with a
// "pushall" request; after that the printer sends changes as they happen.
// Everything here runs in the fetch task.
#include "app.h"
#include <PubSubClient.h>
#include "paced_client.h"

namespace {

constexpr uint16_t MQTT_PORT = 8883;
// The largest message is the full status report: ~3.5 KB on an A1, more with an
// AMS. Anything bigger than the buffer is dropped, so keep a good margin.
constexpr uint16_t MQTT_BUFFER_BYTES = 10240;
}  // namespace
uint32_t printerLargestMessage = 0;
namespace {
constexpr unsigned long PUSHALL_INTERVAL_MS = 30UL * 60UL * 1000UL;
constexpr unsigned long RETRY_MIN_MS = 30UL * 1000UL;
constexpr unsigned long RETRY_MAX_MS = 5UL * 60UL * 1000UL;
constexpr unsigned long POLL_PRINTING_MS = 5UL * 1000UL;  // Klipper and OctoPrint
constexpr unsigned long POLL_IDLE_MS = 10UL * 1000UL;

WiFiClientSecure tlsClient;
PacedClient pacedTls(tlsClient);  // waits sleep instead of spinning: paced_client.h
PubSubClient mqtt(pacedTls);

PrinterStatus status = {};  // guarded by dataMutex
uint8_t activeKind = PRINTER_BAMBU;  // settings the current connection uses
char activeHost[64] = "";
char activeSerial[24] = "";
char activeCode[64] = "";
char reportTopic[48] = "";
char requestTopic[48] = "";

unsigned long nextAttemptMs = 0;
unsigned long retryDelayMs = 0;
unsigned long lastPushAllMs = 0;
int failedPolls = 0;  // in a row

// For the "print finished" alert (touched only by the fetch task, except the
// pending alert, which is guarded by dataMutex).
char lastState[12] = "";
bool sawActiveJob = false;
bool alertPending = false;
char pendingTitle[24] = "";
char pendingDetail[48] = "";
EventKind pendingKind = EV_ALERT;

void setProblem(const char* text) {
  lockData();
  status.connected = false;
  strlcpy(status.problem, text, sizeof(status.problem));
  unlockData();
}

void scheduleRetry() {
  retryDelayMs = retryDelayMs ? min(retryDelayMs * 2, RETRY_MAX_MS) : RETRY_MIN_MS;
  nextAttemptMs = millis() + retryDelayMs;
}

void requestPushAll() {
  mqtt.publish(requestTopic, "{\"pushing\":{\"sequence_id\":\"1\",\"command\":\"pushall\"}}");
  lastPushAllMs = millis();
}

void noteStateChange(const char* state, const char* job) {
  if (strcmp(state, lastState) == 0) return;
  if (printerJobActive(state)) {
    if (!printerJobActive(lastState) && lastState[0]) logEvent(EV_INFO, "Print started: %s", job[0] ? job : "3D printer");
    sawActiveJob = true;
  } else if (sawActiveJob && (strcmp(state, "FINISH") == 0 || strcmp(state, "FAILED") == 0)) {
    // Only after we saw the job running, so a print that finished before
    // Ghostlight started doesn't raise an alert.
    lockData();
    bool finished = strcmp(state, "FINISH") == 0;
    strlcpy(pendingTitle, finished ? "Print finished" : "Print failed", sizeof(pendingTitle));
    pendingKind = finished ? EV_OK : EV_ALERT;
    strlcpy(pendingDetail, job[0] ? job : "3D printer", sizeof(pendingDetail));
    alertPending = true;
    unlockData();
    sawActiveJob = false;
  } else if (sawActiveJob && strcmp(state, "CANCELLED") == 0) {
    logEvent(EV_INFO, "Print cancelled: %s", job[0] ? job : "3D printer");
    sawActiveJob = false;
  }
  strlcpy(lastState, state, sizeof(lastState));
}

// Reports are partial: only the fields that changed are included.
void onMessage(char* topic, byte* payload, unsigned int length) {
  (void)topic;
  if (length > printerLargestMessage) printerLargestMessage = length;
  JsonDocument filter;
  JsonObject wanted = filter["print"].to<JsonObject>();
  for (const char* key : {"gcode_state", "mc_percent", "mc_remaining_time", "layer_num",
                          "total_layer_num", "nozzle_temper", "bed_temper", "subtask_name"}) {
    wanted[key] = true;
  }
  JsonDocument doc;
  if (deserializeJson(doc, payload, length, DeserializationOption::Filter(filter))) return;
  JsonObjectConst p = doc["print"];
  if (p.isNull()) return;

  char state[12];
  char job[40];
  lockData();
  if (p["gcode_state"].is<const char*>()) strlcpy(status.state, p["gcode_state"], sizeof(status.state));
  if (!p["mc_percent"].isNull()) status.percent = p["mc_percent"].as<int>();
  if (!p["mc_remaining_time"].isNull()) status.remainingMin = p["mc_remaining_time"].as<int>();
  if (!p["layer_num"].isNull()) status.layer = p["layer_num"].as<int>();
  if (!p["total_layer_num"].isNull()) status.totalLayers = p["total_layer_num"].as<int>();
  if (!p["nozzle_temper"].isNull()) status.nozzleC = p["nozzle_temper"].as<float>();
  if (!p["bed_temper"].isNull()) status.bedC = p["bed_temper"].as<float>();
  if (p["subtask_name"].is<const char*>()) strlcpy(status.job, p["subtask_name"], sizeof(status.job));
  status.hasData = true;
  strlcpy(state, status.state, sizeof(state));
  strlcpy(job, status.job, sizeof(job));
  unlockData();

  noteStateChange(state, job);
}

void connectPrinter() {
  // A quick plain connection test first, so a printer that is switched off
  // costs 3 seconds instead of a long TLS timeout.
  WiFiClient probe;
  if (!probe.connect(activeHost, MQTT_PORT, 3000)) {
    setProblem("Printer offline");
    scheduleRetry();
    return;
  }
  probe.stop();

  tlsClient.setInsecure();  // the printer's certificate is self-signed
  tlsClient.setHandshakeTimeout(10);
  mqtt.setServer(activeHost, MQTT_PORT);
  mqtt.setBufferSize(MQTT_BUFFER_BYTES);
  mqtt.setKeepAlive(30);
  mqtt.setSocketTimeout(10);
  mqtt.setCallback(onMessage);

  char clientId[24];
  snprintf(clientId, sizeof(clientId), "ghostlight-%06lx", (unsigned long)(ESP.getEfuseMac() & 0xFFFFFF));
  MemNow before = memNow();
  bool connected = mqtt.connect(clientId, "bblp", activeCode);
  memTraceFrom(before, TRACE_CONNECT, "printer", mqtt.state());
  if (!connected) {
    int rc = mqtt.state();
    setProblem(rc == MQTT_CONNECT_BAD_CREDENTIALS || rc == MQTT_CONNECT_UNAUTHORIZED ? "Access code refused"
                                                                                     : "Can't connect");
    Serial.printf("Printer MQTT connect failed: %d\n", rc);
    scheduleRetry();
    return;
  }

  snprintf(reportTopic, sizeof(reportTopic), "device/%s/report", activeSerial);
  snprintf(requestTopic, sizeof(requestTopic), "device/%s/request", activeSerial);
  mqtt.subscribe(reportTopic);
  lockData();
  status.connected = true;
  status.problem[0] = 0;
  unlockData();
  retryDelayMs = 0;
  requestPushAll();
}

// Klipper and OctoPrint: ask for everything, every few seconds.
void pollPrinter(const IntegrationConfig& cfg) {
  if ((long)(millis() - nextAttemptMs) < 0) return;
  PrinterStatus next = {};
  next.nozzleC = next.bedC = NAN;
  const char* problem = "Can't connect";
  bool ok = cfg.printerKind == PRINTER_KLIPPER ? moonrakerPoll(cfg, next, problem) : octoprintPoll(cfg, next, problem);
  if (!ok) {
    // One missed answer is no reason to show "Offline" in the middle of a print.
    if (++failedPolls == 1 && printerSnapshot().connected) {
      nextAttemptMs = millis() + POLL_PRINTING_MS;
      return;
    }
    setProblem(problem);
    scheduleRetry();
    return;
  }
  failedPolls = 0;
  retryDelayMs = 0;
  next.configured = next.connected = next.hasData = true;
  lockData();
  status = next;
  unlockData();
  noteStateChange(next.state, next.job);
  nextAttemptMs = millis() + (printerJobActive(next.state) ? POLL_PRINTING_MS : POLL_IDLE_MS);
}

}  // namespace

bool printerJobActive(const char* state) {
  return strcmp(state, "RUNNING") == 0 || strcmp(state, "PAUSE") == 0 ||
         strcmp(state, "PREPARE") == 0 || strcmp(state, "SLICING") == 0;
}

const char* printerStateLabel(const char* state) {
  if (strcmp(state, "IDLE") == 0) return "Idle";
  if (strcmp(state, "PREPARE") == 0) return "Preparing";
  if (strcmp(state, "SLICING") == 0) return "Slicing";
  if (strcmp(state, "RUNNING") == 0) return "Printing";
  if (strcmp(state, "PAUSE") == 0) return "Paused";
  if (strcmp(state, "FINISH") == 0) return "Done";
  if (strcmp(state, "FAILED") == 0) return "Failed";
  if (strcmp(state, "CANCELLED") == 0) return "Cancelled";
  return state[0] ? state : "Unknown";
}

PrinterStatus printerSnapshot() {
  lockData();
  PrinterStatus copy = status;
  unlockData();
  return copy;
}

bool printerIsConnected() {
  return mqtt.connected();
}

void printerDisconnect() {
  if (mqtt.connected()) mqtt.disconnect();
  lockData();
  if (status.connected) strlcpy(status.problem, "No WiFi", sizeof(status.problem));
  status.connected = false;
  unlockData();
}

void printerService() {
  const IntegrationConfig& cfg = fetchConfig();
  bool configured = cfg.printerHost[0] && (cfg.printerKind == PRINTER_KLIPPER || cfg.printerSecret[0]) &&
                    (cfg.printerKind != PRINTER_BAMBU || cfg.printerSerial[0]);

  // Settings changed: start over with the new ones.
  if (cfg.printerKind != activeKind || strcmp(cfg.printerHost, activeHost) || strcmp(cfg.printerSerial, activeSerial) ||
      strcmp(cfg.printerSecret, activeCode)) {
    if (mqtt.connected()) mqtt.disconnect();
    activeKind = cfg.printerKind;
    strlcpy(activeHost, cfg.printerHost, sizeof(activeHost));
    strlcpy(activeSerial, cfg.printerSerial, sizeof(activeSerial));
    strlcpy(activeCode, cfg.printerSecret, sizeof(activeCode));
    lockData();
    status = PrinterStatus{};
    unlockData();
    lastState[0] = 0;
    sawActiveJob = false;
    failedPolls = 0;
    retryDelayMs = 0;
    nextAttemptMs = millis();
  }

  lockData();
  status.configured = configured;
  bool wasConnected = status.connected;
  unlockData();
  if (!configured) return;
  if (cfg.printerKind != PRINTER_BAMBU) {
    pollPrinter(cfg);
    return;
  }

  if (mqtt.connected()) {
    mqtt.loop();
    if (millis() - lastPushAllMs > PUSHALL_INTERVAL_MS) requestPushAll();
    return;
  }

  if (wasConnected) {  // the connection just dropped: try again soon
    setProblem("Connection lost");
    retryDelayMs = 0;
    nextAttemptMs = millis() + 5000;
  }
  if ((long)(millis() - nextAttemptMs) >= 0) connectPrinter();
}

bool takePrinterAlert(char* title, size_t titleSize, char* detail, size_t detailSize, EventKind& kind) {
  lockData();
  bool pending = alertPending;
  if (pending) {
    strlcpy(title, pendingTitle, titleSize);
    strlcpy(detail, pendingDetail, detailSize);
    kind = pendingKind;
    alertPending = false;
  }
  unlockData();
  return pending;
}
