// Settings: themes, text colours, time zones, the widget catalogue, loading from flash.
#include "app.h"

// Every widget that can be placed on a screen. "key" is what is stored in
// flash and used by the settings page and /api/widget.
const WidgetInfo WIDGET_CATALOG[] = {
  {HOME_WIDGET_NONE,         "none",        "Empty",                    false},
  {HOME_WIDGET_CLOCK,        "clock",       "Clock (full width)",       true},
  {HOME_WIDGET_WEEK,         "week",        "Week",                     false},
  {HOME_WIDGET_TIMER,        "timer",       "Timer",                    false},
  {HOME_WIDGET_RAIN,         "rain",        "Rain",                     false},
  {HOME_WIDGET_OUTDOOR,      "outdoor",     "Outdoor",                  false},
  {HOME_WIDGET_KP,           "kp",          "KP index",                 false},
  {HOME_WIDGET_UV,           "uv",          "UV index",                 false},
  {HOME_WIDGET_WIND,         "wind",        "Wind",                     false},
  {HOME_WIDGET_SUN,          "sun",         "Sun event",                false},
  {HOME_WIDGET_AI,           "ai",          "AI usage",                 false},
  {HOME_WIDGET_AI_WIDE,      "aiwide",      "AI usage (full width)",    true},
  {HOME_WIDGET_MOON,         "moon",        "Moon phase",               false},
  {HOME_WIDGET_PRINTER,      "printer",     "3D printer",               false},
  {HOME_WIDGET_PRINTER_WIDE, "printerwide", "3D printer (full width)",  true},
  {HOME_WIDGET_PVE_NODE,     "pvenode",     "Server load",              false},  // keys from when it was Proxmox only
  {HOME_WIDGET_PVE_GUESTS,   "pveguests",   "Server VMs/containers",    false},
  {HOME_WIDGET_PVE_STORAGE,  "pvestorage",  "Server storage",           false},
  {HOME_WIDGET_PVE_STORAGE_WIDE, "pvestoragewide", "Server storage (full width)", true},
  {HOME_WIDGET_PC,           "pc",          "PC stats",                 false},
  {HOME_WIDGET_PIHOLE,       "pihole",      "Ad blocker",               false},
  {HOME_WIDGET_DISKS,        "disks",       "Disk health",              false},
  {HOME_WIDGET_DOWNLOADS,    "downloads",   "Downloads",                false},
  {HOME_WIDGET_CUSTOM_1,     "custom1",     "Custom 1",                 false},
  {HOME_WIDGET_CUSTOM_2,     "custom2",     "Custom 2",                 false},
  {HOME_WIDGET_CUSTOM_3,     "custom3",     "Custom 3",                 false},
  {HOME_WIDGET_CUSTOM_4,     "custom4",     "Custom 4",                 false},
};
const size_t WIDGET_CATALOG_COUNT = sizeof(WIDGET_CATALOG) / sizeof(WIDGET_CATALOG[0]);

const WidgetInfo& widgetInfo(HomeWidgetType type) {
  for (const WidgetInfo& info : WIDGET_CATALOG) {
    if (info.type == type) return info;
  }
  return WIDGET_CATALOG[0];
}

const char* homeWidgetKey(HomeWidgetType type) { return widgetInfo(type).key; }
const char* homeWidgetLabel(HomeWidgetType type) { return widgetInfo(type).label; }
bool isWideWidget(HomeWidgetType type) { return widgetInfo(type).wide; }

HomeWidgetType homeWidgetFromKey(const String& key) {
  for (const WidgetInfo& info : WIDGET_CATALOG) {
    if (key == info.key) return info.type;
  }
  return HOME_WIDGET_NONE;
}

// A full-width widget only goes in a row's left cell, and empties the right one.
void normalizeScreen(ScreenConfig& screen) {
  for (int row = 0; row < CELLS_PER_SCREEN / 2; row++) {
    HomeWidgetType& left = screen.cells[row * 2];
    HomeWidgetType& right = screen.cells[row * 2 + 1];
    if (isWideWidget(right)) right = HOME_WIDGET_NONE;
    if (isWideWidget(left)) right = HOME_WIDGET_NONE;
  }
}

bool screenHasWidgets(int index) {
  if (index < 0 || index >= SCREEN_COUNT) return false;
  for (HomeWidgetType type : screens[index].cells) {
    if (type != HOME_WIDGET_NONE) return true;
  }
  return false;
}

String screenTitle(int index) {
  const ScreenConfig& screen = screens[index];
  if (screen.name[0]) return String(screen.name);
  if (index == 0) return buddyNickname.length() > 0 ? buddyNickname : String("Ghostlight");
  return String("Screen ") + String(index + 1);
}

// Screens are stored as "clock,none,week,timer,rain,outdoor" (key "scrN") and
// a name (key "scrNn").
String screenCellsToText(const ScreenConfig& screen) {
  String text;
  for (int i = 0; i < CELLS_PER_SCREEN; i++) {
    if (i) text += ",";
    text += homeWidgetKey(screen.cells[i]);
  }
  return text;
}

void screenCellsFromText(ScreenConfig& screen, const String& text) {
  int start = 0;
  for (int i = 0; i < CELLS_PER_SCREEN; i++) {
    int comma = text.indexOf(',', start);
    String key = comma < 0 ? text.substring(start) : text.substring(start, comma);
    screen.cells[i] = homeWidgetFromKey(key);
    start = comma < 0 ? text.length() : comma + 1;
  }
  normalizeScreen(screen);
}

void saveScreen(int index) {
  char key[8];
  snprintf(key, sizeof(key), "scr%d", index);
  prefs.putString(key, screenCellsToText(screens[index]));
  snprintf(key, sizeof(key), "scr%dn", index);
  prefs.putString(key, screens[index].name);
}

namespace {

void setScreen(int index, const char* name, std::initializer_list<HomeWidgetType> cells) {
  ScreenConfig& screen = screens[index];
  strlcpy(screen.name, name, sizeof(screen.name));
  int i = 0;
  for (HomeWidgetType type : cells) {
    if (i < CELLS_PER_SCREEN) screen.cells[i++] = type;
  }
  while (i < CELLS_PER_SCREEN) screen.cells[i++] = HOME_WIDGET_NONE;
}

// First boot with screens: build them from the old fixed Home layout (clock +
// four chosen widgets) and the old Weather page.
void migrateOldLayout() {
  HomeWidgetType oldSlots[4] = {HOME_WIDGET_WEEK, HOME_WIDGET_TIMER, HOME_WIDGET_RAIN, HOME_WIDGET_OUTDOOR};
  for (int i = 0; i < 4; i++) {
    char key[12];
    snprintf(key, sizeof(key), "homeSlot%d", i);
    if (prefs.isKey(key)) {
      HomeWidgetType type = homeWidgetFromKey(prefs.getString(key, ""));
      if (type != HOME_WIDGET_NONE) oldSlots[i] = type;
    }
  }
  setScreen(0, "", {HOME_WIDGET_CLOCK, HOME_WIDGET_NONE, oldSlots[0], oldSlots[1], oldSlots[2], oldSlots[3]});
  setScreen(1, "Weather", {HOME_WIDGET_OUTDOOR, HOME_WIDGET_RAIN, HOME_WIDGET_UV, HOME_WIDGET_WIND,
                           HOME_WIDGET_SUN, HOME_WIDGET_KP});
  setScreen(2, "", {});
  setScreen(3, "", {});
  for (int i = 0; i < SCREEN_COUNT; i++) saveScreen(i);
}

void loadString(const char* key, char* out, size_t size) {
  strlcpy(out, prefs.getString(key, "").c_str(), size);
}

}  // namespace

void loadScreens() {
  if (!prefs.isKey("scr0")) {
    migrateOldLayout();
    return;
  }
  for (int i = 0; i < SCREEN_COUNT; i++) {
    char key[8];
    snprintf(key, sizeof(key), "scr%d", i);
    screenCellsFromText(screens[i], prefs.getString(key, ""));
    snprintf(key, sizeof(key), "scr%dn", i);
    loadString(key, screens[i].name, sizeof(screens[i].name));
  }
}

const char* printerServiceName(uint8_t kind) {
  const char* const names[PRINTER_KINDS] = {"Bambu Lab", "Klipper", "OctoPrint"};
  return names[kind < PRINTER_KINDS ? kind : 0];
}

const char* serverServiceName(uint8_t kind) {
  const char* const names[SERVER_KINDS] = {"Proxmox", "Glances"};
  return names[kind < SERVER_KINDS ? kind : 0];
}

const char* blockerServiceName(uint8_t kind) {
  const char* const names[BLOCKER_KINDS] = {"Pi-hole", "AdGuard"};
  return names[kind < BLOCKER_KINDS ? kind : 0];
}

const char* downloadsServiceName(uint8_t kind) {
  const char* const names[DOWNLOADS_KINDS] = {"SABnzbd", "qBittorrent", "Transmission"};
  return names[kind < DOWNLOADS_KINDS ? kind : 0];
}

// The stored names (pveHost, bblCode, sabKey...) are from when each kind of
// device could only be one service. They stay, so nobody loses their settings.
void loadIntegrations() {
  IntegrationConfig cfg = {};
  auto loadKind = [](const char* key, uint8_t kinds) -> uint8_t {
    uint8_t kind = prefs.getUChar(key, 0);
    return kind < kinds ? kind : 0;
  };
  cfg.serverKind = loadKind("srvKind", SERVER_KINDS);
  cfg.printerKind = loadKind("prnKind", PRINTER_KINDS);
  cfg.blockerKind = loadKind("blkKind", BLOCKER_KINDS);
  cfg.downloadsKind = loadKind("dlKind", DOWNLOADS_KINDS);
  loadString("blkUser", cfg.blockerUser, sizeof(cfg.blockerUser));
  loadString("dlUser", cfg.downloadsUser, sizeof(cfg.downloadsUser));
  loadString("pveHost", cfg.serverHost, sizeof(cfg.serverHost));
  loadString("pveNode", cfg.serverNode, sizeof(cfg.serverNode));
  loadString("pveTokId", cfg.serverUser, sizeof(cfg.serverUser));
  loadString("pveSecret", cfg.serverSecret, sizeof(cfg.serverSecret));
  loadString("pveStore", cfg.serverStorage, sizeof(cfg.serverStorage));
  loadString("bblHost", cfg.printerHost, sizeof(cfg.printerHost));
  loadString("bblSerial", cfg.printerSerial, sizeof(cfg.printerSerial));
  loadString("bblCode", cfg.printerSecret, sizeof(cfg.printerSecret));
  loadString("agRegion", cfg.agileRegion, sizeof(cfg.agileRegion));
  loadString("agProduct", cfg.agileProduct, sizeof(cfg.agileProduct));
  cfg.agileAlerts = prefs.getBool("agAlerts", true);
  cfg.agileAlertBelow = prefs.getChar("agBelow", 0);
  cfg.agileQuietFrom = prefs.getUChar("agQuiet0", 22) % 24;
  cfg.agileQuietTo = prefs.getUChar("agQuiet1", 7) % 24;
  loadString("phHost", cfg.blockerHost, sizeof(cfg.blockerHost));
  loadString("phPass", cfg.blockerPassword, sizeof(cfg.blockerPassword));
  loadString("scrHost", cfg.scrutinyHost, sizeof(cfg.scrutinyHost));
  loadString("sabHost", cfg.downloadsHost, sizeof(cfg.downloadsHost));
  loadString("sabKey", cfg.downloadsSecret, sizeof(cfg.downloadsSecret));
  lockData();
  integrations = cfg;
  integrationsVersion++;
  unlockData();
}

void saveIntegrations(const IntegrationConfig& cfg) {
  prefs.putUChar("srvKind", cfg.serverKind);
  prefs.putUChar("prnKind", cfg.printerKind);
  prefs.putUChar("blkKind", cfg.blockerKind);
  prefs.putUChar("dlKind", cfg.downloadsKind);
  prefs.putString("blkUser", cfg.blockerUser);
  prefs.putString("dlUser", cfg.downloadsUser);
  prefs.putString("pveHost", cfg.serverHost);
  prefs.putString("pveNode", cfg.serverNode);
  prefs.putString("pveTokId", cfg.serverUser);
  prefs.putString("pveSecret", cfg.serverSecret);
  prefs.putString("pveStore", cfg.serverStorage);
  prefs.putString("bblHost", cfg.printerHost);
  prefs.putString("bblSerial", cfg.printerSerial);
  prefs.putString("bblCode", cfg.printerSecret);
  prefs.putString("agRegion", cfg.agileRegion);
  prefs.putString("agProduct", cfg.agileProduct);
  prefs.putBool("agAlerts", cfg.agileAlerts);
  prefs.putChar("agBelow", cfg.agileAlertBelow);
  prefs.putUChar("agQuiet0", cfg.agileQuietFrom);
  prefs.putUChar("agQuiet1", cfg.agileQuietTo);
  prefs.putString("phHost", cfg.blockerHost);
  prefs.putString("phPass", cfg.blockerPassword);
  prefs.putString("scrHost", cfg.scrutinyHost);
  prefs.putString("sabHost", cfg.downloadsHost);
  prefs.putString("sabKey", cfg.downloadsSecret);
}

// The fetch task's copy of the settings, refreshed only when they change
// (it is read many times a second).
const IntegrationConfig& fetchConfig() {
  static IntegrationConfig cached;
  static uint32_t seen = UINT32_MAX;
  lockData();
  if (seen != integrationsVersion) {
    cached = integrations;
    seen = integrationsVersion;
  }
  unlockData();
  return cached;
}

IntegrationConfig integrationsSnapshot() {
  lockData();
  IntegrationConfig cfg = integrations;
  unlockData();
  return cfg;
}

void lockData() {
  if (dataMutex) xSemaphoreTake(dataMutex, portMAX_DELAY);
}

void unlockData() {
  if (dataMutex) xSemaphoreGive(dataMutex);
}

const char* timezonePosixByKey(const String& key) {
  if (key == "utc") return "UTC0";
  if (key == "atlantic_azores") return "AZOT1AZOST,M3.5.0/0,M10.5.0/1";
  if (key == "europe_west") return "WET0WEST,M3.5.0/1,M10.5.0";
  if (key == "uk") return "GMT0BST,M3.5.0/1,M10.5.0";
  if (key == "europe_central") return "CET-1CEST,M3.5.0/2,M10.5.0/3";
  if (key == "europe_east") return "EET-2EEST,M3.5.0/3,M10.5.0/4";
  if (key == "africa_south") return "SAST-2";
  if (key == "middle_east_gulf") return "GST-4";
  if (key == "india") return "IST-5:30";
  if (key == "thailand") return "ICT-7";
  if (key == "china") return "CST-8";
  if (key == "us_eastern") return "EST5EDT,M3.2.0/2,M11.1.0/2";
  if (key == "us_central") return "CST6CDT,M3.2.0/2,M11.1.0/2";
  if (key == "us_mountain") return "MST7MDT,M3.2.0/2,M11.1.0/2";
  if (key == "us_arizona") return "MST7";
  if (key == "us_pacific") return "PST8PDT,M3.2.0/2,M11.1.0/2";
  if (key == "alaska") return "AKST9AKDT,M3.2.0/2,M11.1.0/2";
  if (key == "hawaii") return "HST10";
  if (key == "canada_atlantic") return "AST4ADT,M3.2.0/2,M11.1.0/2";
  if (key == "brazil_east") return "BRT3";
  if (key == "argentina") return "ART3";
  if (key == "asia_tokyo") return "JST-9";
  if (key == "korea") return "KST-9";
  if (key == "australia_perth") return "AWST-8";
  if (key == "australia_darwin") return "ACST-9:30";
  if (key == "australia_sydney") return "AEST-10AEDT,M10.1.0,M4.1.0/3";
  if (key == "new_zealand") return "NZST-12NZDT,M9.5.0/2,M4.1.0/3";
  return "CET-1CEST,M3.5.0/2,M10.5.0/3";
}

const char* timezoneLabelByKey(const String& key) {
  if (key == "utc") return "UTC";
  if (key == "atlantic_azores") return "Azores";
  if (key == "europe_west") return "Western Europe";
  if (key == "uk") return "United Kingdom";
  if (key == "europe_central") return "Central Europe";
  if (key == "europe_east") return "Eastern Europe";
  if (key == "africa_south") return "South Africa";
  if (key == "middle_east_gulf") return "Gulf / UAE";
  if (key == "india") return "India";
  if (key == "thailand") return "Thailand / ICT";
  if (key == "china") return "China";
  if (key == "us_eastern") return "US Eastern";
  if (key == "us_central") return "US Central";
  if (key == "us_mountain") return "US Mountain";
  if (key == "us_arizona") return "US Arizona";
  if (key == "us_pacific") return "US Pacific";
  if (key == "alaska") return "Alaska";
  if (key == "hawaii") return "Hawaii";
  if (key == "canada_atlantic") return "Canada Atlantic";
  if (key == "brazil_east") return "Brazil East";
  if (key == "argentina") return "Argentina";
  if (key == "asia_tokyo") return "Japan";
  if (key == "korea") return "South Korea";
  if (key == "australia_perth") return "Australia West";
  if (key == "australia_darwin") return "Australia Central";
  if (key == "australia_sydney") return "Australia East";
  if (key == "new_zealand") return "New Zealand";
  return "Central Europe";
}

String sanitizeTimezoneKey(const String& key) {
  const char* supported[] = {
    "utc", "atlantic_azores", "europe_west", "uk", "europe_central", "europe_east",
    "africa_south", "middle_east_gulf", "india", "thailand", "china",
    "us_eastern", "us_central", "us_mountain", "us_arizona", "us_pacific",
    "alaska", "hawaii", "canada_atlantic", "brazil_east", "argentina",
    "asia_tokyo", "korea", "australia_perth", "australia_darwin",
    "australia_sydney", "new_zealand"
  };
  for (const char* supportedKey : supported) {
    if (key == supportedKey) return key;
  }
  return "europe_central";
}

void applyDeviceTimezoneByKey(const String& key) {
  timezoneKey = sanitizeTimezoneKey(key);
  setenv("TZ", timezonePosixByKey(timezoneKey), 1);
  tzset();
}

void appendTimezoneOptions(Print& page, const String& selectedKey) {
  struct TimezoneGroup {
    const char* label;
    const char* keys[8];
    int count;
  };

  const TimezoneGroup groups[] = {
    {"Global", {"utc"}, 1},
    {"Europe", {"atlantic_azores", "europe_west", "uk", "europe_central", "europe_east"}, 5},
    {"Africa & Middle East", {"africa_south", "middle_east_gulf"}, 2},
    {"Asia", {"india", "thailand", "china", "asia_tokyo", "korea"}, 5},
    {"North America", {"us_eastern", "us_central", "us_mountain", "us_arizona", "us_pacific", "alaska", "hawaii", "canada_atlantic"}, 8},
    {"South America", {"brazil_east", "argentina"}, 2},
    {"Australia & Oceania", {"australia_perth", "australia_darwin", "australia_sydney", "new_zealand"}, 4}
  };

  for (const TimezoneGroup& group : groups) {
    page.print("<optgroup label='");
    page.print(group.label);
    page.print("'>");
    for (int i = 0; i < group.count; i++) {
      const char* key = group.keys[i];
      page.print("<option value='");
      page.print(key);
      page.print("'");
      if (selectedKey == key) page.print(" selected");
      page.print(">");
      page.print(timezoneLabelByKey(key));
      page.print("</option>");
    }
    page.print("</optgroup>");
  }
}

String sanitizeWindUnit(const String& key) {
  return key == "kmh" || key == "mph" || key == "kn" ? key : String("ms");
}

String sanitizeDateFormat(const String& key) {
  return key == "us" || key == "slash" || key == "iso" ? key : String("europe");
}

// =========================================================
// THEME / SETTINGS
// =========================================================
void applyThemeByKey(const String& accentKey, const String& bgKey) {
  if (accentKey == "standard")    COL_ACCENT = 0xEF7D;
  else if (accentKey == "cyan")   COL_ACCENT = 0x5EFA;
  else if (accentKey == "ice")    COL_ACCENT = 0xEFFF;
  else if (accentKey == "white")  COL_ACCENT = TFT_WHITE;
  else if (accentKey == "mint")   COL_ACCENT = 0x07F0;
  else if (accentKey == "green")  COL_ACCENT = TFT_GREEN;
  else if (accentKey == "blue")   COL_ACCENT = 0x3D9F;
  else if (accentKey == "purple") COL_ACCENT = 0xA2F5;
  else if (accentKey == "pink")   COL_ACCENT = 0xF97F;
  else if (accentKey == "orange") COL_ACCENT = 0xFD20;
  else if (accentKey == "amber")  COL_ACCENT = 0xFEA0;
  else if (accentKey == "red")    COL_ACCENT = TFT_RED;
  else if (accentKey == "neoncyan") COL_ACCENT = 0x07FF;  // neon colours for the Neon theme
  else if (accentKey == "magenta")  COL_ACCENT = 0xF81F;
  else if (accentKey == "acid")     COL_ACCENT = 0xB7E3;
  else                            COL_ACCENT = 0x5EFA;

  if (bgKey == "slate") {
    COL_BG = 0x08A3; COL_PANEL = 0x1106; COL_PANEL_ALT = 0x18C7; COL_STROKE = 0x31EC;
  } else if (bgKey == "deep") {
    COL_BG = 0x0000; COL_PANEL = 0x0841; COL_PANEL_ALT = 0x1082; COL_STROKE = 0x2945;
  } else if (bgKey == "nordic") {
    COL_BG = 0x0864; COL_PANEL = 0x10C6; COL_PANEL_ALT = 0x1908; COL_STROKE = 0x3A2D;
  } else if (bgKey == "forest") {
    COL_BG = 0x0208; COL_PANEL = 0x0ACB; COL_PANEL_ALT = 0x134D; COL_STROKE = 0x2D72;
  } else if (bgKey == "coffee") {
    COL_BG = 0x18A3; COL_PANEL = 0x2945; COL_PANEL_ALT = 0x39C7; COL_STROKE = 0x5A89;
  } else if (bgKey == "soft") {
    COL_BG = 0x10A2; COL_PANEL = 0x1924; COL_PANEL_ALT = 0x2145; COL_STROKE = 0x3A49;
  } else if (bgKey == "midnight") {
    COL_BG = 0x0008; COL_PANEL = 0x0011; COL_PANEL_ALT = 0x0018; COL_STROKE = 0x3A7F;
  } else if (bgKey == "graphite") {
    COL_BG = 0x1082; COL_PANEL = 0x18C3; COL_PANEL_ALT = 0x2104; COL_STROKE = 0x4208;
  } else if (bgKey == "garnet") {
    COL_BG = 0x1004; COL_PANEL = 0x1886; COL_PANEL_ALT = 0x20E8; COL_STROKE = 0x41AC;
  } else if (bgKey == "ochre") {
    COL_BG = 0x20E1; COL_PANEL = 0x3184; COL_PANEL_ALT = 0x4226; COL_STROKE = 0x632B;
  } else if (bgKey == "neon") {
    // Near-black with blue in it, and card outlines in a dim version of the
    // accent, so every card glows faintly in the accent colour.
    COL_BG = 0x0021; COL_PANEL = 0x0884; COL_PANEL_ALT = 0x08C5;
    COL_STROKE = tft.alphaBlend(90, COL_ACCENT, COL_PANEL);
  } else {
    COL_BG = 0x08A3; COL_PANEL = 0x1106; COL_PANEL_ALT = 0x18C7; COL_STROKE = 0x31EC;
  }
}

void applyTextColorByKey(const String& key) {
  textColorKey = key;

  if (key == "standard") {
    COL_TEXT = 0xEF7D; COL_DIM  = 0x94B2;
  } else if (key == "white") {
    COL_TEXT = TFT_WHITE; COL_DIM = 0xBDF7;
  } else if (key == "ice") {
    COL_TEXT = 0xEFFF; COL_DIM = 0x9D7F;
  } else if (key == "mint") {
    COL_TEXT = 0x07F0; COL_DIM = 0x05EC;
  } else if (key == "orange") {
    COL_TEXT = 0xFD20; COL_DIM = 0xBA26;
  } else if (key == "amber") {
    COL_TEXT = 0xFEA0; COL_DIM = 0xBCE0;
  } else if (key == "green") {
    COL_TEXT = TFT_GREEN; COL_DIM = 0x86E8;
  } else if (key == "cyan") {
    COL_TEXT = 0x5EFA; COL_DIM = 0x3D96;
  } else if (key == "blue") {
    COL_TEXT = 0x3D9F; COL_DIM = 0x22B1;
  } else if (key == "purple") {
    COL_TEXT = 0xA2F5; COL_DIM = 0x79ED;
  } else if (key == "red") {
    COL_TEXT = TFT_RED; COL_DIM = 0xB9E7;
  } else if (key == "pink") {
    COL_TEXT = 0xF97F; COL_DIM = 0xC2F1;
  } else if (key == "neoncyan") {
    COL_TEXT = 0x07FF; COL_DIM = 0x0451;
  } else if (key == "magenta") {
    COL_TEXT = 0xF81F; COL_DIM = 0x9811;
  } else if (key == "acid") {
    COL_TEXT = 0xB7E3; COL_DIM = 0x6C61;
  } else {
    COL_TEXT = 0xEF7D;
    COL_DIM  = 0x94B2;
    textColorKey = "standard";
  }
}

void loadStoredSettings() {
  prefs.begin("deskbuddy", false);  // the project's old name: changing it would lose everyone's settings

  String accent = prefs.getString("accent", "cyan");
  String bg     = prefs.getString("bg", "slate");
  String txt    = prefs.getString("text", "standard");

  notesText        = prefs.getString("notes", "No notes yet.");
  buddyNickname    = prefs.getString("nickname", "");
  locationName     = prefs.getString("locname", "Berlin");
  LAT              = prefs.getFloat("lat", 52.5200f);
  LNG              = prefs.getFloat("lng", 13.4050f);
  sleepIntervalMin = prefs.getInt("sleepMin", 10);
  unitKey          = prefs.getString("units", "metric");
  // Before wind had its own setting, it followed the units.
  windUnitKey      = sanitizeWindUnit(prefs.getString("wind", unitKey == "imperial" ? "mph" : "ms"));
  regionFormatKey  = prefs.getString("region", "europe");
  // Before the clock had its own setting, the US date format also meant 12-hour time.
  clockFormatKey   = prefs.getString("clock", regionFormatKey == "us" ? "12" : "24");
  timezoneKey      = sanitizeTimezoneKey(prefs.getString("tz", "europe_central"));
  flashModeEnabled = prefs.getBool("flashMode", false);
  wifiEnabled      = prefs.getBool("wifiEnabled", true);
  devicePassword   = prefs.getString("devPass", "");

  screenRotateSec  = prefs.getInt("rotSec", 0);
  graphCells       = prefs.getUInt("graphs", 0);
  bgPattern        = constrain(prefs.getUChar("bgPat", BG_PLAIN), BG_PLAIN, BG_SCANLINES);
  pixelShiftEnabled = prefs.getBool("pxShift", true);
  screensaverMin   = prefs.getInt("ssMin", 0);
  loadScreens();
  loadIntegrations();
  loadCustomWidgets();

  for (int i = 0; i < 6; i++) {
    String key = String("timer") + String(i);
    timerPresetMin[i] = sanitizeTimerMinutes(prefs.getInt(key.c_str(), timerPresetMin[i]));
  }

  if (unitKey != "metric" && unitKey != "imperial") unitKey = "metric";
  regionFormatKey = sanitizeDateFormat(regionFormatKey);
  if (clockFormatKey != "24" && clockFormatKey != "12") clockFormatKey = "24";
  buddyNickname.trim();
  applyThemeByKey(accent, bg);
  applyTextColorByKey(txt);
  applyDeviceTimezoneByKey(timezoneKey);
}

void resetDataCaches() {
  tempC = NAN;
  precipMm = NAN;
  windSpeedMs = NAN;
  windDirectionDeg = NAN;
  kpIndex = NAN;
  sunriseMin = -1;
  sunsetMin = -1;
  lastWeatherFetch = 0;
  lastKpFetch = 0;
  dataDirty = true;
  pageDirty = true;
}
