#pragma once
// lwIP sockets behind DiagNet.

#include "diag_transport.h"

namespace esphome {
namespace openhvac_core {

DiagNet &lwip_diag_net();

}  // namespace openhvac_core
}  // namespace esphome
