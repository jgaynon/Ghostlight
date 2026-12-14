// Turning service replies into status: no network, screen, locks or Arduino
// types, so this also builds and runs on a PC, where test/ checks it with
// sample replies (pio test -e native, see SETUP_GUIDE.md).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <ArduinoJson.h>

// Named, but not needed here, by the headers below.
class String;
struct IntegrationConfig;
enum EventKind : uint8_t;

#include "printer.h"
#include "custom.h"
#include "agile.h"

// ---- 3D printers ----
// "parts/Benchy.gcode" -> "Benchy"
void jobNameFromFile(const char* file, char* out, size_t size);

// Bambu Lab sends a full report when asked (pushall) and then only the fields
// that changed. Parses one MQTT message into doc, keeping only what Ghostlight
// shows; false if it isn't JSON or has no "print" part.
bool bambuParseReport(const uint8_t* payload, size_t length, JsonDocument& doc);
// Copies the fields the report has into s, leaving the others as they were.
void bambuApplyReport(JsonObjectConst print, PrinterStatus& s);

// Moonraker's /printer/objects/query reply, result.status: state, job, progress
// and temperatures.
void moonrakerApply(JsonObjectConst status, PrinterStatus& out);
// Time left and layers while printing, given what the slicer said about the
// file (0 if unknown).
void moonrakerApplyTiming(JsonObjectConst status, float slicerSeconds, int slicerLayers, PrinterStatus& out);

// OctoPrint's /api/job reply: state, job, progress and time left. Returns true
// if OctoPrint reports an error.
bool octoprintApplyJob(JsonVariantConst job, PrinterStatus& out);

// ---- Custom widgets ----
// Paths such as "data.0.value": names, list positions, and -1 for the last item.
void customBuildFilter(const char* path, JsonDocument& filter);
JsonVariantConst customFollowPath(JsonVariantConst node, const char* path);
void customNumberText(float v, uint8_t decimals, char* out, size_t size);
// Takes a number, a number written as text ("23.5"), true/false or a text.
bool customTakeValue(JsonVariantConst v, const CustomConfig& cfg, CustomStatus& out);

// ---- Weather ----
// NOAA's planetary Kp feed, in either of the formats it has used.
bool parseKpFeed(JsonVariantConst feed, float& kpOut);
// The newest `max` valid values, oldest first. Returns how many.
int parseKpHistory(JsonVariantConst feed, float* out, int max);

// ---- Energy ----
// "2026-11-30T22:30:00Z" -> Unix time; 0 if it isn't a time.
time_t utcFromIso(const char* text);
// Octopus's unit-rate results: slots that haven't ended by now, oldest first.
// Returns how many were stored in next.slots.
int agileParsePrices(JsonArrayConst results, time_t now, AgileStatus& next);

// ---- Downloads ----
// SABnzbd's "0:12:34" (h:mm:ss), or "1:02:03:04" with days in front -> seconds.
long parseTimeLeft(const char* text);
