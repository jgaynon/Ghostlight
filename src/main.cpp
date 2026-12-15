// Entry point: setup() and loop().
#include "app.h"

// =========================================================
// SETUP / LOOP
// =========================================================
void waitForNtpTime() {
  time_t now = time(nullptr);
  unsigned long t0 = millis();
  while (now < 1700000000 && millis() - t0 < 10000) {
    delay(200);
    now = time(nullptr);
  }
}

// Shows a pending pop-up from the fetch task: print finished/failed, ZFS pool
// problem, failing disk, failed download, cheap electricity. One at a time: the
// next waits until the one on screen is closed.
void showPendingAlerts() {
  if (alertDialogOpen) return;
  char title[sizeof(alertTitle)];
  char detail[sizeof(alertDetail)];
  EventKind kind;
  if (takePrinterAlert(title, sizeof(title), detail, sizeof(detail), kind)) openAlertDialog(title, detail, kind);
  else if (takePveAlert(title, sizeof(title), detail, sizeof(detail))) openAlertDialog(title, detail);
  else if (takeDiskAlert(title, sizeof(title), detail, sizeof(detail))) openAlertDialog(title, detail);
  else if (takeDownloadAlert(title, sizeof(title), detail, sizeof(detail))) openAlertDialog(title, detail);
  else if (takeAgileAlert(title, sizeof(title), detail, sizeof(detail), kind)) openAlertDialog(title, detail, kind);
}

void setup() {
  Serial.begin(115200);
  memTraceBegin();
  dataMutex = xSemaphoreCreateMutex();

  pinMode(BACKLIGHT_PIN, OUTPUT);
  analogWrite(BACKLIGHT_PIN, BL_FULL);
  pinMode(AUX_POWER_PIN, OUTPUT);
  digitalWrite(AUX_POWER_PIN, HIGH);

  loadStoredSettings();
  eventLogBegin();  // records why the device (re)started
  setBacklight(BL_FULL);
  lastInteractionMs = millis();

  delay(200);

  tft.init();
  tft.setRotation(ROT);
  tft.invertDisplay(INV);
  tft.setSwapBytes(true);

  // A log of the boot steps on screen (boot_screen.cpp).
  bootScreenBegin();
  bootStepDone(bootStep("Display"), BOOT_OK, String(SCREEN_W) + "x" + SCREEN_H);

  int step = bootStep("Touch");
  touchSPI.begin(T_SCK, T_MISO, T_MOSI);
  pinMode(TOUCH_CS_PIN, OUTPUT);
  digitalWrite(TOUCH_CS_PIN, HIGH);
  ts.begin(touchSPI);
  ts.setRotation(ROT);
  bootStepDone(step, BOOT_OK, "XPT2046");

  step = bootStep("WiFi");
  connectWiFiAtBoot();
  bootScreenRedraw();  // the setup portal may have drawn over it
  bool online = WiFi.status() == WL_CONNECTED;
  if (!wifiEnabled) bootStepDone(step, BOOT_OFF, "turned off");
  else if (online) bootStepDone(step, BOOT_OK, WiFi.localIP().toString());
  else bootStepDone(step, BOOT_FAIL, "retrying later");

  step = bootStep("Time");
  configTzTime(timezonePosixByKey(timezoneKey),
               "pool.ntp.org", "time.google.com", "time.cloudflare.com");
  if (online) waitForNtpTime();
  time_t now = time(nullptr);
  if (now > 1700000000) {
    struct tm tmNow;
    localtime_r(&now, &tmNow);
    bootStepDone(step, BOOT_OK, formatClockParts(tmNow, false));
  } else {
    bootStepDone(step, BOOT_FAIL, "not synced yet");
  }

  step = bootStep("Web UI");
  setupWebServer();
  bootStepDone(step, BOOT_OK, String(DEVICE_HOSTNAME) + ".local");

  memTrace(TRACE_MARK, "setup done");
  startBackgroundFetcher();  // weather, Kp, Proxmox and the printer, off the UI thread
  if (online) bootWaitForServices(7000);
  memTrace(TRACE_MARK, "first page");

  pageDirty = true;
  dataDirty = true;
  notesDirty = true;

  drawCurrentPageFull();
  updateCurrentPageDynamic();

  lastClockTick = millis();
  lastScreenChangeMs = millis();
}

void loop() {
  server.handleClient();
  char watched[17];
  snprintf(watched, sizeof(watched), "web %s", server.uri().c_str());
  memWatch(watched);
  handleNetworkServices();
  updateWiFiConnectionState();
  confirmOtaImageWhenHealthy();
  updateFocusTimerState();
  updateAlertDialogState();
  showPendingAlerts();
  updateScreenRotation();
  handleAutoSleep();
  updatePixelShift();
  mediaHousekeeping();
  eventLogHousekeeping();
  checkFetcherAlive();
  memWatch("loop");

  int tx = 0, ty = 0;
  if (touchNewPress(tx, ty)) {
    lastInteractionMs = millis();

    if (screensaverActive) {  // a tap only ends the screensaver
      wakeDisplay();
      return;
    }

    if (sleepOff) {
      if (manualDimMode) {
        sleepOff = false;
        sleepDimmed = true;
        setBacklight(BL_DIM);
        pageDirty = true;
      } else {
        wakeDisplay();
      }
      return;
    }

    if (handleAlertTouch(tx, ty)) {
      return;
    }

    if (tx >= SCREEN_W - 36 && ty <= TOPBAR_H) {
      toggleSleepMode();
      pageDirty = true;
    } else {
      if (sleepDimmed) {
        if (!manualDimMode) {
          wakeDisplay();
        } else {
          if (!handleHomeTouch(tx, ty) && !handleStatusTouch(tx, ty) && !handleLogTouch(tx, ty) &&
              !handleMusicTouch(tx, ty)) {
            handleNavTouch(tx, ty);
          }
        }
      } else {
        if (!handleHomeTouch(tx, ty) && !handleStatusTouch(tx, ty) && !handleLogTouch(tx, ty) &&
            !handleMusicTouch(tx, ty)) {
          handleNavTouch(tx, ty);
        }
      }
    }
  }

  // The Music page redraws as soon as a push or a tap changes it, not just
  // on the once-a-second tick (cheap when nothing changed).
  if (currentPage == PAGE_MUSIC && lastDrawnPage == PAGE_MUSIC && !pageDirty && !alertDialogOpen && !focusMenuOpen &&
      !screensaverActive) {
    updateMusicDynamic();
  }

  maybeStartScreensaver();
  if (screensaverActive) {
    screensaverFrame();
    return;  // the page stays hidden; it's redrawn when the screensaver ends
  }

  if (pageDirty || lastDrawnPage != currentPage) {
    drawCurrentPageFull();
    updateCurrentPageDynamic();
    pageDirty = false;
    dataDirty = false;
    snprintf(watched, sizeof(watched), "draw page %d", (int)currentPage);
    memWatch(watched);
  }

  if (millis() - lastClockTick >= CLOCK_TICK_MS) {
    lastClockTick = millis();
    updateCurrentPageDynamic();
    dataDirty = false;
  }

  delay(10);
}
