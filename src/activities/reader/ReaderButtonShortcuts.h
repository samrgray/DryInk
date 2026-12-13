#pragma once

#include <cstdint>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "ReaderUtils.h"
#include "util/QuickLockTrigger.h"

// A reader owns one tracker for each logical side/front navigation button. Page turns fire
// on press when no long action is assigned; other short actions wait for release.
// Long actions fire once when the hold threshold is reached.
// When a double-click action is assigned, a short press waits up to
// DOUBLE_CLICK_MS after release for a second press. The second press edge runs
// the double-click action; otherwise the short action runs once the window ends.
// Buttons without a double-click action keep their immediate response.
// Tracking only starts on a press edge, so a button already held while a
// reader activity opens cannot turn into an accidental shortcut.
class ReaderButtonShortcuts {
 public:
  struct Result {
    bool consumed = false;
    bool triggered = false;
    bool longPress = false;
    bool up = false;
    bool front = false;
    uint8_t action = CrossPointSettings::IGNORE;
  };

  static QuickLockTrigger quickLockTrigger(const Result& result) {
    if (result.front) return result.up ? QuickLockTrigger::FrontLeftLong : QuickLockTrigger::FrontRightLong;
    if (result.up) return result.longPress ? QuickLockTrigger::SideUpLong : QuickLockTrigger::SideUpShort;
    return result.longPress ? QuickLockTrigger::SideDownLong : QuickLockTrigger::SideDownShort;
  }

  static bool shouldConsume(const Result& result, const MappedInputManager& input) {
    // Chord Page Turn arrives as an injected front-button release while a side
    // button may still be held. Let that release reach the reader page handler.
    return result.consumed && !input.hasInjectedRelease(MappedInputManager::Button::Right) &&
           !input.hasInjectedRelease(MappedInputManager::Button::Left);
  }

  // Gap allowed between releasing the first click and pressing the second.
  static constexpr unsigned long DOUBLE_CLICK_MS = 300;

  Result update(MappedInputManager& input, const unsigned long now) {
    Result upResult = updateOne(input, MappedInputManager::Button::Up, true, up_, now, SETTINGS.sideButtonUpShort,
                                SETTINGS.sideButtonUpLong, SETTINGS.sideButtonUpDouble);
    Result downResult =
        updateOne(input, MappedInputManager::Button::Down, false, down_, now, SETTINGS.sideButtonDownShort,
                  SETTINGS.sideButtonDownLong, SETTINGS.sideButtonDownDouble);
    Result leftResult =
        updateOne(input, MappedInputManager::Button::Left, true, left_, now, CrossPointSettings::PREVIOUS_PAGE,
                  SETTINGS.frontButtonLeftLong, CrossPointSettings::IGNORE);
    Result rightResult =
        updateOne(input, MappedInputManager::Button::Right, false, right_, now, CrossPointSettings::PAGE_TURN,
                  SETTINGS.frontButtonRightLong, CrossPointSettings::IGNORE);
    leftResult.front = rightResult.front = true;
    if (leftResult.triggered) return leftResult;
    if (rightResult.triggered) return rightResult;
    if (upResult.triggered) return upResult;
    if (downResult.triggered) return downResult;
    // Only one result leaves per frame, so expired single clicks wait for a
    // frame with no other trigger instead of being dropped.
    if (flushExpiredClick(up_, now, true, SETTINGS.sideButtonUpShort, upResult)) return upResult;
    if (flushExpiredClick(down_, now, false, SETTINGS.sideButtonDownShort, downResult)) return downResult;
    upResult.consumed = upResult.consumed || downResult.consumed || leftResult.consumed || rightResult.consumed;
    return upResult;
  }

 private:
  struct ButtonState {
    unsigned long pressedAt = 0;
    bool tracking = false;
    bool actionFired = false;
    // A released short press waiting to see whether a second click follows.
    bool awaitingSecondClick = false;
    unsigned long firstReleasedAt = 0;
  };
  ButtonState up_;
  ButtonState down_;
  ButtonState left_;
  ButtonState right_;

  static bool flushExpiredClick(ButtonState& state, const unsigned long now, const bool up, const uint8_t shortAction,
                                Result& result) {
    if (!state.awaitingSecondClick || now - state.firstReleasedAt <= DOUBLE_CLICK_MS) return false;
    state.awaitingSecondClick = false;
    if (shortAction == CrossPointSettings::IGNORE) return false;
    result = Result{};
    result.up = up;
    result.triggered = true;
    result.action = shortAction;
    return true;
  }

  static Result updateOne(MappedInputManager& input, const MappedInputManager::Button button, const bool up,
                          ButtonState& state, const unsigned long now, const uint8_t shortAction,
                          const uint8_t longAction, const uint8_t doubleAction) {
    Result result;
    result.up = up;
    const bool pressEdge = input.wasPressed(button);
    bool secondClick = false;
    bool flushedFirstClick = false;
    if (pressEdge) {
      if (state.awaitingSecondClick) {
        state.awaitingSecondClick = false;
        secondClick = now - state.firstReleasedAt <= DOUBLE_CLICK_MS;
        // Too slow for a double click: the earlier click still counts as a single.
        flushedFirstClick = !secondClick && shortAction != CrossPointSettings::IGNORE;
      }
      state.pressedAt = now;
      state.tracking = true;
      state.actionFired = false;
    }
    if (!state.tracking) return result;

    result.consumed = true;
    const bool pressed = input.isPressed(button);
    const bool released = input.wasReleased(button);
    const bool hasDoubleClick = doubleAction != CrossPointSettings::IGNORE;
    const bool immediatePageTurn =
        longAction == CrossPointSettings::IGNORE && !hasDoubleClick &&
        (shortAction == CrossPointSettings::PAGE_TURN || shortAction == CrossPointSettings::PREVIOUS_PAGE);
    if (secondClick && hasDoubleClick) {
      state.actionFired = true;
      result.triggered = true;
      result.action = doubleAction;
    } else if (flushedFirstClick) {
      // This press starts fresh tracking; its own release is handled later.
      result.triggered = true;
      result.action = shortAction;
    } else if (pressEdge && immediatePageTurn) {
      state.actionFired = true;
      result.triggered = true;
      result.action = shortAction;
      // A page turn can open the end-of-book menu before release. Suppress at
      // the input layer so earlier menu handlers cannot reuse this press.
      if (button == MappedInputManager::Button::Left || button == MappedInputManager::Button::Right)
        input.suppressNextFrontRelease(button);
      else
        input.suppressNextSideRelease(button);
    } else if (!state.actionFired && longAction != CrossPointSettings::IGNORE &&
               now - state.pressedAt >= ReaderUtils::SKIP_HOLD_MS && (pressed || released)) {
      state.actionFired = true;
      result.triggered = true;
      result.longPress = true;
      result.action = longAction;
    } else if (released) {
      if (!state.actionFired && hasDoubleClick) {
        state.awaitingSecondClick = true;
        state.firstReleasedAt = now;
      } else if (!state.actionFired) {
        result.triggered = true;
        result.action = shortAction;
      }
    }
    if (!pressed) state.tracking = false;
    return result;
  }
};
