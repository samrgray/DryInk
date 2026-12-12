#include "HalFrontlight.h"

#include <Logging.h>

#if FREEINK_DEVICE_PICCO
#include <Wire.h>

#include <cmath>
#endif

HalFrontlight HalFrontlight::instance;

namespace {
#if FREEINK_DEVICE_PICCO
// Picco's frontlight is an LM3630A-style dual-string driver (one cool string,
// one warm string; register map in the SDK's FrontlightManager). Light is
// roughly "brightness code" x "full-scale current", and the SDK's dimmest
// setting (from the stock firmware's table) still runs the current register
// near the top of its 5-bit range: code 1 at current 24 on the cool string.
// The SDK notes that code 1 at current 0 is still visibly lit, so the
// hardware goes about 4x dimmer than the SDK's 1% (2-6x depending on warmth).
//
// DryInk's 1-9% are night levels that scale the SDK's 1% setting down toward
// that floor, and 10-100% cover the SDK's whole 1-100% range unchanged.
constexpr uint8_t PICCO_NIGHT_TOP = 10;  // DryInk percent that equals the SDK's 1%
constexpr uint8_t PICCO_REG_COOL_PWM = 0x03;
constexpr uint8_t PICCO_REG_WARM_PWM = 0x04;
constexpr uint8_t PICCO_REG_COOL_CURRENT = 0x05;
constexpr uint8_t PICCO_REG_WARM_CURRENT = 0x06;
constexpr uint8_t PICCO_CURRENT_MASK = 0x1f;

bool piccoRead(const uint8_t reg, uint8_t& value) {
  const uint8_t address = BoardConfig::ACTIVE.i2cFrontlight.address;
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(address, static_cast<uint8_t>(1), static_cast<uint8_t>(true)) != 1) return false;
  value = static_cast<uint8_t>(Wire.read());
  return true;
}

bool piccoWrite(const uint8_t reg, const uint8_t value) {
  Wire.beginTransmission(BoardConfig::ACTIVE.i2cFrontlight.address);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

// Map DryInk's 10-100% onto the SDK's 1-100%.
uint8_t piccoSdkPercent(const uint8_t percent) {
  return static_cast<uint8_t>(1u + ((percent - PICCO_NIGHT_TOP) * 99u + 45u) / (100u - PICCO_NIGHT_TOP));
}
#endif
}  // namespace

void HalFrontlight::initializeHardware() {
  if (initialized) return;
  // I2C frontlights report presence only after the SDK probes the driver.
  manager.begin();
  initialized = true;
}

void HalFrontlight::begin(const uint8_t brightness, const uint8_t warmth, const bool on) {
  initializeHardware();
  if (!manager.present()) {
    return;
  }
  lastBrightness = brightness > 100 ? 100 : brightness;
#if FREEINK_DEVICE_PICCO
  piccoNightTopValid = false;
#endif
  manager.setColorTemperature(warmth > 100 ? 100 : warmth);
  lit = on;
  applyBrightness();
  LOG_INF("LIGHT", "Frontlight up: %u%% warm=%u%% %s", lastBrightness, manager.colorTemperature(), lit ? "on" : "off");
}

void HalFrontlight::setBrightness(const uint8_t percent) {
  lastBrightness = percent > 100 ? 100 : percent;
  if (lit) {
    applyBrightness();
  }
}

void HalFrontlight::setWarmth(const uint8_t warmPercent) {
#if FREEINK_DEVICE_PICCO
  // The SDK rewrites every register for the new mix; recapture its 1% for it.
  piccoNightTopValid = false;
#endif
  manager.setColorTemperature(warmPercent > 100 ? 100 : warmPercent);
#if FREEINK_DEVICE_PICCO
  if (lit && hasPiccoNightLevels() && lastBrightness > 0 && lastBrightness < PICCO_NIGHT_TOP) {
    applyPiccoNightLevel(lastBrightness);
  }
#endif
}

void HalFrontlight::setOn(const bool on) {
  if (on == lit) {
    return;
  }
  lit = on;
  applyBrightness();
}

void HalFrontlight::applyBrightness() {
  const uint8_t percent = lit ? lastBrightness : 0;
#if FREEINK_DEVICE_PICCO
  if (hasPiccoNightLevels() && percent > 0) {
    if (percent < PICCO_NIGHT_TOP) {
      applyPiccoNightLevel(percent);
      return;
    }
    piccoNightTopValid = false;
    manager.setBrightness(piccoSdkPercent(percent));
    return;
  }
  piccoNightTopValid = false;
#endif
  manager.setBrightness(percent);
}

#if FREEINK_DEVICE_PICCO
bool HalFrontlight::hasPiccoNightLevels() const {
  return manager.present() && BoardConfig::isPicco() &&
         BoardConfig::ACTIVE.i2cFrontlight.controller == BoardConfig::I2cFrontlightController::PiccoDualLed;
}

void HalFrontlight::applyPiccoNightLevel(const uint8_t level) {
  if (!piccoNightTopValid) {
    // Let the SDK wake and configure the driver, enable the strings the warmth
    // needs, and write its 1%. Its registers become the top of the night range.
    manager.setBrightness(1);
    static constexpr uint8_t regs[4] = {PICCO_REG_COOL_PWM, PICCO_REG_WARM_PWM, PICCO_REG_COOL_CURRENT,
                                        PICCO_REG_WARM_CURRENT};
    for (int i = 0; i < 4; ++i) {
      if (!piccoRead(regs[i], piccoNightTop[i])) {
        LOG_ERR("LIGHT", "Picco night level: register 0x%02x read failed, staying at 1%%", regs[i]);
        return;
      }
    }
    piccoNightTop[2] &= PICCO_CURRENT_MASK;
    piccoNightTop[3] &= PICCO_CURRENT_MASK;
    piccoNightTopValid = true;
  }

  // Level 1 is the floor (code 1, current 0 on each lit string); level 10 is
  // the SDK's 1%. In between, each step multiplies the light by a similar
  // ratio. The driver's brightness codes are already exponential, so codes
  // move linearly; full-scale current (LM3630A: 5 mA + 0.75 mA per step) moves
  // geometrically. Strings with a tiny SDK current have fewer distinct steps.
  const float t = static_cast<float>(level - 1u) / static_cast<float>(PICCO_NIGHT_TOP - 1u);
  const auto scaledPwm = [&](const uint8_t top) -> uint8_t {
    // A string the SDK left off (warmth 0% or 100%) stays off; a lit one keeps code >= 1.
    return top == 0 ? 0 : static_cast<uint8_t>(1.0f + (top - 1.0f) * t + 0.5f);
  };
  const auto scaledCurrent = [&](const uint8_t top) -> uint8_t {
    const float fullScaleMa = 5.0f * powf((5.0f + 0.75f * top) / 5.0f, t);
    return static_cast<uint8_t>((fullScaleMa - 5.0f) / 0.75f + 0.5f);
  };
  const uint8_t coolPwm = scaledPwm(piccoNightTop[0]);
  const uint8_t warmPwm = scaledPwm(piccoNightTop[1]);
  uint8_t coolCurrentReg = 0;
  uint8_t warmCurrentReg = 0;
  bool ok = piccoRead(PICCO_REG_COOL_CURRENT, coolCurrentReg) && piccoRead(PICCO_REG_WARM_CURRENT, warmCurrentReg);
  if (ok) {
    // Keep the upper (non-current) bits as the SDK left them.
    coolCurrentReg = static_cast<uint8_t>((coolCurrentReg & ~PICCO_CURRENT_MASK) | scaledCurrent(piccoNightTop[2]));
    warmCurrentReg = static_cast<uint8_t>((warmCurrentReg & ~PICCO_CURRENT_MASK) | scaledCurrent(piccoNightTop[3]));
    ok = piccoWrite(PICCO_REG_COOL_PWM, coolPwm) && ok;
    ok = piccoWrite(PICCO_REG_WARM_PWM, warmPwm) && ok;
    ok = piccoWrite(PICCO_REG_COOL_CURRENT, coolCurrentReg) && ok;
    ok = piccoWrite(PICCO_REG_WARM_CURRENT, warmCurrentReg) && ok;
  }
  if (!ok) {
    LOG_ERR("LIGHT", "Picco night level %u: register write failed", level);
    piccoNightTopValid = false;
  }
}
#endif
