#include "system_health.h"
#include "timer_math.h"
#include "uptime.h"
#include "system_info.h"
#include "esphome/core/hal.h"

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace esphome {
namespace openhvac_core {

void SystemHealthSampler::record_sample(uint32_t free_heap, uint32_t max_block, int8_t rssi) {
  this->heap_window_.record(free_heap);
  this->max_block_window_.record(max_block);
  this->frag_window_.record(heap_fragmentation_pct(free_heap, max_block));
  // 0 and the -127 "not connected" sentinel are not measurements: they must never pull the window's Min / Avg down.
  if (rssi != 0 && rssi != RSSI_NOT_CONNECTED) {
    this->rssi_window_.record(rssi);
  }
}

void SystemHealthSampler::loop(uint32_t now) {
#ifdef USE_ESP32
  if (!has_elapsed(now, this->last_sample_ms_, SAMPLE_INTERVAL_MS)) {
    return;
  }
  this->last_sample_ms_ = now;
  this->record_sample(esp_get_free_heap_size(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                      system_info::get_wifi_rssi());
#else
  (void) now;
#endif
}

void SystemHealthSampler::commit_windows(SystemHealthTelemetry &out) {
  out.heap = this->heap_window_.commit_window();
  out.max_block = this->max_block_window_.commit_window();
  out.frag = this->frag_window_.commit_window();
  out.rssi = this->rssi_window_.commit_window();
}

SystemHealthSnapshot SystemHealthSampler::snapshot() const {
  SystemHealthSnapshot s;
#ifdef USE_ESP32
  s.free_heap = esp_get_free_heap_size();
  s.min_free_heap = esp_get_minimum_free_heap_size();
  s.max_block = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  s.frag_pct = heap_fragmentation_pct(s.free_heap, s.max_block);
  s.task_stack_free = uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t);
#endif
  s.core_temp_c = system_info::get_internal_temp_c();
  s.wifi_rssi = system_info::get_wifi_rssi();
  s.uptime_s = uptime_seconds();
  return s;
}

}  // namespace openhvac_core
}  // namespace esphome
