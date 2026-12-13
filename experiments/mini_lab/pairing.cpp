#include "pairing.h"

#include <Arduino.h>
#include <cstring>

namespace pairing {
namespace {
enum class Trial { Scan, Primary, Late, Baseline };
Trial current = Trial::Scan;
}  // namespace

const char* label() {
    switch (current) {
        case Trial::Scan:    return "M21 SCAN";
        case Trial::Primary: return "M21 ADV";
        case Trial::Late:    return "M21 LATE";
        default:             return "HID ONLY";
    }
}

void configure(const char* savedSuffix, mini_hid::PairingOptions& options) {
    options = {};
    // camera_wake::loadSavedSuffix has already checked the target's alphabet.
    if (!savedSuffix || std::strlen(savedSuffix) != 6) current = Trial::Baseline;
    if (current == Trial::Baseline) {
        Serial.println("[PAIR] HID ONLY, no manufacturer data");
        return;
    }
    mini_hid::configureM21(savedSuffix, options);
    options.manufacturerInPrimary = current == Trial::Primary;
    options.centralFirst = current == Trial::Late;
    Serial.printf("[PAIR] %s candidate company=004C type=21 len=%u target=saved\n",
                  label(), unsigned(options.manufacturerData.size()));
}

bool cycle() {
    const auto previous = current;
    switch (previous) {
        case Trial::Scan:    current = Trial::Primary; break;
        case Trial::Primary: current = Trial::Late; break;
        case Trial::Late:    current = Trial::Baseline; break;
        case Trial::Baseline: current = Trial::Scan; break;
    }
    if (mini_hid::advertise(true)) return true;
    current = previous;
    return false;
}
}  // namespace pairing
