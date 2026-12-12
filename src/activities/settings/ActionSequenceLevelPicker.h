#pragma once

#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <memory>

#include "CrossPointSettings.h"
#include "SettingsList.h"
#include "activities/Activity.h"
#include "activities/util/IntervalSelectionActivity.h"

// Brightness and warmth levels for action sequences span 0-100 in 1% or 5%
// steps, which is too many to cycle one press at a time. Settings and the
// reader's Controls menu both open this slider instead.
inline bool isActionSequenceLevelSetting(const SettingInfo& setting) {
  return setting.type == SettingType::VALUE && setting.valuePtr != nullptr && isActionSequenceSetting(setting);
}

// Returns false (after logging) if the picker could not be allocated.
inline bool openActionSequenceLevelPicker(Activity& host, GfxRenderer& renderer, MappedInputManager& mappedInput,
                                          const SettingInfo& setting) {
  constexpr int LARGE_STEP = 10;
  auto picker = makeUniqueNoThrow<IntervalSelectionActivity>(
      renderer, mappedInput, "ActionSequenceLevel", setting.nameId, SETTINGS.*(setting.valuePtr),
      setting.valueRange.min, setting.valueRange.max, setting.valueRange.step, LARGE_STEP, StrId::STR_NONE_OPT,
      /*readerActivity=*/false, /*allowPowerAsConfirm=*/false, /*ignoreInitialConfirmRelease=*/false,
      /*showPercentValue=*/true, StrId::STR_NONE_OPT, /*overrideDisabledReaderTouchscreen=*/false,
      /*showTouchHeaderBackButton=*/true, /*valueFormatter=*/nullptr, /*tapStep=*/setting.valueRange.step);
  if (!picker) {
    LOG_ERR("SET", "OOM opening action sequence level picker");
    return false;
  }
  const auto valuePtr = setting.valuePtr;
  const auto range = setting.valueRange;
  host.startActivityForResult(std::move(picker), [&host, valuePtr, range](const ActivityResult& result) {
    if (!result.isCancelled) {
      const uint32_t value = std::get<IntervalResult>(result.data).value;
      SETTINGS.*valuePtr =
          static_cast<uint8_t>(std::clamp(value, static_cast<uint32_t>(range.min), static_cast<uint32_t>(range.max)));
      SETTINGS.saveToFile();
    }
    host.requestUpdate();
  });
  return true;
}
