// The colours of a title's pages, taken from its artwork: one hue is chosen from the wallpaper and the logo, and the
// shades the pages need are made from it:
//  - colours are compared in OKLCH, where equal steps look equal;
//  - a point counts by how colourful it is, more in the middle of the picture, and skin counts little;
//  - the logo votes too (its colour was chosen by the people who made the title): most when the wallpaper has that
//    colour as well, or has hardly any colour itself;
//  - gold and yellow turn to mud when dark, so they stay light and take dark text;
//  - without any real colour the pages are grey.

#pragma once

#include "gfx/draw_list.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace sx
{

struct Palette
{
    using Color = hui::gfx::Color;
    Color fill = Color::rgb(0xf2f2f2);  // the 4K label
    Color ink = Color::rgb(0x111111);   // the text on it
    Color row = Color::rgb(0x8a8a8e);   // the row under the cursor, half see-through
    Color light = Color::rgb(0xe6e6e8); // small text
    Color ring = Color::rgb(0xe6e6e8);  // the loading ring and its steps
    Color deep = Color::rgb(0x141416);  // behind everything
};

inline Palette mix(const Palette &a, const Palette &b, float t)
{
    using hui::gfx::mix;
    return {mix(a.fill, b.fill, t), mix(a.ink, b.ink, t), mix(a.row, b.row, t), mix(a.light, b.light, t), mix(a.ring, b.ring, t), mix(a.deep, b.deep, t)};
}

namespace title_colour
{

constexpr float kDegrees = 57.29577951f;

struct Vote
{
    float hue, chroma, weight;
};

inline float step(float x, float a, float b)
{
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// How far hue a is from hue b, -180..180.
inline float turn(float a, float b)
{
    return std::remainder(a - b, 360.0f);
}

inline void oklch(const unsigned char *p, float &l, float &c, float &h)
{
    static const std::array<float, 256> linear = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i)
        {
            const float v = static_cast<float>(i) / 255.0f;
            t[static_cast<std::size_t>(i)] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    const float r = linear[p[0]], g = linear[p[1]], b = linear[p[2]];
    const float x = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    const float y = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    const float z = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    l = 0.2104542553f * x + 0.7936177850f * y - 0.0040720468f * z;
    const float a = 1.9779984951f * x - 2.4285922050f * y + 0.4505937099f * z;
    const float bb = 0.0259040371f * x + 0.7827717662f * y - 0.8086757660f * z;
    c = std::hypot(a, bb);
    h = std::atan2(bb, a) * kDegrees;
    if (h < 0.0f)
        h += 360.0f;
}

// Back to a colour of the screen: colour is taken away until it fits.
inline hui::gfx::Color shade(float l, float c, float h)
{
    float v[3];
    for (;; c *= 0.97f)
    {
        const float a = c * std::cos(h / kDegrees), b = c * std::sin(h / kDegrees);
        const auto cube = [](float x) { return x * x * x; };
        const float x = cube(l + 0.3963377774f * a + 0.2158037573f * b), y = cube(l - 0.1055613458f * a - 0.0638541728f * b),
                    z = cube(l - 0.0894841775f * a - 1.2914855480f * b);
        v[0] = 4.0767416621f * x - 3.3077115913f * y + 0.2309699292f * z;
        v[1] = -1.2684380046f * x + 2.6097574011f * y - 0.3413193965f * z;
        v[2] = -0.0041960863f * x - 0.7034186147f * y + 1.7076147010f * z;
        if (c < 0.002f || std::all_of(v, v + 3, [](float s) { return s >= -0.002f && s <= 1.002f; }))
            break;
    }
    for (float &s : v)
    {
        s = std::clamp(s, 0.0f, 1.0f);
        s = s <= 0.0031308f ? 12.92f * s : 1.055f * std::pow(s, 1.0f / 2.4f) - 0.055f;
    }
    return {v[0], v[1], v[2], 1.0f};
}

// The points with colour in an RGBA picture; share: how much of the picture (of the logo: of its lettering) they are.
inline std::vector<Vote> votes(const std::vector<unsigned char> &px, int w, int h, bool logo, float &share)
{
    std::vector<Vote> out;
    float seen = 0.0f, sum = 0.0f;
    const int every = std::max(1, w / 160); // a hundred points across are plenty
    for (int y = 0; y < h; y += every)
        for (int x = 0; x < w; x += every)
        {
            const unsigned char *p = &px[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4];
            if (logo && p[3] < 160)
                continue;
            seen += 1.0f;
            float l, c, hue;
            oklch(p, l, c, hue);
            float k = (logo ? step(c, 0.035f, 0.13f) : step(c, 0.018f, 0.11f)) * step(l, 0.14f, 0.32f) * (1.0f - step(l, 0.93f, 0.99f));
            if (!logo)
            {
                const float dx = (static_cast<float>(x) + 0.5f) / static_cast<float>(w) * 2.0f - 1.0f;
                const float dy = (static_cast<float>(y) + 0.5f) / static_cast<float>(h) * 2.0f - 1.0f;
                k *= 0.55f + 0.45f * std::exp(-(dx * dx + dy * dy) * 1.3f);
                if (hue > 25.0f && hue < 75.0f && c > 0.03f && c < 0.125f && l > 0.38f)
                    k *= 0.25f; // skin
            }
            if (k > 0.001f)
                out.push_back({hue, c, k});
            sum += k > 0.001f ? k : 0.0f;
        }
    share = sum / std::max(1.0f, seen);
    return out;
}

using Curve = std::array<float, 72>;

// How much colour there is around each hue (5 degrees each), as shares of the whole.
inline Curve curve(const std::vector<Vote> &points)
{
    Curve bins{}, out{};
    float total = 0.0f;
    for (const Vote &v : points)
    {
        bins[static_cast<std::size_t>(v.hue / 5.0f) % 72] += v.weight;
        total += v.weight;
    }
    constexpr float soft[7] = {0.25f, 0.6f, 0.9f, 1.0f, 0.9f, 0.6f, 0.25f};
    for (std::size_t i = 0; i < 72 && total > 0.0f; ++i)
        for (std::size_t d = 0; d < 7; ++d)
            out[i] += bins[(i + 69 + d) % 72] * soft[d] / total;
    return out;
}

} // namespace title_colour

// wall: the wallpaper, small (64 x 36 is plenty). logo: the title's logo on transparency, empty without one. Both RGBA.
inline Palette pick_palette(const std::vector<unsigned char> &wall, int wall_w, int wall_h, const std::vector<unsigned char> &logo,
                            int logo_w, int logo_h)
{
    using namespace title_colour;
    float wall_much = 0.0f, logo_much = 0.0f;
    const std::vector<Vote> w = votes(wall, wall_w, wall_h, false, wall_much), g = votes(logo, logo_w, logo_h, true, logo_much);
    const Curve wc = curve(w), gc = curve(g);
    const float trust = step(logo_much, 0.08f, 0.40f), pale = 1.0f - step(wall_much, 0.03f, 0.14f);
    int best = 0;
    float top = -1.0f;
    for (int i = 0; i < 72; ++i)
    {
        const float a = wc[static_cast<std::size_t>(i)], b = gc[static_cast<std::size_t>(i)];
        const float score = a * (1.0f + 3.0f * trust * b) * (1.0f - 0.8f * pale * trust) + trust * b * (0.05f + 1.15f * pale);
        if (score > top)
            top = score, best = i;
    }
    const float centre = static_cast<float>(best) * 5.0f + 2.5f;
    std::vector<Vote> near;
    float total = 0.0f, lean = 0.0f;
    for (const auto &[from, factor] : {std::pair{&w, 1.0f}, std::pair{&g, 2.0f * trust}})
        for (const Vote &v : *from)
            if (std::fabs(turn(v.hue, centre)) < 20.0f)
            {
                near.push_back({v.hue, v.chroma, v.weight * factor});
                total += v.weight * factor;
                lean += turn(v.hue, centre) * v.weight * factor;
            }
    if (total <= 0.0f)
        return {};
    float hue = std::fmod(centre + lean / total + 360.0f, 360.0f);
    // How strong: what the most colourful third of those points has, not the washed-out average.
    std::sort(near.begin(), near.end(), [](const Vote &a, const Vote &b) { return a.chroma > b.chroma; });
    float chroma = 0.0f, run = 0.0f;
    for (const Vote &v : near)
    {
        run += v.weight;
        chroma = v.chroma;
        if (run > total * 0.33f)
            break;
    }
    // Little colour, and none of it strong.
    if (wall_much < 0.035f && logo_much < 0.10f && (wall_much < 0.012f || chroma < 0.10f))
        return {};
    if (hue > 82.0f && hue < 122.0f)
        hue = 82.0f + (hue - 82.0f) * 0.3f; // greenish yellow to gold
    chroma = std::clamp(chroma, 0.045f, 0.17f);
    const float gold = step(hue, 50.0f, 72.0f) * (1.0f - step(hue, 112.0f, 130.0f)), l = 0.54f + 0.20f * gold;
    Palette p;
    p.fill = shade(l, chroma, hue);
    p.ink = hui::gfx::Color::rgb(l < 0.64f ? 0xffffff : 0x17120a);
    p.row = shade(0.54f + 0.06f * gold, chroma, hue);
    p.light = shade(0.82f, std::min(chroma, 0.125f), hue);
    p.ring = shade(0.75f + 0.05f * gold, chroma, hue);
    p.deep = shade(0.20f, std::min(chroma * 0.30f, 0.032f), hue);
    return p;
}

} // namespace sx
