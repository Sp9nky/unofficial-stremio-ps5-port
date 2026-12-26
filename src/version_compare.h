// Which of two version names is newer, for the update check.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace sx
{

inline std::vector<int> version_numbers(const std::string &text)
{
    std::vector<int> v;
    int cur = -1;
    for (const char c : text)
    {
        if (c >= '0' && c <= '9')
            cur = (cur < 0 ? 0 : cur * 10) + (c - '0');
        else
        {
            if (cur >= 0)
                v.push_back(cur);
            cur = -1;
            if (c == '-' || c == '+' || c == ' ')
                break;
        }
    }
    if (cur >= 0)
        v.push_back(cur);
    return v;
}

inline bool version_newer(const std::string &a, const std::string &b) // a is newer than b
{
    const std::vector<int> x = version_numbers(a), y = version_numbers(b);
    for (std::size_t i = 0; i < std::max(x.size(), y.size()); ++i)
    {
        const int p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
        if (p != q)
            return p > q;
    }
    // Same numbers: the finished version is newer than its beta.
    return b.find("-beta") != std::string::npos && a.find("-beta") == std::string::npos;
}

} // namespace sx
