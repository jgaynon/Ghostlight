// Memory trace: what the device was doing, and how much memory was free, around
// start-up and when something fails. GET /api/trace shows it as a text table;
// failures also go to the serial log. It lives in RTC memory, so it costs no heap,
// and the problems and the last steps before a crash or watchdog restart are kept
// through the restart.
#pragma once

enum TraceKind : uint8_t {
  TRACE_MARK,     // a point in time (a boot step)
  TRACE_GET,      // an HTTP request that worked; memory is from before it, value = how long it took (ms)
  TRACE_FAIL,     // one that didn't; value = the error code
  TRACE_CONNECT,  // the printer's permanent connection; value = the MQTT state
  TRACE_NO_MEM,   // memory ran out; value = bytes asked for, text = the task, with the code that asked
  TRACE_CARD,     // a card wasn't drawn for lack of memory; value = its bytes
  TRACE_LOW,      // the least free memory so far went lower; value = it, text = what had just run
};

struct MemNow {
  uint32_t ms, freeBytes, largestBlock;
};

void memTraceBegin();  // first thing in setup()
MemNow memNow();        // memory that can hold ordinary data
uint32_t memLowest();   // the least that was ever free
void memTrace(TraceKind kind, const char* text, int32_t value = 0);
void memTraceFrom(const MemNow& before, TraceKind kind, const char* text, int32_t value);
// Records a new low point (below about 30 KB) and names what had just run. Call
// it after work that may need a lot of memory.
void memWatch(const char* where);
void urlHost(const char* url, char* out, size_t size);  // only the host: paths can hold API keys
void handleTraceGet();  // GET /api/trace
