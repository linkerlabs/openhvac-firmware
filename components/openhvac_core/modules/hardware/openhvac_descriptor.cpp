#include "openhvac_descriptor.h"

#if __has_include("../../build_info.h")
#include "../../build_info.h"
#elif __has_include("build_info.h")
#include "build_info.h"
#elif __has_include("../../linter_defaults.h")
#include "../../linter_defaults.h"
#elif __has_include("linter_defaults.h")
#include "linter_defaults.h"
#endif

#ifndef OPENHVAC_BRAND
#define OPENHVAC_BRAND "generic"
#endif

#ifndef OPENHVAC_FIRMWARE_VERSION
#define OPENHVAC_FIRMWARE_VERSION "dev"
#endif

#ifndef OPENHVAC_GIT_COMMIT
#define OPENHVAC_GIT_COMMIT "unknown"
#endif

#ifndef OPENHVAC_OFFICIAL_BUILD
#define OPENHVAC_OFFICIAL_BUILD 0
#endif

namespace esphome {
namespace openhvac_core {

// Immutable binary inventory descriptor embedded directly in .rodata_custom_desc
#ifdef USE_ESP32
__attribute__((used, section(".rodata_custom_desc")))
#else
__attribute__((used))
#endif
const OpenHvacBinaryDescriptor G_OPENHVAC_DESCRIPTOR = {
    .magic            = OPENHVAC_DESC_MAGIC,
    .struct_version   = 1,
    .hw_family        = 1,
    .flags            = (OPENHVAC_OFFICIAL_BUILD != 0) ? static_cast<uint16_t>(BUILD_FLAG_OFFICIAL)
                                                       : static_cast<uint16_t>(BUILD_FLAG_COMMUNITY),
    .brand            = OPENHVAC_BRAND,
    .firmware_version = OPENHVAC_FIRMWARE_VERSION,
    .git_commit       = OPENHVAC_GIT_COMMIT,
    .build_date       = __DATE__,
    .build_time       = __TIME__,
};

void anchor_openhvac_descriptor() {
#ifdef USE_ESP32
  // Prevent GNU linker --gc-sections from discarding the binary descriptor
  asm volatile("" : : "r"(&G_OPENHVAC_DESCRIPTOR));
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
