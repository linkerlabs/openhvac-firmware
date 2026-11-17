#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace openhvac_test {

struct TestCase {
  std::string name;
  std::string file;
  int line;
  std::function<void()> func;
};

class TestRegistry {
 public:
  static TestRegistry &instance() {
    static TestRegistry reg;
    return reg;
  }

  void add(const std::string &name, const std::string &file, int line, std::function<void()> func) {
    cases_.push_back({name, file, line, func});
  }

  const std::vector<TestCase> &cases() const { return cases_; }

 private:
  std::vector<TestCase> cases_;
};

struct TestStats {
  size_t total_tests{0};
  size_t passed_tests{0};
  size_t failed_tests{0};
  size_t total_asserts{0};
  size_t failed_asserts{0};
  bool current_test_failed{false};
  std::string current_test_name;
};

inline TestStats g_stats;

inline void report_failure(const char *file, int line, const char *expr, const std::string &details = "") {
  g_stats.failed_asserts++;
  g_stats.current_test_failed = true;
  std::fprintf(stderr, "  \033[1;31m[FAIL]\033[0m %s:%d: Assertion failed: (%s)\n", file, line, expr);
  if (!details.empty()) {
    std::fprintf(stderr, "         \033[33mInfo: %s\033[0m\n", details.c_str());
  }
}

template <typename T>
inline typename std::enable_if<std::is_enum<T>::value, std::string>::type
to_string_repr(const T &val) {
  return std::to_string(static_cast<typename std::underlying_type<T>::type>(val));
}

template <typename T>
inline typename std::enable_if<!std::is_enum<T>::value, std::string>::type
to_string_repr(const T &val) {
  std::ostringstream oss;
  oss << val;
  return oss.str();
}

inline std::string to_string_repr(uint8_t val) {
  return std::to_string(static_cast<unsigned int>(val));
}

inline std::string to_string_repr(int8_t val) {
  return std::to_string(static_cast<int>(val));
}

inline std::string to_string_repr(bool val) {
  return val ? "true" : "false";
}

template <typename T1, typename T2>
inline void check_eq_impl(const char *file, int line, const char *e1, const char *e2, const T1 &v1, const T2 &v2) {
  g_stats.total_asserts++;
  if (!(v1 == v2)) {
    std::string details = std::string(e1) + " == " + to_string_repr(v1) + ", " +
                          std::string(e2) + " == " + to_string_repr(v2);
    report_failure(file, line, (std::string(e1) + " == " + std::string(e2)).c_str(), details);
  }
}

template <typename T1, typename T2>
inline void check_ne_impl(const char *file, int line, const char *e1, const char *e2, const T1 &v1, const T2 &v2) {
  g_stats.total_asserts++;
  if (v1 == v2) {
    std::string details = std::string(e1) + " != " + to_string_repr(v1);
    report_failure(file, line, (std::string(e1) + " != " + std::string(e2)).c_str(), details);
  }
}

inline void check_bool_impl(const char *file, int line, const char *expr, bool cond) {
  g_stats.total_asserts++;
  if (!cond) {
    report_failure(file, line, expr);
  }
}

inline int run_all_tests() {
  const auto &cases = TestRegistry::instance().cases();
  g_stats.total_tests = cases.size();

  std::printf("\n\033[1;36m=================================================================\033[0m\n");
  std::printf("\033[1;36m LinkerLabs OpenHVAC — Embedded C++ Host SIL Unit Test Suite\033[0m\n");
  std::printf("\033[1;36m=================================================================\033[0m\n\n");

  auto start_time = std::chrono::high_resolution_clock::now();

  for (const auto &tc : cases) {
    g_stats.current_test_name = tc.name;
    g_stats.current_test_failed = false;

    std::printf("\033[1m[ RUN      ]\033[0m %s\n", tc.name.c_str());

    try {
      tc.func();
    } catch (const std::exception &ex) {
      g_stats.failed_asserts++;
      g_stats.current_test_failed = true;
      std::fprintf(stderr, "  \033[1;31m[EXCEPTION]\033[0m %s\n", ex.what());
    } catch (...) {
      g_stats.failed_asserts++;
      g_stats.current_test_failed = true;
      std::fprintf(stderr, "  \033[1;31m[UNKNOWN EXCEPTION]\033[0m\n");
    }

    if (g_stats.current_test_failed) {
      g_stats.failed_tests++;
      std::printf("\033[1;31m[  FAILED  ]\033[0m %s\n", tc.name.c_str());
    } else {
      g_stats.passed_tests++;
      std::printf("\033[1;32m[       OK ]\033[0m %s\n", tc.name.c_str());
    }
  }

  auto end_time = std::chrono::high_resolution_clock::now();
  auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time).count();

  std::printf("\n\033[1;36m-----------------------------------------------------------------\033[0m\n");
  std::printf(" Total Tests:   %zu\n", g_stats.total_tests);
  std::printf(" Passed Tests:  \033[1;32m%zu\033[0m\n", g_stats.passed_tests);
  if (g_stats.failed_tests > 0) {
    std::printf(" Failed Tests:  \033[1;31m%zu\033[0m\n", g_stats.failed_tests);
    std::printf(" Failed Asserts:\033[1;31m%zu\033[0m / %zu\n", g_stats.failed_asserts, g_stats.total_asserts);
  } else {
    std::printf(" Failed Tests:  0\n");
    std::printf(" Total Asserts: %zu (100%% passed)\n", g_stats.total_asserts);
  }
  std::printf(" Elapsed Time:  %lld ms\n", static_cast<long long>(elapsed_ms));
  std::printf("\033[1;36m-----------------------------------------------------------------\033[0m\n\n");

  return (g_stats.failed_tests == 0) ? 0 : 1;
}

#define TEST_CASE(name) \
  static void test_func_##name(); \
  namespace { \
  struct TestReg_##name { \
    TestReg_##name() { \
      ::openhvac_test::TestRegistry::instance().add(#name, __FILE__, __LINE__, test_func_##name); \
    } \
  } reg_##name; \
  } \
  static void test_func_##name()

#define CHECK(expr) ::openhvac_test::check_bool_impl(__FILE__, __LINE__, #expr, (expr))
#define CHECK_FALSE(expr) ::openhvac_test::check_bool_impl(__FILE__, __LINE__, "!(" #expr ")", !(expr))
#define CHECK_EQ(a, b) ::openhvac_test::check_eq_impl(__FILE__, __LINE__, #a, #b, (a), (b))
#define CHECK_NE(a, b) ::openhvac_test::check_ne_impl(__FILE__, __LINE__, #a, #b, (a), (b))

}  // namespace openhvac_test
