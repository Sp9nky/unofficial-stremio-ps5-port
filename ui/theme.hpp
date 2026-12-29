// Stremio on PS5: the design tokens every screen draws with.
//
// The identity is Stremio's: near-black ground with violet light, the violet
// accent, white focus. Everything is laid out on the toolkit's 1920 x 1080
// virtual canvas (third_party/hui), which it scales to 1080p, 1440p or 4K.

#pragma once

#include "gfx/draw_list.hpp"

namespace sx::theme
{

using hui::gfx::Color;

inline Color ground = Color::rgb(0x0c0b11);       // the page
inline Color accent = Color::rgb(0x7b5bf5);       // Stremio violet
inline Color accent_soft = Color::rgb(0xa58bff);  // violet text on dark
inline Color accent_deep = Color::rgb(0x3a2a8f);  // the glow behind the page
inline const Color ink = Color::rgb(0xffffff, 0.94f);   // titles
inline const Color ink_2 = Color::rgb(0xffffff, 0.72f); // body text
inline const Color ink_3 = Color::rgb(0xffffff, 0.52f); // labels, 5.5:1 on the ground
inline const Color surface = Color::rgb(0xffffff, 0.07f);
inline const Color surface_hi = Color::rgb(0xffffff, 0.13f);
inline const Color hairline = Color::rgb(0xffffff, 0.10f);
inline const Color watched = Color::rgb(0x22b365);
inline const Color imdb = Color::rgb(0xf5c518);

// The themes in Settings. Violet is the default.
inline Color panel = Color::rgb(0x1c162c); // behind the player's controls
inline constexpr const char *kThemeNames[] = {"Violet", "Crimson", "Emerald", "Black and Gold"};
constexpr int kThemeCount = 4;

inline void apply(int theme)
{
    static constexpr unsigned v[kThemeCount][5] = {
        {0x0c0b11, 0x7b5bf5, 0xa58bff, 0x3a2a8f, 0x1c162c},
        {0x14080b, 0xe5485e, 0xf0546a, 0x6e1826, 0x2c1018},
        {0x061410, 0x22a877, 0x34d098, 0x0e5a40, 0x0a2620},
        {0x000000, 0xc8942a, 0xf0b840, 0x4a3608, 0x070707}};
    const unsigned *c = v[theme >= 0 && theme < kThemeCount ? theme : 0];
    ground = Color::rgb(c[0]);
    accent = Color::rgb(c[1]);
    accent_soft = Color::rgb(c[2]);
    accent_deep = Color::rgb(c[3]);
    panel = Color::rgb(c[4]);
}

// Layout (virtual pixels).
constexpr float kRailWidth = 140.0f;  // the left navigation
constexpr float kLeft = 190.0f;       // where page content starts
constexpr float kRight = 1860.0f;     // where it ends
constexpr float kScreenW = 1920.0f;
constexpr float kScreenH = 1080.0f;

// Type sizes: nothing a person has to read is under 20.
constexpr float kLabel = 20.0f;
constexpr float kBody = 24.0f;
constexpr float kSubtitle = 28.0f;
constexpr float kHeading = 32.0f;

} // namespace sx::theme
