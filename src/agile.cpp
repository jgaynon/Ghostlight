// Octopus Agile prices: half-hourly unit rates for the next day or so, from
//   https://api.oegb-kraken.energy/v1/products/<product>/electricity-tariffs/  (moved from api.octopus.energy in 2026)
//     E-1R-<product>-<region>/standard-unit-rates/
// Tomorrow's prices are published around 4 pm. Runs in the fetch task.
#include "app.h"

namespace {

AgileStatus status = {};  // guarded by dataMutex
CarbonStatus carbon = {};  // guarded by dataMutex
volatile bool refreshRequested = true;
time_t lastFetch = 0;
bool retrySoon = false;  // the last request got no answer
time_t lastCarbonFetch = 0;

void isoFromUtc(time_t t, char* out, size_t size) {
  struct tm tmUtc;
  gmtime_r(&t, &tmUtc);
  strftime(out, size, "%Y-%m-%dT%H:%MZ", &tmUtc);
}

void storeProblem(const char* text) {
  lockData();
  status.ok = false;
  strlcpy(status.problem, text, sizeof(status.problem));
  unlockData();
}

bool fetchPrices(const IntegrationConfig& cfg) {
  const char* product = cfg.agileProduct[0] ? cfg.agileProduct : AGILE_DEFAULT_PRODUCT;
  time_t now = time(nullptr);
  char from[24], to[24];
  isoFromUtc(now - 30 * 60, from, sizeof(from));
  isoFromUtc(now + 48 * 3600, to, sizeof(to));
  char url[256];
  snprintf(url, sizeof(url),
           "https://api.oegb-kraken.energy/v1/products/%s/electricity-tariffs/E-1R-%s-%c/standard-unit-rates/"
           "?page_size=100&period_from=%s&period_to=%s",
           product, product, cfg.agileRegion[0], from, to);

  JsonDocument filter;
  JsonObject f = filter["results"][0].to<JsonObject>();
  f["value_inc_vat"] = true;
  f["valid_from"] = true;
  f["payment_method"] = true;
  JsonDocument doc;
  int code = httpGetJson(url, doc, nullptr, &filter);
  retrySoon = code < 0;
  if (code != HTTP_CODE_OK) {
    storeProblem(code == 404 ? "Tariff not found" : code < 0 ? "Can't reach Octopus" : "Octopus error");
    return false;
  }

  AgileStatus next = {};
  next.configured = true;
  agileParsePrices(doc["results"], now, next);  // parsers.cpp
  if (next.count == 0) {
    storeProblem("No prices");
    return false;
  }
  next.ok = next.hasData = true;
  lockData();
  status = next;
  unlockData();
  return true;
}

// The Carbon Intensity API's region for each Agile (distribution) region.
int carbonRegionFor(char region) {
  switch (region) {
    case 'A': return 10;  // East England
    case 'B': return 9;   // East Midlands
    case 'C': return 13;  // London
    case 'D': return 6;   // North Wales and Merseyside
    case 'E': return 8;   // West Midlands
    case 'F': return 4;   // North East England
    case 'G': return 3;   // North West England
    case 'H': return 12;  // South England
    case 'J': return 14;  // South East England
    case 'K': return 7;   // South Wales
    case 'L': return 11;  // South West England
    case 'M': return 5;   // Yorkshire
    case 'N': return 2;   // South Scotland
    case 'P': return 1;   // North Scotland
    default:  return 15;  // England
  }
}

uint8_t carbonIndexFrom(const char* text) {
  if (strcmp(text, "very low") == 0) return 0;
  if (strcmp(text, "low") == 0) return 1;
  if (strcmp(text, "moderate") == 0) return 2;
  if (strcmp(text, "high") == 0) return 3;
  return 4;
}

void fetchCarbon(char region) {
  time_t now = time(nullptr);
  char from[24];
  isoFromUtc(now, from, sizeof(from));
  char url[160];
  snprintf(url, sizeof(url), "https://api.carbonintensity.org.uk/regional/intensity/%s/fw24h/regionid/%d",
           from, carbonRegionFor(region));
  JsonDocument filter;
  JsonObject f = filter["data"]["data"][0].to<JsonObject>();
  f["from"] = true;
  f["intensity"]["forecast"] = true;
  f["intensity"]["index"] = true;
  JsonDocument doc;
  int code = httpGetJson(url, doc, nullptr, &filter);
  if (code != HTTP_CODE_OK) {
    lockData();
    carbon.ok = false;
    strlcpy(carbon.problem, code < 0 ? "Can't reach the API" : "API error", sizeof(carbon.problem));
    unlockData();
    lastCarbonFetch = now - CARBON_INTERVAL_SEC + 120;  // try again in 2 minutes
    return;
  }
  CarbonStatus next = {};
  for (JsonObjectConst s : doc["data"]["data"].as<JsonArrayConst>()) {
    if (next.count >= CARBON_MAX_SLOTS) break;
    time_t start = utcFromIso(s["from"] | "");
    if (!start || !s["intensity"]["forecast"].is<int>()) continue;
    next.slots[next.count++] = {start, (uint16_t)(s["intensity"]["forecast"].as<int>()),
                                carbonIndexFrom(s["intensity"]["index"] | "")};
  }
  next.ok = next.hasData = next.count > 0;
  if (!next.ok) strlcpy(next.problem, "No forecast", sizeof(next.problem));
  lockData();
  carbon = next;
  unlockData();
  dataDirty = true;
}

}  // namespace

AgileSummary agileSummary() {
  AgileSummary s = {};
  time_t now = time(nullptr);
  lockData();
  s.configured = status.configured;
  s.ok = status.ok;
  strlcpy(s.problem, status.problem, sizeof(s.problem));
  s.count = status.count;
  int i = agileSlotAt(status, now);
  s.nowPrice = i >= 0 ? status.slots[i].price : NAN;
  s.carbonCount = carbon.count;
  strlcpy(s.carbonProblem, carbon.problem, sizeof(s.carbonProblem));
  int c = carbonSlotAt(carbon, now);
  s.carbonNow = c >= 0 ? carbon.slots[c].forecast : -1;
  unlockData();
  return s;
}

void carbonSnapshot(CarbonStatus& out) {
  lockData();
  out = carbon;
  unlockData();
}

int carbonSlotAt(const CarbonStatus& s, time_t t) {
  for (int i = 0; i < s.count; i++) {
    if (t >= s.slots[i].start && t < s.slots[i].start + 1800) return i;
  }
  return -1;
}

uint16_t carbonIndexColor(uint8_t index) {
  switch (index) {
    case 0:
    case 1:  return COL_GREEN;
    case 2:  return COL_YELLOW;
    case 3:  return 0xFD20;  // orange
    default: return COL_RED;
  }
}

const char* carbonIndexName(uint8_t index) {
  const char* names[5] = {"Very low", "Low", "Moderate", "High", "Very high"};
  return names[min((int)index, 4)];
}

void agileSnapshot(AgileStatus& out) {
  lockData();
  out = status;
  unlockData();
}

bool agileConfigured() {
  lockData();
  bool c = integrations.agileRegion[0] != 0;
  unlockData();
  return c;
}

uint16_t agilePriceColor(float p) {
  if (p <= 0.0f) return 0x5D9F;   // paid to use it: light blue
  if (p < 15.0f) return COL_GREEN;
  if (p < 25.0f) return COL_YELLOW;
  if (p < 35.0f) return 0xFD20;   // orange
  return COL_RED;
}

String agilePriceText(float p) {
  if (fabsf(p) < 0.05f) p = 0;  // not "-0.0p"
  return String(p, 1) + "p";
}

void agileRefreshNow() {
  refreshRequested = true;
}

void ensureAgile() {
  const IntegrationConfig& cfg = fetchConfig();
  bool configured = cfg.agileRegion[0] != 0;
  lockData();
  if (status.configured != configured) {
    status = AgileStatus{};
    carbon = CarbonStatus{};
    lastCarbonFetch = 0;
  }
  status.configured = configured;
  // Drop slots that are over, so the list starts with the current one.
  time_t now = time(nullptr);
  int over = 0;
  while (over < status.count && status.slots[over].start + 1800 <= now) over++;
  if (over > 0) {
    memmove(status.slots, status.slots + over, sizeof(AgileSlot) * (status.count - over));
    status.count -= over;
  }
  bool empty = status.count == 0;
  if (configured) agileCheckAlerts(status, cfg, now);
  unlockData();
  if (!configured) return;

  // Carbon intensity: every 30 minutes, and right away after a settings change.
  bool carbonDue = refreshRequested || !lastCarbonFetch || now - lastCarbonFetch >= (time_t)CARBON_INTERVAL_SEC;
  if (carbonDue) {
    lastCarbonFetch = now;
    fetchCarbon(cfg.agileRegion[0]);
  }

  bool due = refreshRequested || now - lastFetch >= (time_t)AGILE_INTERVAL_SEC;
  if (empty && now - lastFetch >= 60) due = true;  // ran out of prices: retry each minute
  if (!due) return;
  refreshRequested = false;
  lastFetch = now;
  fetchPrices(cfg);
  if (retrySoon) lastFetch = now - AGILE_INTERVAL_SEC + FETCH_RETRY_SEC;
  dataDirty = true;
}

const char* agileRegionName(char region) {
  switch (region) {
    case 'A': return "Eastern England";
    case 'B': return "East Midlands";
    case 'C': return "London";
    case 'D': return "Merseyside and North Wales";
    case 'E': return "West Midlands";
    case 'F': return "North East England";
    case 'G': return "North West England";
    case 'H': return "Southern England";
    case 'J': return "South East England";
    case 'K': return "South Wales";
    case 'L': return "South West England";
    case 'M': return "Yorkshire";
    case 'N': return "South Scotland";
    case 'P': return "North Scotland";
    default:  return "";
  }
}
