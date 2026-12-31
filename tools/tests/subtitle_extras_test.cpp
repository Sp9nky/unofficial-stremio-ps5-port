// Offline test of the subtitle request extras: behaviorHints videoHash/videoSize/filename are parsed,
// encoded as Stremio's subtitles extras, and kept by Continue Watching. Run with run_subtitle_extras_test.sh.
#include <cstdio>
#include <string>

#include "stremio.h"
#include "stream_json.hpp"

static int bad = 0;

static void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++bad;
}

int main() {
    Addon addon;
    const json manifest = json::parse(R"({
      "id":"test","name":"Test","version":"1.0.0","resources":["subtitles"],
      "types":["movie"],"catalogs":[]
    })");
    check(parse_addon(manifest, "https://example.com/manifest.json", addon), "manifest parses");

    const json streams = json::parse(R"({"streams":[{
      "name":"x","url":"https://example.com/video",
      "behaviorHints":{
        "filename":"My Movie (2026).mkv",
        "videoHash":"0123456789abcdef",
        "videoSize":123456789012
      }
    }]})");
    const auto parsed = parse_streams(streams, "addon");
    check(parsed.size() == 1, "stream parses");
    if (parsed.size() != 1) return 1;
    const Stream& st = parsed[0];
    check(st.video_hash == "0123456789abcdef", "videoHash is read from behaviorHints");
    check(st.video_size == 123456789012LL, "videoSize is read from behaviorHints");
    check(st.filename == "My Movie (2026).mkv", "filename is read from behaviorHints");

    const std::string extras = subtitle_extras(st);
    check(extras == "videoHash=0123456789abcdef&videoSize=123456789012&filename=My%20Movie%20%282026%29.mkv",
          "extras use the Stremio subtitles format");
    check(addon.resource_url("subtitles", "movie", "tt1", extras) ==
              "https://example.com/subtitles/movie/tt1/videoHash=0123456789abcdef&videoSize=123456789012&filename=My%20Movie%20%282026%29.mkv.json",
          "subtitle request URL carries the extras");

    const Stream restored = stream_from_json(stream_to_json(st));
    check(restored.video_hash == st.video_hash && restored.video_size == st.video_size,
          "Continue Watching keeps videoHash and videoSize");

    const json plain = json::parse(R"({"streams":[{"name":"x","url":"https://example.com/video"}]})");
    const auto no_hints = parse_streams(plain, "addon");
    check(no_hints.size() == 1 && no_hints[0].video_hash.empty() && no_hints[0].video_size == 0 &&
              subtitle_extras(no_hints[0]).empty(),
          "no behaviorHints means no extras");

    if (bad == 0) std::puts("subtitle extras OK");
    return bad == 0 ? 0 : 1;
}
