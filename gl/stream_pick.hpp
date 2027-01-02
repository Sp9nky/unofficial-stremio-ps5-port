// Remembers the stream source a viewer picked for a series and scores candidate
// streams for the next episode (so multi-edition series keep the same release,
// subfolder, and aspect ratio across episodes and revisits).
#pragma once

#include "stremio.h"
#include "util.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <string>
#include <vector>

namespace sx
{

struct SavedSource
{
    std::string binge_group;
    std::string addon;
    std::string resolution;
    std::string name;   // display first line of stream name
    std::string hint;   // normalized release group / distinguishing tokens
    std::string folder; // batch subfolder path from description, if any

    bool empty() const
    {
        return binge_group.empty() && addon.empty() && resolution.empty() && name.empty() && hint.empty() && folder.empty();
    }
};

namespace pick_detail
{

inline std::string strip_emoji_first_line(const std::string &s)
{
    const std::size_t nl = s.find('\n');
    const std::string line = nl == std::string::npos ? s : s.substr(0, nl);
    std::string out;
    for (std::size_t i = 0; i < line.size();)
    {
        const unsigned char c = static_cast<unsigned char>(line[i]);
        const std::size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (i + len > line.size())
            break;
        const bool emoji = len == 4 || (len == 3 && c == 0xE2 && (static_cast<unsigned char>(line[i + 1]) == 0x9A || static_cast<unsigned char>(line[i + 1]) == 0x9C)) ||
                           (len == 3 && c == 0xEF && static_cast<unsigned char>(line[i + 1]) == 0xB8);
        if (!emoji)
            out.append(line, i, len);
        i += len;
    }
    return trim(out);
}

inline std::string stream_res_key(const ::Stream &st)
{
    const std::string s = lower(st.name + " " + st.description + " " + st.filename);
    const auto has = [&](const char *w) { return s.find(w) != std::string::npos; };
    if (has("2160p") || has("4k") || has("uhd"))
        return "4K";
    if (has("1440p") || has("2k"))
        return "1440p";
    if (has("1080p") || has("1080i") || has("fhd"))
        return "1080p";
    if (has("720p"))
        return "720p";
    if (has("576p") || has("480p") || has("360p") || has("dvdrip") || has("dvdscr"))
        return "SD";
    return "Other";
}

inline bool is_noise_token(const std::string &t)
{
    if (t.size() < 2)
        return true;
    // Pure numbers (episode numbers, years, sizes, bitrates) vary between episodes.
    bool all_digits = true;
    for (unsigned char c : t)
        if (!std::isdigit(c))
            all_digits = false;
    if (all_digits)
        return true;
    // S01E05 / E05 / EP05 / 01x05
    if ((t[0] == 'e' || (t.size() >= 2 && t[0] == 'e' && t[1] == 'p')) &&
        std::all_of(t.begin() + (t.size() >= 2 && t[1] == 'p' ? 2 : 1), t.end(), [](unsigned char c) { return std::isdigit(c); }))
        return true;
    if (t[0] == 's' && t.find('e') != std::string::npos)
    {
        bool se = true;
        for (std::size_t i = 1; i < t.size(); ++i)
            if (t[i] != 'e' && !std::isdigit(static_cast<unsigned char>(t[i])))
                se = false;
        if (se)
            return true;
    }
    // 8-char hex CRC32 like [A1B2C3D4]
    if (t.size() == 8 && std::all_of(t.begin(), t.end(), [](unsigned char c) { return std::isxdigit(c); }))
        return true;
    // File extensions & common resolution/container noise already checked elsewhere.
    static const char *const kNoise[] = {"mkv", "mp4", "avi", "mov", "v2", "v3", "v4", "eng", "jpn", "sub", "subs", "ep", "episode",
                                         "2160p", "1440p", "1080p", "1080i", "720p", "576p", "480p", "360p", "4k", "2k", "uhd", "fhd"};
    for (const char *n : kNoise)
        if (t == n)
            return true;
    return false;
}

inline bool is_emoji_lead(const std::string &line)
{
    if (line.empty())
        return false;
    const unsigned char c = static_cast<unsigned char>(line[0]);
    const std::size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    if (len > line.size())
        return false;
    return len == 4 ||
           (len == 3 && c == 0xE2 && (static_cast<unsigned char>(line[1]) == 0x9A || static_cast<unsigned char>(line[1]) == 0x9C)) ||
           (len == 3 && c == 0xEF && static_cast<unsigned char>(line[1]) == 0xB8);
}

inline bool has_video_ext(const std::string &s)
{
    const std::string l = lower(s);
    static const char *const kExts[] = {".mkv", ".mp4", ".avi", ".mov", ".m4v", ".ts", ".webm"};
    for (const char *ext : kExts)
    {
        const std::size_t elen = std::char_traits<char>::length(ext);
        if (l.size() >= elen && l.compare(l.size() - elen, elen, ext) == 0)
            return true;
    }
    return false;
}

// Extracts the subfolder path inside a multi-edition batch torrent from stream description lines,
// e.g. "Episode 001-206 Uncropped (1080p Upscale)" vs "Season 05 - Dreams!...".
inline std::string extract_stream_folder(const ::Stream &st)
{
    const std::string &desc = st.description;
    if (desc.empty())
        return "";
    const std::string lfname = lower(st.filename);
    std::size_t pos = 0;
    while (pos <= desc.size())
    {
        const std::size_t nl = desc.find('\n', pos);
        std::string line = nl == std::string::npos ? desc.substr(pos) : desc.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        line = trim(line);
        const std::string ll = lower(line);
        if (!line.empty() && ll.rfind("http://", 0) != 0 && ll.rfind("https://", 0) != 0 && !is_emoji_lead(line))
        {
            const std::size_t sep = line.find_last_of("/\\");
            if (sep != std::string::npos && sep > 0 && sep + 1 < line.size())
            {
                const std::string tail = lower(trim(line.substr(sep + 1)));
                if (has_video_ext(line) || (!lfname.empty() && tail == lfname))
                    return trim(line.substr(0, sep));
            }
        }
        if (nl == std::string::npos)
            break;
        pos = nl + 1;
    }
    return "";
}

inline bool contains_bounded(const std::string &haystack, const char *needle)
{
    const std::size_t nlen = std::char_traits<char>::length(needle);
    if (nlen == 0 || haystack.size() < nlen)
        return false;
    std::size_t p = 0;
    while ((p = haystack.find(needle, p)) != std::string::npos)
    {
        const bool left_ok = (p == 0) || !std::isalnum(static_cast<unsigned char>(haystack[p - 1]));
        const bool right_ok = (p + nlen == haystack.size()) || !std::isalnum(static_cast<unsigned char>(haystack[p + nlen]));
        if (left_ok && right_ok)
            return true;
        p += 1;
    }
    return false;
}

inline std::string normalize_aspect_tokens(const std::string &raw)
{
    const std::string l = lower(raw);
    std::string out;
    const auto has_tok = [&](const char *pat) { return contains_bounded(l, pat); };
    if (has_tok("16:9") || has_tok("16x9") || has_tok("16-9") || has_tok("16 9") || has_tok("widescreen") || has_tok("1.78") ||
        has_tok("cropped"))
        out += " ar16x9";
    if (has_tok("4:3") || has_tok("4x3") || has_tok("4-3") || has_tok("4 3") || has_tok("fullscreen") || has_tok("1.33") ||
        has_tok("uncropped"))
        out += " ar4x3";
    return out;
}

inline bool aspect_conflict(const std::string &a_text, const std::string &b_text)
{
    const std::string la = lower(a_text) + normalize_aspect_tokens(a_text);
    const std::string lb = lower(b_text) + normalize_aspect_tokens(b_text);
    const bool a16 = la.find("ar16x9") != std::string::npos, a43 = la.find("ar4x3") != std::string::npos;
    const bool b16 = lb.find("ar16x9") != std::string::npos, b43 = lb.find("ar4x3") != std::string::npos;
    return (a16 && !a43 && b43 && !b16) || (a43 && !a16 && b16 && !b43);
}

inline bool edition_conflict(const std::string &a_text, const std::string &b_text)
{
    if (aspect_conflict(a_text, b_text))
        return true;
    const bool au = lower(a_text).find("uncropped") != std::string::npos;
    const bool bu = lower(b_text).find("uncropped") != std::string::npos;
    return au != bu;
}

inline std::vector<std::string> tokenize_hint(const std::string &raw)
{
    const std::string l = lower(raw);
    std::vector<std::string> toks;
    std::string cur;
    auto flush = [&]() {
        if (!cur.empty() && !is_noise_token(cur))
            toks.push_back(cur);
        cur.clear();
    };
    for (unsigned char c : l)
    {
        if (std::isalnum(c))
            cur.push_back(static_cast<char>(c));
        else
            flush();
    }
    flush();
    return toks;
}

inline int hint_overlap_score(const std::string &a, const std::string &b)
{
    if (a.empty() || b.empty())
        return 0;
    const auto ta = tokenize_hint(a);
    const auto tb = tokenize_hint(b);
    if (ta.empty() || tb.empty())
        return 0;
    std::set<std::string> sa(ta.begin(), ta.end());
    std::set<std::string> sb(tb.begin(), tb.end());

    // Aspect ratio agreement/conflict matters strongly for shows with 4:3 vs 16:9 releases (e.g. One Piece).
    const bool a16 = sa.count("ar16x9") > 0, a43 = sa.count("ar4x3") > 0;
    const bool b16 = sb.count("ar16x9") > 0, b43 = sb.count("ar4x3") > 0;
    if ((a16 && !a43 && b43 && !b16) || (a43 && !a16 && b16 && !b43))
        return -10;

    int score = 0;
    for (const auto &t : sa)
        if (sb.count(t))
            ++score;
    if ((a16 && b16) || (a43 && b43))
        score += 3;
    // Strong bonus if the leading release-group token matches (e.g. "erai" / "subsplease" / "judas").
    if (!ta.empty() && !tb.empty() && ta[0] == tb[0])
        score += 3;
    return score;
}

inline int folder_match_score(const std::string &saved_folder, const std::string &cand_folder)
{
    if (saved_folder.empty())
        return 0;
    if (cand_folder.empty())
        return -5;
    if (lower(saved_folder) == lower(cand_folder))
        return 100;
    if (edition_conflict(saved_folder, cand_folder))
        return -60;
    const auto ta = tokenize_hint(saved_folder);
    const auto tb = tokenize_hint(cand_folder);
    std::set<std::string> sa(ta.begin(), ta.end());
    std::set<std::string> sb(tb.begin(), tb.end());
    int shared = 0;
    for (const auto &t : sa)
        if (sb.count(t))
            ++shared;
    int score = std::min(50, shared * 10);
    if (!ta.empty() && !tb.empty() && ta[0] == tb[0])
        score += 20;
    if (shared == 0)
        score -= 20;
    return score;
}

// Extract distinguishing release group / edition tokens from a stream.
// Always uses description line 1 (torrent release title) and batch subfolder when present
// so per-episode title words in filename do not dominate the hint.
inline std::string extract_release_hint(const ::Stream &st)
{
    const std::string desc_line1 = strip_emoji_first_line(st.description);
    const std::string fld = extract_stream_folder(st);
    const std::string src_for_group = !desc_line1.empty() ? desc_line1 : st.filename;
    if (src_for_group.empty() && fld.empty())
        return "";
    std::vector<std::string> out;
    auto push_unique = [&](const std::string &t) {
        if (out.size() < 16 && std::find(out.begin(), out.end(), t) == out.end())
            out.push_back(t);
    };

    // 1. Capture bracketed release group from description line 1 (else filename).
    auto add_bracket_group = [&](const std::string &s) -> bool {
        if (!s.empty() && s[0] == '[')
        {
            const std::size_t close = s.find(']');
            if (close != std::string::npos && close > 1 && close < 40)
            {
                for (const auto &t : tokenize_hint(s.substr(1, close - 1)))
                    push_unique(t);
                return true;
            }
        }
        return false;
    };
    if (!add_bracket_group(desc_line1))
        add_bracket_group(st.filename);

    // 2. Normalized aspect/edition tokens from filename + description.
    for (const auto &t : tokenize_hint(normalize_aspect_tokens(st.filename + " " + st.description)))
        push_unique(t);

    // 3. Batch subfolder tokens (distinguishes editions inside the same torrent).
    if (!fld.empty())
        for (const auto &t : tokenize_hint(fld))
            push_unique(t);

    // 4. Release tokens from description line 1 (or filename fallback + trailing -GROUP).
    if (!desc_line1.empty())
    {
        for (const auto &t : tokenize_hint(desc_line1))
            push_unique(t);
    }
    else if (!st.filename.empty())
    {
        std::string base = st.filename;
        const std::size_t dot = base.rfind('.');
        if (dot != std::string::npos && base.size() - dot <= 5)
            base.resize(dot);
        const std::size_t dash = base.rfind('-');
        if (dash != std::string::npos && dash + 1 < base.size() && base.size() - dash <= 20)
        {
            const std::string grp = trim(base.substr(dash + 1));
            if (!grp.empty() && grp.find(' ') == std::string::npos)
                for (const auto &t : tokenize_hint(grp))
                    push_unique(t);
        }
        for (const auto &t : tokenize_hint(st.filename))
            push_unique(t);
    }
    return join(out, " ");
}

} // namespace pick_detail

inline std::string stream_folder(const ::Stream &st)
{
    return pick_detail::extract_stream_folder(st);
}

// UTF-8 safe prefix truncation that never splits a multi-byte codepoint.
inline std::string truncate_utf8(const std::string &s, std::size_t max_bytes)
{
    if (s.size() <= max_bytes)
        return s;
    std::size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
        --cut;
    return s.substr(0, cut);
}

inline SavedSource saved_source_of(const ::Stream &st)
{
    SavedSource s;
    s.binge_group = st.binge_group;
    s.addon = st.addon;
    s.resolution = pick_detail::stream_res_key(st);
    const std::string first = pick_detail::strip_emoji_first_line(st.name);
    s.name = !first.empty() ? first : st.addon;
    s.folder = pick_detail::extract_stream_folder(st);
    s.hint = pick_detail::extract_release_hint(st);
    return s;
}

// Match tiers (lower is stronger):
//   1 = exact binge_group (tie-broken by folder, release hint, addon, resolution, name)
//   2 = same addon + same resolution + strong release/group hint + folder match
//   3 = same addon + same resolution + same display name
//   4 = same addon + same resolution
//   5 = same addon (only if allow_weak)
inline int match_saved_source(const std::vector<::Stream> &sorted, const SavedSource &saved,
                              bool allow_weak = true, int *out_tier = nullptr)
{
    if (out_tier)
        *out_tier = 0;
    if (saved.empty() || sorted.empty())
        return -1;

    const std::string saved_ed = saved.hint + " " + saved.folder;

    // Tier 1: exact binge_group — scan all matches so multi-edition batch torrents pick the right subfolder/edition.
    // While addons are still loading (allow_weak == false), wait if the only binge_group hit is from a different
    // addon (e.g. a generic bingeGroup like "1080p") or conflicts on edition/aspect ratio.
    if (!saved.binge_group.empty())
    {
        int best_i = -1;
        int best_score = 0;
        bool best_clean = false;
        for (std::size_t i = 0; i < sorted.size(); ++i)
        {
            if (sorted[i].binge_group != saved.binge_group)
                continue;
            const std::string cand_folder = pick_detail::extract_stream_folder(sorted[i]);
            const std::string cand_hint = pick_detail::extract_release_hint(sorted[i]);
            const std::string first = pick_detail::strip_emoji_first_line(sorted[i].name);
            const std::string cand_name = !first.empty() ? first : sorted[i].addon;
            int sc = pick_detail::folder_match_score(saved.folder, cand_folder);
            sc += pick_detail::hint_overlap_score(saved.hint, cand_hint) * 4;
            const bool same_addon = saved.addon.empty() || sorted[i].addon == saved.addon;
            if (!saved.addon.empty() && same_addon)
                sc += 15;
            if (!saved.resolution.empty() && pick_detail::stream_res_key(sorted[i]) == saved.resolution)
                sc += 15;
            if (!saved.name.empty() && cand_name == saved.name)
                sc += 8;
            const bool conflict = pick_detail::edition_conflict(saved_ed, cand_hint + " " + cand_folder);
            if (best_i < 0 || sc > best_score)
            {
                best_i = static_cast<int>(i);
                best_score = sc;
                best_clean = same_addon && !conflict;
            }
        }
        if (best_i >= 0 && (allow_weak || best_clean))
        {
            if (out_tier)
                *out_tier = 1;
            return best_i;
        }
    }

    // Tier 2: same addon + same resolution + best release hint/folder match (requires score >= 4)
    if (!saved.addon.empty() && (!saved.hint.empty() || !saved.folder.empty()))
    {
        int best_i = -1, best_score = 3;
        for (std::size_t i = 0; i < sorted.size(); ++i)
        {
            if (sorted[i].addon != saved.addon)
                continue;
            if (!saved.resolution.empty() && pick_detail::stream_res_key(sorted[i]) != saved.resolution)
                continue;
            const std::string cand_folder = pick_detail::extract_stream_folder(sorted[i]);
            const int fs = pick_detail::folder_match_score(saved.folder, cand_folder);
            const int hs = pick_detail::hint_overlap_score(saved.hint, pick_detail::extract_release_hint(sorted[i]));
            if (hs < 0 || fs <= -50)
                continue;
            const int sc = hs + (fs > 0 ? fs / 10 : 0);
            if (sc > best_score)
            {
                best_score = sc;
                best_i = static_cast<int>(i);
            }
        }
        if (best_i >= 0)
        {
            if (out_tier)
                *out_tier = 2;
            return best_i;
        }
    }

    if (!allow_weak)
        return -1;

    // Tier 3: same addon + same resolution + same stream name (prefer non-conflicting aspect/edition)
    if (!saved.addon.empty() && !saved.name.empty())
    {
        int fallback_i = -1;
        for (std::size_t i = 0; i < sorted.size(); ++i)
        {
            const std::string first = pick_detail::strip_emoji_first_line(sorted[i].name);
            const std::string nm = !first.empty() ? first : sorted[i].addon;
            if (sorted[i].addon == saved.addon && nm == saved.name &&
                (saved.resolution.empty() || pick_detail::stream_res_key(sorted[i]) == saved.resolution))
            {
                const std::string cand_ed = pick_detail::extract_release_hint(sorted[i]) + " " + pick_detail::extract_stream_folder(sorted[i]);
                if (!pick_detail::edition_conflict(saved_ed, cand_ed))
                {
                    if (out_tier)
                        *out_tier = 3;
                    return static_cast<int>(i);
                }
                if (fallback_i < 0)
                    fallback_i = static_cast<int>(i);
            }
        }
        if (fallback_i >= 0)
        {
            if (out_tier)
                *out_tier = 3;
            return fallback_i;
        }
    }

    // Tier 4: same addon + same resolution (prefer non-conflicting aspect/edition)
    if (!saved.addon.empty() && !saved.resolution.empty())
    {
        int fallback_i = -1;
        for (std::size_t i = 0; i < sorted.size(); ++i)
            if (sorted[i].addon == saved.addon && pick_detail::stream_res_key(sorted[i]) == saved.resolution)
            {
                const std::string cand_ed = pick_detail::extract_release_hint(sorted[i]) + " " + pick_detail::extract_stream_folder(sorted[i]);
                if (!pick_detail::edition_conflict(saved_ed, cand_ed))
                {
                    if (out_tier)
                        *out_tier = 4;
                    return static_cast<int>(i);
                }
                if (fallback_i < 0)
                    fallback_i = static_cast<int>(i);
            }
        if (fallback_i >= 0)
        {
            if (out_tier)
                *out_tier = 4;
            return fallback_i;
        }
    }

    // Tier 5: same addon
    if (!saved.addon.empty())
    {
        for (std::size_t i = 0; i < sorted.size(); ++i)
            if (sorted[i].addon == saved.addon)
            {
                if (out_tier)
                    *out_tier = 5;
                return static_cast<int>(i);
            }
    }

    return -1;
}

} // namespace sx
