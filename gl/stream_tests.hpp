// Which Usenet releases to ask the provider about. Many that an indexer lists have been taken down, so the best are
// tried in the list's order, a few at a time, until one is there; those that are not leave the list.
#pragma once

#include <cstddef>
#include <vector>

namespace sx
{

enum class Tested
{
    not_needed, // not from Usenet, or from Easynews, which only lists what it has
    no,
    testing,
    there,
    gone,
    unknown, // the indexer or the provider did not say
};

// Indices into `order` to start testing now.
inline std::vector<std::size_t> tests_to_start(const std::vector<Tested> &order, int at_once)
{
    std::vector<std::size_t> out;
    int running = 0;
    for (const Tested t : order)
        running += t == Tested::testing ? 1 : 0;
    for (std::size_t i = 0; i < order.size() && running < at_once; ++i)
    {
        if (order[i] == Tested::there)
            break; // the best one that exists: nothing below it needs to be asked about
        if (order[i] == Tested::no)
        {
            out.push_back(i);
            ++running;
        }
    }
    return out;
}

} // namespace sx
