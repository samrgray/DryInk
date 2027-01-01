#pragma once

#include <OpdsParser.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// Publicly shared cloud folders, browsed through the same bounded entry list as
// OPDS catalogs. Only folders shared as "Anyone with the link" are readable:
// no account, token, or password is ever involved.
namespace cloudfolder {

// Fragment appended to a listing URL to open a later page of the same folder.
// Listings have no server-side paging, so a page is the same document with the
// first N supported rows skipped. Fragments are never sent to the server.
constexpr char PAGE_FRAGMENT[] = "#from=";

bool isGoogleDriveUrl(std::string_view url);
// Any supported provider. See ICloudFolder.h for iCloud Drive.
bool isCloudFolderUrl(std::string_view url);

// Folder link as copied from Drive's Share dialog -> listing document URL.
// Empty when the link does not name a folder (for example, a single file).
std::string driveListingUrl(std::string_view folderLink);

// Splits "<listing>#from=N"; returns N, or 0 when absent or malformed.
size_t takePageOffset(std::string& url);
std::string withPageOffset(const std::string& url, size_t offset);

// True for files the reader can open or show. Others are left out of listings.
bool isSupportedFile(std::string_view name);

// Streaming scanner for Drive's listing document. A listing repeats about a
// kilobyte of markup per row, so it is never buffered: memory is one tag plus
// one title, regardless of folder size.
class DriveListingParser {
 public:
  DriveListingParser(OpdsEntry* entries, size_t capacity, size_t skip)
      : entries_(entries), capacity_(capacity), skip_(skip) {}

  // Always consumes the whole chunk; malformed markup is skipped.
  void write(const uint8_t* data, size_t length);

  size_t entryCount() const { return count_; }
  // More supported rows follow the ones stored.
  bool hasMore() const { return hasMore_; }
  // The folder holds rows, but none the reader can open.
  bool onlyUnsupported() const { return sawUnsupported_ && supportedSeen_ == 0; }

 private:
  enum class State : uint8_t { Text, Tag, RawText };

  void onTag();
  void commitLink();

  OpdsEntry* entries_;
  size_t capacity_;
  size_t skip_;
  size_t count_ = 0;
  size_t supportedSeen_ = 0;
  bool hasMore_ = false;
  bool sawUnsupported_ = false;

  State state_ = State::Text;
  char quote_ = 0;
  std::string tag_;    // Current tag without angle brackets, bounded.
  std::string href_;   // Non-empty while inside a link that names an item.
  std::string title_;  // Visible text of that link, bounded.
  bool isFolder_ = false;
};

}  // namespace cloudfolder
