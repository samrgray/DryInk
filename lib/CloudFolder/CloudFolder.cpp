#include "CloudFolder.h"

#include <FsHelpers.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "ICloudFolder.h"

namespace cloudfolder {
namespace {
constexpr size_t MAX_TAG_BYTES = 512;
constexpr size_t MAX_TITLE_BYTES = 512;  // Before entity decoding; a FAT name holds 255.
constexpr size_t MIN_ID_BYTES = 10;
constexpr size_t MAX_ID_BYTES = 128;

char lower(const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

bool equalsIgnoreCase(const std::string_view a, const std::string_view b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](const char x, const char y) { return lower(x) == lower(y); });
}

bool isIdChar(const char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

// Leading run of ID characters, or empty when it cannot be a Drive ID.
std::string_view idAt(const std::string_view text) {
  size_t length = 0;
  while (length < text.size() && isIdChar(text[length])) ++length;
  return length < MIN_ID_BYTES || length > MAX_ID_BYTES ? std::string_view{} : text.substr(0, length);
}

std::string_view hostOf(std::string_view url) {
  const size_t scheme = url.find("://");
  if (scheme != std::string_view::npos) url.remove_prefix(scheme + 3);
  return url.substr(0, url.find_first_of("/?#:"));
}

// Value of a query parameter, still percent-encoded.
std::string_view queryValue(const std::string_view url, const std::string_view key) {
  size_t pos = url.find('?');
  const size_t end = std::min(url.find('#'), url.size());
  while (pos != std::string_view::npos && pos < end) {
    const size_t start = pos + 1;
    pos = url.find('&', start);
    const auto pair = url.substr(start, std::min(pos, end) - start);
    if (pair.size() > key.size() && pair[key.size()] == '=' && pair.substr(0, key.size()) == key)
      return pair.substr(key.size() + 1);
  }
  return {};
}

std::string_view idAfter(const std::string_view url, const std::string_view marker) {
  const size_t at = url.find(marker);
  return at == std::string_view::npos ? std::string_view{} : idAt(url.substr(at + marker.size()));
}

std::string_view folderId(const std::string_view url) {
  auto id = idAfter(url, "/folders/");
  if (id.empty() &&
      (url.find("/open?") != std::string_view::npos || url.find("/folderview?") != std::string_view::npos ||
       url.find("/embeddedfolderview?") != std::string_view::npos))
    id = idAt(queryValue(url, "id"));
  return id;
}

// Folders and files shared before September 2021 can also need this key.
void appendResourceKey(std::string& out, const std::string_view sourceUrl) {
  const auto key = queryValue(sourceUrl, "resourcekey");
  if (key.empty() || key.size() > MAX_ID_BYTES || !std::all_of(key.begin(), key.end(), isIdChar)) return;
  out.append("&resourcekey=").append(key);
}

void appendUtf8(std::string& out, const uint32_t cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return;
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

// Decodes the entities an HTML escaper emits; anything else stays literal.
std::string decodeEntities(const std::string_view text) {
  struct Named {
    std::string_view name;
    char value;
  };
  static constexpr Named NAMED[] = {{"amp", '&'},  {"lt", '<'},    {"gt", '>'},
                                    {"quot", '"'}, {"apos", '\''}, {"nbsp", ' '}};
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    const size_t semicolon = text[i] == '&' ? text.find(';', i) : std::string_view::npos;
    if (semicolon == std::string_view::npos || semicolon - i > 10) {
      out += text[i];
      continue;
    }
    const auto entity = text.substr(i + 1, semicolon - i - 1);
    if (entity.size() > 1 && entity[0] == '#') {
      const bool hex = lower(entity[1]) == 'x';
      const std::string digits(entity.substr(hex ? 2 : 1));
      char* end = nullptr;
      const auto cp = strtoul(digits.c_str(), &end, hex ? 16 : 10);
      if (!digits.empty() && *end == '\0') {
        appendUtf8(out, static_cast<uint32_t>(cp));
        i = semicolon;
        continue;
      }
    }
    const auto* const match =
        std::find_if(std::begin(NAMED), std::end(NAMED), [&](const Named& named) { return named.name == entity; });
    if (match == std::end(NAMED)) {
      out += text[i];
      continue;
    }
    out += match->value;
    i = semicolon;
  }
  return out;
}

std::string collapseWhitespace(const std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (const char c : text) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      if (!out.empty() && out.back() != ' ') out += ' ';
    } else {
      out += c;
    }
  }
  if (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::string_view tagName(const std::string_view tag) { return tag.substr(0, tag.find_first_of(" \t\r\n/", 1)); }

std::string attribute(const std::string_view tag, const std::string_view name) {
  size_t i = tagName(tag).size();
  while (i < tag.size()) {
    while (i < tag.size() && (strchr(" \t\r\n/", tag[i]) != nullptr)) ++i;
    const size_t keyStart = i;
    while (i < tag.size() && strchr(" \t\r\n/=", tag[i]) == nullptr) ++i;
    const auto key = tag.substr(keyStart, i - keyStart);
    if (i >= tag.size() || tag[i] != '=') {
      if (key.empty()) ++i;
      continue;
    }
    ++i;
    std::string_view value;
    if (i < tag.size() && (tag[i] == '"' || tag[i] == '\'')) {
      const size_t close = tag.find(tag[i], i + 1);
      if (close == std::string_view::npos) return {};
      value = tag.substr(i + 1, close - i - 1);
      i = close + 1;
    } else {
      const size_t start = i;
      while (i < tag.size() && strchr(" \t\r\n", tag[i]) == nullptr) ++i;
      value = tag.substr(start, i - start);
    }
    if (equalsIgnoreCase(key, name)) return decodeEntities(value);
  }
  return {};
}
}  // namespace

bool isGoogleDriveUrl(const std::string_view url) { return equalsIgnoreCase(hostOf(url), "drive.google.com"); }

bool isCloudFolderUrl(const std::string_view url) { return isGoogleDriveUrl(url) || isICloudDriveUrl(url); }

std::string driveListingUrl(const std::string_view folderLink) {
  if (!isGoogleDriveUrl(folderLink)) return {};
  const auto id = folderId(folderLink);
  if (id.empty()) return {};
  std::string url = "https://drive.google.com/embeddedfolderview?id=";
  url.append(id);
  appendResourceKey(url, folderLink);
  return url;
}

size_t takePageOffset(std::string& url) {
  const size_t at = url.find(PAGE_FRAGMENT);
  if (at == std::string::npos) return 0;
  const auto offset = strtoul(url.c_str() + at + strlen(PAGE_FRAGMENT), nullptr, 10);
  url.resize(at);
  return offset;
}

std::string withPageOffset(const std::string& url, const size_t offset) {
  return offset == 0 ? url : url + PAGE_FRAGMENT + std::to_string(offset);
}

bool isSupportedFile(const std::string_view name) {
  return FsHelpers::hasEpubExtension(name) || FsHelpers::hasXtcExtension(name) || FsHelpers::hasTxtExtension(name) ||
         FsHelpers::hasMarkdownExtension(name) || FsHelpers::hasBmpExtension(name) || FsHelpers::hasPngExtension(name);
}

void DriveListingParser::write(const uint8_t* data, const size_t length) {
  for (size_t i = 0; i < length; ++i) {
    const char c = static_cast<char>(data[i]);
    switch (state_) {
      case State::Text:
        if (c == '<') {
          state_ = State::Tag;
          quote_ = 0;
          tag_.clear();
        } else if (!href_.empty() && title_.size() < MAX_TITLE_BYTES) {
          title_ += c;
        }
        break;
      case State::Tag:
        if (quote_ == 0 && c == '>') {
          state_ = State::Text;
          onTag();
          break;
        }
        if (quote_ != 0) {
          if (c == quote_) quote_ = 0;
        } else if ((c == '"' || c == '\'') && !tag_.empty() && tag_.back() == '=') {
          quote_ = c;
        }
        if (tag_.size() < MAX_TAG_BYTES) tag_ += c;
        break;
      case State::RawText:
        // Script and style bodies may contain '<'. Keep only the last few bytes
        // and resume at the closing tag.
        if (c == '<') tag_.clear();
        if (tag_.size() < 8) tag_ += lower(c);
        if (tag_ == "</script" || tag_ == "</style") {
          state_ = State::Tag;
          quote_ = 0;
        }
        break;
    }
  }
}

void DriveListingParser::onTag() {
  const auto name = tagName(tag_);
  if (equalsIgnoreCase(name, "script") || equalsIgnoreCase(name, "style")) {
    state_ = State::RawText;
    tag_.clear();
    return;
  }
  if (equalsIgnoreCase(name, "/a")) {
    commitLink();
    return;
  }
  // Separate the text of neighbouring elements inside a link.
  if (!equalsIgnoreCase(name, "a")) {
    if (!href_.empty() && title_.size() < MAX_TITLE_BYTES) title_ += ' ';
    return;
  }

  href_.clear();
  title_.clear();
  const std::string link = attribute(tag_, "href");
  if (!isGoogleDriveUrl(link)) return;  // Docs, Sheets, and Slides live on docs.google.com.
  if (!folderId(link).empty()) {
    href_ = driveListingUrl(link);
    isFolder_ = true;
    return;
  }
  const auto id = idAfter(link, "/file/d/");
  if (id.empty()) return;
  // confirm=t skips the "can't scan for viruses" page shown for large files.
  href_ = "https://drive.usercontent.google.com/download?id=";
  href_.append(id).append("&export=download&confirm=t");
  appendResourceKey(href_, link);
  isFolder_ = false;
}

void DriveListingParser::commitLink() {
  if (href_.empty()) return;
  std::string title = collapseWhitespace(decodeEntities(title_));
  std::string href = std::move(href_);
  href_.clear();
  title_.clear();
  if (title.empty()) return;
  if (!isFolder_ && !isSupportedFile(title)) {
    sawUnsupported_ = true;
    return;
  }
  if (supportedSeen_++ < skip_) return;
  if (!entries_ || count_ >= capacity_) {
    hasMore_ = true;
    return;
  }
  OpdsEntry& entry = entries_[count_++];
  entry = OpdsEntry{};
  entry.type = isFolder_ ? OpdsEntryType::NAVIGATION : OpdsEntryType::BOOK;
  entry.title = std::move(title);
  entry.href = std::move(href);
}

}  // namespace cloudfolder
