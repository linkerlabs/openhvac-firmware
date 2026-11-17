#pragma once

#include "framework/test_framework.h"
#include <map>
#include <string>

// Lightweight mock JSON object representing ArduinoJson JsonObject
class MockJsonObject {
 public:
  struct ValueProxy {
    MockJsonObject &parent;
    std::string key;

    template <typename T>
    void operator=(const T &val) {
      parent.store_[key] = openhvac_test::to_string_repr(val);
    }

    void operator=(const char *val) {
      parent.store_[key] = (val != nullptr) ? val : "";
    }

    void operator=(const std::string &val) {
      parent.store_[key] = val;
    }
  };

  ValueProxy operator[](const char *key) {
    return ValueProxy{*this, key ? key : ""};
  }

  std::string get(const std::string &key) const {
    auto it = store_.find(key);
    return (it != store_.end()) ? it->second : "";
  }

  bool has(const std::string &key) const {
    return store_.find(key) != store_.end();
  }

  size_t size() const { return store_.size(); }
  void clear() { store_.clear(); }

 private:
  std::map<std::string, std::string> store_;
};
