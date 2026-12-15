// Widget screens: cell layout, the clock and the Home widgets.
#include "app.h"

// Where a cell is on screen. Cells are numbered left to right, top to bottom;
// a full-width widget sits in a row's left cell and covers the whole row.
void getCellRect(int cell, bool wide, int& x, int& y, int& w, int& h) {
  int row = cell / 2;
  bool rightColumn = (cell % 2) == 1;
  x = (rightColumn && !wide) ? 124 : 8;
  y = PAGE_ROW1_Y + row * SCREEN_ROW_GAP;
  w = wide ? 224 : 108;
  h = HOME_WIDGET_H;
}

// The <option> list for one cell. Right-hand cells can't hold full-width widgets.
void appendWidgetOptions(Print& page, HomeWidgetType selected, bool allowWide) {
  for (size_t i = 0; i < WIDGET_CATALOG_COUNT; i++) {
    const WidgetInfo& info = WIDGET_CATALOG[i];
    if (info.wide && !allowWide) continue;
    int custom = info.type - HOME_WIDGET_CUSTOM_1;
    String label = custom >= 0 && custom < CUSTOM_COUNT ? htmlEscape(customWidgetLabel(custom)) : String(info.label);
    page.printf("<option value='%s'%s%s>%s</option>", info.key, info.wide ? " data-wide='1'" : "",
                info.type == selected ? " selected" : "", label.c_str());
  }
}

void clearWidgetCaches() {
  for (uint32_t& cache : cacheCells) cache = 0;
}

// Draws the widgets of the current screen. Each one only redraws when what it
// shows has changed, unless force is set.
void drawScreenWidgets(bool force) {
  const ScreenConfig& screen = screens[currentScreen];
  spriteAllocFailed = false;
  for (int row = 0; row < CELLS_PER_SCREEN / 2; row++) {
    int left = row * 2;
    int x, y, w, h;
    if (isWideWidget(screen.cells[left])) {
      getCellRect(left, true, x, y, w, h);
      drawWidget(screen.cells[left], x, y, w, h, cacheCells[left], force);
      if (spriteAllocFailed) cacheCells[left] = 0;  // try again next time
      spriteAllocFailed = false;
      continue;
    }
    for (int cell = left; cell <= left + 1; cell++) {
      getCellRect(cell, false, x, y, w, h);
      drawWidget(screen.cells[cell], x, y, w, h, cacheCells[cell], force, isGraphCell(currentScreen, cell));
      if (spriteAllocFailed) cacheCells[cell] = 0;  // try again next time
      spriteAllocFailed = false;
    }
  }
}

// =========================================================
// WIDGETS
// =========================================================
// Full width: the time, the date and today's sunrise and sunset.
void drawClockWidget(int x, int y, int w, int h, uint32_t& cache, bool force) {
  time_t now = time(nullptr);
  struct tm tmNow;
  localtime_r(&now, &tmNow);

  String timeBuf = formatClockParts(tmNow, true);
  String dateBuf = formatDateParts(tmNow);

  String sr = formatMinuteOfDay(sunriseMin);
  String ss = formatMinuteOfDay(sunsetMin);

  String combined = timeBuf + "|" + dateBuf + "|" + sr + "|" + ss + "|" +
                    String(COL_ACCENT) + "|" + String(COL_TEXT);

  if (!force && textHash(combined) == cache) return;
  cache = textHash(combined);

  makeSpriteCard(sprSmall, w, h);

  // Sunrise and sunset on the right, right-aligned, with their icons in front.
  const int timesW = max(measureText(sprSmall, sr, TEXT_BODY), measureText(sprSmall, ss, TEXT_BODY));
  const int iconX = w - 10 - timesW - 13;  // icon centre
  sprSmall.setTextDatum(TR_DATUM);
  sprSmall.setTextColor(COL_ACCENT, COL_PANEL);
  drawText(sprSmall, sr, w - 10, 17, TEXT_BODY);  // baseline 30, like the time
  drawText(sprSmall, ss, w - 10, 45, TEXT_BODY);  // baseline 58, like the date
  drawCleanSunIcon(sprSmall, iconX, 25, COL_ACCENT);
  drawMoonIcon(sprSmall, iconX, 53, COL_ACCENT);

  // The time, with AM/PM in the small size. Without seconds if it would run
  // into the icons.
  sprSmall.setTextDatum(TL_DATUM);
  sprSmall.setTextColor(COL_TEXT, COL_PANEL);
  const int maxRight = iconX - 9 - 4;
  for (int withSeconds = 1; withSeconds >= 0; withSeconds--) {
    String t = formatClockParts(tmNow, withSeconds);
    int splitAt = use12HourClock() ? t.lastIndexOf(' ') : -1;
    String main = splitAt > 0 ? t.substring(0, splitAt) : t;
    String suffix = splitAt > 0 ? t.substring(splitAt + 1) : "";
    int mainW = measureText(sprSmall, main, TEXT_VALUE);
    int totalW = mainW + (suffix.length() ? 3 + measureText(sprSmall, suffix, TEXT_CAPTION) : 0);
    if (withSeconds && 10 + totalW > maxRight) continue;
    drawText(sprSmall, main, 10, 11, TEXT_VALUE);
    if (suffix.length()) drawText(sprSmall, suffix, 10 + mainW + 3, 23, TEXT_CAPTION);
    break;
  }

  sprSmall.setTextColor(COL_DIM, COL_PANEL);
  drawText(sprSmall, dateBuf, 10, 45, TEXT_BODY);

  pushSpriteAndDelete(sprSmall, x, y);
}

void drawMetricSprite(int x, int y, int w, int h, const char* label, const String& value, uint32_t& cache, bool force, const String& detail) {
  String combined = String(label) + "|" + value + "|" + detail + "|" + String(COL_PANEL) + "|" +
                    String(COL_STROKE) + "|" + String(COL_TEXT);

  if (!force && textHash(combined) == cache) return;
  cache = textHash(combined);

  makeSpriteCard(sprSmall, w, h);

  sprSmall.setTextDatum(TL_DATUM);
  sprSmall.setTextColor(COL_DIM, COL_PANEL);
  drawText(sprSmall, label, 10, CARD_TITLE_Y, TEXT_CAPTION);

  drawBigValue(sprSmall, value, 10, detail.length() ? CARD_VALUE_Y : CARD_VALUE_Y_ALONE, w - 20, COL_TEXT);
  drawCardDetail(sprSmall, detail, 10, CARD_DETAIL_Y, w - 20, COL_ACCENT);

  pushSpriteAndDelete(sprSmall, x, y);
}

void drawWeatherStyleMetricSprite(int x, int y, int w, int h, const char* label, const String& value, uint32_t& cache, bool force, const String& detail) {
  String combined = String(label) + "|" + value + "|" + detail + "|" + String(COL_PANEL) + "|" +
                    String(COL_STROKE) + "|" + String(COL_TEXT);

  if (!force && textHash(combined) == cache) return;
  cache = textHash(combined);

  makeSpriteCard(sprSmall, w, h);

  sprSmall.setTextDatum(TL_DATUM);
  sprSmall.setTextColor(COL_DIM, COL_PANEL);
  drawText(sprSmall, label, 10, CARD_TITLE_Y, TEXT_CAPTION);

  drawBigValue(sprSmall, value, 10, detail.length() ? CARD_VALUE_Y : CARD_VALUE_Y_ALONE, w - 20, COL_TEXT);
  drawCardDetail(sprSmall, detail, 10, CARD_DETAIL_Y, w - 20, COL_ACCENT);

  pushSpriteAndDelete(sprSmall, x, y);
}

void drawSunEventWidget(int x, int y, int w, int h, uint32_t& cache, bool force) {
  String label = nextSunLabel();
  String value = nextSunTimeText();
  String combined = label + "|" + value + "|" + String(COL_PANEL) + "|" +
                    String(COL_STROKE) + "|" + String(COL_TEXT) + "|" + String(COL_ACCENT);

  if (!force && textHash(combined) == cache) return;
  cache = textHash(combined);

  makeSpriteCard(sprSmall, w, h);

  sprSmall.setTextDatum(TL_DATUM);
  sprSmall.setTextColor(COL_DIM, COL_PANEL);
  drawText(sprSmall, label, 10, CARD_TITLE_Y, TEXT_CAPTION);

  sprSmall.setTextColor(COL_TEXT, COL_PANEL);
  if (use12HourClock()) {
    int splitAt = value.lastIndexOf(' ');
    String mainValue = splitAt > 0 ? value.substring(0, splitAt) : value;
    String suffix = splitAt > 0 ? value.substring(splitAt + 1) : "";
    drawText(sprSmall, mainValue, 10, CARD_VALUE_Y_ALONE, TEXT_VALUE);
    if (suffix.length() > 0) {
      int suffixX = 10 + measureText(sprSmall, mainValue, TEXT_VALUE) + 3;
      drawText(sprSmall, suffix, suffixX, CARD_VALUE_Y_ALONE + CARD_UNIT_DY, TEXT_BODY);
    }
  } else {
    drawText(sprSmall, value, 10, CARD_VALUE_Y_ALONE, TEXT_VALUE);
  }

  pushSpriteAndDelete(sprSmall, x, y);
}

void drawPlaceholderSprite(int x, int y, int w, int h, const char* label, uint32_t& cache, bool force) {
  String combined = String(label) + "|" + String(COL_PANEL) + "|" + String(COL_STROKE) + "|" + String(COL_TEXT);

  if (!force && textHash(combined) == cache) return;
  cache = textHash(combined);

  makeSpriteCard(sprSmall, w, h);

  sprSmall.setTextDatum(TL_DATUM);
  sprSmall.setTextColor(COL_DIM, COL_PANEL);
  drawText(sprSmall, label, 10, CARD_TITLE_Y, TEXT_CAPTION);

  sprSmall.setTextColor(COL_STROKE, COL_PANEL);
  drawText(sprSmall, "Empty", 10, 31, TEXT_BODY);

  pushSpriteAndDelete(sprSmall, x, y);
}

void drawFocusTimerWidget(int x, int y, int w, int h, uint32_t& cache, bool force) {
  String value = formatTimerClock(focusRemainingSec);
  String hint = focusHintText();
  String combined = value + "|" + hint + "|" + String(focusMenuOpen ? 1 : 0) +
                    "|" + String(COL_PANEL) + "|" + String(COL_ACCENT) + "|" + String(COL_TEXT);

  if (!force && textHash(combined) == cache) return;
  cache = textHash(combined);

  makeSpriteCard(sprSmall, w, h);

  sprSmall.setTextDatum(TL_DATUM);
  sprSmall.setTextColor(COL_DIM, COL_PANEL);
  drawText(sprSmall, "Timer", 10, CARD_TITLE_Y, TEXT_CAPTION);

  if (focusMenuOpen) {
    sprSmall.setTextColor(COL_TEXT, COL_PANEL);
    drawText(sprSmall, "Select", 10, CARD_VALUE_Y, TEXT_VALUE);
    sprSmall.setTextColor(COL_DIM, COL_PANEL);
    drawText(sprSmall, "duration", 10, CARD_DETAIL_Y, TEXT_BODY);
  } else {
    sprSmall.setTextColor(focusTimerFinished ? COL_GREEN : COL_TEXT, COL_PANEL);
    drawText(sprSmall, value, 10, CARD_VALUE_Y, TEXT_VALUE);
    drawCardDetail(sprSmall, hint, 10, CARD_DETAIL_Y, w - 20, COL_DIM);
  }

  pushSpriteAndDelete(sprSmall, x, y);
}

uint16_t usageBarColor(float percent) {
  if (percent >= 90.0f) return COL_RED;
  if (percent >= 70.0f) return COL_YELLOW;
  return COL_ACCENT;
}

// A rounded bar on a faint track; percent < 0 draws just the track.
void drawUsageBar(TFT_eSprite& spr, int x, int y, int w, int h, float percent, uint16_t color) {
  int r = h / 2;
  spr.fillRoundRect(x, y, w, h, r, tint(COL_STROKE, COL_PANEL, 150));
  if (percent < 0) return;
  int fillW = (int)lroundf(w * constrain(percent, 0.0f, 100.0f) / 100.0f);
  if (fillW > 0) spr.fillRoundRect(x, y, max(fillW, h), h, r, color);
}

// "2h14m" or "47m": how long until a window resets.
static String resetCountdown(long seconds) {
  long minutes = (seconds + 59) / 60;
  if (minutes >= 60) {
    char buf[12];
    snprintf(buf, sizeof(buf), "%ldh%02ldm", minutes / 60, minutes % 60);
    return buf;
  }
  return String(minutes) + "m";
}

// Each service: name and value, a bar for the main window and a thinner bar for
// the second window. The small card shows the first two services; the full-width
// one up to four, two per column. Old data (no push for a while) is dimmed.
void drawUsageWidget(int x, int y, int w, int h, uint32_t& cache, bool force, bool wide) {
  const int shown = wide ? usageRowCount : min(usageRowCount, 2);
  bool hasData = shown > 0;
  bool stale = hasData && (millis() - usageReceivedMs > USAGE_STALE_MS);

  String combined = String(wide) + "|" + String(hasData) + "|" + String(stale) + "|" + String(COL_PANEL) + "|" +
                    String(COL_ACCENT) + "|" + String(COL_TEXT);
  String resetText[USAGE_MAX_ROWS];  // the full-width card also counts down to each 5-hour reset
  for (int i = 0; i < shown; i++) {
    long left = wide ? usageResetsIn(i) : -1;
    if (left >= 0) resetText[i] = resetCountdown(left);
    char part[64];
    snprintf(part, sizeof(part), "|%s,%.1f,%.1f,%s,%s", usageRows[i].label, usageRows[i].percent,
             usageRows[i].percent2, usageRows[i].text, resetText[i].c_str());
    combined += part;
  }
  if (!force && textHash(combined) == cache) return;
  cache = textHash(combined);

  makeSpriteCard(sprSmall, w, h);
  sprSmall.setTextDatum(TL_DATUM);
  sprSmall.setTextColor(COL_DIM, COL_PANEL);
  bool single = shown == 1;  // one service gets the whole card, with its name as the title
  String title = String(single ? usageRows[0].label : "AI usage") + (stale ? " (old)" : "");
  drawText(sprSmall, fitText(sprSmall, title, TEXT_CAPTION, w - 20), 10, CARD_TITLE_Y, TEXT_CAPTION);

  if (!hasData) {
    sprSmall.setTextColor(COL_TEXT, COL_PANEL);
    drawText(sprSmall, "No data yet", 10, 26, TEXT_BODY);
    sprSmall.setTextColor(COL_DIM, COL_PANEL);
    drawText(sprSmall, "Start PC script", 10, 48, TEXT_CAPTION);
    pushSpriteAndDelete(sprSmall, x, y);
    return;
  }

  if (single) {
    const int barW = w - 20;
    const UsageRow& row = usageRows[0];
    uint16_t color = stale ? COL_DIM : row.percent >= 0 ? usageBarColor(row.percent) : COL_TEXT;
    drawBigValue(sprSmall, row.text, 10, CARD_VALUE_Y, barW, color);
    drawUsageBar(sprSmall, 10, 51, barW, 5, row.percent, color);
    drawUsageBar(sprSmall, 10, 59, barW, 3, row.percent2, COL_DIM);
    pushSpriteAndDelete(sprSmall, x, y);
    return;
  }

  // Three or four services sit in two columns of two.
  const int columns = shown > 2 ? 2 : 1;
  const int columnGap = 12;
  const int columnW = (w - 20 - (columns - 1) * columnGap) / columns;
  // The full-width card keeps a strip to the right of the bars for the reset time.
  const int resetW = wide ? measureText(sprSmall, "0h00m", TEXT_CAPTION) + 3 : 0;
  const int barW = columnW - resetW;

  const int gap = 4;  // between the name and the value
  // All names are small when any is too wide to fit next to "100%", whatever
  // the values are now, so they don't change size as the values do.
  uint8_t nameSize = TEXT_BODY;
  for (int i = 0; i < shown; i++) {
    if (measureText(sprSmall, usageRows[i].label, TEXT_BODY) + gap + measureText(sprSmall, "100%", TEXT_BODY) > columnW) {
      nameSize = TEXT_CAPTION;
    }
  }
  // Likewise all values are small when any still doesn't fit ("ChatGPT" at 100%).
  uint8_t valueSize = TEXT_BODY;
  for (int i = 0; i < shown; i++) {
    if (measureText(sprSmall, usageRows[i].label, nameSize) + gap + measureText(sprSmall, usageRows[i].text, TEXT_BODY) > columnW) {
      valueSize = TEXT_CAPTION;
    }
  }
  const int captionDy = 6;  // puts TEXT_CAPTION on TEXT_BODY's baseline
  const int RESET_DY = 17;  // the reset time sits beside the bars
  for (int i = 0; i < shown; i++) {
    const UsageRow& row = usageRows[i];
    int barX = 10 + (i / 2) * (columnW + columnGap);
    int rowY = CARD_ROW_Y + (i % 2) * CARD_ROW_STEP;

    sprSmall.setTextDatum(TL_DATUM);
    sprSmall.setTextColor(stale ? COL_DIM : COL_TEXT, COL_PANEL);
    int valueW = measureText(sprSmall, row.text, valueSize);
    drawText(sprSmall, fitText(sprSmall, row.label, nameSize, columnW - gap - valueW), barX,
             rowY + (nameSize == TEXT_CAPTION ? captionDy : 0), nameSize);

    sprSmall.setTextDatum(TR_DATUM);
    uint16_t valueColor = stale ? COL_DIM : (row.percent >= 0 ? usageBarColor(row.percent) : COL_TEXT);
    sprSmall.setTextColor(valueColor, COL_PANEL);
    drawText(sprSmall, row.text, barX + columnW, rowY + (valueSize == TEXT_CAPTION ? captionDy : 0), valueSize);

    drawUsageBar(sprSmall, barX, rowY + 17, barW, 4, row.percent,
                 stale ? COL_DIM : usageBarColor(row.percent));
    drawUsageBar(sprSmall, barX, rowY + 22, barW, 2, row.percent2, COL_DIM);

    if (resetText[i].length()) {
      sprSmall.setTextDatum(TR_DATUM);
      sprSmall.setTextColor(COL_DIM);  // no background, so it doesn't clip the name's descenders
      drawText(sprSmall, resetText[i], barX + columnW, rowY + RESET_DY, TEXT_CAPTION);
    }
  }
  sprSmall.setTextDatum(TL_DATUM);

  pushSpriteAndDelete(sprSmall, x, y);
}

// Moon phase: % lit, the phase name and a drawing of the current phase.
void drawMoonWidget(int x, int y, int w, int h, uint32_t& cache, bool force) {
  MoonInfo moon = moonInfoAt(time(nullptr));
  int percent = (int)lroundf(moon.illumination * 100.0f);
  bool southern = LAT < 0;
  // The picture changes a little each hour, so it is part of the key.
  int pictureStep = (int)(moon.ageDays * 4.0f);

  char key[64];
  snprintf(key, sizeof(key), "moon|%d|%d|%d|%d|%u|%u|%u", percent, moon.phaseIndex, pictureStep,
           southern, COL_PANEL, COL_TEXT, COL_ACCENT);
  uint32_t hash = textHash(String(key));
  if (!force && hash == cache) return;
  cache = hash;

  makeSpriteCard(sprSmall, w, h);
  sprSmall.setTextDatum(TL_DATUM);
  sprSmall.setTextColor(COL_DIM, COL_PANEL);
  drawText(sprSmall, "Moon", 10, CARD_TITLE_Y, TEXT_CAPTION);

  sprSmall.setTextColor(COL_TEXT, COL_PANEL);
  drawText(sprSmall, String(percent) + "%", 10, CARD_VALUE_Y, TEXT_VALUE);
  drawCardDetail(sprSmall, moonPhaseName(moon.phaseIndex), 10, CARD_DETAIL_Y, w - 20, COL_ACCENT);

  drawMoonPhase(sprSmall, w - 24, 33, 16, moon.ageDays, southern, COL_MOON, COL_PANEL_ALT);

  pushSpriteAndDelete(sprSmall, x, y);
}

void drawWidget(HomeWidgetType type, int x, int y, int w, int h, uint32_t& cache, bool force, bool graph) {
  if (graph && widgetHasGraph(type)) {
    drawGraphWidget(type, x, y, w, h, cache, force);
    return;
  }
  switch (type) {
    case HOME_WIDGET_NONE:
      break;
    case HOME_WIDGET_CLOCK:
      drawClockWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_WEEK:
      drawMetricSprite(x, y, w, h, "Week", weekNumberText(), cache, force);
      break;
    case HOME_WIDGET_TIMER:
      drawFocusTimerWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_RAIN:
      drawWeatherStyleMetricSprite(x, y, w, h, "Rain", rainText(), cache, force);
      break;
    case HOME_WIDGET_OUTDOOR:
      drawWeatherStyleMetricSprite(x, y, w, h, "Outdoor", tempText(), cache, force, tempRangeText());
      break;
    case HOME_WIDGET_KP:
      drawWeatherStyleMetricSprite(x, y, w, h, "KP index", kpText(), cache, force, kpLevelText());
      break;
    case HOME_WIDGET_UV:
      drawWeatherStyleMetricSprite(x, y, w, h, "UV index", uvText(), cache, force, uvLevelText());
      break;
    case HOME_WIDGET_WIND:
      drawWeatherStyleMetricSprite(x, y, w, h, "Wind", windText(), cache, force, windDirectionText());
      break;
    case HOME_WIDGET_SUN:
      drawSunEventWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_AI:
      drawUsageWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_AI_WIDE:
      drawUsageWidget(x, y, w, h, cache, force, true);
      break;
    case HOME_WIDGET_MOON:
      drawMoonWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_PRINTER:
      drawPrinterWidget(x, y, w, h, cache, force, false);
      break;
    case HOME_WIDGET_PRINTER_WIDE:
      drawPrinterWidget(x, y, w, h, cache, force, true);
      break;
    case HOME_WIDGET_PVE_NODE:
      drawPveNodeWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_PVE_GUESTS:
      drawPveGuestsWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_PVE_STORAGE:
      drawPveStorageWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_PVE_STORAGE_WIDE:
      drawPveStorageListWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_PC:
      drawPcWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_PIHOLE:
      drawPiholeWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_DISKS:
      drawDisksWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_DOWNLOADS:
      drawDownloadsWidget(x, y, w, h, cache, force);
      break;
    case HOME_WIDGET_CUSTOM_1:
    case HOME_WIDGET_CUSTOM_2:
    case HOME_WIDGET_CUSTOM_3:
    case HOME_WIDGET_CUSTOM_4:
      drawCustomWidget(type - HOME_WIDGET_CUSTOM_1, x, y, w, h, cache, force);
      break;
  }
}
