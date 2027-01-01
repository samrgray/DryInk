#include "ICloudFolderClient.h"

#include <Logging.h>
#include <Memory.h>

#include "HttpRequestDiagnostics.h"

namespace {
// The server cannot list a single folder, so every item in the share is
// scanned. 100 items per reply; stop a runaway share after 5000.
constexpr int MAX_CHANGES_PAGES = 50;
}  // namespace

ICloudFolderClient::Result ICloudFolderClient::post(const std::string& url, const std::string& body,
                                                    cloudfolder::ICloudReply& reply, HttpDownloader::Session& session) {
  HttpDownloader::DownloadOptions options;
  options.transport = HttpDownloader::Transport::WOLFSSL;
  options.session = &session;
  options.postBody = body;
  options.maxRedirects = 0;
  HttpRequestDiagnostics diagnostics;
  const auto result = HttpDownloader::streamUrl(
      url,
      [&reply](const uint8_t* data, const size_t length) {
        reply.write(data, length);
        return true;
      },
      nullptr, "", "", std::move(options), &diagnostics);
  if (result == HttpDownloader::OK && reply.complete()) return Result::Ok;
  LOG_ERR("CLOUD", "iCloud request failed: error=%d status=%d", static_cast<int>(result), diagnostics.status);
  if (result == HttpDownloader::OK || diagnostics.status >= 500) return Result::ServerError;
  return diagnostics.status <= 0 ? Result::Unreachable : Result::NotShared;
}

ICloudFolderClient::Result ICloudFolderClient::ensureShare(const cloudfolder::ICloudLocation& location,
                                                           HttpDownloader::Session& session) {
  if (!share.token.empty()) return Result::Ok;
  reset();
  // Each reply parser holds a 2 KB token buffer, too large for the task stack.
  auto reply = makeUniqueNoThrow<cloudfolder::ICloudResolveReply>(share);
  if (!reply) {
    LOG_ERR("CLOUD", "Cannot allocate share parser");
    return Result::OutOfMemory;
  }
  const auto result =
      post(cloudfolder::ICLOUD_RESOLVE_URL, cloudfolder::icloudResolveBody(location.shareId), *reply, session);
  if (result != Result::Ok) {
    reset();
    return result;
  }
  // Shares limited to invited people resolve without an anonymous token.
  if (share.token.empty() || share.owner.empty()) {
    reset();
    return Result::NotShared;
  }
  return Result::Ok;
}

// Each reply parser adds rows to `page`; cppcheck cannot see through makeUniqueNoThrow.
// cppcheck-suppress constParameterReference
ICloudFolderClient::Result ICloudFolderClient::listOnce(cloudfolder::ICloudFolderPage& page,
                                                        HttpDownloader::Session& session) {
  std::string syncToken;
  for (int i = 0; i < MAX_CHANGES_PAGES; ++i) {
    auto reply = makeUniqueNoThrow<cloudfolder::ICloudChangesReply>(page);
    if (!reply) {
      LOG_ERR("CLOUD", "Cannot allocate folder parser");
      return Result::OutOfMemory;
    }
    const auto result =
        post(cloudfolder::icloudChangesUrl(share), cloudfolder::icloudChangesBody(share, syncToken), *reply, session);
    if (result != Result::Ok) return result;
    if (!reply->moreComing()) return Result::Ok;
    if (reply->syncToken().empty() || reply->syncToken() == syncToken) {
      LOG_ERR("CLOUD", "iCloud listing did not advance");
      return Result::ServerError;
    }
    syncToken = reply->syncToken();
  }
  LOG_ERR("CLOUD", "iCloud share too large; listing is incomplete");
  return Result::Ok;
}

ICloudFolderClient::Result ICloudFolderClient::list(const cloudfolder::ICloudLocation& location, OpdsEntry* entries,
                                                    const size_t capacity, size_t& count, bool& onlyUnsupported,
                                                    std::string& nextPage) {
  count = 0;
  nextPage.clear();
  HttpDownloader::Session session;
  auto result = Result::NotShared;
  // Tokens last 20 minutes. A refused cached token earns one fresh attempt.
  for (int attempt = 0; attempt < 2; ++attempt) {
    const bool cached = !share.token.empty();
    result = ensureShare(location, session);
    if (result != Result::Ok) return result;
    const std::string folderId = location.folderId.empty() ? share.rootFolderId : location.folderId;
    if (folderId.empty()) return Result::NotAFolder;
    cloudfolder::ICloudFolderPage page(entries, capacity, location, folderId);
    result = listOnce(page, session);
    if (result == Result::Ok) {
      onlyUnsupported = page.onlyUnsupported();
      nextPage = page.finish();
      count = page.entryCount();
      return result;
    }
    reset();
    for (size_t i = 0; i < page.entryCount(); ++i) entries[i] = OpdsEntry{};
    if (!cached || result != Result::NotShared) break;
  }
  return result;
}

ICloudFolderClient::Result ICloudFolderClient::signDownload(const cloudfolder::ICloudLocation& location,
                                                            std::string& url) {
  HttpDownloader::Session session;
  auto result = Result::NotShared;
  for (int attempt = 0; attempt < 2; ++attempt) {
    const bool cached = !share.token.empty();
    result = ensureShare(location, session);
    if (result != Result::Ok) return result;
    auto reply = makeUniqueNoThrow<cloudfolder::ICloudLookupReply>();
    if (!reply) {
      LOG_ERR("CLOUD", "Cannot allocate file parser");
      return Result::OutOfMemory;
    }
    result = post(cloudfolder::icloudLookupUrl(share), cloudfolder::icloudLookupBody(share, location.fileId), *reply,
                  session);
    if (result == Result::Ok) {
      if (reply->signedUrl().empty()) return Result::NotShared;
      url = cloudfolder::icloudDownloadUrl(reply->signedUrl());
      return result;
    }
    reset();
    if (!cached || result != Result::NotShared) break;
  }
  return result;
}
