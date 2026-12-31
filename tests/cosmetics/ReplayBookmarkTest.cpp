/**
 * @file ReplayBookmarkTest.cpp
 * @brief Host test for bookmarks: the command, the record codec, and the whole record→read loop.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Reader.hpp"
#include "pl/replay/Crpl2WorldRecords.hpp"
#include "pl/replay/ReplayCommand.hpp"
#include "pl/replay/ReplayRecorder.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

}  // namespace

int main() {
  using namespace pl::replay;

  expect(ParseReplayCommand("/replay bookmark clutch").verb == ReplayVerb::Bookmark,
         "bookmark parses as its own verb");
  expect(ParseReplayCommand("/replay bookmark clutch").argument == "clutch",
         "the bookmark name is the argument");
  expect(ParseReplayCommand("/replay bookmark").verb == ReplayVerb::Bookmark,
         "a bare bookmark parses");
  expect(ParseReplayCommand("/replay bookmark").argument.empty(), "a bare bookmark has no name");
  expect(ParseReplayCommand("/replay bookmarks").verb == ReplayVerb::Help,
         "an unknown word stays help");

  const BookmarkRecord record{42, "clutch"};
  BookmarkRecord decoded;
  expect(DecodeBookmarkRecord(EncodeBookmarkRecord(record), decoded), "a bookmark round trips");
  expect(decoded.tick == 42 && decoded.name == "clutch", "the round trip keeps tick and name");
  expect(!DecodeBookmarkRecord("x", decoded), "a short payload is refused");

  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "crpl2-bookmark-test";
  std::error_code filesystemError;
  std::filesystem::remove_all(dir, filesystemError);
  std::filesystem::create_directories(dir, filesystemError);
  expect(!filesystemError, "temp directory created");

  Recorder::Config config;
  config.directory = dir.string();
  Recorder recorder(config, [](std::string_view) { return true; });

  std::string error;
  expect(!recorder.CaptureBookmark("early", error), "a bookmark before start is refused");
  expect(recorder.Start(1000, error), "recording starts");
  expect(recorder.AdvanceTo(10, error), "tick advances to 10");
  expect(recorder.CaptureBookmark("clutch", error), "the bookmark is captured");
  const std::string crpl2Path = recorder.pendingCrpl2Path();
  expect(!crpl2Path.empty(), "a .crpl2 path was chosen");

  std::string outPath;
  expect(recorder.Stop(outPath, error), "recording stops");
  expect(recorder.stats().bookmarks == 1, "the stats count the bookmark");

  Crpl2ReadResult read;
  expect(ReadCrpl2File(crpl2Path, read, error), "the .crpl2 file reads");
  const Crpl2Playback playback(read);
  expect(playback.ok(), "the playback is valid");
  expect(playback.bookmarkCount() == 1, "one bookmark is parsed");
  expect(playback.bookmarks()[0].tick == 10, "the bookmark is at the recording tick");
  expect(playback.bookmarks()[0].name == "clutch", "the bookmark keeps its name");

  std::printf("ReplayBookmarkTest: %d checks passed\n", checks);
  return 0;
}
