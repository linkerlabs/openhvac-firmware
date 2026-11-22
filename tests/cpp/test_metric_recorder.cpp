#include "framework/test_framework.h"
#include "modules/utils/metric_recorder.h"
#include <cmath>
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(metric_snapshot_single_helper) {
  auto snap = MetricSnapshot<uint32_t>::single(1234);
  CHECK_FALSE(snap.empty());
  CHECK(snap.has_data());
  CHECK_EQ(snap.count, 1u);
  CHECK_EQ(snap.min, 1234u);
  CHECK_EQ(snap.max, 1234u);
  CHECK_EQ(snap.avg, 1234u);
  CHECK_EQ(snap.last, 1234u);
}

TEST_CASE(metric_recorder_initial_state) {
  MetricRecorder<uint32_t> rec;
  CHECK(rec.empty());
  CHECK_FALSE(rec.has_data());
  CHECK_EQ(rec.count(), 0u);
  CHECK_EQ(rec.min(), 0u);
  CHECK_EQ(rec.max(), 0u);
  CHECK_EQ(rec.avg(), 0u);
  CHECK_EQ(rec.last(), 0u);

  MetricSnapshot<uint32_t> snap = rec.snapshot();
  CHECK(snap.empty());
  CHECK_FALSE(snap.has_data());
  CHECK_EQ(snap.count, 0u);

  char buf[64];
  size_t written = snap.format(buf, sizeof(buf), "ms");
  CHECK(written > 0u);
  CHECK_EQ(std::string(buf), "N/A");
}

TEST_CASE(metric_recorder_single_sample) {
  MetricRecorder<uint32_t> rec;
  rec.record(42);

  CHECK_FALSE(rec.empty());
  CHECK(rec.has_data());
  CHECK_EQ(rec.count(), 1u);
  CHECK_EQ(rec.min(), 42u);
  CHECK_EQ(rec.max(), 42u);
  CHECK_EQ(rec.avg(), 42u);
  CHECK_EQ(rec.last(), 42u);
}

TEST_CASE(metric_recorder_unsigned_loop_times) {
  MetricRecorder<uint32_t> rec;
  rec += 2;
  rec += 18;
  rec += 5;
  rec += 1;
  rec += 4;

  CHECK_EQ(rec.count(), 5u);
  CHECK_EQ(rec.min(), 1u);
  CHECK_EQ(rec.max(), 18u);
  CHECK_EQ(rec.last(), 4u);
  // (2 + 18 + 5 + 1 + 4) / 5 = 30 / 5 = 6
  CHECK_EQ(rec.avg(), 6u);
}

TEST_CASE(metric_recorder_signed_rssi) {
  MetricRecorder<int8_t> rec;
  rec.record(-85);
  rec.record(-60);
  rec.record(-70);
  rec.record(-65);

  CHECK_EQ(rec.count(), 4u);
  CHECK_EQ(rec.min(), static_cast<int8_t>(-85));
  CHECK_EQ(rec.max(), static_cast<int8_t>(-60));
  CHECK_EQ(rec.last(), static_cast<int8_t>(-65));
  // (-85 + -60 + -70 + -65) / 4 = -280 / 4 = -70
  CHECK_EQ(rec.avg(), static_cast<int8_t>(-70));

  char buf[128];
  MetricSnapshot<int8_t> snap = rec.snapshot();
  snap.format(buf, sizeof(buf), "dBm");
  CHECK_EQ(std::string(buf), "-65dBm (Min: -85dBm | Max: -60dBm | Avg: -70dBm)");
}

TEST_CASE(metric_recorder_float_rail_voltage) {
  MetricRecorder<float> rec;
  rec.record(3.28f);
  rec.record(3.32f);
  rec.record(3.30f);

  CHECK_EQ(rec.count(), 3u);
  CHECK(std::abs(rec.min() - 3.28f) < 0.001f);
  CHECK(std::abs(rec.max() - 3.32f) < 0.001f);
  CHECK(std::abs(rec.last() - 3.30f) < 0.001f);
  // (3.28 + 3.32 + 3.30) / 3 = 9.90 / 3 = 3.30
  CHECK(std::abs(rec.avg() - 3.30f) < 0.001f);

  char buf[128];
  MetricSnapshot<float> snap = rec.snapshot();
  snap.format(buf, sizeof(buf), "V");
  CHECK_EQ(std::string(buf), "3.30V (Min: 3.28V | Max: 3.32V | Avg: 3.30V)");
}

TEST_CASE(metric_recorder_snapshot_and_reset) {
  MetricRecorder<uint32_t> rec;
  rec += 10;
  rec += 20;
  rec += 30;

  MetricSnapshot<uint32_t> snap = rec.snapshot_and_reset();
  CHECK_EQ(snap.count, 3u);
  CHECK_EQ(snap.min, 10u);
  CHECK_EQ(snap.max, 30u);
  CHECK_EQ(snap.avg, 20u);
  CHECK_EQ(snap.last, 30u);

  // Recorder must be reset
  CHECK(rec.empty());
  CHECK_EQ(rec.count(), 0u);
  CHECK_EQ(rec.min(), 0u);
  CHECK_EQ(rec.max(), 0u);
  CHECK_EQ(rec.avg(), 0u);

  // Can ingest new window without interference
  rec += 5;
  CHECK_EQ(rec.count(), 1u);
  CHECK_EQ(rec.min(), 5u);
  CHECK_EQ(rec.max(), 5u);
  CHECK_EQ(rec.avg(), 5u);
}

TEST_CASE(metric_recorder_large_volume_overflow_prevention) {
  MetricRecorder<uint32_t> rec;
  // 100,000 samples of 50,000 -> sum is 5,000,000,000 (crosses 32-bit uint 4.29B limit)
  const uint32_t kIterations = 100000;
  const uint32_t kVal = 50000;
  for (uint32_t i = 0; i < kIterations; ++i) {
    rec.record(kVal);
  }

  CHECK_EQ(rec.count(), kIterations);
  CHECK_EQ(rec.min(), kVal);
  CHECK_EQ(rec.max(), kVal);
  CHECK_EQ(rec.avg(), kVal);
  // Total sum is 5,000,000,000 (greater than UINT32_MAX)
  CHECK(rec.sum() == static_cast<uint64_t>(kIterations) * kVal);
}

TEST_CASE(windowed_metric_dual_latch) {
  WindowedMetric<uint32_t> windowed;
  CHECK(windowed.published().empty());
  CHECK(windowed.active().empty());

  // Window 1: sample some loop times
  windowed.record(3);
  windowed.record(8);
  windowed.record(4);

  // Active has 3 samples, published is still empty
  CHECK_EQ(windowed.active().count(), 3u);
  CHECK(windowed.published().empty());

  // Telemetry tick fires -> commit window
  const auto &pub1 = windowed.commit_window();
  CHECK_EQ(pub1.count, 3u);
  CHECK_EQ(pub1.min, 3u);
  CHECK_EQ(pub1.max, 8u);
  CHECK_EQ(pub1.avg, 5u);  // (3+8+4)/3 = 5
  CHECK_EQ(pub1.last, 4u);

  // Active is now clean for Window 2
  CHECK(windowed.active().empty());

  // Window 2: new samples come in
  windowed.record(1);
  windowed.record(2);

  // While Window 2 is actively accumulating, published() remains 100% stable
  CHECK_EQ(windowed.active().count(), 2u);
  CHECK_EQ(windowed.published().count, 3u);
  CHECK_EQ(windowed.published().min, 3u);
  CHECK_EQ(windowed.published().max, 8u);

  // Second tick commits Window 2
  const auto &pub2 = windowed.commit_window();
  CHECK_EQ(pub2.count, 2u);
  CHECK_EQ(pub2.min, 1u);
  CHECK_EQ(pub2.max, 2u);
  CHECK_EQ(pub2.avg, 1u);  // (1+2)/2 = 1
  CHECK_EQ(pub2.last, 2u);
}
