// Marking the first episode of a series that was never watched: its library entry has "watched": null. Reading that as
// text threw, and the app closed at 70% of the episode. Run with run_watched_test.sh.
#include "util.h"
#include "watched.hpp"

#include <cstdio>

int main()
{
    int failed = 0;
    const auto check = [&](bool ok, const char *what) {
        std::printf("%s %s\n", ok ? "ok    " : "FAILED", what);
        failed += !ok;
    };
    std::vector<Video> videos(3);
    for (int i = 0; i < 3; ++i)
    {
        videos[static_cast<std::size_t>(i)].id = "tt1:1:" + std::to_string(i + 1);
        videos[static_cast<std::size_t>(i)].season = 1;
        videos[static_cast<std::size_t>(i)].episode = i + 1;
    }
    const auto ids = sx::watched::sorted_ids(videos);
    json state{{"watched", nullptr}};
    bool threw = false;
    try
    {
        state.value("watched", std::string());
    }
    catch (const json::exception &)
    {
        threw = true;
    }
    check(threw, "json::value() throws on null, so it is not used");
    auto bits = sx::watched::construct(jstr(state, "watched"), ids);
    check(bits.set_video("tt1:1:1", true), "the first episode of a new series is marked");
    state["watched"] = bits.to_string();
    bits = sx::watched::construct(jstr(state, "watched"), ids);
    check(bits.get_video("tt1:1:1") && !bits.get_video("tt1:1:2"), "and only that one is marked when read again");
    check(bits.set_video("tt1:1:2", true) && bits.get_video("tt1:1:1"), "the next one can be marked too");
    std::puts(failed ? "watched: FAILED" : "watched: all checks passed");
    return failed ? 1 : 0;
}
