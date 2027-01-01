#pragma once

#include <ICloudFolder.h>

#include <string>

#include "HttpDownloader.h"

// Lists one iCloud Drive shared folder at a time and signs file downloads.
// Owned by the browser activity; holds only the share's short-lived access token.
class ICloudFolderClient {
 public:
  enum class Result { Ok, Unreachable, ServerError, NotShared, NotAFolder, OutOfMemory };

  // Fills entries with one page. nextPage receives its link, or is emptied.
  Result list(const cloudfolder::ICloudLocation& location, OpdsEntry* entries, size_t capacity, size_t& count,
              bool& onlyUnsupported, std::string& nextPage);
  // Exchanges a file row for a download URL that is valid for 15 minutes.
  Result signDownload(const cloudfolder::ICloudLocation& location, std::string& url);
  void reset() { share = {}; }

 private:
  Result ensureShare(const cloudfolder::ICloudLocation& location, HttpDownloader::Session& session);
  Result post(const std::string& url, const std::string& body, cloudfolder::ICloudReply& reply,
              HttpDownloader::Session& session);
  Result listOnce(cloudfolder::ICloudFolderPage& page, HttpDownloader::Session& session);

  cloudfolder::ICloudShare share;
};
