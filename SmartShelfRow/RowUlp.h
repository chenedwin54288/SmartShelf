#pragma once

#include <stdint.h>

// Call with the HX711 powered, on channel A / gain 128. On success the ULP
// owns D0/D1 until stopRowUlp(). The caller configures buttons and sleeps.
bool armRowUlp(int32_t rawBaseline, uint32_t thresholdCounts, uint32_t stabilityCounts);

// Call before scale.begin() on every boot, including button wakes.
void stopRowUlp();

// Valid after a ULP wake, until the next arm. A fault is not a shelf event.
bool rowUlpSensorFault();
// Signed HX711 value which completed the stable run. Only valid on a weight wake.
int32_t rowUlpTriggerRaw();
