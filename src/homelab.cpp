// Scrutiny disk health, and downloads from SABnzbd (here) or from qBittorrent or
// Transmission (torrents.cpp).
//   Scrutiny: GET /api/summary (no login)
//   SABnzbd:  GET /api?mode=queue&output=json&apikey=KEY
//             GET /api?mode=history&failed_only=1 (every 2 minutes, for the failed pop-up)
#include "app.h"

namespace {

DiskStatus disks = {};          // guarded by dataMutex
DownloadsStatus downloads = {};  // guarded by dataMutex
volatile bool refreshRequested = true;
unsigned long lastScrutinyMs = 0;
unsigned long lastDownloadsMs = 0;

bool diskAlertPending = false;  // guarded by dataMutex
char diskAlertTitle[24];
char diskAlertDetail[48];
char failingBefore[40] = "";  // fetch task only: names failing at the last check
bool firstDiskCheck = true;

// Download speed history, guarded by dataMutex. Each point is the average of
// the polls in its 30 seconds.
uint16_t speedHistory[DOWNLOADS_HISTORY];
int speedHistoryCount = 0;
double speedSum = 0;        // fetch task only: polls since the last point
int speedPolls = 0;
unsigned long lastSampleMs = 0;

// Failed downloads: the newest failure seen, so only later ones pop up.
unsigned long lastFailedCheckMs = 0;
unsigned long lastSpaceCheckMs = 0;  // Transmission
long newestFailedAt = -1;   // unix time; -1 = not checked yet
bool downloadAlertPending = false;  // guarded by dataMutex
char downloadAlertTitle[24];
char downloadAlertDetail[48];

const char* problemForCode(int code) {
  if (code == 401 || code == 403) return "Login refused";
  if (code == 404) return "Not found";
  if (code == HTTP_JSON_BAD_REPLY) return "Bad reply";
  if (code < 0) return "Offline";
  return "Server error";
}

// =========================================================
// SCRUTINY
// =========================================================
void fetchScrutiny(const char* host) {
  char base[80], url[112];
  httpBaseUrl(host, base, sizeof(base));
  snprintf(url, sizeof(url), "%s/api/summary", base);

  // The summary is large (it includes temperature history); keep only these.
  JsonDocument filter;
  JsonObject drive = filter["data"]["summary"]["*"].to<JsonObject>();
  drive["device"]["device_name"] = true;
  drive["device"]["device_status"] = true;
  drive["device"]["archived"] = true;
  drive["smart"]["temp"] = true;
  JsonDocument doc;
  int code = httpGetJson(url, doc, nullptr, &filter);

  DiskStatus next = {};
  next.configured = true;
  next.hottestC = -1;
  if (code != HTTP_CODE_OK || doc["data"]["summary"].isNull()) {
    next = diskSnapshot();
    next.ok = false;
    strlcpy(next.problem, code == HTTP_CODE_OK ? "Bad reply" : problemForCode(code), sizeof(next.problem));
    lockData();
    disks = next;
    unlockData();
    return;
  }

  for (JsonPairConst pair : doc["data"]["summary"].as<JsonObjectConst>()) {
    JsonObjectConst device = pair.value()["device"];
    if (device["archived"] | false) continue;
    const char* name = device["device_name"] | "?";
    next.count++;
    if ((device["device_status"] | 0) != 0) {
      next.failing++;
      if (next.failingNames[0]) strlcat(next.failingNames, ", ", sizeof(next.failingNames));
      strlcat(next.failingNames, name, sizeof(next.failingNames));
    }
    int temp = pair.value()["smart"]["temp"] | -1;
    if (temp > next.hottestC) {
      next.hottestC = temp;
      strlcpy(next.hottestName, name, sizeof(next.hottestName));
    }
  }
  next.ok = next.hasData = true;

  // A pop-up when a drive starts failing (or is failing when Ghostlight starts).
  if (next.failing > 0 && (firstDiskCheck || strcmp(next.failingNames, failingBefore) != 0)) {
    bool newDrive = firstDiskCheck;
    // Only names that weren't failing before count as news.
    char names[40];
    strlcpy(names, next.failingNames, sizeof(names));
    for (char* tok = strtok(names, ", "); tok && !newDrive; tok = strtok(nullptr, ", ")) {
      if (!strstr(failingBefore, tok)) newDrive = true;
    }
    if (newDrive) {
      lockData();
      strlcpy(diskAlertTitle, next.failing == 1 ? "Disk failing" : "Disks failing", sizeof(diskAlertTitle));
      snprintf(diskAlertDetail, sizeof(diskAlertDetail), "%s (Scrutiny)", next.failingNames);
      diskAlertPending = true;
      unlockData();
    }
  }
  strlcpy(failingBefore, next.failingNames, sizeof(failingBefore));
  firstDiskCheck = false;

  lockData();
  disks = next;
  unlockData();
  dataDirty = true;
}

// =========================================================
// SABNZBD
// =========================================================
void fetchSab(const IntegrationConfig& cfg, DownloadsStatus& out) {
  char base[80], url[200];
  httpBaseUrl(cfg.downloadsHost, base, sizeof(base));
  snprintf(url, sizeof(url), "%s/api?mode=queue&output=json&limit=1&apikey=%s", base, urlEncode(cfg.downloadsSecret).c_str());
  JsonDocument filter;
  filter["queue"]["kbpersec"] = true;
  filter["queue"]["noofslots_total"] = true;
  filter["queue"]["timeleft"] = true;
  filter["queue"]["paused"] = true;
  filter["queue"]["mbleft"] = true;
  filter["queue"]["diskspace2"] = true;
  filter["queue"]["slots"][0]["percentage"] = true;
  filter["error"] = true;
  JsonDocument doc;
  int code = httpGetJson(url, doc, nullptr, &filter);
  out.configured = true;
  if (code != HTTP_CODE_OK) {
    out.ok = false;
    strlcpy(out.problem, problemForCode(code), sizeof(out.problem));
    return;
  }
  JsonObjectConst q = doc["queue"];
  if (q.isNull()) {  // e.g. {"status":false,"error":"API Key Incorrect"}
    out.ok = false;
    strlcpy(out.problem, doc["error"].is<const char*>() ? "API key refused" : "Bad reply", sizeof(out.problem));
    return;
  }
  out.downBps = atof(q["kbpersec"] | "0") * 1024.0;
  out.queued = q["noofslots_total"] | 0;
  out.secondsLeft = out.queued > 0 ? parseTimeLeft(q["timeleft"] | "") : -1;
  out.paused = q["paused"] | false;
  out.mbLeft = atof(q["mbleft"] | "0");
  const char* disk = q["diskspace2"] | "";
  out.diskFreeGb = disk[0] ? atof(disk) : -1.0f;
  const char* pct = q["slots"][0]["percentage"] | "";
  out.jobPercent = (out.queued > 0 && pct[0]) ? constrain(atoi(pct), 0, 100) : -1;
  out.ok = out.hasData = true;
  out.problem[0] = 0;
}

void fetchTorrents(const IntegrationConfig& cfg, DownloadsStatus& out) {
  out.configured = true;
  int code = torrentsPoll(cfg, out);
  if (code != HTTP_CODE_OK) {
    out.ok = false;
    strlcpy(out.problem, problemForCode(code), sizeof(out.problem));
    return;
  }
  if (!lastSpaceCheckMs || millis() - lastSpaceCheckMs >= DOWNLOADS_SPACE_CHECK_SEC * 1000UL) {
    lastSpaceCheckMs = millis();
    out.diskFreeGb = torrentsFreeGb(cfg);
  }
  out.ok = out.hasData = true;
  out.problem[0] = 0;
}

// Adds one point to the speed history (DOWNLOADS_NO_DATA for a gap).
void appendSpeed(uint16_t value) {
  lockData();
  if (speedHistoryCount == DOWNLOADS_HISTORY) {
    memmove(speedHistory, speedHistory + 1, sizeof(uint16_t) * (DOWNLOADS_HISTORY - 1));
    speedHistoryCount--;
  }
  speedHistory[speedHistoryCount++] = value;
  unlockData();
}

void sampleSpeed(const DownloadsStatus& s) {
  if (s.ok) {
    speedSum += s.paused ? 0.0 : s.downBps;
    speedPolls++;
  }
  if (lastSampleMs && millis() - lastSampleMs < DOWNLOADS_SAMPLE_MS) return;
  lastSampleMs = millis();
  if (speedPolls == 0) {
    appendSpeed(DOWNLOADS_NO_DATA);
  } else {
    double tenths = speedSum / speedPolls / (1024.0 * 1024.0) * 10.0;
    appendSpeed((uint16_t)min(tenths + 0.5, 65534.0));
  }
  speedSum = 0;
  speedPolls = 0;
}

void raiseFailedAlert(int count, const char* name) {
  lockData();
  if (count == 1) {
    strlcpy(downloadAlertTitle, "Download failed", sizeof(downloadAlertTitle));
    strlcpy(downloadAlertDetail, name, sizeof(downloadAlertDetail));
  } else {
    snprintf(downloadAlertTitle, sizeof(downloadAlertTitle), "%d downloads failed", count);
    snprintf(downloadAlertDetail, sizeof(downloadAlertDetail), "Latest: %s", name);
  }
  downloadAlertPending = true;
  unlockData();
}

// Looks for downloads that failed since the last check. The first check only
// notes the newest failure, so old ones don't pop up after a restart.
void checkFailed(const IntegrationConfig& cfg) {
  if (cfg.downloadsKind != DOWNLOADS_SABNZBD) {
    char torrent[40] = "";
    int count = torrentsNewFailures(cfg, torrent, sizeof(torrent));
    if (count > 0) raiseFailedAlert(count, torrent);
    newestFailedAt = 0;  // checked; torrents have no time of failure
    return;
  }
  char base[80], url[220];
  httpBaseUrl(cfg.downloadsHost, base, sizeof(base));
  snprintf(url, sizeof(url), "%s/api?mode=history&failed_only=1&limit=5&output=json&apikey=%s", base,
           urlEncode(cfg.downloadsSecret).c_str());
  JsonDocument filter;
  filter["history"]["slots"][0]["name"] = true;
  filter["history"]["slots"][0]["completed"] = true;
  JsonDocument doc;
  if (httpGetJson(url, doc, nullptr, &filter) != HTTP_CODE_OK || doc["history"].isNull()) return;

  JsonArrayConst slots = doc["history"]["slots"];  // newest first
  long newest = 0;
  int fresh = 0;
  const char* name = "";
  for (JsonObjectConst slot : slots) {
    long at = slot["completed"] | 0L;
    if (at > newest) newest = at;
    if (newestFailedAt >= 0 && at > newestFailedAt) {
      if (!fresh) name = slot["name"] | "";
      fresh++;
    }
  }
  if (fresh > 0) raiseFailedAlert(fresh, name);
  newestFailedAt = max(newestFailedAt, newest);
}

}  // namespace

int downloadsHistorySnapshot(uint16_t* out) {
  lockData();
  int count = speedHistoryCount;
  memcpy(out, speedHistory, sizeof(uint16_t) * count);
  unlockData();
  return count;
}

long downloadsNewestFailedAt() {
  return newestFailedAt;
}

bool takeDownloadAlert(char* title, size_t titleSize, char* detail, size_t detailSize) {
  lockData();
  bool pending = downloadAlertPending;
  if (pending) {
    strlcpy(title, downloadAlertTitle, titleSize);
    strlcpy(detail, downloadAlertDetail, detailSize);
    downloadAlertPending = false;
  }
  unlockData();
  return pending;
}

DiskStatus diskSnapshot() {
  lockData();
  DiskStatus copy = disks;
  unlockData();
  return copy;
}

DownloadsStatus downloadsSnapshot() {
  lockData();
  DownloadsStatus copy = downloads;
  unlockData();
  return copy;
}

bool takeDiskAlert(char* title, size_t titleSize, char* detail, size_t detailSize) {
  lockData();
  bool pending = diskAlertPending;
  if (pending) {
    strlcpy(title, diskAlertTitle, titleSize);
    strlcpy(detail, diskAlertDetail, detailSize);
    diskAlertPending = false;
  }
  unlockData();
  return pending;
}

void homelabRefreshNow() {
  refreshRequested = true;
}

void ensureScrutiny() {
  const IntegrationConfig& cfg = fetchConfig();
  bool configured = cfg.scrutinyHost[0] != 0;
  lockData();
  if (disks.configured != configured) disks = DiskStatus{};
  disks.configured = configured;
  unlockData();
  if (!configured) return;
  if (!refreshRequested && lastScrutinyMs && millis() - lastScrutinyMs < SCRUTINY_INTERVAL_SEC * 1000UL) return;
  lastScrutinyMs = millis();
  fetchScrutiny(cfg.scrutinyHost);
}

void ensureDownloads() {
  const IntegrationConfig& cfg = fetchConfig();
  bool configured = cfg.downloadsHost[0] && (cfg.downloadsKind != DOWNLOADS_SABNZBD || cfg.downloadsSecret[0]);
  static uint8_t activeKind = DOWNLOADS_SABNZBD;
  if (cfg.downloadsKind != activeKind) {
    activeKind = cfg.downloadsKind;
    lockData();
    downloads = DownloadsStatus{};
    speedHistoryCount = 0;
    unlockData();
  }
  bool force = refreshRequested;
  refreshRequested = false;  // ensureScrutiny runs first and has seen it
  if (!configured) {
    lockData();
    downloads = DownloadsStatus{};
    speedHistoryCount = 0;
    unlockData();
    newestFailedAt = -1;
    return;
  }
  if (force) {  // the settings may point at another server
    newestFailedAt = -1;
    lastSpaceCheckMs = 0;
    torrentsForget();
  }
  if (!force && lastDownloadsMs && millis() - lastDownloadsMs < DOWNLOADS_INTERVAL_SEC * 1000UL) return;
  lastDownloadsMs = millis();

  DownloadsStatus next = downloadsSnapshot();
  if (cfg.downloadsKind == DOWNLOADS_SABNZBD) fetchSab(cfg, next);
  else fetchTorrents(cfg, next);
  lockData();
  downloads = next;
  unlockData();
  sampleSpeed(next);
  if (next.ok && (newestFailedAt < 0 || millis() - lastFailedCheckMs >= DOWNLOADS_FAILED_CHECK_SEC * 1000UL)) {
    lastFailedCheckMs = millis();
    checkFailed(cfg);
  }
  dataDirty = true;
}
