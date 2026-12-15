// Background task that does all network fetching, so downloads never freeze
// the screen or touch handling. It runs on core 0 (with the WiFi stack); the
// Arduino loop() with drawing and touch runs on core 1.
#include "app.h"

namespace {

volatile bool fetchAllRequested = true;
TaskHandle_t fetcherHandle = nullptr;
constexpr unsigned long CHECK_INTERVAL_MS = 500;  // how often to see whether a fetch is due

// One service's fetch is a few requests with 13 s limits each, so a step that
// takes this long is stuck: blocked for good on a lock or a connection, which
// the task watchdog can't see (it only notices a task that keeps core 0 busy).
// loop() then restarts Ghostlight (checkFetcherAlive).
constexpr unsigned long STUCK_MS = 3UL * 60UL * 1000UL;
volatile unsigned long stepStartMs = 0;
const char* volatile stepName = "start";
volatile unsigned long pausedUntilMs = 0;
volatile bool idleWhilePaused = false;  // the fetcher has seen the pause and is waiting it out

void step(const char* name, void (*work)()) {
  stepName = name;
  stepStartMs = millis();
  work();
}

void fetcherTask(void*) {
  unsigned long lastCheckMs = 0;
  for (;;) {
    stepName = "waiting";
    stepStartMs = millis();
    if ((long)(pausedUntilMs - millis()) > 0) {  // firmware is arriving
      idleWhilePaused = true;
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    idleWhilePaused = false;
    bool online = WiFi.status() == WL_CONNECTED && time(nullptr) > 1700000000;  // and the clock is set
    if (online) {
      bool checkNow = fetchAllRequested || millis() - lastCheckMs >= CHECK_INTERVAL_MS;
      if (fetchAllRequested) {
        fetchAllRequested = false;
        lastWeatherFetch = 0;
        lastKpFetch = 0;
        proxmoxRefreshNow();
        agileRefreshNow();
        piholeRefreshNow();
        homelabRefreshNow();
        customRefreshNow();
      }
      // The printer streams its updates, so it is serviced every time round;
      // everything else only needs checking twice a second.
      if (checkNow) {
        lastCheckMs = millis();
        step("weather", ensureWeather);
        step("Kp index", ensureKpIndex);
        step("server", ensureProxmox);
        step("energy", ensureAgile);
        step("ad blocker", ensurePihole);
        step("disks", ensureScrutiny);
        step("downloads", ensureDownloads);
        step("custom", ensureCustomWidgets);
      }
      step("printer", printerService);
    } else {
      step("printer", printerDisconnect);
    }
    // A connected printer streams updates, so check for them often.
    vTaskDelay(pdMS_TO_TICKS(printerIsConnected() ? 20 : 250));
  }
}

}  // namespace

uint32_t fetcherStackFree() {
  return fetcherHandle ? uxTaskGetStackHighWaterMark(fetcherHandle) : 0;
}

void requestFetchAll() {
  fetchAllRequested = true;
}

void startBackgroundFetcher() {
  if (fetcherHandle) return;
  // TLS handshakes and JSON parsing need more than the default stack. 12 KB
  // leaves ~5 KB spare at the deepest seen (see /api/info diagnostics).
  //
  // Priority 1, just above core 0's idle task, which therefore only runs while
  // the fetcher waits. Long computing can starve it and trip the task watchdog;
  // see pauseFetchingAndWait for the one place that happened.
  xTaskCreatePinnedToCore(fetcherTask, "fetcher", 12288, nullptr, 1, &fetcherHandle, 0);
}

void pauseFetching(uint32_t ms) {
  pausedUntilMs = millis() + ms;
}

// A TLS key exchange is about a second of pure computing. During a firmware
// upload, core 0 is also busy taking in the data, the exchange stretched past
// 5 s with the idle task shut out, and the task watchdog restarted Ghostlight
// mid-upload. So the upload waits until the fetch in progress has finished.
void pauseFetchingAndWait(uint32_t ms) {
  pauseFetching(ms);
  if (!fetcherHandle || xTaskGetCurrentTaskHandle() == fetcherHandle) return;
  unsigned long start = millis();
  while (!idleWhilePaused && millis() - start < 20000) {
    pauseFetching(ms);  // keep the pause from running out while we wait
    delay(50);
  }
}

void checkFetcherAlive() {
  if (!fetcherHandle) return;
  unsigned long started = stepStartMs;
  if (millis() - started < STUCK_MS) return;
  logEvent(EV_ALERT, "Fetching stuck (%s), restarting", stepName);
  delay(200);  // let the log entry settle
  ESP.restart();
}
