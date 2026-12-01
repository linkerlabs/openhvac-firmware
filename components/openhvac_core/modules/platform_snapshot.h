#pragma once

#include <cstdint>
#include "power/power_snapshot.h"
#include "hvac/bus_snapshot.h"
#include "lifecycle/lifecycle_snapshot.h"
#include "lifecycle/firmware_history.h"
#include "hardware/identity_snapshot.h"
#include "utils/system_health.h"
#include "setup/setup_state.h"

namespace esphome {
namespace openhvac_core {

/**
 * Everything telemetry, the boot banner and the verdict evaluators are allowed to see.
 * Built on the stack by the core (the only place that knows every module) when telemetry is
 * requested, a diagnostic client connects, or the 10 s health tick fires. Never stored.
 */
struct PlatformSnapshot {
  PowerSnapshot power{};
  BusSnapshot bus{};
  LifecycleSnapshot lifecycle{};
  IdentitySnapshot identity{};
  SystemHealthSnapshot health{};
  FirmwareHistorySnapshot history{};
  bool verbose_debug{false};  // TelemetryStreamer::is_verbose_debug(); RAM only
  SetupState setup_state{SetupState::VIRGIN};  // SetupStateManager::get_state(); the cached NVS flag (WP-SETUP-1)
};

static_assert(sizeof(PlatformSnapshot) < 512, "PlatformSnapshot must stay a small stack-only value");

}  // namespace openhvac_core
}  // namespace esphome
