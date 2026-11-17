#pragma once

namespace esphome {

class Component {
 public:
  virtual ~Component() = default;
  virtual void setup() {}
  virtual void loop() {}
  virtual float get_setup_priority() const { return 0.0f; }
};

namespace setup_priority {
static constexpr float HARDWARE = 800.0f;
}  // namespace setup_priority

}  // namespace esphome
