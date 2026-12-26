// Chooses the release to update to, from GitHub's list of releases.
//
// Not "releases/latest": the 1.3 release stays marked latest on GitHub so that 1.2
// and older, which only look there, update to 1.3 first. Newer versions are found
// here, in the full list.
#pragma once

#include "json.hpp"
#include "version_compare.h"

#include <cstdint>
#include <string>

namespace sx
{

struct ReleasePick
{
    std::string tag, version, url, sha256, body;
    std::uint64_t size = 0;
    bool found = false;
};

// The highest version among published releases that ship `asset`. Drafts and
// pre-releases are skipped.
inline ReleasePick pick_release(const nlohmann::json &releases, const std::string &asset)
{
    const auto text = [](const nlohmann::json &o, const char *key) {
        const auto it = o.find(key);
        return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const auto flag = [](const nlohmann::json &o, const char *key) {
        const auto it = o.find(key);
        return it != o.end() && it->is_boolean() && it->get<bool>();
    };

    ReleasePick best;
    if (!releases.is_array())
        return best;
    for (const auto &r : releases)
    {
        if (!r.is_object() || flag(r, "draft") || flag(r, "prerelease"))
            continue;
        ReleasePick p;
        p.tag = p.version = text(r, "tag_name");
        if (!p.version.empty() && (p.version[0] == 'v' || p.version[0] == 'V'))
            p.version.erase(0, 1);
        if (p.version.empty() || (best.found && !version_newer(p.version, best.version)))
            continue;
        const auto assets = r.find("assets");
        if (assets == r.end() || !assets->is_array())
            continue;
        for (const auto &a : *assets)
        {
            if (!a.is_object() || text(a, "name") != asset)
                continue;
            p.url = text(a, "browser_download_url");
            const auto size = a.find("size");
            p.size = size != a.end() && size->is_number_unsigned() ? size->get<std::uint64_t>() : 0;
            std::string d = text(a, "digest"); // "sha256:<hex>"
            if (d.compare(0, 7, "sha256:") == 0)
                d.erase(0, 7);
            for (char &c : d)
                if (c >= 'A' && c <= 'F')
                    c += 'a' - 'A';
            p.sha256 = d;
        }
        if (p.url.empty())
            continue;
        p.body = text(r, "body");
        p.found = true;
        best = p;
    }
    return best;
}

} // namespace sx
