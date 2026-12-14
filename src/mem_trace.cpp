// Memory trace (see mem_trace.h).
#include "app.h"
#include <esp_heap_caps.h>
#include <esp_debug_helpers.h>
#include <esp_cpu_utils.h>
#include <esp_core_dump.h>
#include <esp_app_desc.h>
#include <memory>

namespace {

// The first entries after a start are kept, as that is when memory is tightest;
// the newest ones go round in the rest.
constexpr uint32_t KEEP_FIRST = 48;
constexpr uint32_t KEEP_LAST = 32;
// Problems have their own list, so routine requests can't push them out.
constexpr uint32_t KEEP_PROBLEMS = 12;
// The newest entries from before a crash or watchdog restart.
constexpr uint32_t KEEP_BEFORE = 12;
// Code addresses kept with each problem: where memory ran out.
constexpr int CALLERS = 8;

// New low points are only worth recording once memory is really short.
constexpr uint32_t LOW_LINE = 30000;
constexpr uint32_t LOW_STEP = 1024;

struct TraceEntry {
  uint32_t ms;
  uint32_t freeBytes;
  uint32_t largestBlock;
  int32_t value;
  uint16_t repeats;  // the same thing again straight after
  uint8_t kind;
  char text[17];
};

struct Problem {
  TraceEntry e;
  uint32_t start;  // which start it happened in (counts up)
  uint32_t callers[CALLERS];
};

// RTC memory isn't cleared by a crash, a watchdog or a restart, only by a power
// cut. The check value tells a kept trace from leftover bytes; it includes the
// sizes, so a firmware with a different layout starts afresh.
constexpr uint32_t CHECK = 0x6c740000u ^ (sizeof(TraceEntry) << 8) ^ sizeof(Problem);
RTC_NOINIT_ATTR uint32_t rtcCheck;
RTC_NOINIT_ATTR uint32_t starts;          // starts since the last power cut
RTC_NOINIT_ATTR uint32_t added;           // timeline entries this start
RTC_NOINIT_ATTR uint32_t problemsAdded;   // problems since the last power cut
RTC_NOINIT_ATTR uint32_t beforeCount;     // entries in before[]
RTC_NOINIT_ATTR uint32_t beforeReason;    // why the last start happened
RTC_NOINIT_ATTR TraceEntry entries[KEEP_FIRST + KEEP_LAST];
RTC_NOINIT_ATTR Problem problems[KEEP_PROBLEMS];
RTC_NOINIT_ATTR TraceEntry before[KEEP_BEFORE];

uint32_t totals[TRACE_LOW + 1] = {};
uint32_t lowestRecorded = UINT32_MAX;
portMUX_TYPE traceMux = portMUX_INITIALIZER_UNLOCKED;

const char* const KIND_NAMES[] = {"mark", "get", "FAIL", "connect", "NO MEMORY", "NO CARD", "LOW"};

// The crash saved in flash, read once at start-up: reading it needs more stack
// than a web request can spare.
struct Crash {
  bool thisFirmware;
  bool corrupted;
  char task[16];
  char firmware[9];
  uint32_t pc;
  uint32_t depth;
  uint32_t backtrace[16];
  char reason[96];
};
Crash* crash = nullptr;

uint32_t slotOf(uint32_t n) {
  return n < KEEP_FIRST ? n : KEEP_FIRST + (n - KEEP_FIRST) % KEEP_LAST;
}

bool isProblem(uint8_t kind) {
  return kind == TRACE_FAIL || kind == TRACE_NO_MEM || kind == TRACE_CARD || kind == TRACE_LOW;
}

void addProblem(const TraceEntry& e, const uint32_t* callers) {
  portENTER_CRITICAL(&traceMux);
  Problem* last = problemsAdded ? &problems[(problemsAdded - 1) % KEEP_PROBLEMS] : nullptr;
  if (last && last->start == starts && last->e.kind == e.kind && last->e.value == e.value &&
      !strcmp(last->e.text, e.text) && e.kind != TRACE_LOW) {
    if (last->e.repeats < UINT16_MAX) last->e.repeats++;
  } else {
    Problem& p = problems[problemsAdded % KEEP_PROBLEMS];
    p.e = e;
    p.start = starts;
    memset(p.callers, 0, sizeof(p.callers));
    if (callers) memcpy(p.callers, callers, sizeof(p.callers));
    problemsAdded++;
  }
  portEXIT_CRITICAL(&traceMux);
}

// Called by the heap whenever an allocation fails, in the task that asked.
void onAllocFailed(size_t size, uint32_t caps, const char* function) {
  (void)caps;
  (void)function;
  if (xPortInIsrContext()) return;
  // The first few addresses are this function and the heap's own; the code
  // that asked for the memory comes after them.
  uint32_t callers[CALLERS] = {};
  esp_backtrace_frame_t frame;
  esp_backtrace_get_start(&frame.pc, &frame.sp, &frame.next_pc);
  for (int i = 0; i < CALLERS; i++) {
    callers[i] = esp_cpu_process_stack_pc(frame.pc);
    if (!esp_backtrace_get_next_frame(&frame)) break;
  }
  MemNow m = memNow();
  TraceEntry e = {m.ms, m.freeBytes, m.largestBlock, (int32_t)size, 0, TRACE_NO_MEM, ""};
  strlcpy(e.text, pcTaskGetName(nullptr), sizeof(e.text));
  addProblem(e, callers);
  memTraceFrom(m, TRACE_NO_MEM, e.text, (int32_t)size);
}

void readCrash() {
  size_t address, size;
  if (esp_core_dump_image_get(&address, &size) != ESP_OK) return;
  std::unique_ptr<esp_core_dump_summary_t> summary(new (std::nothrow) esp_core_dump_summary_t());
  crash = new (std::nothrow) Crash();
  if (!summary || !crash || esp_core_dump_get_summary(summary.get()) != ESP_OK) {
    delete crash;
    crash = nullptr;
    return;
  }
  strlcpy(crash->task, summary->exc_task, sizeof(crash->task));
  snprintf(crash->firmware, sizeof(crash->firmware), "%.8s", (const char*)summary->app_elf_sha256);
  char current[9];
  esp_app_get_elf_sha256(current, sizeof(current));
  crash->thisFirmware = !strcmp(current, crash->firmware);
  crash->pc = summary->exc_pc;
  crash->depth = std::min<uint32_t>(summary->exc_bt_info.depth, 16);
  crash->corrupted = summary->exc_bt_info.corrupted;
  memcpy(crash->backtrace, summary->exc_bt_info.bt, sizeof(crash->backtrace));
  if (esp_core_dump_get_panic_reason(crash->reason, sizeof(crash->reason)) != ESP_OK) crash->reason[0] = 0;
}

}  // namespace

void memTraceBegin() {
  esp_reset_reason_t why = esp_reset_reason();
  bool kept = rtcCheck == CHECK && why != ESP_RST_POWERON && added <= 1000000 && problemsAdded <= 1000000;
  if (kept) {
    // Keep the newest entries of the start that just ended (fewer than
    // KEEP_LAST, so they are all still there).
    static_assert(KEEP_BEFORE <= KEEP_LAST, "the newest entries must still be kept");
    beforeCount = std::min<uint32_t>(added, KEEP_BEFORE);
    for (uint32_t i = 0; i < beforeCount; i++) before[i] = entries[slotOf(added - beforeCount + i)];
    starts++;
  } else {
    memset(problems, 0, sizeof(problems));
    problemsAdded = 0;
    beforeCount = 0;
    starts = 0;
    rtcCheck = CHECK;
  }
  beforeReason = why;
  memset(entries, 0, sizeof(entries));
  added = 0;
  heap_caps_register_failed_alloc_callback(onAllocFailed);
  readCrash();
  memTrace(TRACE_MARK, "start");
}

MemNow memNow() {
  return {(uint32_t)millis(), (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL),
          (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL)};
}

uint32_t memLowest() {
  return heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
}

void memTrace(TraceKind kind, const char* text, int32_t value) {
  memTraceFrom(memNow(), kind, text, value);
}

void memTraceFrom(const MemNow& m, TraceKind kind, const char* text, int32_t value) {
  TraceEntry e = {m.ms, m.freeBytes, m.largestBlock, value, 0, kind, ""};
  strlcpy(e.text, text, sizeof(e.text));
  portENTER_CRITICAL(&traceMux);
  totals[kind]++;
  TraceEntry* last = added ? &entries[slotOf(added - 1)] : nullptr;
  bool repeat = last && last->kind == kind && last->value == value && !strcmp(last->text, e.text);
  if (repeat) {
    if (last->repeats < UINT16_MAX) last->repeats++;
  } else {
    entries[slotOf(added)] = e;
    added++;
  }
  portEXIT_CRITICAL(&traceMux);
  // Out-of-memory problems are added by onAllocFailed(), with the code that asked.
  if (isProblem(kind) && kind != TRACE_NO_MEM) addProblem(e, nullptr);
  if (kind == TRACE_FAIL || kind == TRACE_NO_MEM || kind == TRACE_CARD) {
    Serial.printf("TRACE %lu %s %s %ld free=%lu block=%lu\n", (unsigned long)m.ms, KIND_NAMES[kind], e.text,
                  (long)value, (unsigned long)m.freeBytes, (unsigned long)m.largestBlock);
  }
  if (kind != TRACE_NO_MEM) memWatch(e.text);
}

void memWatch(const char* where) {
  uint32_t low = memLowest();
  portENTER_CRITICAL(&traceMux);
  bool lower = low < LOW_LINE && low + LOW_STEP <= lowestRecorded;
  if (lower) lowestRecorded = low;
  portEXIT_CRITICAL(&traceMux);
  if (!lower) return;
  MemNow m = memNow();
  TraceEntry e = {m.ms, m.freeBytes, m.largestBlock, (int32_t)low, 0, TRACE_LOW, ""};
  snprintf(e.text, sizeof(e.text), "%s", where);
  totals[TRACE_LOW]++;
  addProblem(e, nullptr);
  Serial.printf("TRACE %lu LOW %lu after %s, free=%lu block=%lu\n", (unsigned long)m.ms, (unsigned long)low, e.text,
                (unsigned long)m.freeBytes, (unsigned long)m.largestBlock);
}

void urlHost(const char* url, char* out, size_t size) {
  const char* host = strstr(url, "://");
  host = host ? host + 3 : url;
  size_t len = strcspn(host, "/?");
  const char* at = (const char*)memchr(host, '@', len);  // skip "user:password@"
  if (at) {
    len -= at + 1 - host;
    host = at + 1;
  }
  snprintf(out, size, "%.*s", (int)len, host);
}

namespace {

void sendEntry(const TraceEntry& e, char* line, size_t size) {
  snprintf(line, size, "%8lu %7lu %7lu  %-9s %6ld %3u  %s\n", (unsigned long)e.ms, (unsigned long)e.freeBytes,
           (unsigned long)e.largestBlock, KIND_NAMES[e.kind < 7 ? e.kind : 0], (long)e.value, e.repeats + 1, e.text);
  server.sendContent(line);
}

void sendAddresses(const char* label, const uint32_t* pcs, uint32_t count, char* line, size_t size) {
  size_t used = snprintf(line, size, "%s", label);
  for (uint32_t i = 0; i < count && pcs[i] && used + 12 < size; i++) used += snprintf(line + used, size - used, " 0x%08lx", (unsigned long)pcs[i]);
  if (used + 2 < size) strcpy(line + used, "\n");
  server.sendContent(line);
}

const char* resetName(uint32_t r) {
  switch (r) {
    case ESP_RST_SW:       return "restart";
    case ESP_RST_PANIC:    return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_BROWNOUT: return "low power";
    case ESP_RST_EXT:      return "reset button";
    default:               return "other";
  }
}

}  // namespace

void handleTraceGet() {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/plain; charset=utf-8", "");
  char line[140];
  MemNow m = memNow();
  snprintf(line, sizeof(line), "fw %.8s, up %lu ms, free %lu, largest block %lu, lowest free %lu\n", firmwareImageId().c_str(),
           (unsigned long)m.ms, (unsigned long)m.freeBytes, (unsigned long)m.largestBlock,
           (unsigned long)memLowest());
  server.sendContent(line);
  snprintf(line, sizeof(line), "requests ok %lu, failed %lu, out of memory %lu, cards skipped %lu, new lows %lu\n",
           (unsigned long)totals[TRACE_GET], (unsigned long)totals[TRACE_FAIL], (unsigned long)totals[TRACE_NO_MEM],
           (unsigned long)totals[TRACE_CARD], (unsigned long)totals[TRACE_LOW]);
  server.sendContent(line);
  snprintf(line, sizeof(line), "start %lu since power on, this one by %s\n", (unsigned long)starts + 1,
           beforeReason == ESP_RST_POWERON ? "power on" : resetName(beforeReason));
  server.sendContent(line);

  // Decode the addresses with the firmware's .elf:
  //   xtensa-esp32-elf-addr2line -pfiaC -e firmware.elf 0x400d1234 ...
  if (crash) {
    snprintf(line, sizeof(line), "\nLast crash saved (%s, firmware %s): task %s, pc 0x%08lx%s\n",
             crash->thisFirmware ? "this firmware" : "an earlier firmware", crash->firmware, crash->task,
             (unsigned long)crash->pc, crash->corrupted ? ", backtrace incomplete" : "");
    server.sendContent(line);
    if (crash->reason[0]) {
      snprintf(line, sizeof(line), "  reason: %s\n", crash->reason);
      server.sendContent(line);
    }
    sendAddresses("  backtrace:", crash->backtrace, std::min<uint32_t>(crash->depth, 8), line, sizeof(line));
    if (crash->depth > 8) sendAddresses("            ", crash->backtrace + 8, crash->depth - 8, line, sizeof(line));
  } else {
    server.sendContent("\nNo crash saved\n");
  }

  server.sendContent("\nProblems, oldest first (start 0 = this one, -1 = the one before...)\n");
  server.sendContent(" start       ms    free   block  what       value   x  text\n");
  uint32_t total = problemsAdded;
  uint32_t first = total > KEEP_PROBLEMS ? total - KEEP_PROBLEMS : 0;
  if (first) server.sendContent("  ...\n");
  for (uint32_t n = first; n < total; n++) {
    portENTER_CRITICAL(&traceMux);
    Problem p = problems[n % KEEP_PROBLEMS];
    portEXIT_CRITICAL(&traceMux);
    snprintf(line, sizeof(line), "%6ld", -(long)(starts - p.start));
    server.sendContent(line);
    sendEntry(p.e, line, sizeof(line));
    if (p.callers[0]) sendAddresses("        code:", p.callers, CALLERS, line, sizeof(line));
  }
  if (!total) server.sendContent("  none\n");

  if (beforeCount) {
    snprintf(line, sizeof(line), "\nBefore this start (%s), newest last\n", resetName(beforeReason));
    server.sendContent(line);
    server.sendContent("      ms    free   block  what       value   x  text\n");
    for (uint32_t i = 0; i < beforeCount && i < KEEP_BEFORE; i++) sendEntry(before[i], line, sizeof(line));
  }

  server.sendContent("\nThis start\n      ms    free   block  what       value   x  text\n");
  uint32_t count = added;
  for (uint32_t n = 0; n < count; n++) {
    if (n == KEEP_FIRST && count > KEEP_FIRST + KEEP_LAST) {
      n = count - KEEP_LAST;
      server.sendContent("  ...\n");
    }
    portENTER_CRITICAL(&traceMux);
    TraceEntry e = entries[slotOf(n)];
    portEXIT_CRITICAL(&traceMux);
    sendEntry(e, line, sizeof(line));
  }
  server.sendContent("");
}
