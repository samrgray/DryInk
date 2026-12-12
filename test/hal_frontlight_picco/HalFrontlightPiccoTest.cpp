#include <HalFrontlight.h>
#include <Wire.h>
#include <gtest/gtest.h>

#include <array>
#include <cmath>

namespace {
// {cool PWM, warm PWM, cool current, warm current}
using Setting = std::array<uint8_t, 4>;
Setting setting() { return {Wire.regs[3], Wire.regs[4], Wire.regs[5], Wire.regs[6]}; }

// Rough light model for an LM3630A-style driver in exponential mode: light
// rises with the brightness code and in proportion to full-scale current.
double light(const Setting& s) {
  double total = 0;
  for (int ch = 0; ch < 2; ++ch) {
    if (s[ch] == 0) continue;
    total += (5.0 + 0.75 * s[ch + 2]) * std::pow(0.85, 44.0 - (s[ch] + 1.0) / 5.8);
  }
  return total;
}

void settle() { delay(5); }

class PiccoNightLevels : public ::testing::Test {
 protected:
  void SetUp() override {
    Frontlight.begin(60, 0, true);
    settle();
  }
};
}  // namespace

TEST_F(PiccoNightLevels, OnePercentIsTheHardwareFloor) {
  Frontlight.setBrightness(1);
  EXPECT_EQ(setting(), (Setting{1, 0, 0, 0}));
  EXPECT_TRUE(Wire.visible());
  EXPECT_EQ(Frontlight.brightness(), 1);
}

TEST_F(PiccoNightLevels, TenPercentIsTheSdkMinimumAndHundredIsUnchanged) {
  Frontlight.setBrightness(10);
  EXPECT_EQ(setting(), (Setting{1, 0, 24, 0}));  // stock firmware's dimmest cool step
  Frontlight.setBrightness(100);
  EXPECT_EQ(setting(), (Setting{177, 0, 31, 0}));
}

TEST_F(PiccoNightLevels, NightLevelsRiseSteadilyAtEveryWarmth) {
  for (unsigned warmth = 0; warmth <= 100; warmth += 5) {
    Frontlight.setWarmth(warmth);
    double previous = 0;
    unsigned distinct = 0;
    for (unsigned percent = 1; percent <= 10; ++percent) {
      Frontlight.setBrightness(percent);
      ASSERT_TRUE(Wire.visible()) << "warmth " << warmth << " percent " << percent;
      const double now = light(setting());
      EXPECT_GE(now, previous) << "warmth " << warmth << " percent " << percent;
      if (now > previous) ++distinct;
      previous = now;
      // Strings stay as the SDK chose them: only warm at 100%, only cool at 0%.
      EXPECT_EQ(Wire.regs[3] != 0, warmth < 100);
      EXPECT_EQ(Wire.regs[4] != 0, warmth > 0);
    }
    // Single-string ends have the most register room: every step is distinct.
    EXPECT_GE(distinct, (warmth == 0 || warmth == 100) ? 10u : 6u) << "warmth " << warmth;
  }
}

TEST_F(PiccoNightLevels, NightFloorIsAtLeastTwiceAsDimAsTheOldMinimum) {
  for (unsigned warmth : {0u, 50u, 100u}) {
    Frontlight.setWarmth(warmth);
    Frontlight.setBrightness(10);
    const double oldMinimum = light(setting());
    Frontlight.setBrightness(1);
    EXPECT_LT(light(setting()) * 2, oldMinimum) << "warmth " << warmth;
  }
}

TEST_F(PiccoNightLevels, WarmthChangeAndOffOnKeepTheNightLevel) {
  Frontlight.setBrightness(3);
  const Setting cool = setting();
  Frontlight.setWarmth(100);
  EXPECT_EQ(Wire.regs[3], 0);
  EXPECT_LT(Wire.regs[6], 31);  // not left at the SDK's 1% current
  Frontlight.setWarmth(0);
  EXPECT_EQ(setting(), cool);
  Frontlight.setOn(false);
  EXPECT_FALSE(Wire.visible());
  Frontlight.setOn(true);
  settle();
  Frontlight.setBrightness(3);
  EXPECT_TRUE(Wire.visible());
  EXPECT_EQ(setting(), cool);
}

TEST_F(PiccoNightLevels, RestoresSavedNightLevelAtBoot) {
  Frontlight.setOn(false);
  Frontlight.begin(2, 0, true);
  EXPECT_TRUE(Wire.visible());
  EXPECT_EQ(Frontlight.brightness(), 2);
  EXPECT_LT(Wire.regs[5], 24);
}
