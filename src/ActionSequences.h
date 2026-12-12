#pragma once

#include <cstdint>

// Button-triggered action sequences: a shortcut runs up to four light and
// Dark Mode steps in order, then saves and redraws once. Brightness steps are
// also exposed as standalone shortcut actions.
namespace ActionSequences {
constexpr uint8_t SEQUENCE_COUNT = 2;
constexpr uint8_t STEPS_PER_SEQUENCE = 4;

// Run saved sequence 0 or 1. Returns true when the shortcut was consumed,
// including an empty sequence, so the press never falls through to another
// handler.
bool run(uint8_t sequenceIndex);

// Nudge the frontlight one notch and turn it on. Notches are 1% below 10% (the
// Picco night range) and 5% above it. Saves the new level.
bool adjustBrightness(bool increase);

// The brightness one notch from `current`; exposed for host tests.
uint8_t nextBrightness(uint8_t current, bool increase);
}  // namespace ActionSequences
