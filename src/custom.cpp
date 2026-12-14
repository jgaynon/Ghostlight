// Custom widgets: any number or short text, fetched from an address or sent here.
//
// Fetched: the address must answer with JSON. The path says where the value is:
// names and positions separated by dots, e.g. "state", "data.0.value" or
// "data.result.-1.value.1" (-1 = the last one). An empty path takes the whole
// reply, for services that answer with just a number.
//
// Sent: POST /api/custom with JSON, e.g.
//   {"widget":1,"value":23.4,"unit":"kWh","name":"Solar","detail":"today","percent":60,"ttl":600}
// Only widget and value are needed. Form fields with the same names work too.
#include "app.h"
#include <memory>

namespace {

// Everything here is guarded by dataMutex: the settings page and /api/custom
// write it from loop(), the fetch task reads and writes it too.
struct Custom {
  CustomConfig cfg;
  CustomStatus status;
  unsigned long receivedMs;
  unsigned long ttlMs;  // sent values only
  float history[CUSTOM_HISTORY];
  int historyCount;
  uint32_t version;  // goes up when the settings change
};
Custom* customs[CUSTOM_COUNT] = {};  // made on first use, so unused widgets take no memory

// dataMutex held. May be null when memory has run out.
Custom* customFor(int index) {
  if (!customs[index]) customs[index] = (Custom*)calloc(1, sizeof(Custom));
  return customs[index];
}

// Fetch task only.
unsigned long nextFetchMs[CUSTOM_COUNT] = {};
unsigned long retryMs[CUSTOM_COUNT] = {};
unsigned long lastSampleMs = 0;
volatile bool refreshRequested = true;

constexpr unsigned long RETRY_MIN_MS = 30UL * 1000UL;
constexpr unsigned long RETRY_MAX_MS = 10UL * 60UL * 1000UL;

const char* problemForCode(int code) {
  if (code == 401 || code == 403) return "Login refused";
  if (code == 404) return "Not found";
  if (code == HTTP_JSON_BAD_REPLY) return "Reply isn't JSON";
  if (code < 0) return "Offline";
  return "Server error";
}

// The login for an address. A plain key is sent as a bearer token, which is what
// Home Assistant and Grafana want; "Basic xyz" is sent as it is; "X-Api-Key: xyz"
// uses that header instead.
void customAuthHeader(const char* key, char* name, size_t nameSize, String& value) {
  strlcpy(name, "Authorization", nameSize);
  value = "";
  if (!key[0]) return;
  const char* colon = strstr(key, ": ");
  if (colon && (size_t)(colon - key) < nameSize) {
    strlcpy(name, key, colon - key + 1);
    value = colon + 2;
  } else {
    value = strchr(key, ' ') ? String(key) : String("Bearer ") + key;
  }
}

void fetchCustom(int index) {
  lockData();
  bool wanted = customs[index] && customs[index]->cfg.url[0];
  unlockData();
  if (!wanted) return;
  std::unique_ptr<CustomConfig> copy(new CustomConfig);  // too big for the stack
  CustomConfig& cfg = *copy;
  lockData();
  cfg = customs[index]->cfg;
  uint32_t version = customs[index]->version;
  unlockData();

  char url[170];
  bool hasScheme = strncmp(cfg.url, "http://", 7) == 0 || strncmp(cfg.url, "https://", 8) == 0;
  snprintf(url, sizeof(url), "%s%s", hasScheme ? "" : "http://", cfg.url);
  char header[40];
  String auth;
  customAuthHeader(cfg.key, header, sizeof(header), auth);

  JsonDocument filter;
  if (cfg.path[0]) customBuildFilter(cfg.path, filter);
  JsonDocument doc;
  int code = httpGetJson(url, doc, auth.c_str(), cfg.path[0] ? &filter : nullptr, header);

  CustomStatus next = {};
  const char* problem = nullptr;
  if (code != HTTP_CODE_OK) problem = problemForCode(code);
  else if (!customTakeValue(customFollowPath(doc.as<JsonVariantConst>(), cfg.path), cfg, next)) problem = "No value there";

  lockData();
  if (customs[index]->version == version) {  // else the settings changed meanwhile
    CustomStatus& s = customs[index]->status;
    if (problem) {
      s.ok = false;
      strlcpy(s.problem, problem, sizeof(s.problem));
    } else {
      next.ok = next.hasData = true;
      s = next;
      customs[index]->receivedMs = millis();
    }
  }
  unlockData();
  dataDirty = true;

  // After a failure, wait longer each time, so a server that is off doesn't
  // hold up everything else.
  unsigned long every = cfg.everySec * 1000UL;
  if (problem) {
    retryMs[index] = retryMs[index] ? min(retryMs[index] * 2, RETRY_MAX_MS) : RETRY_MIN_MS;
    every = max(every, retryMs[index]);
  } else {
    retryMs[index] = 0;
  }
  nextFetchMs[index] = millis() + every;
}

// dataMutex held.
bool isCurrent(const Custom& c) {
  if (!c.status.hasData) return false;
  return c.cfg.url[0] ? c.status.ok : millis() - c.receivedMs < c.ttlMs;
}

void sampleHistories() {
  lockData();
  for (Custom* custom : customs) {
    if (!custom || !custom->status.hasData) continue;
    Custom& c = *custom;
    if (c.historyCount == CUSTOM_HISTORY) {
      memmove(c.history, c.history + 1, sizeof(float) * (CUSTOM_HISTORY - 1));
      c.historyCount--;
    }
    c.history[c.historyCount++] = isCurrent(c) && c.status.numeric ? c.status.number : NAN;
  }
  unlockData();
}

void sendError(int code, const char* message) {
  server.send(code, "application/json", String("{\"ok\":false,\"error\":\"") + message + "\"}");
}

}  // namespace

CustomStatus customSnapshot(int index) {
  CustomStatus s = {};
  s.percent = -1;
  snprintf(s.name, sizeof(s.name), "Custom %d", index + 1);
  lockData();
  if (!customs[index]) {
    unlockData();
    return s;
  }
  const Custom& c = *customs[index];
  s = c.status;
  s.fetched = c.cfg.url[0] != 0;
  s.configured = s.fetched || s.hasData || c.cfg.name[0];
  if (s.hasData && !s.fetched && !isCurrent(c)) {
    s.ok = false;
    strlcpy(s.problem, "No update", sizeof(s.problem));
  }
  // The settings page wins over what was sent along with the value.
  if (c.cfg.name[0]) strlcpy(s.name, c.cfg.name, sizeof(s.name));
  if (c.cfg.unit[0]) strlcpy(s.unit, c.cfg.unit, sizeof(s.unit));
  unlockData();
  if (!s.name[0]) snprintf(s.name, sizeof(s.name), "Custom %d", index + 1);
  return s;
}

int customHistorySnapshot(int index, float* out) {
  lockData();
  int count = customs[index] ? customs[index]->historyCount : 0;
  if (count) memcpy(out, customs[index]->history, sizeof(float) * count);
  unlockData();
  return count;
}

String customWidgetLabel(int index) {
  CustomStatus s = customSnapshot(index);
  String label = String("Custom ") + (index + 1);
  return label == s.name ? label : label + ": " + s.name;
}

void customConfigSnapshot(int index, CustomConfig& out) {
  lockData();
  if (customs[index]) {
    out = customs[index]->cfg;
  } else {
    out = CustomConfig{};
    out.decimals = CUSTOM_DECIMALS_AUTO;
    out.everySec = 60;
  }
  unlockData();
}

// Takes new settings. What is shown is only forgotten when the value itself
// comes from somewhere else now.
void customApplyConfig(int index, const CustomConfig& cfg) {
  bool empty = !cfg.name[0] && !cfg.unit[0] && !cfg.url[0] && !cfg.path[0];
  lockData();
  if ((empty && !customs[index]) || !customFor(index)) {
    unlockData();
    return;
  }
  Custom& c = *customs[index];
  bool sameSource = strcmp(c.cfg.url, cfg.url) == 0 && strcmp(c.cfg.path, cfg.path) == 0;
  c.cfg = cfg;
  c.version++;
  if (!sameSource) {
    c.status = CustomStatus{};
    c.historyCount = 0;
  } else if (c.status.hasData && c.status.numeric) {
    customNumberText(c.status.number, cfg.decimals, c.status.text, sizeof(c.status.text));
    if (cfg.barMax > 0) c.status.percent = constrain(c.status.number / cfg.barMax * 100.0f, 0.0f, 100.0f);
    else if (cfg.url[0]) c.status.percent = -1;
  }
  unlockData();
}

void loadCustomWidgets() {
  std::unique_ptr<CustomConfig> loaded(new CustomConfig);
  CustomConfig& cfg = *loaded;
  for (int i = 0; i < CUSTOM_COUNT; i++) {
    cfg = CustomConfig{};
    char key[8];
    auto name = [&](const char* field) {
      snprintf(key, sizeof(key), "cu%d%s", i, field);
      return key;
    };
    auto text = [&](const char* field, char* out, size_t size) {
      name(field);
      if (prefs.isKey(key)) strlcpy(out, prefs.getString(key, "").c_str(), size);
    };
    text("name", cfg.name, sizeof(cfg.name));
    text("unit", cfg.unit, sizeof(cfg.unit));
    text("url", cfg.url, sizeof(cfg.url));
    text("path", cfg.path, sizeof(cfg.path));
    text("key", cfg.key, sizeof(cfg.key));
    cfg.decimals = prefs.getUChar(name("dec"), CUSTOM_DECIMALS_AUTO);
    cfg.everySec = constrain(prefs.getUShort(name("sec"), 60), 10, 3600);
    cfg.barMax = prefs.getFloat(name("bar"), 0);
    customApplyConfig(i, cfg);
  }
}

void saveCustomWidget(int index) {
  std::unique_ptr<CustomConfig> copy(new CustomConfig);
  CustomConfig& cfg = *copy;
  customConfigSnapshot(index, cfg);
  char key[8];
  auto name = [&](const char* field) {
    snprintf(key, sizeof(key), "cu%d%s", index, field);
    return key;
  };
  auto text = [&](const char* field, const char* value) {
    name(field);
    if (value[0]) prefs.putString(key, value);
    else if (prefs.isKey(key)) prefs.remove(key);
  };
  text("name", cfg.name);
  text("unit", cfg.unit);
  text("url", cfg.url);
  text("path", cfg.path);
  text("key", cfg.key);
  prefs.putUChar(name("dec"), cfg.decimals);
  prefs.putUShort(name("sec"), cfg.everySec);
  prefs.putFloat(name("bar"), cfg.barMax);
}

void customRefreshNow() {
  refreshRequested = true;
}

void ensureCustomWidgets() {
  if (refreshRequested) {
    refreshRequested = false;
    for (int i = 0; i < CUSTOM_COUNT; i++) {
      nextFetchMs[i] = millis();
      retryMs[i] = 0;
    }
  }
  for (int i = 0; i < CUSTOM_COUNT; i++) {
    if ((long)(millis() - nextFetchMs[i]) >= 0) fetchCustom(i);
  }
  if (millis() - lastSampleMs >= CUSTOM_SAMPLE_MS) {
    lastSampleMs = millis();
    sampleHistories();
  }
}

// POST /api/custom. Needs the device password when one is set.
void handleCustomPost() {
  if (devicePassword.length() > 0 && !server.authenticate(OTA_USER, devicePassword.c_str())) {
    server.requestAuthentication(BASIC_AUTH, "Ghostlight", "Device password required");
    return;
  }
  JsonDocument doc;
  if (server.hasArg("value")) {  // form fields, as "curl -d widget=1 -d value=23" sends them
    doc["widget"] = server.arg("widget").toInt();
    for (const char* key : {"value", "unit", "name", "detail"}) {
      if (server.hasArg(key)) doc[key] = server.arg(key);
    }
    if (server.hasArg("percent")) doc["percent"] = server.arg("percent").toFloat();
    if (server.hasArg("ttl")) doc["ttl"] = (uint32_t)max(server.arg("ttl").toInt(), 0L);
  } else if (!server.hasArg("plain") || deserializeJson(doc, server.arg("plain")) || !doc.is<JsonObject>()) {
    sendError(400, "send JSON (Content-Type: application/json) or the form fields widget and value");
    return;
  }
  int index = (doc["widget"] | 0) - 1;
  if (index < 0 || index >= CUSTOM_COUNT) {
    sendError(400, "widget must be 1 to 4");
    return;
  }
  std::unique_ptr<CustomConfig> copy(new CustomConfig);
  CustomConfig& cfg = *copy;
  customConfigSnapshot(index, cfg);
  if (cfg.url[0]) {
    sendError(409, "this widget fetches its value from an address");
    return;
  }
  CustomStatus next = {};
  if (!customTakeValue(doc["value"], cfg, next)) {
    sendError(400, "value must be a number, a text or true/false");
    return;
  }
  strlcpy(next.name, doc["name"] | "", sizeof(next.name));
  strlcpy(next.unit, doc["unit"] | "", sizeof(next.unit));
  strlcpy(next.detail, doc["detail"] | "", sizeof(next.detail));
  if (doc["percent"].is<float>()) next.percent = constrain(doc["percent"].as<float>(), 0.0f, 100.0f);
  next.ok = next.hasData = true;
  uint32_t ttl = constrain(doc["ttl"] | CUSTOM_DEFAULT_TTL_SEC, (uint32_t)10, (uint32_t)(7 * 86400));
  lockData();
  Custom* c = customFor(index);
  if (c) {
    c->status = next;
    c->receivedMs = millis();
    c->ttlMs = ttl * 1000UL;
  }
  unlockData();
  if (!c) {
    sendError(503, "out of memory");
    return;
  }
  dataDirty = true;
  server.send(200, "application/json", "{\"ok\":true}");
}
