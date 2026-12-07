#pragma once

#include <cstdint>

// Piezo drum pad input. GPIO34 is ADC1 channel 6. Silkscreen: D34 (some ESP32
// DevKit boards label it "pin 5").
constexpr uint8_t kPiezoPin = 34;
constexpr uint8_t kPiezoAdcChannel = 6;
