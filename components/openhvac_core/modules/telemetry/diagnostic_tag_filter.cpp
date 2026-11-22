#include "diagnostic_tag_filter.h"
#include <cstring>
#include <algorithm>

namespace esphome {
namespace openhvac_core {

// Known noisy ESPHome / FreeRTOS background infrastructure prefixes to suppress in wildcard mode
static const char *const SYSTEM_NOISE_PREFIXES[] = {
    "wifi",
    "api",
    "mdns",
    "ota",
    "esp-idf",
    "network",
    "preferences",
    "scheduler",
    "component",
    "sensor",
    "binary_sensor",
    "switch",
    "button",
    "text_sensor",
};

std::string DiagnosticTagFilter::sanitize_tag_(const std::string &raw) {
  if (raw.empty()) {
    return "";
  }

  // Trim whitespace, quotes, and brackets: ' ', '\t', '\r', '\n', '\'', '"', '[', ']'
  const char *trim_chars = " \t\r\n'\"[]";
  size_t first = raw.find_first_not_of(trim_chars);
  if (first == std::string::npos) {
    return "";
  }
  size_t last = raw.find_last_not_of(trim_chars);
  return raw.substr(first, (last - first + 1));
}

void DiagnosticTagFilter::clear() {
  this->tags_.clear();
  this->wildcard_ = false;
}

void DiagnosticTagFilter::add_tag(const std::string &tag) {
  std::string clean = sanitize_tag_(tag);
  if (clean.empty()) {
    return;
  }

  if (clean == "*") {
    this->wildcard_ = true;
    return;
  }

  // Deduplicate case-insensitively
  for (const auto &existing : this->tags_) {
    if (strcasecmp(existing.c_str(), clean.c_str()) == 0) {
      return;
    }
  }

  this->tags_.push_back(clean);
}

void DiagnosticTagFilter::set_tags(const std::string &tags_csv) {
  this->clear();

  if (tags_csv.empty()) {
    return;
  }

  // Fast zero-copy pointer scanner (no <sstream> or locale runtime overhead)
  size_t start = 0;
  const size_t len = tags_csv.length();

  while (start < len) {
    size_t end = tags_csv.find(',', start);
    if (end == std::string::npos) {
      end = len;
    }

    if (end > start) {
      std::string segment = tags_csv.substr(start, end - start);
      this->add_tag(segment);
    }

    start = end + 1;
  }
}

bool DiagnosticTagFilter::match_rule_(const char *tag, const std::string &rule) {
  if (tag == nullptr || rule.empty()) {
    return false;
  }

  // 1. Explicit wildcard suffix rule: e.g. "CN105*" matches anything starting with "CN105"
  if (rule.back() == '*') {
    size_t prefix_len = rule.length() - 1;
    return (prefix_len == 0) || (strncasecmp(tag, rule.c_str(), prefix_len) == 0);
  }

  // 2. Exact match (case-insensitive)
  if (strcasecmp(tag, rule.c_str()) == 0) {
    return true;
  }

  // 3. Subsystem delimiter match: e.g. rule "CN105" matches "CN105_CONN", "CN105.packet", "CN105:fsm"
  // Prevents false positives like "STATUS" matching "STATUS_LED" or "STATISTICS"
  const size_t rule_len = rule.length();
  if (strncasecmp(tag, rule.c_str(), rule_len) == 0) {
    char delimiter = tag[rule_len];
    if (delimiter == '_' || delimiter == '.' || delimiter == '-' || delimiter == ':' || delimiter == '/') {
      return true;
    }
  }

  return false;
}

bool DiagnosticTagFilter::matches(const char *tag) const {
  if (tag == nullptr) {
    return false;
  }

  // 1. Explicitly permit authorized OpenHVAC platform telemetry & diagnostic tags
  if (strncasecmp(tag, "openhvac.health", 15) == 0 ||
      strncasecmp(tag, "openhvac.banner", 15) == 0 ||
      strncasecmp(tag, "openhvac.bus", 12) == 0 ||
      strncasecmp(tag, "openhvac.events", 15) == 0 ||
      strncasecmp(tag, "openhvac.power", 14) == 0 ||
      strncasecmp(tag, "openhvac.diag_server", 20) == 0) {
    return true;
  }

  // 2. Hard anti-recursion safety guard: suppress generic internal openhvac logs
  if (strncasecmp(tag, "openhvac", 8) == 0) {
    return false;
  }

  // 2. Wildcard mode: pass through anything that is not noisy background infrastructure
  if (this->wildcard_) {
    for (const char *sys : SYSTEM_NOISE_PREFIXES) {
      if (strncasecmp(tag, sys, strlen(sys)) == 0) {
        return false;
      }
    }
    return true;
  }

  // 3. Always include standard ESPHome climate component
  if (strcasecmp(tag, "climate") == 0 || strncasecmp(tag, "climate.", 8) == 0) {
    return true;
  }

  // 4. Match against configured rules
  for (const auto &rule : this->tags_) {
    if (match_rule_(tag, rule)) {
      return true;
    }
  }

  return false;
}

}  // namespace openhvac_core
}  // namespace esphome
