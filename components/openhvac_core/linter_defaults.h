// ==============================================================================
// OpenHVAC Static Analysis & Linter Defaults (IDE / Language Server ONLY)
// ==============================================================================
// WARNING: This file exists strictly for IDE language servers (clangd / ccls)
// and static analysis tools when the project has not yet been built.
//
// In real builds, the toolchain dynamically generates "build_info.h" directly
// from the authoritative hardware profile in yaml/board/<board>.yaml.
//
// The dummy values below (all 0) must NEVER be used in production firmware.
// ==============================================================================
#pragma once

#ifndef OPENHVAC_GIT_COMMIT
#define OPENHVAC_GIT_COMMIT "dev"
#endif
#ifndef OPENHVAC_GIT_BRANCH
#define OPENHVAC_GIT_BRANCH "main"
#endif
#ifndef OPENHVAC_IS_DIRTY
#define OPENHVAC_IS_DIRTY 0
#endif
#ifndef OPENHVAC_BOARD_NAME
#define OPENHVAC_BOARD_NAME "openhvac"
#endif
#ifndef OPENHVAC_BOARD_REV
#define OPENHVAC_BOARD_REV "1.0"
#endif
#ifndef OPENHVAC_BRAND
#define OPENHVAC_BRAND "generic"
#endif
#ifndef OPENHVAC_FIRMWARE_VERSION
#define OPENHVAC_FIRMWARE_VERSION "0.0.0"
#endif

// Explicit dummy pin placeholders (dummy 0 for IDE symbol indexing only)
#ifndef OPENHVAC_PIN_HVAC_TX
#define OPENHVAC_PIN_HVAC_TX 0
#endif
#ifndef OPENHVAC_PIN_HVAC_RX
#define OPENHVAC_PIN_HVAC_RX 0
#endif
#ifndef OPENHVAC_PIN_STATUS_LED
#define OPENHVAC_PIN_STATUS_LED 0
#endif
#ifndef OPENHVAC_PIN_BUCK_ADC
#define OPENHVAC_PIN_BUCK_ADC 0
#endif
#ifndef OPENHVAC_PIN_DIAG_TX
#define OPENHVAC_PIN_DIAG_TX 0
#endif
#ifndef OPENHVAC_PIN_DIAG_RX
#define OPENHVAC_PIN_DIAG_RX 0
#endif

#ifndef OPENHVAC_HVAC_INTEGRATION
#define OPENHVAC_HVAC_INTEGRATION "generic"
#endif
#ifndef OPENHVAC_HVAC_LIB_VERSION
#define OPENHVAC_HVAC_LIB_VERSION ""
#endif
