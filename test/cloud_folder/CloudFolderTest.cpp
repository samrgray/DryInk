#include <CloudFolder.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>

using namespace cloudfolder;

namespace {
constexpr char FILE_ID[] = "1aBcDeFgHiJkLmNoPqRsTuVwXyZ012345";

std::string row(const std::string& href, const std::string& name) {
  return "<div class=\"flip-entry\"><div class=\"flip-entry-info\"><a href=\"" + href +
         "\" target=\"_blank\"><div class=\"flip-entry-visual\"><img src=\"https://x/y.png\" alt=\"a>b\"/></div>"
         "<div class=\"flip-entry-title\">" +
         name + "</div></a></div><div class=\"flip-entry-last-modified\"><div>6/15/20</div></div></div>";
}
std::string file(const std::string& name) {
  return row(std::string("https://drive.google.com/file/d/") + FILE_ID + "/view?usp=drive_web", name);
}

template <size_t N>
DriveListingParser parse(std::array<OpdsEntry, N>& entries, const std::string& html, size_t skip, size_t chunk) {
  DriveListingParser parser(entries.data(), N, skip);
  for (size_t i = 0; i < html.size(); i += chunk)
    parser.write(reinterpret_cast<const uint8_t*>(html.data()) + i, std::min(chunk, html.size() - i));
  return parser;
}
}  // namespace

TEST(CloudFolder, AcceptsFolderLinkForms) {
  const std::string id = FILE_ID;
  const std::string expected = "https://drive.google.com/embeddedfolderview?id=" + id;
  EXPECT_EQ(driveListingUrl("https://drive.google.com/drive/folders/" + id + "?usp=sharing"), expected);
  EXPECT_EQ(driveListingUrl("https://drive.google.com/drive/u/1/folders/" + id), expected);
  EXPECT_EQ(driveListingUrl("drive.google.com/drive/folders/" + id), expected);
  EXPECT_EQ(driveListingUrl("https://drive.google.com/open?usp=x&id=" + id), expected);
  EXPECT_EQ(driveListingUrl("https://drive.google.com/drive/folders/" + id + "?resourcekey=0-ab_C&usp=sharing"),
            expected + "&resourcekey=0-ab_C");
}

TEST(CloudFolder, RejectsOtherLinks) {
  const std::string id = FILE_ID;
  EXPECT_EQ(driveListingUrl("https://drive.google.com/file/d/" + id + "/view"), "");
  EXPECT_EQ(driveListingUrl("https://drive.google.com/drive/my-drive"), "");
  EXPECT_EQ(driveListingUrl("https://drive.google.com.evil.example/drive/folders/" + id), "");
  EXPECT_FALSE(isGoogleDriveUrl("http://calibre.local/opds?u=drive.google.com"));
  EXPECT_FALSE(isGoogleDriveUrl("https://accounts.google.com/ServiceLogin?continue=https://drive.google.com/"));
}

TEST(CloudFolder, ParsesRowsAtEveryChunkSize) {
  const std::string html =
      "<html><head><style>a>b{}</style><script>if(a<b){x('<a href=\"z\">')}</script></head><body>" +
      row(std::string("https://drive.google.com/drive/folders/") + FILE_ID, "Sci-Fi &amp; Fantasy") +
      file("It&#39;s caf&#xE9;.EPUB") + file("scan.pdf") +
      row(std::string("https://docs.google.com/document/d/") + FILE_ID + "/edit", "Notes.txt") + file("a\n  b.txt") +
      "</body></html>";
  for (const size_t chunk : {size_t{1}, size_t{7}, size_t{64}, html.size()}) {
    std::array<OpdsEntry, 8> entries;
    const auto parser = parse(entries, html, 0, chunk);
    ASSERT_EQ(parser.entryCount(), 3u) << chunk;
    EXPECT_FALSE(parser.hasMore());
    EXPECT_EQ(entries[0].type, OpdsEntryType::NAVIGATION);
    EXPECT_EQ(entries[0].title, "Sci-Fi & Fantasy");
    EXPECT_EQ(entries[0].href, std::string("https://drive.google.com/embeddedfolderview?id=") + FILE_ID);
    EXPECT_EQ(entries[1].type, OpdsEntryType::BOOK);
    EXPECT_EQ(entries[1].title, "It's caf\xC3\xA9.EPUB");
    EXPECT_EQ(entries[1].href, std::string("https://drive.usercontent.google.com/download?id=") + FILE_ID +
                                   "&export=download&confirm=t");
    EXPECT_EQ(entries[2].title, "a b.txt");
  }
}

TEST(CloudFolder, PagesThroughLongFolders) {
  std::string html;
  for (int i = 0; i < 7; ++i) html += file("book" + std::to_string(i) + ".epub") + file("skip.pdf");
  std::array<OpdsEntry, 3> entries;
  EXPECT_TRUE(parse(entries, html, 0, 50).hasMore());
  EXPECT_EQ(entries[2].title, "book2.epub");
  const auto last = parse(entries, html, 6, 50);
  EXPECT_EQ(last.entryCount(), 1u);
  EXPECT_FALSE(last.hasMore());
  EXPECT_EQ(entries[0].title, "book6.epub");

  std::string url = withPageOffset("https://drive.google.com/embeddedfolderview?id=x", 50);
  EXPECT_EQ(takePageOffset(url), 50u);
  EXPECT_EQ(url, "https://drive.google.com/embeddedfolderview?id=x");
  EXPECT_EQ(takePageOffset(url), 0u);
}

TEST(CloudFolder, ReportsFoldersWithNothingToOpen) {
  std::array<OpdsEntry, 2> entries;
  EXPECT_TRUE(parse(entries, file("scan.pdf"), 0, 9).onlyUnsupported());
  EXPECT_FALSE(parse(entries, "<html><body></body></html>", 0, 9).onlyUnsupported());
}

TEST(CloudFolder, BoundsHostileMarkup) {
  std::array<OpdsEntry, 2> entries;
  const auto parser =
      parse(entries, "<a " + std::string(100000, 'x') + ">" + file(std::string(100000, 'n')) + "<a href=\"", 0, 999);
  EXPECT_EQ(parser.entryCount(), 0u);
}
