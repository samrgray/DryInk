#include "ActionSequences.h"

#include <DryInkHalFrontlight.h>
#include <Logging.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"

namespace ActionSequences {
namespace {

// The lowest DryInk brightness that maps to the SDK's 1%. Below it, Picco
// renders night levels one percent apart, so notches there are 1%.
constexpr uint8_t FINE_STEP_CEILING = 10;
constexpr uint8_t COARSE_STEP = 5;
constexpr uint8_t MIN_LIT_BRIGHTNESS = 1;
constexpr uint8_t MAX_BRIGHTNESS = 100;

struct Sequence {
  uint8_t steps[STEPS_PER_SEQUENCE];
  uint8_t brightness;
  uint8_t warmth;
};

Sequence sequenceFor(const uint8_t index) {
  const auto& s = SETTINGS;
  if (index == 0) {
    return {{s.actionSequence1Step1, s.actionSequence1Step2, s.actionSequence1Step3, s.actionSequence1Step4},
            s.actionSequence1Brightness,
            s.actionSequence1Warmth};
  }
  return {{s.actionSequence2Step1, s.actionSequence2Step2, s.actionSequence2Step3, s.actionSequence2Step4},
          s.actionSequence2Brightness,
          s.actionSequence2Warmth};
}

// Mirror the hardware state into the persisted light settings.
void syncLightSettings() {
  SETTINGS.frontlightBrightness = Frontlight.brightness();
  if (Frontlight.hasColorTemperature()) SETTINGS.frontlightWarmth = Frontlight.warmth();
  SETTINGS.frontlightOn = Frontlight.isOn() ? 1 : 0;
}

// The render task reads Dark Mode at the start of each frame. Hold its lock so
// a frame never mixes polarities, unless this task already holds it.
void setDarkMode(const uint8_t inverted) {
  if (RenderLock::heldByCurrentTask()) {
    SETTINGS.screenInverted = inverted;
    return;
  }
  RenderLock lock;
  SETTINGS.screenInverted = inverted;
}

// Apply a brightness notch to the hardware only. Returns false if nothing changed.
bool stepBrightness(const bool increase) {
  if (!Frontlight.isOn()) {
    // Brighter than off means on at the last level; dimmer than off stays off.
    if (!increase) return false;
    Frontlight.setOn(true);
    return true;
  }
  const uint8_t current = Frontlight.brightness();
  const uint8_t next = nextBrightness(current, increase);
  if (next == current) return false;
  Frontlight.setBrightness(next);
  return true;
}

}  // namespace

uint8_t nextBrightness(const uint8_t current, const bool increase) {
  if (increase) {
    if (current < FINE_STEP_CEILING) return static_cast<uint8_t>(current + 1);
    return static_cast<uint8_t>(std::min<int>(MAX_BRIGHTNESS, (current / COARSE_STEP + 1) * COARSE_STEP));
  }
  if (current <= FINE_STEP_CEILING) return static_cast<uint8_t>(std::max<int>(MIN_LIT_BRIGHTNESS, current - 1));
  return static_cast<uint8_t>(((current - 1) / COARSE_STEP) * COARSE_STEP);
}

bool adjustBrightness(const bool increase) {
  if (!Frontlight.present()) return false;
  if (!stepBrightness(increase)) return true;
  syncLightSettings();
  activityManager.persistGlobalSettings();
  LOG_INF("LIGHT", "Brightness %s to %u by shortcut", increase ? "raised" : "lowered", Frontlight.brightness());
  return true;
}

bool run(const uint8_t sequenceIndex) {
  if (sequenceIndex >= SEQUENCE_COUNT) {
    LOG_ERR("SEQ", "Unknown action sequence %u", sequenceIndex);
    return false;
  }
  const Sequence sequence = sequenceFor(sequenceIndex);
  const bool hasLight = Frontlight.present();
  // Resolve Dark Mode first and write it once, so a sequence that toggles it
  // twice still costs one locked write and at most one redraw.
  uint8_t inverted = SETTINGS.screenInverted ? 1 : 0;
  bool lightChanged = false;
  uint8_t stepsRun = 0;

  for (const uint8_t step : sequence.steps) {
    switch (step) {
      case CrossPointSettings::SEQ_STEP_NONE:
        continue;
      case CrossPointSettings::SEQ_STEP_DARK_MODE_ON:
        inverted = 1;
        break;
      case CrossPointSettings::SEQ_STEP_DARK_MODE_OFF:
        inverted = 0;
        break;
      case CrossPointSettings::SEQ_STEP_TOGGLE_DARK_MODE:
        inverted = inverted ? 0 : 1;
        break;
      case CrossPointSettings::SEQ_STEP_FRONTLIGHT_ON:
      case CrossPointSettings::SEQ_STEP_FRONTLIGHT_OFF:
      case CrossPointSettings::SEQ_STEP_TOGGLE_FRONTLIGHT: {
        if (!hasLight) break;
        const bool on = step == CrossPointSettings::SEQ_STEP_FRONTLIGHT_ON ||
                        (step == CrossPointSettings::SEQ_STEP_TOGGLE_FRONTLIGHT && !Frontlight.isOn());
        Frontlight.setOn(on);
        lightChanged = true;
        break;
      }
      case CrossPointSettings::SEQ_STEP_SET_BRIGHTNESS:
        if (!hasLight) break;
        // Choosing a level is an obvious "I want light" intent, as in the panel.
        Frontlight.setBrightness(std::clamp<uint8_t>(sequence.brightness, MIN_LIT_BRIGHTNESS, MAX_BRIGHTNESS));
        Frontlight.setOn(true);
        lightChanged = true;
        break;
      case CrossPointSettings::SEQ_STEP_INCREASE_BRIGHTNESS:
      case CrossPointSettings::SEQ_STEP_DECREASE_BRIGHTNESS:
        if (!hasLight) break;
        lightChanged |= stepBrightness(step == CrossPointSettings::SEQ_STEP_INCREASE_BRIGHTNESS);
        break;
      case CrossPointSettings::SEQ_STEP_SET_WARMTH:
        if (!hasLight || !Frontlight.hasColorTemperature()) break;
        Frontlight.setWarmth(std::min<uint8_t>(sequence.warmth, MAX_BRIGHTNESS));
        lightChanged = true;
        break;
      default:
        LOG_ERR("SEQ", "Skipping unknown step %u in sequence %u", step, sequenceIndex + 1);
        continue;
    }
    ++stepsRun;
  }

  if (stepsRun == 0) {
    LOG_INF("SEQ", "Sequence %u has no steps", sequenceIndex + 1);
    return true;
  }

  const bool darkChanged = inverted != (SETTINGS.screenInverted ? 1 : 0);
  if (darkChanged) setDarkMode(inverted);
  if (lightChanged) syncLightSettings();
  if (darkChanged || lightChanged) activityManager.persistGlobalSettings();
  if (darkChanged) activityManager.requestUpdate();
  LOG_INF("SEQ", "Ran sequence %u: %u steps", sequenceIndex + 1, stepsRun);
  return true;
}

}  // namespace ActionSequences
