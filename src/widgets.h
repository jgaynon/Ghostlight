// Widget screens: cell layout, the clock and the Home widgets.
#pragma once

void getCellRect(int cell, bool wide, int& x, int& y, int& w, int& h);
void appendWidgetOptions(Print& page, HomeWidgetType selected, bool allowWide);
void clearWidgetCaches();
void drawScreenWidgets(bool force);
void drawClockWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);

void drawMetricSprite(int x, int y, int w, int h, const char* label, const String& value, uint32_t& cache, bool force = false, const String& detail = "");
void drawWeatherStyleMetricSprite(int x, int y, int w, int h, const char* label, const String& value, uint32_t& cache, bool force = false, const String& detail = "");
void drawSunEventWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawPlaceholderSprite(int x, int y, int w, int h, const char* label, uint32_t& cache, bool force = false);
void drawFocusTimerWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
uint16_t usageBarColor(float percent);
void drawUsageBar(TFT_eSprite& spr, int x, int y, int w, int h, float percent, uint16_t color);
void drawUsageWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false, bool wide = false);
void drawMoonWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawWidget(HomeWidgetType type, int x, int y, int w, int h, uint32_t& cache, bool force = false,
                bool graph = false);

// widgets_lab.cpp: other devices on the network, and custom widgets
extern bool printerDemo;  // /api/widget?demo=1: draw a sample print
void drawPrinterWidget(int x, int y, int w, int h, uint32_t& cache, bool force, bool wide);
void drawPveNodeWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawPveGuestsWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawPveStorageWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawPveStorageListWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawPcWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawPiholeWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawDisksWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawDownloadsWidget(int x, int y, int w, int h, uint32_t& cache, bool force = false);
void drawCustomWidget(int index, int x, int y, int w, int h, uint32_t& cache, bool force = false);
String thousandsText(uint32_t n);  // 137167 -> "137,167"
String compactCount(uint32_t n);   // 2140 -> "2.1k"
