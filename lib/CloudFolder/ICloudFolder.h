#pragma once

#include <OpdsParser.h>
#include <StreamingJsonParser.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// iCloud Drive folders shared as "Anyone with the link", read through the same
// anonymous CloudKit calls that icloud.com makes for a visitor without an Apple
// Account. Three steps, all POST:
//   resolve  share link      -> short-lived token, zone owner, root folder
//   changes  token, zone     -> every item under the share, in no useful order
//   lookup   token, file ID  -> signed download URL, valid for 15 minutes
namespace cloudfolder {

bool isICloudDriveUrl(std::string_view url);

// Place inside a share, carried in the fragment of a browser path.
struct ICloudLocation {
  std::string shareId;
  std::string folderId;  // Empty for the shared folder itself.
  std::string fileId;    // Set for a download link.
  // Last row of the previous page; afterId is empty on the first page.
  bool afterIsFolder = false;
  std::string afterName;
  std::string afterId;
};

// False when the link does not carry a share ID or its fragment is malformed.
bool parseICloudLocation(std::string_view url, ICloudLocation& out);
std::string icloudUrl(const ICloudLocation& location);

struct ICloudShare {
  std::string token;
  std::string owner;
  std::string rootFolderId;  // Empty when the share is a single file.
};

constexpr char ICLOUD_RESOLVE_URL[] =
    "https://ckdatabasews.icloud.com/database/1/com.apple.cloudkit/production/public/records/resolve";
std::string icloudResolveBody(std::string_view shareId);
std::string icloudChangesUrl(const ICloudShare& share);
std::string icloudChangesBody(const ICloudShare& share, std::string_view syncToken);
std::string icloudLookupUrl(const ICloudShare& share);
std::string icloudLookupBody(const ICloudShare& share, std::string_view fileId);
// Completes the "${f}" name placeholder in a signed URL.
std::string icloudDownloadUrl(std::string signedUrl);

// Tracks the key path of each JSON value in a CloudKit reply. Replies carry
// kilobytes of sharing keys per record, so they are scanned, never stored.
// Holds a 2 KB token buffer: allocate on the heap.
class ICloudReply {
 public:
  ICloudReply();
  virtual ~ICloudReply() = default;
  ICloudReply(const ICloudReply&) = delete;
  ICloudReply& operator=(const ICloudReply&) = delete;

  void write(const uint8_t* data, size_t length) { parser_.feed(reinterpret_cast<const char*>(data), length); }
  // A whole, well-formed JSON object was received.
  bool complete() const { return closed_ && !parser_.hasError(); }

 protected:
  enum class Key : uint8_t {
    None,
    AnonymousPublicAccess,
    Deleted,
    DownloadUrl,
    EncryptedBasename,
    Extension,
    Fields,
    FileContent,
    MoreComing,
    OwnerRecordName,
    Parent,
    RecordName,
    Records,
    Results,
    RootRecordName,
    SyncToken,
    Token,
    Value,
    ZoneId,
    Zones,
  };
  static constexpr size_t MAX_PATH = 8;

  virtual void onString(std::string_view value) = 0;
  virtual void onBool(bool) {}
  virtual void onObjectEnd() {}

  template <typename... Keys>
  bool at(const Keys... keys) const {
    const Key wanted[] = {keys...};
    if (depth_ != sizeof...(Keys)) return false;
    for (size_t i = 0; i < sizeof...(Keys); ++i)
      if (path_[i] != wanted[i]) return false;
    return true;
  }

 private:
  void open();
  void close();

  StreamingJsonParser parser_;
  std::array<Key, MAX_PATH> path_{};
  size_t depth_ = 0;
  bool closed_ = false;
};

class ICloudResolveReply final : public ICloudReply {
 public:
  explicit ICloudResolveReply(ICloudShare& share) : share_(share) {}

 private:
  void onString(std::string_view value) override;
  ICloudShare& share_;
};

// Collects one sorted page of one folder out of the whole-share listing:
// folders first, then supported files, in the File Browser's natural order.
// Keeps the `capacity` lowest rows after the cursor, so memory does not depend
// on the size of the share. Feed every changes page through the same collector.
class ICloudFolderPage {
 public:
  ICloudFolderPage(OpdsEntry* entries, size_t capacity, const ICloudLocation& location, std::string folderId)
      : entries_(entries), capacity_(capacity), location_(location), folderId_(std::move(folderId)) {}

  void add(bool isFolder, std::string name, std::string id);

  const std::string& folderId() const { return folderId_; }
  size_t entryCount() const { return count_; }
  bool hasMore() const { return hasMore_; }
  bool onlyUnsupported() const { return sawUnsupported_ && count_ == 0; }
  // Replaces row IDs with browser links. Call once, after the last changes page.
  // Returns the next page's link, or empty.
  std::string finish();

 private:
  OpdsEntry* entries_;
  size_t capacity_;
  const ICloudLocation& location_;
  std::string folderId_;
  size_t count_ = 0;
  bool hasMore_ = false;
  bool sawUnsupported_ = false;
};

class ICloudChangesReply final : public ICloudReply {
 public:
  explicit ICloudChangesReply(ICloudFolderPage& page) : page_(page) {}
  bool moreComing() const { return moreComing_; }
  const std::string& syncToken() const { return syncToken_; }

 private:
  void onString(std::string_view value) override;
  void onBool(bool value) override;
  void onObjectEnd() override;

  ICloudFolderPage& page_;
  bool moreComing_ = false;
  std::string syncToken_;
  std::string recordName_;
  std::string parentName_;
  std::string basename_;
  std::string extension_;
  bool deleted_ = false;
};

class ICloudLookupReply final : public ICloudReply {
 public:
  const std::string& signedUrl() const { return signedUrl_; }

 private:
  void onString(std::string_view value) override;
  std::string signedUrl_;
};

}  // namespace cloudfolder
