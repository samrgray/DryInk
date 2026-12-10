#include <AppVersion.h>

// Only this translation unit receives the changing version and Git defines.
#ifndef DRYINK_VERSION
#define DRYINK_VERSION "dev"
#endif

#ifndef DRYINK_GIT_SHA
#define DRYINK_GIT_SHA "unknown"
#endif

#ifndef DRYINK_GIT_DIRTY
#define DRYINK_GIT_DIRTY "unknown"
#endif

#ifndef DRYINK_SUPPORT_VERSION
#define DRYINK_SUPPORT_VERSION "unknown"
#endif
#ifndef DRYINK_SDK_SHA
#define DRYINK_SDK_SHA "unknown"
#endif

namespace AppVersion {
const char* version() { return DRYINK_VERSION; }
const char* versionLabel() { return "DryInk " DRYINK_VERSION; }
const char* userAgent() { return "DryInk-ESP32-" DRYINK_VERSION; }
const char* supportVersion() { return DRYINK_SUPPORT_VERSION; }
const char* sdkSha() { return DRYINK_SDK_SHA; }
const char* gitSha() { return DRYINK_GIT_SHA; }
const char* gitDirtyFlag() { return DRYINK_GIT_DIRTY; }
}  // namespace AppVersion
