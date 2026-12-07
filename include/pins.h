#pragma once

#include <cstdint>

// Piezo drum pad input. GPIO34 is ADC1 channel 6; it is input-only and has no
// internal pull resistor, so the piezo bias/load network must be on the board.
// Silkscreen: D34 (some ESP32 DevKit boards label it "pin 5").
constexpr uint8_t kPiezoPin = 34;
constexpr uint8_t kPiezoAdcChannel = 6;
