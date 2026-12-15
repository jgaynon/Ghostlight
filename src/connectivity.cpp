// WiFi (setup portal, reconnects), mDNS, network OTA, update rollback, and their screens.
#include "app.h"
#include <WiFiManager.h>
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <esp_ota_ops.h>

// Tells the ESP32 core not to accept a new update at boot; confirmOtaImageWhenHealthy() does it later.
extern "C" bool verifyRollbackLater() { return true; }

// Returns "pending" while a freshly installed update is still on probation.
String otaImageState() {
  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK) return "unknown";
  if (state == ESP_OTA_IMG_PENDING_VERIFY) return "pending";
  if (state == ESP_OTA_IMG_VALID) return "valid";
  return "factory";  // flashed by USB, not through an update
}

// Short ID of the running firmware image: the start of the SHA-256 that the
// build tools append to every image (the last 32 bytes of the .bin file).
String firmwareImageId() {
  static String id;
  if (id.length() == 0) {
    uint8_t sha[32];
    if (esp_partition_get_sha256(esp_ota_get_running_partition(), sha) == ESP_OK) {
      char hex[17];
      for (int i = 0; i < 8; i++) snprintf(hex + i * 2, 3, "%02x", sha[i]);
      id = hex;
    } else {
      id = "unknown";
    }
  }
  return id;
}

// Marks a freshly installed update as good once it has been online for a while.
void confirmOtaImageWhenHealthy() {
  static bool done = false;
  static unsigned long onlineSinceMs = 0;
  if (done) return;

  if (WiFi.status() != WL_CONNECTED) {
    onlineSinceMs = 0;
    return;
  }
  if (onlineSinceMs == 0) onlineSinceMs = millis();
  if (millis() - onlineSinceMs < OTA_CONFIRM_MS) return;

  done = true;
  if (otaImageState() == "pending") {
    esp_ota_mark_app_valid_cancel_rollback();
    Serial.println("Update confirmed: this firmware is now the one to keep");
  }
}

// =========================================================
// WIFI SETUP PORTAL / OTA SCREENS
// =========================================================
void drawInfoScreen(const char* title) {
  tft.fillScreen(COL_BG);
  tft.fillRect(0, 0, SCREEN_W, TOPBAR_H, COL_PANEL_ALT);
  tft.drawFastHLine(0, TOPBAR_H - 1, SCREEN_W, COL_STROKE);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(COL_TEXT, COL_PANEL_ALT);
  drawText(tft, title, 10, 9, TEXT_BODY);
}

void showSetupPortalScreen() {
  setBacklight(BL_FULL);
  drawInfoScreen("WiFi setup");
  drawCard(8, 44, 224, 228, true);

  tft.setTextColor(COL_DIM, COL_PANEL);
  drawText(tft, "1. On your phone, join WiFi:", 18, 56, TEXT_BODY);
  tft.setTextColor(COL_ACCENT, COL_PANEL);
  drawText(tft, SETUP_AP_NAME, 18, 78, TEXT_VALUE);

  tft.setTextColor(COL_TEXT, COL_PANEL);
  drawText(tft, "2. A setup page opens.", 18, 116, TEXT_BODY);
  tft.setTextColor(COL_DIM, COL_PANEL);
  drawText(tft, "If not, browse to", 30, 136, TEXT_BODY);
  tft.setTextColor(COL_ACCENT, COL_PANEL);
  drawText(tft, "192.168.4.1", 30, 154, TEXT_BODY);

  tft.setTextColor(COL_TEXT, COL_PANEL);
  drawText(tft, "3. Pick your network,", 18, 182, TEXT_BODY);
  drawText(tft, "    enter the password, save.", 18, 200, TEXT_BODY);

  tft.setTextColor(COL_DIM, COL_PANEL);
  drawText(tft, "Closes after " + String(SETUP_PORTAL_TIMEOUT_SEC / 60) + " min if unused.", 18, 240, TEXT_BODY);
}

void showUpdateScreen(const String& source) {
  wakeDisplay();
  drawInfoScreen("Firmware update");
  drawCard(8, 44, 224, 160, true);
  tft.setTextColor(COL_TEXT, COL_PANEL);
  drawText(tft, "Updating...", 18, 58, TEXT_VALUE);
  tft.setTextColor(COL_DIM, COL_PANEL);
  drawText(tft, "Via " + source, 18, 90, TEXT_BODY);
  tft.setTextColor(COL_YELLOW, COL_PANEL);
  drawText(tft, "Do not unplug.", 18, 110, TEXT_BODY);
}

// percent < 0 means the total size is unknown; detail is shown under the bar.
void drawUpdateProgress(int percent, const String& detail) {
  const int bx = 18, by = 140, bw = 204, bh = 14;
  tft.drawRoundRect(bx, by, bw, bh, 6, COL_STROKE);
  if (percent >= 0) {
    int fillW = (bw - 4) * constrain(percent, 0, 100) / 100;
    tft.fillRoundRect(bx + 2, by + 2, fillW, bh - 4, 4, COL_ACCENT);
  }
  tft.fillRect(bx, by + bh + 6, bw, 18, COL_PANEL);
  tft.setTextColor(COL_TEXT, COL_PANEL);
  String text = detail.length() ? detail : String(percent) + "%";
  drawText(tft, text, bx, by + bh + 6, TEXT_BODY);
}

// =========================================================
// WIFI / NETWORK SERVICES
// =========================================================
void configureWiFiManager(WiFiManager& wm) {
  wm.setHostname(DEVICE_HOSTNAME);
  wm.setTitle("Ghostlight");
  wm.setDarkMode(true);
  wm.setConnectTimeout(20);
  wm.setConfigPortalTimeout(SETUP_PORTAL_TIMEOUT_SEC);
  // Only offer WiFi setup in the portal. The portal has no password, so its
  // built-in firmware upload page must stay hidden.
  static std::vector<const char*> menu = {"wifi", "exit"};
  wm.setMenu(menu);
  wm.setAPCallback([](WiFiManager*) { showSetupPortalScreen(); });
}

void startNetworkServices() {
  if (!mdnsRunning && MDNS.begin(DEVICE_HOSTNAME)) {
    MDNS.addService("http", "tcp", 80);
    mdnsRunning = true;
  }

  // Network OTA (Arduino IDE / PlatformIO) only runs when a device password is set.
  if (!otaRunning && devicePassword.length() > 0) {
    ArduinoOTA.setHostname(DEVICE_HOSTNAME);
    ArduinoOTA.setPassword(devicePassword.c_str());
    ArduinoOTA.setMdnsEnabled(false);  // mDNS is managed above
    ArduinoOTA.onStart([]() {
      showUpdateScreen("network upload");
      pauseFetchingAndWait(15000);  // see fetcher.cpp
    });
    ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
      pauseFetching(15000);
      static int lastPercent = -1;
      int percent = total ? (int)((progress * 100ULL) / total) : -1;
      if (percent != lastPercent) {
        lastPercent = percent;
        drawUpdateProgress(percent, "");
      }
    });
    ArduinoOTA.onEnd([]() { drawUpdateProgress(100, "Done. Restarting..."); });
    ArduinoOTA.onError([](ota_error_t error) {
      String reason = "Update failed";
      if (error == OTA_AUTH_ERROR) reason = "Wrong password";
      else if (error == OTA_BEGIN_ERROR) reason = "Not enough space";
      else if (error == OTA_CONNECT_ERROR || error == OTA_RECEIVE_ERROR) reason = "Connection lost";
      drawUpdateProgress(0, reason);
      delay(3000);
      pageDirty = true;
    });
    ArduinoOTA.begin();
    if (mdnsRunning) MDNS.enableArduino(3232, true);
    otaRunning = true;
  }
}

void stopNetworkServices() {
  if (otaRunning) {
    ArduinoOTA.end();
    otaRunning = false;
  }
  if (mdnsRunning) {
    MDNS.end();
    mdnsRunning = false;
  }
}

void restartNetworkServices() {
  stopNetworkServices();
  if (wifiEnabled && WiFi.status() == WL_CONNECTED) startNetworkServices();
}

void beginWiFiConnect() {
  if (!wifiEnabled) {
    WiFi.disconnect(true, false);  // turn the radio off but keep saved credentials
    WiFi.mode(WIFI_OFF);
    wifiConnectInProgress = false;
    return;
  }

  WiFi.setHostname(DEVICE_HOSTNAME);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin();  // uses the credentials saved by the setup portal
  wifiConnectInProgress = true;
  wifiConnectStartedMs = millis();
}

void connectWiFiAtBoot() {
  if (!wifiEnabled) {
    beginWiFiConnect();
    return;
  }

  WiFi.setHostname(DEVICE_HOSTNAME);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);

  WiFiManager wm;
  configureWiFiManager(wm);

  // With saved credentials, never hold boot in the portal: after a power cut the
  // router may still be starting. Ghostlight keeps retrying in the background, and
  // the Status page can open the portal if the saved network is really gone.
  // getWiFiIsSaved() can read empty this early on ESP32 core 4.x, so also trust
  // our own flag, set once a saved network has connected.
  bool hasSavedWiFi = wm.getWiFiIsSaved() || prefs.getBool("wifiSaved", false);
  wm.setEnableConfigPortal(!hasSavedWiFi);

  if (!wm.autoConnect(SETUP_AP_NAME)) {
    WiFi.mode(WIFI_STA);
    if (hasSavedWiFi) beginWiFiConnect();
  }
  lastWifiRetryMs = millis();
}

// Opens the setup portal from the running device (Status page). Blocks until the
// user saves a network or the portal times out.
void runSetupPortalNow() {
  server.stop();  // the portal needs port 80
  stopNetworkServices();

  WiFiManager wm;
  configureWiFiManager(wm);
  bool ok = wm.startConfigPortal(SETUP_AP_NAME);

  WiFi.mode(WIFI_STA);
  if (!ok) beginWiFiConnect();
  server.begin();

  wifiWasConnected = false;
  lastWifiRetryMs = millis();
  lastInteractionMs = millis();
  pageDirty = true;
}

void onWiFiConnected() {
  logEvent(EV_OK, "WiFi connected, %s", WiFi.localIP().toString().c_str());
  if (!prefs.getBool("wifiSaved", false)) prefs.putBool("wifiSaved", true);
  startNetworkServices();
  // Not the first time: the fetch task starts with a full round of its own, and
  // a second one right after would coincide with drawing the first page.
  static bool reconnected = false;
  if (reconnected) requestFetchAll();
  reconnected = true;
  dataDirty = true;
  pageDirty = true;

  Serial.print("Ghostlight web: http://");
  Serial.print(WiFi.localIP());
  Serial.print("  or  http://");
  Serial.print(DEVICE_HOSTNAME);
  Serial.println(".local");
}

void updateWiFiConnectionState() {
  if (!wifiEnabled) return;

  bool connected = WiFi.status() == WL_CONNECTED;

  if (connected && !wifiWasConnected) {
    wifiWasConnected = true;
    wifiConnectInProgress = false;
    wifiRetryCount = 0;
    onWiFiConnected();
    return;
  }

  if (!connected && wifiWasConnected) {
    logEvent(EV_WARN, "WiFi lost");
    wifiWasConnected = false;
    lastWifiRetryMs = millis();
    pageDirty = true;
  }

  if (connected) return;

  if (wifiConnectInProgress) {
    if (millis() - wifiConnectStartedMs >= WIFI_CONNECT_TIMEOUT_MS) {
      wifiConnectInProgress = false;
      lastWifiRetryMs = millis();
      pageDirty = true;
    }
    return;
  }

  // Not connected and not trying: retry the saved network. The first retries come
  // quickly, because a connect right after a restart often fails once (the router
  // may still hold the old connection); after that, once a minute.
  static const unsigned long QUICK_RETRY_MS[] = {3000UL, 10000UL, 20000UL};
  const uint8_t quickRetries = sizeof(QUICK_RETRY_MS) / sizeof(QUICK_RETRY_MS[0]);
  unsigned long interval = wifiRetryCount < quickRetries ? QUICK_RETRY_MS[wifiRetryCount] : WIFI_RETRY_INTERVAL_MS;
  if (millis() - lastWifiRetryMs >= interval) {
    lastWifiRetryMs = millis();
    if (wifiRetryCount < 255) wifiRetryCount++;
    beginWiFiConnect();
  }
}

void setWifiEnabled(bool enabled) {
  wifiEnabled = enabled;
  prefs.putBool("wifiEnabled", wifiEnabled);

  if (!wifiEnabled) {
    stopNetworkServices();
    wifiConnectInProgress = false;
    wifiWasConnected = false;
    WiFi.disconnect(true, false);  // keep saved credentials
    WiFi.mode(WIFI_OFF);
  } else {
    beginWiFiConnect();
  }

  dataDirty = true;
  pageDirty = true;
}

// Called from loop(): lets network OTA (Arduino IDE / PlatformIO uploads) run.
void handleNetworkServices() {
  if (otaRunning) ArduinoOTA.handle();
}
