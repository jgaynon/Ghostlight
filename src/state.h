// State shared between modules. Defined in state.cpp.
#pragma once
#include <Arduino.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <WebServer.h>
#include <Preferences.h>
#include "app_config.h"

extern const char* const FIRMWARE_BUILT;  // when state.cpp was last compiled (informational)

// Hardware and services
extern TFT_eSPI tft;
extern TFT_eSprite sprSmall;  // every card is drawn in this (see beginSprite)
extern SPIClass touchSPI;
extern XPT2046_Touchscreen ts;
extern WebServer server;
extern Preferences prefs;

// Location
extern float LAT;
extern float LNG;
extern String locationName;

// Theme colours (RGB565), set by applyThemeByKey() / applyTextColorByKey()
extern uint16_t COL_BG;
extern uint16_t COL_PANEL;
extern uint16_t COL_PANEL_ALT;
extern uint16_t COL_STROKE;
extern uint16_t COL_TEXT;
extern uint16_t COL_DIM;
extern uint16_t COL_ACCENT;

// User settings
extern String textColorKey;
extern String unitKey;          // metric = C/mm, imperial = F/in
extern String windUnitKey;      // ms, kmh, mph or kn
extern String regionFormatKey;  // date format: europe = dd.mm.yyyy, slash = dd/mm/yyyy, us = mm/dd/yyyy, iso = yyyy-mm-dd
extern String clockFormatKey;   // "24" or "12" (AM/PM)
extern String timezoneKey;
extern String notesText;
extern String buddyNickname;
extern ScreenConfig screens[SCREEN_COUNT];
extern int screenRotateSec;  // 0 = don't rotate screens automatically
extern uint32_t graphCells;  // cells showing a graph: bit screen * CELLS_PER_SCREEN + cell
enum BackgroundPattern : uint8_t { BG_PLAIN = 0, BG_GRID = 1, BG_SCANLINES = 2 };
extern uint8_t bgPattern;          // behind the cards
extern bool pixelShiftEnabled;     // burn-in protection
extern IntegrationConfig integrations;  // guard with dataMutex (the fetch task reads it)
extern uint32_t integrationsVersion;    // goes up whenever integrations changes
extern int timerPresetMin[6];
extern bool flashModeEnabled;
extern int sleepIntervalMin;
extern int sleepOffDelaySec;
extern String devicePassword;  // protects firmware updates and Forget WiFi; empty = updates off

// AI usage rows pushed from the PC
extern UsageRow usageRows[USAGE_MAX_ROWS];
extern int usageRowCount;
extern unsigned long usageReceivedMs;
long usageResetsIn(int row);  // seconds until the row's main window resets, counting from now; -1 = unknown or past

// Page state
extern Page currentPage;
extern Page lastDrawnPage;
extern int currentScreen;
extern unsigned long lastScreenChangeMs;
extern unsigned long lastClockTick;
extern bool pageDirty;
extern bool dataDirty;
extern bool notesDirty;

// Draw caches. Each holds a hash of what was last drawn in that spot (see
// textHash()), so a redraw only happens when the content changes. 0 = redraw.
extern uint32_t cacheCells[CELLS_PER_SCREEN];
extern uint32_t cacheFocusTimer;
extern uint32_t cacheTimerMenu;
extern uint32_t cacheAlert;
extern uint32_t cacheAlertCountdown;
extern uint32_t cacheAlertFlash;
extern uint32_t lastWifiText;
extern uint32_t lastSignalText;
extern uint32_t lastIpText;
extern uint32_t lastUptimeText;
extern uint32_t lastNotesText;
extern uint32_t lastNetworkToggleText;

// Focus timer
extern bool focusMenuOpen;
extern bool focusTimerRunning;
extern bool focusTimerFinished;
extern unsigned long focusEndMs;
extern unsigned long focusDurationSec;
extern unsigned long focusRemainingSec;
extern bool alertDialogOpen;
extern unsigned long alertDialogStartedMs;
extern char alertTitle[24];
extern char alertDetail[48];

// WiFi and network services
extern bool wifiEnabled;
extern bool wifiConnectInProgress;
extern unsigned long wifiConnectStartedMs;
extern bool wifiWasConnected;
extern unsigned long lastWifiRetryMs;
extern uint8_t wifiRetryCount;  // retries since the last successful connection
extern bool otaRunning;
extern bool mdnsRunning;

// Data written by the background fetch task (fetcher.cpp). Numbers can be read
// directly; anything with text goes through dataMutex.
extern SemaphoreHandle_t dataMutex;

// Weather, sun and Kp data (NAN / -1 = not known yet)
extern float tempC;
extern float tempMinC;
extern float tempMaxC;
extern float precipMm;
extern float windSpeedMs;
extern float windDirectionDeg;
extern float uvIndex;
extern time_t lastWeatherFetch;
extern float kpIndex;
extern time_t lastKpFetch;
extern WeatherHistory weatherHistory;  // guard with dataMutex
extern float kpHistory[KP_HISTORY];    // oldest first; guard with dataMutex
extern int kpHistoryCount;
extern int sunriseMin;  // minutes after local midnight
extern int sunsetMin;
extern time_t lastSyncTime;

// Sleep
extern bool sleepDimmed;
extern bool sleepOff;
extern bool manualDimMode;
extern unsigned long lastInteractionMs;
