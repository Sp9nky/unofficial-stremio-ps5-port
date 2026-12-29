#include "stream_filter.hpp"

#include <cstdio>

static int failed = 0;
static void check(bool ok, const char *what)
{
    if (!ok)
        ++failed, std::printf("FAILED: %s\n", what);
}

int main()
{
    using V = std::vector<std::string>;
    sx::StreamFilter f;
    const V streams = {"Paper Lantern", "Tidepool", "Paper Lantern RD", "Tidepool", "Paper Lantern"};
    const V installed = {"Paper Lantern RD", "Paper Lantern", "Night Market", "Tidepool"};
    auto keep = sx::apply_filter(streams, installed, "", false, &f);
    check(f.options.size() == 4 && f.options[0].first == "All" && f.options[0].second == 5, "All comes first and counts everything");
    check(f.options[1].first == "Paper Lantern RD" && f.options[2].first == "Paper Lantern" && f.options[3].first == "Tidepool",
          "any addon is listed, in the order they are installed, without the ones that found nothing");
    check(f.active == 0 && std::count(keep.begin(), keep.end(), true) == 5, "All keeps every stream");
    keep = sx::apply_filter(streams, installed, "Tidepool", false, &f);
    check(f.active == 3 && f.options[3].second == 2 && keep == std::vector<bool>({false, true, false, true, false}), "one addon");
    keep = sx::apply_filter(streams, installed, "Night Market", false, &f);
    check(f.active == 0 && std::count(keep.begin(), keep.end(), true) == 5, "a choice that found nothing falls back to All");
    keep = sx::apply_filter(streams, installed, "Night Market", true, &f);
    check(f.options[static_cast<std::size_t>(f.active)].first == "Night Market" && std::count(keep.begin(), keep.end(), true) == 0,
          "a choice that is still loading stays chosen");
    sx::apply_filter({"4K", "4K", "1080p"}, {}, "1080p", true, &f);
    check(f.options.size() == 3 && f.active == 2, "resolutions keep the order of the list, and are not listed twice");
    sx::apply_filter({}, {}, "", true, &f);
    check(f.options.size() == 1 && f.active == 0, "no streams at all");
    std::puts(failed ? "stream filter: FAILED" : "stream filter: all checks passed");
    return failed ? 1 : 0;
}
