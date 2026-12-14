// Checks src/parsers.cpp against sample replies, on a PC: pio test -e native
// The samples are trimmed copies of what each service sends.
#include <math.h>
#include <string.h>
#include <unity.h>

#include "parsers.h"

void setUp() {}
void tearDown() {}

namespace {

PrinterStatus emptyPrinter() {
  PrinterStatus s = {};
  s.nozzleC = s.bedC = NAN;
  return s;
}

JsonDocument parse(const char* json) {
  JsonDocument doc;
  TEST_ASSERT_FALSE_MESSAGE(deserializeJson(doc, json), json);
  return doc;
}

bool bambuMessage(const char* json, PrinterStatus& s) {
  JsonDocument doc;
  if (!bambuParseReport((const uint8_t*)json, strlen(json), doc)) return false;
  bambuApplyReport(doc["print"], s);
  return true;
}

}  // namespace

// =========================================================
// 3D PRINTERS
// =========================================================
void test_job_name_from_file() {
  char out[40];
  jobNameFromFile("parts/Benchy.gcode", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("Benchy", out);
  jobNameFromFile("a/b/clip.G", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("clip", out);
  jobNameFromFile("Bracket.GCO", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("Bracket", out);
  jobNameFromFile("model.stl", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("model.stl", out);  // only G-code endings go
  jobNameFromFile("", out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("", out);
}

void test_bambu_full_then_partial_report() {
  PrinterStatus s = emptyPrinter();
  TEST_ASSERT_TRUE(bambuMessage(
      R"({"print":{"gcode_state":"RUNNING","mc_percent":12,"mc_remaining_time":95,"layer_num":8,)"
      R"("total_layer_num":210,"nozzle_temper":219.8,"bed_temper":55.1,"subtask_name":"Benchy",)"
      R"("ams":{"ams":[{"id":"0","humidity":"4"}]},"lights_report":[{"node":"chamber_light","mode":"on"}]}})",
      s));
  TEST_ASSERT_TRUE(s.hasData);
  TEST_ASSERT_EQUAL_STRING("RUNNING", s.state);
  TEST_ASSERT_EQUAL(12, s.percent);
  TEST_ASSERT_EQUAL(95, s.remainingMin);
  TEST_ASSERT_EQUAL(8, s.layer);
  TEST_ASSERT_EQUAL(210, s.totalLayers);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 219.8f, s.nozzleC);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 55.1f, s.bedC);
  TEST_ASSERT_EQUAL_STRING("Benchy", s.job);

  // Later messages carry only what changed; everything else stays.
  TEST_ASSERT_TRUE(bambuMessage(R"({"print":{"mc_percent":13,"nozzle_temper":220.0}})", s));
  TEST_ASSERT_EQUAL(13, s.percent);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 220.0f, s.nozzleC);
  TEST_ASSERT_EQUAL_STRING("RUNNING", s.state);
  TEST_ASSERT_EQUAL(95, s.remainingMin);
  TEST_ASSERT_EQUAL_STRING("Benchy", s.job);

  TEST_ASSERT_TRUE(bambuMessage(R"({"print":{"gcode_state":"FINISH","mc_percent":100}})", s));
  TEST_ASSERT_EQUAL_STRING("FINISH", s.state);
  TEST_ASSERT_EQUAL(100, s.percent);
}

void test_bambu_ignores_other_messages() {
  PrinterStatus s = emptyPrinter();
  TEST_ASSERT_FALSE(bambuMessage("not json", s));
  TEST_ASSERT_FALSE(bambuMessage(R"({"info":{"command":"get_version","module":[]}})", s));
  TEST_ASSERT_FALSE(bambuMessage(R"({"print":"not an object"})", s));
  TEST_ASSERT_FALSE(s.hasData);
}

void test_bambu_keeps_only_shown_fields() {
  const char* json = R"({"print":{"mc_percent":5,"ams":{"ams":[{"id":"0","tray":[{"id":"0"}]}]},"stg":[1,2,3]}})";
  JsonDocument doc;
  TEST_ASSERT_TRUE(bambuParseReport((const uint8_t*)json, strlen(json), doc));
  TEST_ASSERT_TRUE(doc["print"]["ams"].isNull());
  TEST_ASSERT_TRUE(doc["print"]["stg"].isNull());
  TEST_ASSERT_EQUAL(5, doc["print"]["mc_percent"].as<int>());
}

void test_bambu_long_job_name_is_cut() {
  PrinterStatus s = emptyPrinter();
  TEST_ASSERT_TRUE(bambuMessage(
      R"({"print":{"subtask_name":"A very long plate name that does not fit on the card at all"}})", s));
  TEST_ASSERT_EQUAL(sizeof(s.job) - 1, strlen(s.job));
  TEST_ASSERT_EQUAL_STRING_LEN("A very long plate name", s.job, 22);
}

void test_moonraker_printing() {
  JsonDocument doc = parse(
      R"({"result":{"status":{"print_stats":{"state":"printing","filename":"parts/Benchy.gcode",)"
      R"("print_duration":600.0,"info":{"current_layer":12,"total_layer":80}},)"
      R"("display_status":{"progress":0.25},"virtual_sdcard":{"progress":0.2},)"
      R"("extruder":{"temperature":210.4},"heater_bed":{"temperature":60.0}}}})");
  JsonObjectConst status = doc["result"]["status"];
  PrinterStatus s = emptyPrinter();
  moonrakerApply(status, s);
  TEST_ASSERT_EQUAL_STRING("RUNNING", s.state);
  TEST_ASSERT_EQUAL_STRING("Benchy", s.job);
  TEST_ASSERT_EQUAL(25, s.percent);  // display_status wins over virtual_sdcard
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 210.4f, s.nozzleC);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 60.0f, s.bedC);

  moonrakerApplyTiming(status, 3600, 0, s);  // the slicer said an hour
  TEST_ASSERT_EQUAL(50, s.remainingMin);
  TEST_ASSERT_EQUAL(12, s.layer);
  TEST_ASSERT_EQUAL(80, s.totalLayers);
}

void test_moonraker_time_left_without_slicer_estimate() {
  JsonDocument doc = parse(
      R"({"print_stats":{"state":"printing","filename":"x.gcode","print_duration":600.0},)"
      R"("virtual_sdcard":{"progress":0.25}})");
  PrinterStatus s = emptyPrinter();
  moonrakerApply(doc.as<JsonObjectConst>(), s);
  TEST_ASSERT_EQUAL(25, s.percent);  // from virtual_sdcard when display_status is missing
  TEST_ASSERT_TRUE(isnan(s.nozzleC));
  TEST_ASSERT_TRUE(isnan(s.bedC));  // no heated bed

  moonrakerApplyTiming(doc.as<JsonObjectConst>(), 0, 0, s);
  TEST_ASSERT_EQUAL(30, s.remainingMin);  // 10 min for a quarter: 30 more
  TEST_ASSERT_EQUAL(0, s.layer);

  // The slicer's estimate has run out: the pace so far takes over.
  moonrakerApplyTiming(doc.as<JsonObjectConst>(), 300, 120, s);
  TEST_ASSERT_EQUAL(30, s.remainingMin);
}

void test_moonraker_states() {
  const char* pairs[][2] = {{"complete", "FINISH"}, {"cancelled", "CANCELLED"}, {"error", "FAILED"},
                            {"paused", "PAUSE"},    {"standby", "IDLE"},         {"", "IDLE"}};
  for (auto& pair : pairs) {
    JsonDocument doc;
    doc["print_stats"]["state"] = pair[0];
    PrinterStatus s = emptyPrinter();
    moonrakerApply(doc.as<JsonObjectConst>(), s);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(pair[1], s.state, pair[0]);
  }
}

void test_octoprint_printing() {
  JsonDocument job = parse(
      R"({"job":{"file":{"display":"Benchy.gcode","name":"benchy_1.gcode"}},)"
      R"("progress":{"completion":42.7,"printTimeLeft":125},"state":"Printing from SD"})");
  PrinterStatus s = emptyPrinter();
  TEST_ASSERT_FALSE(octoprintApplyJob(job, s));
  TEST_ASSERT_EQUAL_STRING("RUNNING", s.state);
  TEST_ASSERT_EQUAL_STRING("Benchy", s.job);  // the display name, not the stored one
  TEST_ASSERT_EQUAL(42, s.percent);
  TEST_ASSERT_EQUAL(3, s.remainingMin);  // 125 s, rounded up
}

void test_octoprint_finished_idle_and_errors() {
  PrinterStatus s = emptyPrinter();
  JsonDocument finished = parse(
      R"({"job":{"file":{"name":"bracket.GCO"}},"progress":{"completion":100.0,"printTimeLeft":null},"state":"Operational"})");
  TEST_ASSERT_FALSE(octoprintApplyJob(finished, s));
  TEST_ASSERT_EQUAL_STRING("FINISH", s.state);
  TEST_ASSERT_EQUAL_STRING("bracket", s.job);
  TEST_ASSERT_EQUAL(0, s.remainingMin);

  JsonDocument idle = parse(R"({"job":{"file":{"name":null}},"progress":{"completion":null},"state":"Operational"})");
  TEST_ASSERT_FALSE(octoprintApplyJob(idle, s));
  TEST_ASSERT_EQUAL_STRING("IDLE", s.state);

  JsonDocument error = parse(R"({"state":"Error: Heating failed, system halted"})");
  TEST_ASSERT_TRUE(octoprintApplyJob(error, s));
  TEST_ASSERT_EQUAL_STRING("FAILED", s.state);

  JsonDocument offline = parse(R"({"state":"Offline after error"})");
  TEST_ASSERT_TRUE(octoprintApplyJob(offline, s));
  TEST_ASSERT_EQUAL_STRING("FAILED", s.state);

  const char* pairs[][2] = {{"Paused", "PAUSE"},           {"Pausing", "PAUSE"},     {"Starting print from SD", "PREPARE"},
                            {"Cancelling", "CANCELLED"},   {"Resuming", "RUNNING"},  {"Finishing", "RUNNING"}};
  for (auto& pair : pairs) {
    JsonDocument doc;
    doc["state"] = pair[0];
    octoprintApplyJob(doc, s);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(pair[1], s.state, pair[0]);
  }
}

void test_printer_job_active() {
  TEST_ASSERT_TRUE(printerJobActive("RUNNING"));
  TEST_ASSERT_TRUE(printerJobActive("PAUSE"));
  TEST_ASSERT_TRUE(printerJobActive("PREPARE"));
  TEST_ASSERT_TRUE(printerJobActive("SLICING"));
  TEST_ASSERT_FALSE(printerJobActive("FINISH"));
  TEST_ASSERT_FALSE(printerJobActive("IDLE"));
  TEST_ASSERT_FALSE(printerJobActive(""));
}

// =========================================================
// CUSTOM WIDGETS
// =========================================================
namespace {

CustomConfig customConfig(uint8_t decimals = CUSTOM_DECIMALS_AUTO, float barMax = 0) {
  CustomConfig cfg = {};
  cfg.decimals = decimals;
  cfg.barMax = barMax;
  return cfg;
}

}  // namespace

void test_custom_paths() {
  JsonDocument doc = parse(R"({"data":[{"value":1.5},{"value":2.5},{"value":3.5}],"state":"21.4","on":true})");
  JsonVariantConst root = doc.as<JsonVariantConst>();
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.5f, customFollowPath(root, "data.0.value").as<float>());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 3.5f, customFollowPath(root, "data.-1.value").as<float>());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.5f, customFollowPath(root, "data.-2.value").as<float>());
  TEST_ASSERT_TRUE(customFollowPath(root, "data.-4.value").isNull());
  TEST_ASSERT_TRUE(customFollowPath(root, "data.9.value").isNull());
  TEST_ASSERT_TRUE(customFollowPath(root, "missing.value").isNull());
  TEST_ASSERT_EQUAL_STRING("21.4", customFollowPath(root, "state").as<const char*>());

  // An empty path means the whole reply, e.g. a script that answers 42.
  JsonDocument bare = parse("42");
  TEST_ASSERT_EQUAL(42, customFollowPath(bare.as<JsonVariantConst>(), "").as<int>());
}

void test_custom_filter_keeps_only_the_path() {
  JsonDocument filter;
  customBuildFilter("data.0.value", filter);
  JsonDocument doc;
  TEST_ASSERT_FALSE(deserializeJson(
      doc, R"({"data":[{"value":1,"name":"a"},{"value":2,"name":"b"}],"other":{"big":[1,2,3]}})",
      DeserializationOption::Filter(filter)));
  TEST_ASSERT_TRUE(doc["other"].isNull());
  TEST_ASSERT_TRUE(doc["data"][0]["name"].isNull());
  TEST_ASSERT_EQUAL(2, doc["data"][1]["value"].as<int>());  // a list's filter applies to every item
  TEST_ASSERT_EQUAL(2, customFollowPath(doc.as<JsonVariantConst>(), "data.-1.value").as<int>());
}

void test_custom_number_text() {
  char out[24];
  const struct {
    float v;
    uint8_t decimals;
    const char* text;
  } cases[] = {
      {12345678.0f, CUSTOM_DECIMALS_AUTO, "12M"}, {1234567.0f, CUSTOM_DECIMALS_AUTO, "1.2M"},
      {1500.4f, CUSTOM_DECIMALS_AUTO, "1500"},    {3.0f, CUSTOM_DECIMALS_AUTO, "3"},
      {3.14159f, CUSTOM_DECIMALS_AUTO, "3.14"},   {42.26f, CUSTOM_DECIMALS_AUTO, "42.3"},
      {-7.5f, CUSTOM_DECIMALS_AUTO, "-7.50"},     {2.6f, 0, "3"},
      {1.5f, 2, "1.50"},                          {1234.5678f, 3, "1234.568"},
  };
  for (auto& c : cases) {
    customNumberText(c.v, c.decimals, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING(c.text, out);
  }
}

void test_custom_take_value() {
  JsonDocument doc = parse(R"({"n":50,"s":"23.5","t":"Charging","b":true,"f":false,"x":null,"o":{"a":1},"bad":"12abc"})");
  CustomStatus out = {};
  CustomConfig bar = customConfig(CUSTOM_DECIMALS_AUTO, 200);

  TEST_ASSERT_TRUE(customTakeValue(doc["n"], bar, out));
  TEST_ASSERT_TRUE(out.numeric);
  TEST_ASSERT_EQUAL_STRING("50", out.text);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 25.0f, out.percent);

  TEST_ASSERT_TRUE(customTakeValue(doc["s"], bar, out));  // Home Assistant sends states as text
  TEST_ASSERT_TRUE(out.numeric);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 23.5f, out.number);
  TEST_ASSERT_EQUAL_STRING("23.5", out.text);

  TEST_ASSERT_TRUE(customTakeValue(doc["t"], bar, out));
  TEST_ASSERT_FALSE(out.numeric);
  TEST_ASSERT_TRUE(isnan(out.number));
  TEST_ASSERT_EQUAL_STRING("Charging", out.text);
  TEST_ASSERT_EQUAL_FLOAT(-1.0f, out.percent);  // no bar for text

  TEST_ASSERT_TRUE(customTakeValue(doc["bad"], bar, out));
  TEST_ASSERT_FALSE(out.numeric);  // a number has to be the whole text
  TEST_ASSERT_EQUAL_STRING("12abc", out.text);

  TEST_ASSERT_TRUE(customTakeValue(doc["b"], bar, out));
  TEST_ASSERT_EQUAL_STRING("On", out.text);
  TEST_ASSERT_TRUE(customTakeValue(doc["f"], bar, out));
  TEST_ASSERT_EQUAL_STRING("Off", out.text);

  TEST_ASSERT_FALSE(customTakeValue(doc["x"], bar, out));
  TEST_ASSERT_FALSE(customTakeValue(doc["o"], bar, out));
  TEST_ASSERT_FALSE(customTakeValue(doc["missing"], bar, out));
}

void test_custom_bar() {
  JsonDocument doc = parse(R"({"over":300,"under":-5,"half":0.5})");
  CustomStatus out = {};
  TEST_ASSERT_TRUE(customTakeValue(doc["over"], customConfig(CUSTOM_DECIMALS_AUTO, 200), out));
  TEST_ASSERT_EQUAL_FLOAT(100.0f, out.percent);
  TEST_ASSERT_TRUE(customTakeValue(doc["under"], customConfig(CUSTOM_DECIMALS_AUTO, 200), out));
  TEST_ASSERT_EQUAL_FLOAT(0.0f, out.percent);
  TEST_ASSERT_TRUE(customTakeValue(doc["half"], customConfig(CUSTOM_DECIMALS_AUTO, 1), out));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, out.percent);
  TEST_ASSERT_TRUE(customTakeValue(doc["half"], customConfig(), out));
  TEST_ASSERT_EQUAL_FLOAT(-1.0f, out.percent);  // no bar set
}

// =========================================================
// WEATHER
// =========================================================
void test_kp_object_feed() {
  JsonDocument doc = parse(
      R"([{"time_tag":"2026-12-14T15:00:00","Kp":2.33,"a_running":9,"station_count":8},)"
      R"({"time_tag":"2026-12-14T18:00:00","Kp":4.67,"a_running":39,"station_count":8},)"
      R"({"time_tag":"2026-12-14T21:00:00","Kp":null,"a_running":null,"station_count":0}])");
  float kp = -1;
  TEST_ASSERT_TRUE(parseKpFeed(doc.as<JsonVariantConst>(), kp));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.67f, kp);  // the newest with a value
}

void test_kp_row_feed() {
  JsonDocument doc = parse(
      R"([["time_tag","Kp","a_running","station_count"],)"
      R"(["2024-05-10 15:00:00.000","8.00","207","8"],)"
      R"(["2024-05-10 18:00:00.000","8.67","300","8"],)"
      R"(["2024-05-10 21:00:00.000","12.5","0","0"]])");
  float kp = -1;
  TEST_ASSERT_TRUE(parseKpFeed(doc.as<JsonVariantConst>(), kp));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 8.67f, kp);  // 12.5 is outside 0-9

  float history[16];
  TEST_ASSERT_EQUAL(2, parseKpHistory(doc.as<JsonVariantConst>(), history, 16));  // header row skipped
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 8.0f, history[0]);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 8.67f, history[1]);
}

void test_kp_history_keeps_newest_oldest_first() {
  JsonDocument doc;
  for (int i = 0; i < 20; i++) doc.add<JsonObject>()["Kp"] = i * 0.25f;
  float history[16];
  TEST_ASSERT_EQUAL(16, parseKpHistory(doc.as<JsonVariantConst>(), history, 16));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4 * 0.25f, history[0]);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 19 * 0.25f, history[15]);
}

void test_kp_unusable_feed() {
  float kp = 3.0f;
  JsonDocument notList = parse(R"({"Kp":5})");
  TEST_ASSERT_FALSE(parseKpFeed(notList.as<JsonVariantConst>(), kp));
  JsonDocument onlyHeader = parse(R"([["time_tag","Kp"]])");
  TEST_ASSERT_FALSE(parseKpFeed(onlyHeader.as<JsonVariantConst>(), kp));
  JsonDocument empty = parse("[]");
  TEST_ASSERT_FALSE(parseKpFeed(empty.as<JsonVariantConst>(), kp));
  TEST_ASSERT_EQUAL_FLOAT(3.0f, kp);  // left alone
}

// =========================================================
// ENERGY
// =========================================================
void test_utc_from_iso() {
  // Expected values worked out separately with Python's datetime.
  TEST_ASSERT_EQUAL_INT64(1796077800, (int64_t)utcFromIso("2026-11-30T22:30:00Z"));
  TEST_ASSERT_EQUAL_INT64(1796077800, (int64_t)utcFromIso("2026-11-30T22:30Z"));  // no seconds
  TEST_ASSERT_EQUAL_INT64(1709164800, (int64_t)utcFromIso("2024-02-29T00:00:00Z"));
  TEST_ASSERT_EQUAL_INT64(951912000, (int64_t)utcFromIso("2000-03-01T12:00:00Z"));
  TEST_ASSERT_EQUAL_INT64(0, (int64_t)utcFromIso("not a time"));
  TEST_ASSERT_EQUAL_INT64(0, (int64_t)utcFromIso("2026-11-30"));
}

void test_agile_prices() {
  // Newest first, as Octopus sends them, with a direct-debit duplicate, a slot
  // that is already over, and one without a price.
  JsonDocument doc = parse(R"({"results":[
    {"value_inc_vat":22.6,"valid_from":"2026-12-15T00:00:00Z","payment_method":null},
    {"value_inc_vat":99.0,"valid_from":"2026-12-15T00:00:00Z","payment_method":"NON_DIRECT_DEBIT"},
    {"value_inc_vat":null,"valid_from":"2026-12-14T23:30:00Z","payment_method":null},
    {"value_inc_vat":23.6,"valid_from":"2026-12-14T23:00:00Z","payment_method":"DIRECT_DEBIT"},
    {"value_inc_vat":25.0,"valid_from":"2026-12-14T22:30:00Z"}]})");
  const time_t now = 1797289200 + 600;  // 23:10, during the 23:00 slot
  AgileStatus status = {};
  TEST_ASSERT_EQUAL(2, agileParsePrices(doc["results"], now, status));
  TEST_ASSERT_EQUAL_INT64(1797289200, (int64_t)status.slots[0].start);  // oldest first
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 23.6f, status.slots[0].price);
  TEST_ASSERT_EQUAL_INT64(1797289200 + 3600, (int64_t)status.slots[1].start);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 22.6f, status.slots[1].price);

  TEST_ASSERT_EQUAL(0, agileSlotAt(status, now));
  TEST_ASSERT_EQUAL(-1, agileSlotAt(status, now + 1800));  // 23:40 has no price
  TEST_ASSERT_EQUAL(1, agileSlotAt(status, now + 3000));
  TEST_ASSERT_EQUAL(-1, agileSlotAt(status, now - 3600));
}

void test_agile_cheapest_window() {
  AgileStatus s = {};
  const float prices[] = {30, 10, 12, 11, 9, 40, 1, 1, 1, 1, 50};
  time_t t = 1797289200;
  for (float p : prices) {
    s.slots[s.count++] = {t, p};
    t += 1800;
    if (s.count == 6) t += 1800;  // a gap: the four 1p slots don't follow on from 40p
  }
  float average = 0;
  // Slots 6-9 (all 1p) are back to back, so they win.
  TEST_ASSERT_EQUAL(6, agileCheapestWindow(s, 0, average));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.0f, average);

  // Windows that cross the gap don't count: from slot 3, 3-6 would cross it.
  s.count = 8;  // now only 6 and 7 come after the gap
  TEST_ASSERT_EQUAL(1, agileCheapestWindow(s, 0, average));  // 10, 12, 11, 9
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 10.5f, average);
  TEST_ASSERT_EQUAL(-1, agileCheapestWindow(s, 3, average));
  TEST_ASSERT_EQUAL_FLOAT(0.0f, average);
}

// =========================================================
// DOWNLOADS
// =========================================================
void test_sab_time_left() {
  TEST_ASSERT_EQUAL(754, parseTimeLeft("0:12:34"));
  TEST_ASSERT_EQUAL(93784, parseTimeLeft("1:02:03:04"));
  TEST_ASSERT_EQUAL(45, parseTimeLeft("45"));
  TEST_ASSERT_EQUAL(0, parseTimeLeft(""));
  TEST_ASSERT_EQUAL(0, parseTimeLeft("0:00:00"));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_job_name_from_file);
  RUN_TEST(test_bambu_full_then_partial_report);
  RUN_TEST(test_bambu_ignores_other_messages);
  RUN_TEST(test_bambu_keeps_only_shown_fields);
  RUN_TEST(test_bambu_long_job_name_is_cut);
  RUN_TEST(test_moonraker_printing);
  RUN_TEST(test_moonraker_time_left_without_slicer_estimate);
  RUN_TEST(test_moonraker_states);
  RUN_TEST(test_octoprint_printing);
  RUN_TEST(test_octoprint_finished_idle_and_errors);
  RUN_TEST(test_printer_job_active);
  RUN_TEST(test_custom_paths);
  RUN_TEST(test_custom_filter_keeps_only_the_path);
  RUN_TEST(test_custom_number_text);
  RUN_TEST(test_custom_take_value);
  RUN_TEST(test_custom_bar);
  RUN_TEST(test_kp_object_feed);
  RUN_TEST(test_kp_row_feed);
  RUN_TEST(test_kp_history_keeps_newest_oldest_first);
  RUN_TEST(test_kp_unusable_feed);
  RUN_TEST(test_utc_from_iso);
  RUN_TEST(test_agile_prices);
  RUN_TEST(test_agile_cheapest_window);
  RUN_TEST(test_sab_time_left);
  return UNITY_END();
}
