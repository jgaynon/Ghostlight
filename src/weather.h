// Weather, sunrise/sunset (Open-Meteo) and the Kp index (NOAA SWPC).
#pragma once

bool fetchWeather();
void ensureWeather();
bool fetchKpIndex();
void ensureKpIndex();
