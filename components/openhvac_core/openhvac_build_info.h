#pragma once

// Single entry point for toolchain-generated build identity macros.
// Real builds: build_info.h (generated from yaml/board/<board>.yaml). IDE/linter-only fallback: linter_defaults.h.
#if __has_include("build_info.h")
#include "build_info.h"
#else
#include "linter_defaults.h"
#endif
