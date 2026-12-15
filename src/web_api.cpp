// Web endpoints: firmware upload, device password, Forget WiFi, AI usage, device info.
#include "app.h"
#include <Update.h>
#include <WiFiManager.h>
#include <esp_ota_ops.h>
#include <esp_core_dump.h>
#include <esp_flash.h>
#include <memory>

// =========================================================
// WEB: FIRMWARE UPDATE / DEVICE PASSWORD / FORGET WIFI
// =========================================================
String simplePage(const String& title, const String& body) {
  String page = webPageHead(title.c_str());  // styles: web_style.cpp
  page.reserve(page.length() + 80 + body.length());
  page += "<body><div class='wrap narrow'><div class='panel'>";
  page += body;
  page += "</div></div></body></html>";
  return page;
}

// Returns true when the request carries the device password. Otherwise it has
// already sent a refusal or a login prompt.
bool requireDevicePassword() {
  if (devicePassword.length() == 0) {
    server.send(403, "text/html; charset=utf-8", simplePage("Updates off",
      "<h1>Firmware updates are off</h1><p>Set a device password in the Ghostlight settings first.</p><p><a href='/'>Back to settings</a></p>"));
    return false;
  }
  if (!server.authenticate(OTA_USER, devicePassword.c_str())) {
    server.requestAuthentication(BASIC_AUTH, "Ghostlight", "Device password required");
    return false;
  }
  return true;
}

// GET /api/coredump: the crash saved in flash, for Espressif's esp-coredump tool
// (see SETUP_GUIDE.md). Task stacks can hold pieces of passwords and keys, so it
// needs the device password.
void handleCoredumpGet() {
  if (!requireDevicePassword()) return;
  size_t address, size;
  if (esp_core_dump_image_get(&address, &size) != ESP_OK) {
    server.send(404, "text/plain", "No crash saved\n");
    return;
  }
  std::unique_ptr<uint8_t[]> chunk(new (std::nothrow) uint8_t[1024]);
  if (!chunk) {
    server.send(503, "text/plain", "out of memory\n");
    return;
  }
  server.setContentLength(size);
  server.sendHeader("Content-Disposition", "attachment; filename=\"ghostlight-coredump.bin\"");
  server.send(200, "application/octet-stream", "");
  for (size_t done = 0; done < size;) {
    size_t n = std::min<size_t>(1024, size - done);
    if (esp_flash_read(nullptr, chunk.get(), address + done, n) != ESP_OK) break;
    server.sendContent((const char*)chunk.get(), n);
    done += n;
  }
}

void handleUpdatePage() {
  if (!requireDevicePassword()) return;

  String body;
  body += "<h1>Firmware update</h1>";
  body += "<p>Upload a compiled Ghostlight <b>.bin</b> file. In Arduino IDE use <i>Sketch &gt; Export Compiled Binary</i>. ";
  body += "Ghostlight restarts by itself when the upload finishes. Your settings are kept.</p>";
  body += "<form id='f' method='POST' action='/update' enctype='multipart/form-data'>";
  body += "<input type='file' name='firmware' accept='.bin' required>";
  body += "<button type='submit'>Upload and install</button>";
  body += "<progress id='p' max='100' value='0' hidden></progress><p id='s'></p></form>";
  body += "<p><a href='/'>Back to settings</a></p>";
  body += "<script>";
  body += "document.getElementById('f').addEventListener('submit',function(e){e.preventDefault();";
  body += "var x=new XMLHttpRequest(),p=document.getElementById('p'),s=document.getElementById('s');";
  body += "p.hidden=false;x.upload.onprogress=function(ev){if(ev.lengthComputable){p.value=Math.round(ev.loaded*100/ev.total);}};";
  body += "x.onload=function(){s.textContent=x.responseText;if(x.status==200){setTimeout(function(){location.href='/';},15000);}};";
  body += "x.onerror=function(){s.textContent='Upload failed. Check the connection and try again.';};";
  body += "x.open('POST','/update');x.send(new FormData(this));});";
  body += "</script>";
  server.send(200, "text/html; charset=utf-8", simplePage("Firmware update", body));
}

static bool webUpdateAuthorized = false;
static String webUpdateError = "";

void handleUpdateUpload() {
  HTTPUpload& upload = server.upload();

  if (upload.status == UPLOAD_FILE_START) {
    webUpdateError = "";
    webUpdateAuthorized = devicePassword.length() > 0 &&
                          server.authenticate(OTA_USER, devicePassword.c_str());
    if (!webUpdateAuthorized) return;

    showUpdateScreen("web upload");
    drawUpdateProgress(-1, "Finishing a fetch...");
    pauseFetchingAndWait(15000);  // renewed with every piece; see fetcher.cpp
    drawUpdateProgress(-1, "Receiving...");
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) webUpdateError = Update.errorString();
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (!webUpdateAuthorized || webUpdateError.length()) return;
    pauseFetching(15000);
    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      webUpdateError = Update.errorString();
      return;
    }
    static size_t lastShownKb = 0;
    size_t kb = upload.totalSize / 1024;
    if (kb < lastShownKb || kb - lastShownKb >= 32) {
      lastShownKb = kb;
      drawUpdateProgress(-1, String(kb) + " KB received");
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (!webUpdateAuthorized || webUpdateError.length()) return;
    if (!Update.end(true)) webUpdateError = Update.errorString();
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    if (webUpdateAuthorized) Update.abort();
    webUpdateError = "Upload aborted";
  }
}

void handleUpdateDone() {
  if (!webUpdateAuthorized) {
    requireDevicePassword();
    return;
  }

  if (webUpdateError.length() || Update.hasError()) {
    String reason = webUpdateError.length() ? webUpdateError : String(Update.errorString());
    if (Update.isRunning()) Update.abort();
    server.send(500, "text/plain", "Update failed: " + reason);
    drawUpdateProgress(0, "Update failed");
    delay(2000);
    pageDirty = true;
    return;
  }

  logEvent(EV_OK, "Firmware update installed");
  server.send(200, "text/plain", "Update installed. Ghostlight is restarting...");
  drawUpdateProgress(100, "Done. Restarting...");
  delay(1000);
  ESP.restart();
}

void handleDevicePassword() {
  String current = server.arg("current");
  String next    = server.arg("newpass");
  String confirm = server.arg("confirm");
  bool turnOff   = server.hasArg("disable");

  String result;
  if (devicePassword.length() > 0 && current != devicePassword) {
    result = "wrong";
  } else if (turnOff) {
    devicePassword = "";
    result = "off";
  } else if (next.length() < 8) {
    result = "short";
  } else if (next != confirm) {
    result = "mismatch";
  } else {
    devicePassword = next;
    result = "saved";
  }

  if (result == "saved" || result == "off") {
    prefs.putString("devPass", devicePassword);
    restartNetworkServices();
  }

  server.sendHeader("Location", "/?dev=" + result + "#network");
  server.send(303);
}

void handleForgetWiFi() {
  if (devicePassword.length() > 0 && server.arg("current") != devicePassword) {
    server.sendHeader("Location", "/?dev=wrong#network");
    server.send(303);
    return;
  }

  String body;
  body += "<h1>WiFi forgotten</h1>";
  body += "<p>Ghostlight is restarting into setup mode. On your phone or laptop, join the WiFi network <b>";
  body += SETUP_AP_NAME;
  body += "</b> and choose your new network. If the setup page does not open by itself, go to <b>http://192.168.4.1</b>.</p>";
  server.send(200, "text/html; charset=utf-8", simplePage("WiFi forgotten", body));

  delay(1000);
  prefs.putBool("wifiSaved", false);
  WiFiManager wm;
  wm.resetSettings();
  ESP.restart();
}

// =========================================================
// WEB: AI USAGE API
// =========================================================
// POST /api/usage with JSON:
// {"rows":[{"label":"Claude","percent":23.5,"percent2":41,"text":"24%","resets_in":7200}, ...]}
// percent/percent2 are 0-100 (leave out if unknown); text is optional; resets_in is
// the seconds until the main (5-hour) window resets, shown on the full-width card.
// Needs the device password (HTTP basic auth, user "admin") when one is set.
void handleUsagePost() {
  if (devicePassword.length() > 0 && !server.authenticate(OTA_USER, devicePassword.c_str())) {
    server.requestAuthentication(BASIC_AUTH, "Ghostlight", "Device password required");
    return;
  }
  if (!server.hasArg("plain")) {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing JSON body\"}");
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, server.arg("plain"))) {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid JSON\"}");
    return;
  }
  JsonArrayConst rows = doc["rows"];
  if (rows.isNull()) {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"rows missing\"}");
    return;
  }

  int count = 0;
  for (JsonObjectConst r : rows) {
    if (count >= USAGE_MAX_ROWS) break;
    UsageRow& row = usageRows[count];

    strlcpy(row.label, r["label"] | "?", sizeof(row.label));
    row.percent  = r["percent"].isNull()  ? -1.0f : constrain(r["percent"].as<float>(), 0.0f, 100.0f);
    row.percent2 = r["percent2"].isNull() ? -1.0f : constrain(r["percent2"].as<float>(), 0.0f, 100.0f);
    row.resetsIn = r["resets_in"].isNull() ? -1 : max(0L, r["resets_in"].as<long>());

    const char* text = r["text"] | "";
    if (*text) {
      strlcpy(row.text, text, sizeof(row.text));
    } else if (row.percent >= 0) {
      snprintf(row.text, sizeof(row.text), "%d%%", (int)lroundf(row.percent));
    } else {
      strlcpy(row.text, "--", sizeof(row.text));
    }
    count++;
  }

  usageRowCount = count;
  usageReceivedMs = millis();
  clearWidgetCaches();

  char reply[40];
  snprintf(reply, sizeof(reply), "{\"ok\":true,\"rows\":%d}", count);
  server.send(200, "application/json", reply);
}

void sendJson(const JsonDocument& doc) {
  String json;
  serializeJson(doc, json);
  server.send(200, "application/json", json);
}

void handleUsageGet() {
  JsonDocument doc;
  JsonArray rows = doc["rows"].to<JsonArray>();
  for (int i = 0; i < usageRowCount; i++) {
    JsonObject row = rows.add<JsonObject>();
    row["label"] = usageRows[i].label;
    row["percent"] = usageRows[i].percent;
    row["percent2"] = usageRows[i].percent2;
    row["text"] = usageRows[i].text;
    long left = usageResetsIn(i);
    if (left >= 0) row["resets_in"] = left;
  }
  if (usageRowCount) doc["age_sec"] = (millis() - usageReceivedMs) / 1000UL;
  else doc["age_sec"] = nullptr;
  sendJson(doc);
}

// GET /api/info: which firmware is running and how the device is doing.
// "build" identifies the exact firmware image, so update tools can tell
// whether a new one is running (or whether it rolled back).
void handleInfoGet() {
  JsonDocument doc;
  doc["build"] = firmwareImageId();
  doc["built"] = FIRMWARE_BUILT;
  doc["uptime_s"] = millis() / 1000UL;
  doc["ota_state"] = otaImageState();
  doc["partition"] = esp_ota_get_running_partition()->label;
  doc["updates_enabled"] = devicePassword.length() > 0;
  // Not ESP.getFreeHeap(): that also counts ~46 KB of instruction memory, which
  // can't hold ordinary data.
  MemNow mem = memNow();
  doc["free_heap"] = mem.freeBytes;
  doc["largest_free_block"] = mem.largestBlock;
  doc["min_free_heap"] = memLowest();
  JsonObject diag = doc["diagnostics"].to<JsonObject>();
  diag["fetcher_stack_free"] = fetcherStackFree();
  diag["loop_stack_free"] = uxTaskGetStackHighWaterMark(nullptr);
  diag["mqtt_largest_message"] = printerLargestMessage;
  diag["settings_space_free"] = prefs.freeEntries();  // of 630; each 32 bytes
  doc["wifi_rssi"] = WiFi.RSSI();
  JsonObject events = doc["event_log"].to<JsonObject>();
  events["count"] = eventLogCount();
  events["flash_saves"] = eventLogSaves();

  JsonObject data = doc["data"].to<JsonObject>();
  data["temp_c"] = tempC;  // NAN is sent as null
  data["rain_mm"] = precipMm;
  data["kp"] = kpIndex;
  data["sunrise"] = formatMinuteOfDay(sunriseMin);
  data["sunset"] = formatMinuteOfDay(sunsetMin);
  data["last_sync"] = (long long)lastSyncTime;

  PrinterStatus printer = printerSnapshot();
  JsonObject p = doc["printer"].to<JsonObject>();
  p["configured"] = printer.configured;
  p["connected"] = printer.connected;
  p["service"] = printerServiceName(integrations.printerKind);
  if (printer.problem[0]) p["problem"] = printer.problem;
  if (printer.hasData) {
    p["state"] = printer.state;
    p["percent"] = printer.percent;
    p["remaining_min"] = printer.remainingMin;
    if (printer.job[0]) p["job"] = printer.job;
  }

  PveStatus pve = pveSnapshot();
  JsonObject x = doc["server"].to<JsonObject>();
  x["service"] = serverServiceName(integrations.serverKind);
  x["configured"] = pve.configured;
  x["ok"] = pve.ok;
  if (pve.problem[0]) x["problem"] = pve.problem;
  if (pve.hasData) {
    x["node"] = pve.node;
    x["cpu_pct"] = lroundf(pve.cpu * 100.0f);
    x["guests_running"] = pve.guestsRunning;
    x["guests_total"] = pve.guestsTotal;
    JsonArray st = x["storage"].to<JsonArray>();
    for (int i = 0; i < pve.storageCount; i++) {
      JsonObject o = st.add<JsonObject>();
      o["name"] = pve.storages[i].name;
      o["used_pct"] = lround(pve.storages[i].used / pve.storages[i].total * 100.0);
    }
    JsonArray pools = x["zfs"].to<JsonArray>();
    for (int i = 0; i < pve.zfsCount; i++) {
      JsonObject o = pools.add<JsonObject>();
      o["name"] = pve.zfsName[i];
      o["health"] = pve.zfsHealth[i];
    }
  }
  PveHistory pveHist;
  pveHistorySnapshot(pveHist);
  x["history_points"] = pveHist.count;

  JsonObject pc = doc["pc"].to<JsonObject>();
  pc["fresh"] = pcStatsFresh();
  if (pcStats.hasData) {
    pc["name"] = pcStats.name;
    pc["age_s"] = (millis() - pcStats.receivedMs) / 1000;
    if (!isnan(pcStats.cpu)) pc["cpu"] = lroundf(pcStats.cpu);
    if (!isnan(pcStats.gpu)) pc["gpu"] = lroundf(pcStats.gpu);
    pc["history_points"] = pcHistoryCount;
  }

  PiholeStatus ph = piholeSnapshot();
  JsonObject phj = doc["ad_blocker"].to<JsonObject>();
  phj["service"] = blockerServiceName(integrations.blockerKind);
  phj["configured"] = ph.configured;
  phj["ok"] = ph.ok;
  if (ph.problem[0]) phj["problem"] = ph.problem;
  if (ph.hasData) {
    phj["blocking"] = ph.blocking;
    phj["total"] = ph.total;
    phj["blocked"] = ph.blocked;
    phj["percent"] = roundf(ph.percent * 10) / 10;
    phj["clients"] = ph.clients;
    phj["history_hours"] = ph.historyCount;
  }

  DiskStatus disk = diskSnapshot();
  JsonObject dj = doc["disks"].to<JsonObject>();
  dj["configured"] = disk.configured;
  dj["ok"] = disk.ok;
  if (disk.problem[0]) dj["problem"] = disk.problem;
  if (disk.hasData) {
    dj["count"] = disk.count;
    dj["failing"] = disk.failing;
    if (disk.failingNames[0]) dj["failing_names"] = disk.failingNames;
    dj["hottest_c"] = disk.hottestC;
    dj["hottest"] = disk.hottestName;
  }
  DownloadsStatus dl = downloadsSnapshot();
  JsonObject dlj = doc["downloads"].to<JsonObject>();
  dlj["service"] = downloadsServiceName(integrations.downloadsKind);
  dlj["configured"] = dl.configured;
  dlj["ok"] = dl.ok;
  if (dl.problem[0]) dlj["problem"] = dl.problem;
  if (dl.hasData) {
    dlj["kbps"] = lround(dl.downBps / 1024.0);
    dlj["queued"] = dl.queued;
    dlj["seconds_left"] = dl.secondsLeft;
    dlj["paused"] = dl.paused;
    dlj["mb_left"] = lround(dl.mbLeft);
    dlj["disk_free_gb"] = lround(dl.diskFreeGb);
    dlj["job_percent"] = dl.jobPercent;
    static uint16_t speeds[DOWNLOADS_HISTORY];
    dlj["history_points"] = downloadsHistorySnapshot(speeds);
    dlj["newest_failed_at"] = downloadsNewestFailedAt();
  }

  JsonArray custom = doc["custom"].to<JsonArray>();
  for (int i = 0; i < CUSTOM_COUNT; i++) {
    CustomStatus cs = customSnapshot(i);
    JsonObject o = custom.add<JsonObject>();
    o["widget"] = i + 1;
    o["configured"] = cs.configured;
    if (!cs.configured) continue;
    o["name"] = cs.name;
    o["ok"] = cs.ok;
    if (cs.problem[0]) o["problem"] = cs.problem;
    if (!cs.hasData) continue;
    if (cs.numeric) o["value"] = cs.number;
    else o["value"] = cs.text;
    if (cs.unit[0]) o["unit"] = cs.unit;
    if (cs.percent >= 0) o["percent"] = lroundf(cs.percent);
  }

  AgileSummary agile = agileSummary();
  JsonObject ag = doc["agile"].to<JsonObject>();
  ag["configured"] = agile.configured;
  ag["ok"] = agile.ok;
  if (agile.problem[0]) ag["problem"] = agile.problem;
  ag["slots"] = agile.count;
  if (!isnan(agile.nowPrice)) ag["now_p"] = agile.nowPrice;
  if (time_t cheapest = agileCheapestStart()) ag["cheapest_start"] = (uint32_t)cheapest;
  ag["carbon_slots"] = agile.carbonCount;
  if (agile.carbonProblem[0]) ag["carbon_problem"] = agile.carbonProblem;
  if (agile.carbonNow >= 0) ag["carbon_g"] = agile.carbonNow;

  WeatherHistory wh;
  lockData();
  wh = weatherHistory;
  int kpCount = kpHistoryCount;
  unlockData();
  doc["history"]["weather_hours"] = wh.count;
  doc["history"]["weather_now_index"] = wh.nowIndex;
  doc["history"]["kp_points"] = kpCount;

  JsonObject scr = doc["screens"].to<JsonObject>();
  scr["current"] = currentScreen;
  JsonArray list = scr["layout"].to<JsonArray>();
  for (int i = 0; i < SCREEN_COUNT; i++) {
    if (!screenHasWidgets(i)) continue;
    // Cells showing a graph are marked with "*".
    String cells;
    for (int c = 0; c < CELLS_PER_SCREEN; c++) {
      if (c) cells += ",";
      cells += homeWidgetKey(screens[i].cells[c]);
      if (isGraphCell(i, c) && widgetHasGraph(screens[i].cells[c])) cells += "*";
    }
    list.add(screenTitle(i) + ": " + cells);
  }
  sendJson(doc);
}

namespace {
WiFiClient previewClient;

// Streams a finished widget sprite to previewClient as a 24-bit BMP.
void sendSpriteAsBmp(TFT_eSprite& spr) {
  const int w = spriteCardW(), h = spriteCardH();
  const uint32_t rowBytes = (w * 3 + 3) & ~3u;
  const uint32_t imageBytes = rowBytes * h;
  uint8_t header[54] = {'B', 'M'};
  auto put32 = [&](int at, uint32_t v) {
    for (int i = 0; i < 4; i++) header[at + i] = (v >> (8 * i)) & 0xFF;
  };
  put32(2, 54 + imageBytes);
  put32(10, 54);
  put32(14, 40);
  put32(18, w);
  put32(22, h);  // positive height: rows stored bottom-up
  header[26] = 1;
  header[28] = 24;
  put32(34, imageBytes);

  server.setContentLength(54 + imageBytes);
  server.send(200, "image/bmp", "");
  previewClient.write(header, sizeof(header));

  uint8_t row[SCREEN_W * 3 + 4] = {0};
  for (int y = h - 1; y >= 0; y--) {
    for (int x = 0; x < w; x++) {
      uint16_t c = spr.readPixel(x, y);
      uint8_t r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
      row[x * 3 + 0] = (b << 3) | (b >> 2);
      row[x * 3 + 1] = (g << 2) | (g >> 4);
      row[x * 3 + 2] = (r << 3) | (r >> 2);
    }
    previewClient.write(row, rowBytes);
  }
}
}  // namespace

// GET /api/screen: the whole screen as a BMP. The display can't be read back,
// so the page is drawn again, a strip at a time, into a small sprite.
// Optional: page=home|notes|status|energy|log|music, screen=1..N, overlay=timer|alert|boot|rain|log
// (log: the event log with example events).
void handleScreenshot() {
  const int STRIP_H = 32;
  Page savedPage = currentPage;
  int savedScreen = currentScreen;
  bool savedMenu = focusMenuOpen, savedAlert = alertDialogOpen;
  char savedTitle[sizeof(alertTitle)], savedDetail[sizeof(alertDetail)];
  strlcpy(savedTitle, alertTitle, sizeof(savedTitle));
  strlcpy(savedDetail, alertDetail, sizeof(savedDetail));

  String page = server.arg("page");
  if (page == "home") currentPage = PAGE_HOME;
  else if (page == "notes") currentPage = PAGE_NOTES;
  else if (page == "status") currentPage = PAGE_STATUS;
  else if (page == "energy") currentPage = PAGE_ENERGY;
  else if (page == "log") currentPage = PAGE_LOG;
  else if (page == "music") currentPage = PAGE_MUSIC;
  if (server.hasArg("screen")) {
    currentPage = PAGE_HOME;
    currentScreen = constrain((int)server.arg("screen").toInt() - 1, 0, SCREEN_COUNT - 1);
  }
  String overlay = server.arg("overlay");
  bool bootPreview = overlay == "boot";
  bool rainPreview = overlay == "rain";

  // Try a look without saving it: theme=, accent=, text= (keys as on the
  // settings page) and pattern=0..2. Everything is put back afterwards.
  const uint16_t savedColors[7] = {COL_BG, COL_PANEL, COL_PANEL_ALT, COL_STROKE, COL_TEXT, COL_DIM, COL_ACCENT};
  const uint8_t savedPattern = bgPattern;
  const String savedTextKey = textColorKey;
  bool tryLook = server.hasArg("theme") || server.hasArg("accent") || server.hasArg("text") || server.hasArg("pattern");
  if (tryLook) {
    String accent = server.hasArg("accent") ? server.arg("accent") : prefs.getString("accent", "cyan");
    String theme = server.hasArg("theme") ? server.arg("theme") : prefs.getString("bg", "slate");
    applyThemeByKey(accent, theme);
    applyTextColorByKey(server.hasArg("text") ? server.arg("text") : savedTextKey);
    if (server.hasArg("pattern")) bgPattern = constrain((int)server.arg("pattern").toInt(), 0, 2);
  }
  if (overlay == "log") {
    currentPage = PAGE_LOG;
    eventLogPreview(true);
  } else if (overlay == "timer") {
    currentPage = PAGE_HOME;
    focusMenuOpen = true;
  } else if (overlay == "alert" && !alertDialogOpen) {
    alertDialogOpen = true;
    strlcpy(alertTitle, "Print finished", sizeof(alertTitle));
    strlcpy(alertDetail, "Benchy.3mf", sizeof(alertDetail));
  }

  // Static: a sprite made on the stack starts with a garbage FreeFont pointer
  // (TFT_eSprite doesn't clear it), which crashes the first font 1 text.
  static TFT_eSprite strip(&tft);
  strip.setTextFont(1);
  strip.setColorDepth(16);
  if (!strip.createSprite(SCREEN_W, STRIP_H)) {
    server.send(503, "text/plain", "Not enough memory");
  } else {
    const uint32_t rowBytes = SCREEN_W * 3;
    const uint32_t imageBytes = rowBytes * SCREEN_H;
    uint8_t header[54] = {'B', 'M'};
    auto put32 = [&](int at, uint32_t v) {
      for (int i = 0; i < 4; i++) header[at + i] = (v >> (8 * i)) & 0xFF;
    };
    put32(2, 54 + imageBytes);
    put32(10, 54);
    put32(14, 40);
    put32(18, SCREEN_W);
    put32(22, (uint32_t)(-SCREEN_H));  // negative height: rows stored top-down
    header[26] = 1;
    header[28] = 24;
    put32(34, imageBytes);
    WiFiClient client = server.client();
    server.setContentLength(54 + imageBytes);
    server.send(200, "image/bmp", "");
    client.write(header, sizeof(header));

    static uint8_t row[SCREEN_W * 3];
    for (int top = 0; top < SCREEN_H; top += STRIP_H) {
      // A card is skipped when memory is short for a moment (a TLS fetch in
      // the background); the screen redraws it later, here the strip is redone.
      for (int attempt = 0; attempt < 5; attempt++) {
        uint32_t failuresBefore = spriteAllocFailures;
        strip.setOrigin(0, -top);
        strip.fillSprite(COL_BG);
        gfx = &strip;
        captureStrip = &strip;
        if (bootPreview) {
          bootScreenPreview();
        } else if (rainPreview) {
          screensaverPreview();
        } else {
          drawCurrentPageFull();
          updateCurrentPageDynamic();
        }
        gfx = &tft;
        captureStrip = nullptr;
        if (spriteAllocFailures == failuresBefore) break;
        delay(150);
      }
      strip.setOrigin(0, 0);
      for (int y = 0; y < STRIP_H; y++) {
        for (int x = 0; x < SCREEN_W; x++) {
          uint16_t c = strip.readPixel(x, y);
          uint8_t r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
          row[x * 3 + 0] = (b << 3) | (b >> 2);
          row[x * 3 + 1] = (g << 2) | (g >> 4);
          row[x * 3 + 2] = (r << 3) | (r >> 2);
        }
        client.write(row, rowBytes);
      }
    }
    strip.deleteSprite();
  }

  if (tryLook) {
    COL_BG = savedColors[0]; COL_PANEL = savedColors[1]; COL_PANEL_ALT = savedColors[2]; COL_STROKE = savedColors[3];
    COL_TEXT = savedColors[4]; COL_DIM = savedColors[5]; COL_ACCENT = savedColors[6];
    textColorKey = savedTextKey;
    bgPattern = savedPattern;
  }
  currentPage = savedPage;
  currentScreen = savedScreen;
  focusMenuOpen = savedMenu;
  alertDialogOpen = savedAlert;
  eventLogPreview(false);
  strlcpy(alertTitle, savedTitle, sizeof(alertTitle));
  strlcpy(alertDetail, savedDetail, sizeof(alertDetail));
  if (!alertDialogOpen) setBacklight(sleepOff ? BL_OFF : sleepDimmed ? BL_DIM : BL_FULL);
  pageDirty = true;  // the drawing above updated the redraw caches
}

// GET /api/widget?type=moon: draws one Home widget off-screen, exactly as it
// would look right now, and returns it as a BMP image. (The display on this
// board can't be read back, so this is the way to see a widget remotely.)
void handleWidgetPreview() {
  if (server.arg("type") == "energy") {  // the Energy page: part 0 = now card, 1-2 = chart halves
    previewClient = server.client();
    spriteCaptureHook = sendSpriteAsBmp;
    drawEnergyPreview(constrain((int)server.arg("part").toInt(), 0, 3), server.arg("demo") == "1");
    spriteCaptureHook = nullptr;
    previewClient = WiFiClient();
    return;
  }
  HomeWidgetType type = homeWidgetFromKey(server.arg("type"));
  if (type == HOME_WIDGET_NONE) {
    server.send(404, "text/plain", "Unknown widget type");
    return;
  }
  int x, y, w, h;
  getCellRect(0, isWideWidget(type), x, y, w, h);

  previewClient = server.client();
  spriteCaptureHook = sendSpriteAsBmp;
  uint32_t scratchCache = 0;
  printerDemo = server.arg("demo") == "1";
  drawWidget(type, 0, 0, w, h, scratchCache, true, server.arg("graph") == "1");
  printerDemo = false;
  spriteCaptureHook = nullptr;
  previewClient = WiFiClient();
}

void setupWebServer() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/info", HTTP_GET, handleInfoGet);
  server.on("/api/trace", HTTP_GET, handleTraceGet);
  server.on("/api/coredump", HTTP_GET, handleCoredumpGet);
  server.on("/api/widget", HTTP_GET, handleWidgetPreview);
  server.on("/api/screen", HTTP_GET, handleScreenshot);
  registerWebStyleRoutes();
  server.on("/api/media", HTTP_POST, handleMediaPost);
  server.on("/api/media/art", HTTP_POST, handleMediaArtDone, handleMediaArtUpload);
  server.on("/api/usage", HTTP_POST, handleUsagePost);
  server.on("/api/pc", HTTP_POST, handlePcPost);
  server.on("/api/custom", HTTP_POST, handleCustomPost);
  server.on("/api/usage", HTTP_GET, handleUsageGet);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/update", HTTP_GET, handleUpdatePage);
  server.on("/update", HTTP_POST, handleUpdateDone, handleUpdateUpload);
  server.on("/device", HTTP_POST, handleDevicePassword);
  server.on("/wifireset", HTTP_POST, handleForgetWiFi);
  server.begin();
}
