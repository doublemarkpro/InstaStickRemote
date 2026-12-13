#pragma once

#include "mini_hid_probe.h"

namespace pairing {
void configure(const char* savedSuffix, mini_hid::PairingOptions& options);
const char* label();
bool cycle();
}  // namespace pairing
