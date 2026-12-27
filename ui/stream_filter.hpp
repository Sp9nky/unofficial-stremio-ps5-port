// The two pickers over a title's streams: which addons and which resolutions there are to choose from, and which
// streams are left. Nothing here is a fixed list: the choices are what the person's own addons answered.

#pragma once

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace sx
{

struct StreamFilter
{
    std::vector<std::pair<std::string, int>> options; // a name and how many streams it has; the first is "All"
    int active = 0;
};

// Fills one picker from the names of the streams (one per stream, in the order they are shown) and says which streams
// it keeps. order: names to list first, in this order. wanted: the choice, empty for all. A choice without streams
// counts as "All", unless its answer is still on the way (waiting): then it stays, so the list does not jump about.
inline std::vector<bool> apply_filter(const std::vector<std::string> &names, const std::vector<std::string> &order,
                                      const std::string &wanted, bool waiting, StreamFilter *out)
{
    out->options.assign(1, {"All", static_cast<int>(names.size())});
    out->active = 0;
    const auto add = [&](const std::string &name) {
        const auto first = out->options.begin() + 1;
        if (std::any_of(first, out->options.end(), [&](const auto &o) { return o.first == name; }))
            return;
        const int count = static_cast<int>(std::count(names.begin(), names.end(), name));
        if (count == 0 && !(waiting && name == wanted))
            return;
        if (name == wanted)
            out->active = static_cast<int>(out->options.size());
        out->options.push_back({name, count});
    };
    for (const std::string &name : order)
        add(name);
    for (const std::string &name : names)
        add(name);
    if (waiting && !wanted.empty())
        add(wanted);
    std::vector<bool> keep(names.size(), true);
    if (out->active > 0)
        for (std::size_t i = 0; i < names.size(); ++i)
            keep[i] = names[i] == wanted;
    return keep;
}

} // namespace sx
