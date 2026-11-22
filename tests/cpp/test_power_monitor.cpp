#include "framework/test_framework.h"
#include "modules/power/dc_signal_filter.h"
#include "modules/power/transient_valley_detector.h"
#include "modules/power/analog_noise_analyzer.h"
#include "modules/power/power_monitor.h"

using namespace esphome::openhvac_core;

// ==============================================================================
// 1. UNIT TESTS FOR REUSABLE PRIMITIVES
// ==============================================================================

TEST_CASE(test_dc_signal_filter_math_and_smoothing) {
  DcSignalFilter filter(0.25f);
  CHECK_FALSE(filter.is_initialized());

  // First sample seeds the filter directly (zero lag initialization)
  filter.update(3.0f);
  CHECK(filter.is_initialized());
  CHECK(std::abs(filter.get() - 3.0f) < 0.001f);

  // Step response: feed 4.0f
  // y[1] = 0.25 * 4.0 + 0.75 * 3.0 = 1.0 + 2.25 = 3.25
  filter.update(4.0f);
  CHECK(std::abs(filter.get() - 3.25f) < 0.001f);

  // y[2] = 0.25 * 4.0 + 0.75 * 3.25 = 1.0 + 2.4375 = 3.4375
  filter.update(4.0f);
  CHECK(std::abs(filter.get() - 3.4375f) < 0.001f);

  filter.reset();
  CHECK_FALSE(filter.is_initialized());
  CHECK(std::abs(filter.get() - 0.0f) < 0.001f);
}

TEST_CASE(test_transient_valley_detector_sag_latching) {
  TransientValleyDetector detector;
  CHECK_EQ(detector.get_baseline(), 0u);
  CHECK_EQ(detector.get_max_dip_mv(), 0);

  // Set baseline to 3300 mV
  detector.set_baseline(3300);
  CHECK_EQ(detector.get_baseline(), 3300u);

  // Voltages above or equal to baseline do not trigger a sag
  detector.sample(3350);
  detector.sample(3300);
  CHECK_EQ(detector.get_max_dip_mv(), 0);

  // Transient dip down to 2950 mV (dip = 350 mV)
  detector.sample(2950);
  CHECK_EQ(detector.get_max_dip_mv(), 350);

  // Voltage recovers back to 3300 mV -> peak sag must remain latched!
  detector.sample(3300);
  CHECK_EQ(detector.get_max_dip_mv(), 350);

  // Deeper dip down to 2700 mV (dip = 600 mV) -> updates to deepest valley
  detector.sample(2700);
  CHECK_EQ(detector.get_max_dip_mv(), 600);

  detector.reset();
  CHECK_EQ(detector.get_baseline(), 0u);
  CHECK_EQ(detector.get_max_dip_mv(), 0);
}

TEST_CASE(test_analog_noise_analyzer_spread_and_crossings) {
  AnalogNoiseAnalyzer<8> analyzer;
  CHECK_EQ(analyzer.get_sample_count(), 0u);
  CHECK_EQ(analyzer.get_peak_to_peak_spread(), 0u);
  CHECK_EQ(analyzer.get_crossings(), 0u);

  // 1. Stable DC signal around 3300 mV (low variance < 20 mV)
  for (int i = 0; i < 8; i++) {
    analyzer.push(3300 + (i % 3) * 5, 500);
  }
  CHECK_EQ(analyzer.get_sample_count(), 8u);
  CHECK(analyzer.get_peak_to_peak_spread() <= 15u);
  CHECK_EQ(analyzer.get_crossings(), 0u);
  CHECK_FALSE(analyzer.is_floating(250, 3));

  // 2. High AC ripple / floating pin picking up 50Hz mains hum
  // Alternating between 200 mV and 800 mV across the 500 mV threshold
  analyzer.reset();
  for (int i = 0; i < 6; i++) {
    analyzer.push((i % 2 == 0) ? 200 : 800, 500);
  }
  CHECK_EQ(analyzer.get_sample_count(), 6u);
  CHECK(analyzer.get_peak_to_peak_spread() >= 600u);
  CHECK(analyzer.get_crossings() >= 4u);
  CHECK(analyzer.is_floating(250, 3));
}

// ==============================================================================
// 2. INTEGRATION TESTS FOR DOMAIN COORDINATOR (PowerMonitor)
// ==============================================================================

TEST_CASE(test_power_monitor_nominal_operation) {
  BoardProfile hw{};
  hw.adc_pin = 33;
  hw.divider_ratio = 2.0f;
  hw.min_operating_v = 3.0f;
  hw.max_operating_v = 3.6f;
  hw.power_target = PowerSenseTarget::BUCK_RAIL_3V3;

  PowerMonitor pwr;
  pwr.init(&hw);

  // Pin sees 1650 mV -> with 2.0x divider, rail is 3300 mV (3.30V)
  pwr.process_sample_mv(1650);

  CHECK_EQ(pwr.get_state(), PowerRailState::NOMINAL);
  CHECK_FALSE(pwr.is_fault());
  CHECK_EQ(std::string(pwr.get_fault_reason()), "nominal");
  CHECK_EQ(std::string(pwr.get_health_summary()), "Healthy");
}

TEST_CASE(test_power_monitor_fast_attack_transient_sag_capture) {
  BoardProfile hw{};
  hw.adc_pin = 33;
  hw.divider_ratio = 2.0f;
  hw.min_operating_v = 3.0f;
  hw.max_operating_v = 3.6f;

  PowerMonitor pwr;
  pwr.init(&hw);

  // Cold baseline at 3300 mV
  pwr.process_sample_mv(1650);
  pwr.record_post_rf_voltage(3.30f);
  CHECK_EQ(pwr.get_max_dip_mv(), 0);

  // Inject a single-sample transient sag down to 2800 mV (pin sees 1400 mV)
  pwr.process_sample_mv(1400);
  CHECK_EQ(pwr.get_max_dip_mv(), 500);

  // Rail immediately recovers on next sample
  pwr.process_sample_mv(1650);
  // Fast-attack peak valley must remain latched!
  CHECK_EQ(pwr.get_max_dip_mv(), 500);
}

TEST_CASE(test_power_monitor_floating_adc_detection) {
  BoardProfile hw{};
  hw.adc_pin = 33;
  hw.divider_ratio = 2.0f;
  hw.min_operating_v = 3.0f;
  hw.max_operating_v = 3.6f;

  PowerMonitor pwr;
  pwr.init(&hw);

  // Simulate floating CMOS pin picking up 50Hz AC mains hum:
  // Alternating between ~250 mV and ~750 mV rail (pin: 125 mV and 375 mV)
  pwr.process_sample_mv(125);  // 250 mV
  pwr.process_sample_mv(375);  // 750 mV
  pwr.process_sample_mv(130);  // 260 mV
  pwr.process_sample_mv(370);  // 740 mV
  pwr.process_sample_mv(120);  // 240 mV
  pwr.process_sample_mv(380);  // 760 mV

  // Large spread (> 250mV) + crossings across 500mV boundary must trigger SENSOR_FLOATING
  CHECK_EQ(pwr.get_state(), PowerRailState::SENSOR_FLOATING);
  CHECK(pwr.is_fault());
  CHECK_EQ(std::string(pwr.get_fault_reason()), "sensor_floating");
  CHECK_EQ(std::string(pwr.get_health_summary()), "Floating / Unconnected Sensor");
}

TEST_CASE(test_power_monitor_unpowered_rail_detection) {
  BoardProfile hw{};
  hw.adc_pin = 33;
  hw.divider_ratio = 2.0f;
  hw.min_operating_v = 3.0f;
  hw.max_operating_v = 3.6f;

  PowerMonitor pwr;
  pwr.init(&hw);

  // Steady low voltage: pin sees 50 mV (rail 100 mV) with zero noise
  for (int i = 0; i < 8; i++) {
    pwr.process_sample_mv(50);
  }

  CHECK_EQ(pwr.get_state(), PowerRailState::UNPOWERED);
  CHECK(pwr.is_fault());
  CHECK_EQ(std::string(pwr.get_fault_reason()), "unpowered");
  CHECK_EQ(std::string(pwr.get_health_summary()), "Disconnected / Unpowered");
}

TEST_CASE(test_power_monitor_undervoltage_brownout_detection) {
  BoardProfile hw{};
  hw.adc_pin = 33;
  hw.divider_ratio = 2.0f;
  hw.min_operating_v = 3.0f;
  hw.max_operating_v = 3.6f;
  hw.power_target = PowerSenseTarget::BUCK_RAIL_3V3;

  PowerMonitor pwr;
  pwr.init(&hw);

  // Steady undervoltage: pin sees 1400 mV (rail 2800 mV < 3000 mV)
  for (int i = 0; i < 8; i++) {
    pwr.process_sample_mv(1400);
  }

  CHECK_EQ(pwr.get_state(), PowerRailState::BROWNOUT);
  CHECK(pwr.is_fault());
  CHECK_EQ(std::string(pwr.get_fault_reason()), "undervoltage");
  CHECK_EQ(std::string(pwr.get_health_summary()), "Brownout Risk (3.3V rail below 3.0V)");
}

TEST_CASE(test_power_monitor_overvoltage_detection) {
  BoardProfile hw{};
  hw.adc_pin = 33;
  hw.divider_ratio = 2.0f;
  hw.min_operating_v = 3.0f;
  hw.max_operating_v = 3.6f;
  hw.power_target = PowerSenseTarget::BUCK_RAIL_3V3;

  PowerMonitor pwr;
  pwr.init(&hw);

  // Steady overvoltage: pin sees 1850 mV (rail 3700 mV > 3600 mV)
  for (int i = 0; i < 8; i++) {
    pwr.process_sample_mv(1850);
  }

  CHECK_EQ(pwr.get_state(), PowerRailState::OVERVOLTAGE);
  CHECK(pwr.is_fault());
  CHECK_EQ(std::string(pwr.get_fault_reason()), "overvoltage");
  CHECK_EQ(std::string(pwr.get_health_summary()), "Overvoltage (3.3V rail exceeds 3.6V limit)");
}

TEST_CASE(test_power_monitor_recovery_to_nominal) {
  BoardProfile hw{};
  hw.adc_pin = 33;
  hw.divider_ratio = 2.0f;
  hw.min_operating_v = 3.0f;
  hw.max_operating_v = 3.6f;

  PowerMonitor pwr;
  pwr.init(&hw);

  // 1. Initially floating
  for (int i = 0; i < 6; i++) {
    pwr.process_sample_mv((i % 2 == 0) ? 120 : 380);
  }
  CHECK_EQ(pwr.get_state(), PowerRailState::SENSOR_FLOATING);
  CHECK(pwr.is_fault());

  // 2. Hardware voltage divider connected, rail stabilizes at 3300 mV
  for (int i = 0; i < 16; i++) {
    pwr.process_sample_mv(1650);
  }

  CHECK_EQ(pwr.get_state(), PowerRailState::NOMINAL);
  CHECK_FALSE(pwr.is_fault());
  CHECK_EQ(std::string(pwr.get_fault_reason()), "nominal");
  CHECK_EQ(std::string(pwr.get_health_summary()), "Healthy");
}

TEST_CASE(test_power_monitor_as_event_conversion) {
  BoardProfile hw{};
  hw.adc_pin = 33;
  hw.divider_ratio = 2.0f;
  hw.min_operating_v = 3.0f;
  hw.max_operating_v = 3.6f;

  PowerMonitor pwr;
  pwr.init(&hw);

  pwr.process_sample_mv(1650);  // 3300 mV
  PowerFaultEvent evt = pwr.as_event();
  CHECK_FALSE(evt.in_fault);
  CHECK_EQ(evt.dip_mv, 0);
  CHECK(evt.supply_mv >= 3290 && evt.supply_mv <= 3310);
  CHECK_EQ(std::string(evt.reason), "nominal");

  // Trigger brownout
  for (int i = 0; i < 8; i++) {
    pwr.process_sample_mv(1300);  // 2600 mV
  }
  PowerFaultEvent fault_evt = pwr.as_event();
  CHECK(fault_evt.in_fault);
  CHECK_EQ(std::string(fault_evt.reason), "undervoltage");
}

TEST_CASE(test_power_monitor_windowed_voltage_stats) {
  BoardProfile hw{};
  hw.adc_pin = 33;
  hw.divider_ratio = 2.0f;

  PowerMonitor pwr;
  pwr.init(&hw);

  pwr.process_sample_mv(1600);  // 3.20 V
  pwr.process_sample_mv(1700);  // 3.40 V
  pwr.process_sample_mv(1650);  // 3.30 V

  auto snap = pwr.commit_voltage_window();
  CHECK_EQ(snap.count, 3u);
  CHECK(std::abs(snap.min - 3.20f) < 0.01f);
  CHECK(std::abs(snap.max - 3.40f) < 0.01f);
  CHECK(std::abs(snap.avg - 3.30f) < 0.01f);
  CHECK(std::abs(snap.last - 3.30f) < 0.01f);

  const auto &pub = pwr.get_voltage_stats();
  CHECK_EQ(pub.count, 3u);
  CHECK(std::abs(pub.avg - 3.30f) < 0.01f);
}
