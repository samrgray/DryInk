#include <CloudFolder.h>
#include <ICloudFolder.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

using namespace cloudfolder;

namespace {
constexpr char SHARE[] = "https://www.icloud.com/iclouddrive/0aBcDeFgHiJkLmNoPqRsTuVwX";

std::string base64(const std::string& in) {
  constexpr char TABLE[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (size_t i = 0; i < in.size(); i += 3) {
    uint32_t bits = 0;
    for (size_t j = 0; j < 3; ++j) bits = (bits << 8) | (i + j < in.size() ? static_cast<uint8_t>(in[i + j]) : 0);
    for (size_t j = 0; j < 4; ++j) out += i + j <= in.size() ? TABLE[(bits >> (18 - 6 * j)) & 63] : '=';
  }
  return out;
}

// Same shape and noise as a live reply; all identifiers are invented.
std::string record(const std::string& name, const std::string& parent, const std::string& title,
                   const std::string& extension = "", bool deleted = false) {
  return R"({"recordName":")" + name + R"(","recordType":"structure","fields":{"parent":{"value":{"recordName":")" +
         parent + R"(","action":"VALIDATE","zoneID":{"zoneName":"com.apple.CloudDocs"}},"type":"REFERENCE"},)" +
         (extension.empty() ? "" : R"("extension":{"value":")" + extension + R"(","type":"STRING"},)") +
         R"("encryptedBasename":{"value":")" + base64(title) + R"(","type":"ENCRYPTED_BYTES"}},"deleted":)" +
         (deleted ? "true" : "false") +
         R"(,"parent":{"recordName":"directory/OTHER","action":"NONE"},"chainPrivateKey":")" + std::string(3000, 'k') +
         "\"}";
}
std::string changes(const std::vector<std::string>& records, const std::string& more = "false") {
  std::string out = R"({"zones":[{"zoneID":{"zoneName":"com.apple.CloudDocs"},"moreComing":)" + more +
                    R"(,"syncToken":"abc+/=","records":[)";
  for (size_t i = 0; i < records.size(); ++i) out += (i ? "," : "") + records[i];
  return out + "]}]}";
}
void feed(ICloudReply& reply, const std::string& json, size_t chunk = 61) {
  for (size_t i = 0; i < json.size(); i += chunk)
    reply.write(reinterpret_cast<const uint8_t*>(json.data()) + i, std::min(chunk, json.size() - i));
}
ICloudLocation locate(const std::string& url) {
  ICloudLocation location;
  EXPECT_TRUE(parseICloudLocation(url, location)) << url;
  return location;
}
}  // namespace

TEST(ICloudFolder, ParsesShareLinks) {
  EXPECT_EQ(locate(std::string(SHARE) + "#Sci-Fi_%26_More").shareId, "0aBcDeFgHiJkLmNoPqRsTuVwX");
  EXPECT_TRUE(locate(std::string(SHARE) + "#My_Books").folderId.empty());
  EXPECT_TRUE(isCloudFolderUrl("icloud.com/iclouddrive/0abc"));
  EXPECT_FALSE(isCloudFolderUrl("https://www.icloud.com/shortcuts/0abc"));
  EXPECT_FALSE(isCloudFolderUrl("https://evil.example/www.icloud.com/iclouddrive/0abc"));
  ICloudLocation location;
  EXPECT_FALSE(parseICloudLocation("https://www.icloud.com/iclouddrive/", location));
  EXPECT_FALSE(parseICloudLocation(std::string(SHARE) + "#file=a\"b", location));
}

TEST(ICloudFolder, LocationsRoundTrip) {
  ICloudLocation location;
  location.shareId = "0abc";
  location.folderId = "F-1";
  location.afterName = "50% & caf\xC3\xA9 #2=.epub";
  location.afterId = "D-2";
  const auto copy = locate(icloudUrl(location));
  EXPECT_EQ(copy.folderId, "F-1");
  EXPECT_EQ(copy.afterName, location.afterName);
  EXPECT_EQ(copy.afterId, "D-2");
  EXPECT_FALSE(copy.afterIsFolder);
}

TEST(ICloudFolder, ResolvesShareAndRefusesOthers) {
  const auto reply = [](const std::string& root, const std::string& access) {
    return R"({"results":[{"shortGUID":{"value":"x"},"zoneID":{"ownerRecordName":"_0wner"},"share":{"recordName":"S",)"
           R"("zoneID":{"ownerRecordName":"_wrong"}},"rootRecordName":")" +
           root + "\"" + access + "}]}";
  };
  ICloudShare share;
  ICloudResolveReply folder(share);
  feed(folder, reply("directory/ROOT", R"(,"anonymousPublicAccess":{"token":"Cp+/==","tokenTTL":1200000})"));
  EXPECT_TRUE(folder.complete());
  EXPECT_EQ(share.rootFolderId, "ROOT");
  EXPECT_EQ(share.owner, "_0wner");
  EXPECT_EQ(share.token, "Cp+/==");
  EXPECT_NE(icloudChangesUrl(share).find("publicAccessAuthToken=Cp%2B%2F%3D%3D"), std::string::npos);

  ICloudShare invited;
  ICloudResolveReply invitedReply(invited);
  feed(invitedReply, reply("directory/ROOT", ""));
  EXPECT_TRUE(invited.token.empty());

  ICloudShare file;
  ICloudResolveReply fileReply(file);
  feed(fileReply, reply("documentStructure/DOC", R"(,"anonymousPublicAccess":{"token":"Cp"})"));
  EXPECT_TRUE(file.rootFolderId.empty());
}

TEST(ICloudFolder, ListsOneFolderInOrder) {
  const std::string json = changes({record("directory/ROOT", "", "Books"),
                                    record("documentStructure/D10", "directory/ROOT", "Book 10", "epub"),
                                    record("documentStructure/D2", "directory/ROOT", "Book 2", "EPUB"),
                                    record("documentStructure/D3", "directory/SUB", "Nested", "epub"),
                                    record("documentStructure/D4", "directory/ROOT", "Scan", "pdf"),
                                    record("documentStructure/D5", "directory/ROOT", "Gone", "epub", true),
                                    record("documentStructure/D6", "directory/ROOT", "cafe\xCC\x81", "txt"),
                                    record("directory/SUB", "directory/ROOT", "Zines")});
  for (const size_t chunk : {size_t{1}, size_t{61}, json.size()}) {
    std::array<OpdsEntry, 8> entries;
    const auto location = locate(SHARE);
    ICloudFolderPage page(entries.data(), entries.size(), location, "ROOT");
    ICloudChangesReply reply(page);
    feed(reply, json, chunk);
    ASSERT_TRUE(reply.complete());
    EXPECT_FALSE(reply.moreComing());
    EXPECT_EQ(page.finish(), "");
    ASSERT_EQ(page.entryCount(), 4u);
    EXPECT_EQ(entries[0].title, "Zines");
    EXPECT_EQ(entries[0].type, OpdsEntryType::NAVIGATION);
    EXPECT_EQ(locate(entries[0].href).folderId, "SUB");
    EXPECT_EQ(entries[1].title, "Book 2.EPUB");
    EXPECT_EQ(locate(entries[1].href).fileId, "D2");
    EXPECT_EQ(entries[2].title, "Book 10.epub");
    EXPECT_EQ(entries[3].title, "caf\xC3\xA9.txt");
  }
}

TEST(ICloudFolder, PagesWithoutRepeatsOrGaps) {
  // Two replies, out of order, with duplicate names.
  std::vector<std::string> first, second;
  for (int i = 0; i < 11; ++i)
    (i % 2 ? first : second)
        .push_back(record("documentStructure/D" + std::to_string(i), "directory/ROOT",
                          i < 4 ? "Same" : "Book " + std::to_string(20 - i), "epub"));
  second.push_back(record("directory/SUB", "directory/ROOT", "Folder"));

  std::vector<std::string> seen;
  std::string url = SHARE;
  int pages = 0;
  while (!url.empty()) {
    ASSERT_LT(pages++, 10);
    std::array<OpdsEntry, 3> entries;
    const auto location = locate(url);
    ICloudFolderPage page(entries.data(), entries.size(), location, "ROOT");
    ICloudChangesReply a(page), b(page);
    feed(a, changes(first, "true"));
    EXPECT_TRUE(a.moreComing());
    EXPECT_EQ(a.syncToken(), "abc+/=");
    feed(b, changes(second));
    url = page.finish();
    for (size_t i = 0; i < page.entryCount(); ++i) seen.push_back(entries[i].href);
  }
  EXPECT_EQ(pages, 4);
  EXPECT_EQ(seen.size(), 12u);
  std::sort(seen.begin(), seen.end());
  EXPECT_EQ(std::unique(seen.begin(), seen.end()), seen.end());
}

TEST(ICloudFolder, ReadsSignedDownload) {
  ICloudLookupReply reply;
  feed(reply,
       R"({"records":[{"recordName":"documentContent/D","fields":{"thumb1024":{"value":{"downloadURL":"https://t"}},)"
       R"("fileContent":{"value":{"size":3,"downloadURL":"https://cvws.icloud-content.com/B/x/${f}?o=1&k=2"}}}}]})");
  EXPECT_TRUE(reply.complete());
  EXPECT_EQ(icloudDownloadUrl(reply.signedUrl()), "https://cvws.icloud-content.com/B/x/file?o=1&k=2");

  ICloudLookupReply truncated;
  feed(truncated, R"({"records":[{"fields":{)");
  EXPECT_FALSE(truncated.complete());
}
