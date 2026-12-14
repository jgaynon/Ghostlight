// A network client that sleeps for a moment, instead of spinning, while it
// waits for data.
//
// PubSubClient waits for the printer to accept the login in a loop that only
// calls available(), and Arduino's Stream::timedRead (used when ArduinoJson
// reads a reply) loops on read(). Neither loop sleeps, and yield() only lets
// tasks of the same or higher priority run. On the fetcher task that can keep
// core 0's idle task from running for the whole wait (10 s for the printer,
// 8 s for a fetch), and the task watchdog restarts Ghostlight after 5 s. That
// is what restarted it while it reconnected to a printer that had just
// finished a print.
//
// Wrapping the real client makes each empty check wait one tick (1 ms), which
// lets the idle task run. Reads with data waiting are not slowed down.
#pragma once
#include <Client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

class PacedClient : public Client {
 public:
  explicit PacedClient(Client& inner) : inner_(inner) { setTimeout(inner.getTimeout()); }

  int available() override {
    int n = inner_.available();
    if (n <= 0) vTaskDelay(1);
    return n;
  }
  int read() override {
    int c = inner_.read();
    if (c < 0) vTaskDelay(1);
    return c;
  }

  int connect(IPAddress ip, uint16_t port) override { return inner_.connect(ip, port); }
  int connect(const char* host, uint16_t port) override { return inner_.connect(host, port); }
  size_t write(uint8_t b) override { return inner_.write(b); }
  size_t write(const uint8_t* buf, size_t size) override { return inner_.write(buf, size); }
  int read(uint8_t* buf, size_t size) override { return inner_.read(buf, size); }
  int peek() override { return inner_.peek(); }
  void flush() override { inner_.flush(); }
  void stop() override { inner_.stop(); }
  uint8_t connected() override { return inner_.connected(); }
  operator bool() override { return (bool)inner_; }

 private:
  Client& inner_;
};
