#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace esphome {
namespace openhvac_core {

/**
 * Robust, zero-overhead diagnostic tag filter.
 *
 * Provides:
 *  - Whitespace & quote sanitization from YAML/CSV substitutions.
 *  - Fast deduplication and case-insensitive matching.
 *  - Explicit wildcard support ("*") and prefix wildcards ("CN105*").
 *  - Subsystem delimiter awareness (e.g. "CN105" matches "CN105_CONN" without false matching "STATUS_LED").
 *  - Hard anti-recursion defense against "openhvac.*" feedback loops.
 */
class DiagnosticTagFilter {
 public:
  DiagnosticTagFilter() = default;

  // Configure tag filter from comma-separated string (e.g. from YAML substitutions)
  void set_tags(const std::string &tags_csv);

  // Add individual tag with automatic sanitization and deduplication
  void add_tag(const std::string &tag);

  // Reset and clear all rules
  void clear();

  // Test if an incoming log tag matches the configured rules
  bool matches(const char *tag) const;

  // Introspection helpers
  bool is_wildcard() const { return this->wildcard_; }
  size_t size() const { return this->tags_.size(); }
  const std::vector<std::string> &get_tags() const { return this->tags_; }

 private:
  std::vector<std::string> tags_;
  bool wildcard_{false};

  static std::string sanitize_tag_(const std::string &raw);
  static bool match_rule_(const char *tag, const std::string &rule);
};

}  // namespace openhvac_core
}  // namespace esphome
