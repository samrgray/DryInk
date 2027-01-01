#include "ICloudFolder.h"

#include <NaturalSort.h>
#include <Utf8.h>

#include <algorithm>
#include <cstring>
#include <utility>

#include "CloudFolder.h"

namespace cloudfolder {
namespace {
constexpr size_t MAX_ID_BYTES = 128;
constexpr size_t MAX_NAME_BYTES = 255;
constexpr char FOLDER_PREFIX[] = "directory/";
constexpr char FILE_PREFIX[] = "documentStructure/";
constexpr char DATABASE_URL[] = "https://ckdatabasews.icloud.com/database/1/com.apple.clouddocs/production/shared/";

bool isUnreserved(const char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
}

// IDs are placed in JSON bodies and links unescaped, so accept only plain ones.
bool isId(const std::string_view id) {
  return !id.empty() && id.size() <= MAX_ID_BYTES && std::all_of(id.begin(), id.end(), isUnreserved);
}

int hexDigit(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

void appendPercentEncoded(std::string& out, const std::string_view text) {
  constexpr char HEX_DIGITS[] = "0123456789ABCDEF";
  for (const char c : text) {
    if (isUnreserved(c)) {
      out += c;
    } else {
      const auto byte = static_cast<uint8_t>(c);
      out += '%';
      out += HEX_DIGITS[byte >> 4];
      out += HEX_DIGITS[byte & 0x0F];
    }
  }
}

bool percentDecode(const std::string_view text, std::string& out) {
  out.clear();
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '%') {
      out += text[i];
      continue;
    }
    if (i + 2 >= text.size() || hexDigit(text[i + 1]) < 0 || hexDigit(text[i + 2]) < 0) return false;
    out += static_cast<char>((hexDigit(text[i + 1]) << 4) | hexDigit(text[i + 2]));
    i += 2;
  }
  return true;
}

// Names arrive as base64 UTF-8 under a field called "encryptedBasename".
bool decodeBase64(const std::string_view text, std::string& out) {
  out.clear();
  out.reserve(text.size() * 3 / 4);
  uint32_t bits = 0;
  int count = 0;
  for (const char c : text) {
    int value = 0;
    if (c >= 'A' && c <= 'Z') {
      value = c - 'A';
    } else if (c >= 'a' && c <= 'z') {
      value = c - 'a' + 26;
    } else if (c >= '0' && c <= '9') {
      value = c - '0' + 52;
    } else if (c == '+') {
      value = 62;
    } else if (c == '/') {
      value = 63;
    } else if (c == '=') {
      break;
    } else {
      return false;
    }
    bits = (bits << 6) | static_cast<uint32_t>(value);
    count += 6;
    if (count >= 8) {
      count -= 8;
      out += static_cast<char>((bits >> count) & 0xFF);
    }
  }
  return true;
}

// Strict total order, so a page boundary never repeats or drops a row.
int compareRows(const bool aFolder, const std::string& aName, const std::string& aId, const bool bFolder,
                const std::string& bName, const std::string& bId) {
  if (aFolder != bFolder) return aFolder ? -1 : 1;
  const int natural = FsHelpers::naturalCompare(aName.c_str(), bName.c_str());
  if (natural != 0) return natural;
  const int exact = aName.compare(bName);
  return exact != 0 ? exact : aId.compare(bId);
}

std::string databaseUrl(const char* operation, const ICloudShare& share) {
  std::string url = DATABASE_URL;
  url += operation;
  url += "?publicAccessAuthToken=";
  appendPercentEncoded(url, share.token);
  return url;
}

std::string zoneId(const ICloudShare& share) {
  return R"("zoneID":{"zoneName":"com.apple.CloudDocs","ownerRecordName":")" + share.owner + "\"}";
}

// Tokens are base64; refuse anything that could break out of a JSON string.
bool isPlainToken(const std::string_view token) {
  return !token.empty() && token.size() <= 1024 && std::all_of(token.begin(), token.end(), [](const char c) {
    return isUnreserved(c) || c == '+' || c == '/' || c == '=';
  });
}
}  // namespace

bool isICloudDriveUrl(std::string_view url) {
  const size_t scheme = url.find("://");
  if (scheme != std::string_view::npos) url.remove_prefix(scheme + 3);
  for (const std::string_view prefix : {"www.icloud.com/iclouddrive/", "icloud.com/iclouddrive/"})
    if (url.substr(0, prefix.size()) == prefix) return true;
  return false;
}

bool parseICloudLocation(const std::string_view url, ICloudLocation& out) {
  out = {};
  if (!isICloudDriveUrl(url)) return false;
  constexpr std::string_view MARKER = "/iclouddrive/";
  const auto rest = url.substr(url.find(MARKER) + MARKER.size());
  const auto id = rest.substr(0, rest.find_first_of("/?#"));
  if (!isId(id)) return false;
  out.shareId = id;

  // A copied link ends in "#Folder_Name"; only our own fragments hold fields.
  size_t pos = rest.find('#');
  while (pos != std::string_view::npos) {
    const size_t start = pos + 1;
    pos = rest.find('&', start);
    const auto field = rest.substr(start, pos == std::string_view::npos ? pos : pos - start);
    const size_t equals = field.find('=');
    if (equals == std::string_view::npos) continue;
    const auto key = field.substr(0, equals);
    const auto value = field.substr(equals + 1);
    std::string* target = nullptr;
    if (key == "folder") target = &out.folderId;
    if (key == "file") target = &out.fileId;
    if (key == "afterid") target = &out.afterId;
    if (target) {
      if (!isId(value)) return false;
      target->assign(value);
    } else if (key == "afterfolder" || key == "afterfile") {
      out.afterIsFolder = key == "afterfolder";
      if (!percentDecode(value, out.afterName)) return false;
    }
  }
  return true;
}

std::string icloudUrl(const ICloudLocation& location) {
  std::string url = "https://www.icloud.com/iclouddrive/" + location.shareId;
  char separator = '#';
  const auto add = [&](const char* key) -> std::string& {
    url += std::exchange(separator, '&');
    url += key;
    return url += '=';
  };
  if (!location.folderId.empty()) add("folder") += location.folderId;
  if (!location.fileId.empty()) add("file") += location.fileId;
  if (!location.afterId.empty()) {
    appendPercentEncoded(add(location.afterIsFolder ? "afterfolder" : "afterfile"), location.afterName);
    add("afterid") += location.afterId;
  }
  return url;
}

std::string icloudResolveBody(const std::string_view shareId) {
  return R"({"shortGUIDs":[{"value":")" + std::string(shareId) + "\"}]}";
}

std::string icloudChangesUrl(const ICloudShare& share) { return databaseUrl("changes/zone", share); }

std::string icloudChangesBody(const ICloudShare& share, const std::string_view syncToken) {
  std::string body = "{\"zones\":[{" + zoneId(share) +
                     R"(,"resultsLimit":100,"desiredRecordTypes":["structure"],)"
                     R"("desiredKeys":["encryptedBasename","extension","parent"])";
  if (!syncToken.empty()) body.append(R"(,"syncToken":")").append(syncToken).append("\"");
  return body + "}]}";
}

std::string icloudLookupUrl(const ICloudShare& share) { return databaseUrl("records/lookup", share); }

std::string icloudLookupBody(const ICloudShare& share, const std::string_view fileId) {
  return R"({"records":[{"recordName":"documentContent/)" + std::string(fileId) + "\"}]," + zoneId(share) +
         R"(,"desiredKeys":["fileContent"]})";
}

std::string icloudDownloadUrl(std::string signedUrl) {
  constexpr std::string_view PLACEHOLDER = "${f}";
  const size_t at = signedUrl.find(PLACEHOLDER);
  if (at != std::string::npos) signedUrl.replace(at, PLACEHOLDER.size(), "file");
  return signedUrl;
}

ICloudReply::ICloudReply()
    : parser_(JsonCallbacks{
          this,
          [](void* ctx, const char* key, const size_t length) {
            struct Named {
              std::string_view name;
              Key key;
            };
            static constexpr Named NAMED[] = {{"anonymousPublicAccess", Key::AnonymousPublicAccess},
                                              {"deleted", Key::Deleted},
                                              {"downloadURL", Key::DownloadUrl},
                                              {"encryptedBasename", Key::EncryptedBasename},
                                              {"extension", Key::Extension},
                                              {"fields", Key::Fields},
                                              {"fileContent", Key::FileContent},
                                              {"moreComing", Key::MoreComing},
                                              {"ownerRecordName", Key::OwnerRecordName},
                                              {"parent", Key::Parent},
                                              {"recordName", Key::RecordName},
                                              {"records", Key::Records},
                                              {"results", Key::Results},
                                              {"rootRecordName", Key::RootRecordName},
                                              {"syncToken", Key::SyncToken},
                                              {"token", Key::Token},
                                              {"value", Key::Value},
                                              {"zoneID", Key::ZoneId},
                                              {"zones", Key::Zones}};
            auto& self = *static_cast<ICloudReply*>(ctx);
            if (self.depth_ == 0 || self.depth_ > MAX_PATH) return;
            const std::string_view name(key, length);
            const auto* const match = std::find_if(std::begin(NAMED), std::end(NAMED),
                                                   [&](const Named& named) { return named.name == name; });
            self.path_[self.depth_ - 1] = match == std::end(NAMED) ? Key::None : match->key;
          },
          [](void* ctx, const char* value, const size_t length) {
            static_cast<ICloudReply*>(ctx)->onString({value, length});
          },
          [](void*, const char*, size_t) {},
          [](void* ctx, const bool value) { static_cast<ICloudReply*>(ctx)->onBool(value); },
          [](void*) {},
          [](void* ctx) { static_cast<ICloudReply*>(ctx)->open(); },
          [](void* ctx) {
            auto& self = *static_cast<ICloudReply*>(ctx);
            self.close();
            self.onObjectEnd();
          },
          [](void* ctx) { static_cast<ICloudReply*>(ctx)->open(); },
          [](void* ctx) { static_cast<ICloudReply*>(ctx)->close(); },
      }) {}

// Arrays take a path slot too, always Key::None.
void ICloudReply::open() {
  if (depth_ < MAX_PATH) path_[depth_] = Key::None;
  ++depth_;
}

void ICloudReply::close() {
  if (depth_ > 0) --depth_;
  if (depth_ == 0) closed_ = true;
}

void ICloudResolveReply::onString(const std::string_view value) {
  if (at(Key::Results, Key::None, Key::RootRecordName)) {
    constexpr std::string_view PREFIX = FOLDER_PREFIX;
    if (value.substr(0, PREFIX.size()) == PREFIX && isId(value.substr(PREFIX.size())))
      share_.rootFolderId = value.substr(PREFIX.size());
  } else if (at(Key::Results, Key::None, Key::ZoneId, Key::OwnerRecordName)) {
    if (isId(value)) share_.owner = value;
  } else if (at(Key::Results, Key::None, Key::AnonymousPublicAccess, Key::Token)) {
    if (isPlainToken(value)) share_.token = value;
  }
}

void ICloudFolderPage::add(const bool isFolder, std::string name, std::string id) {
  if (!isFolder && !isSupportedFile(name)) {
    sawUnsupported_ = true;
    return;
  }
  if (!location_.afterId.empty() &&
      compareRows(isFolder, name, id, location_.afterIsFolder, location_.afterName, location_.afterId) <= 0)
    return;
  if (!entries_ || capacity_ == 0) return;

  size_t slot = count_;
  while (slot > 0) {
    const OpdsEntry& other = entries_[slot - 1];
    if (compareRows(isFolder, name, id, other.type == OpdsEntryType::NAVIGATION, other.title, other.id) >= 0) break;
    --slot;
  }
  if (count_ == capacity_) {
    hasMore_ = true;
    if (slot == capacity_) return;
  } else {
    ++count_;
  }
  for (size_t i = count_ - 1; i > slot; --i) entries_[i] = std::move(entries_[i - 1]);
  OpdsEntry& entry = entries_[slot];
  entry = OpdsEntry{};
  entry.type = isFolder ? OpdsEntryType::NAVIGATION : OpdsEntryType::BOOK;
  entry.title = std::move(name);
  entry.id = std::move(id);
}

std::string ICloudFolderPage::finish() {
  std::string next;
  if (hasMore_ && count_ > 0) {
    const OpdsEntry& last = entries_[count_ - 1];
    ICloudLocation link;
    link.shareId = location_.shareId;
    link.folderId = location_.folderId;
    link.afterIsFolder = last.type == OpdsEntryType::NAVIGATION;
    link.afterName = last.title;
    link.afterId = last.id;
    next = icloudUrl(link);
  }
  for (size_t i = 0; i < count_; ++i) {
    OpdsEntry& entry = entries_[i];
    ICloudLocation link;
    link.shareId = location_.shareId;
    (entry.type == OpdsEntryType::NAVIGATION ? link.folderId : link.fileId) = std::move(entry.id);
    entry.id.clear();
    entry.href = icloudUrl(link);
  }
  return next;
}

void ICloudChangesReply::onString(const std::string_view value) {
  if (at(Key::Zones, Key::None, Key::SyncToken)) {
    if (isPlainToken(value)) syncToken_ = value;
  } else if (at(Key::Zones, Key::None, Key::Records, Key::None, Key::RecordName)) {
    recordName_ = value;
  } else if (at(Key::Zones, Key::None, Key::Records, Key::None, Key::Fields, Key::Parent, Key::Value,
                Key::RecordName)) {
    parentName_ = value;
  } else if (at(Key::Zones, Key::None, Key::Records, Key::None, Key::Fields, Key::EncryptedBasename, Key::Value)) {
    basename_ = value;
  } else if (at(Key::Zones, Key::None, Key::Records, Key::None, Key::Fields, Key::Extension, Key::Value)) {
    extension_ = value;
  }
}

void ICloudChangesReply::onBool(const bool value) {
  if (at(Key::Zones, Key::None, Key::MoreComing)) moreComing_ = value;
  if (at(Key::Zones, Key::None, Key::Records, Key::None, Key::Deleted)) deleted_ = value;
}

void ICloudChangesReply::onObjectEnd() {
  if (!at(Key::Zones, Key::None, Key::Records, Key::None)) return;
  const std::string record = std::exchange(recordName_, {});
  const std::string parent = std::exchange(parentName_, {});
  const std::string encoded = std::exchange(basename_, {});
  const std::string extension = std::exchange(extension_, {});
  if (std::exchange(deleted_, false)) return;
  constexpr size_t FOLDER_PREFIX_BYTES = sizeof(FOLDER_PREFIX) - 1;
  if (parent.compare(0, FOLDER_PREFIX_BYTES, FOLDER_PREFIX) != 0 ||
      parent.compare(FOLDER_PREFIX_BYTES, std::string::npos, page_.folderId()) != 0)
    return;
  const bool isFolder = record.compare(0, FOLDER_PREFIX_BYTES, FOLDER_PREFIX) == 0;
  if (!isFolder && record.compare(0, sizeof(FILE_PREFIX) - 1, FILE_PREFIX) != 0) return;
  std::string id = record.substr(isFolder ? FOLDER_PREFIX_BYTES : sizeof(FILE_PREFIX) - 1);
  std::string name;
  if (!isId(id) || !decodeBase64(encoded, name)) return;
  if (!isFolder && !extension.empty()) name.append(".").append(extension);
  if (name.empty() || name.size() > MAX_NAME_BYTES || name.find('\0') != std::string::npos) return;
  // macOS can store decomposed accents, which the UI fonts cannot draw.
  page_.add(isFolder, utf8ComposeNfc(name), std::move(id));
}

void ICloudLookupReply::onString(const std::string_view value) {
  if (at(Key::Records, Key::None, Key::Fields, Key::FileContent, Key::Value, Key::DownloadUrl) &&
      value.substr(0, 8) == "https://")
    signedUrl_ = value;
}

}  // namespace cloudfolder
