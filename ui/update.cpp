#include "update.hpp"

#include <algorithm>
#include <cmath>

namespace sx
{

using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::kFullUv;
using hui::gfx::Rect;
using hui::ui::text;

namespace
{

void panel(hui::gfx::DrawList &list, const Rect &r, float radius)
{
    list.shadow({r.x + 10, r.y + 30, r.w - 20, r.h - 20}, radius, 56.0f, Color::rgb(0x000000, 0.5f));
    list.bordered_rect(r, radius, Color::rgb(0x0d0b16, 0.995f), 1.5f, theme::hairline);
}

// A button's body; `weight` (0..1) is how close the cursor's ring is. The ring itself is drawn once, gliding.
void button(hui::gfx::DrawList &list, const Env &env, const Rect &r, const char *label, bool primary, float weight, Color ink)
{
    list.rounded_rect(r, 26.0f, primary ? theme::accent : Color::rgb(0xffffff, 0.055f + 0.075f * weight));
    text(list, env.fonts.semibold, label, r.cx(), r.cy() + 11.0f, 30.0f, ink, Align::center);
}

// The light around the cursor, under the buttons: over them it would tint their labels.
void glow(hui::gfx::DrawList &list, const Rect &r, bool primary)
{
    list.glow(r, 26.0f, 22.0f, theme::accent.with_alpha(primary ? 0.42f : 0.30f));
}

void ring(hui::gfx::DrawList &list, const Rect &r)
{
    list.bordered_rect(r, 26.0f, Color::rgb(0xffffff, 0.0f), 3.0f, Color::rgb(0xffffff));
}

void bar(hui::gfx::DrawList &list, const Rect &r, float progress, float clock, bool indeterminate)
{
    list.rounded_rect(r, r.h * 0.5f, Color::rgb(0xffffff, 0.12f));
    if (indeterminate)
    {
        // A short light that travels back and forth: it is working, and not stuck.
        const float w = r.w * 0.28f, pos = 0.5f - 0.5f * std::cos(clock * 2.2f);
        list.rounded_rect({r.x + (r.w - w) * pos, r.y, w, r.h}, r.h * 0.5f, theme::accent_soft);
        return;
    }
    const float w = std::max(r.h, r.w * std::clamp(progress, 0.0f, 1.0f));
    list.glow({r.x, r.y, w, r.h}, r.h * 0.5f, 14.0f, theme::accent.with_alpha(0.35f));
    list.rounded_rect({r.x, r.y, w, r.h}, r.h * 0.5f, theme::accent_soft);
}

void hint(hui::gfx::DrawList &list, const Env &env, float cx, float cy, bool select, bool back, const char *back_label)
{
    hui::ui::Hint h[2];
    int n = 0;
    if (select)
        h[n++] = {hui::ui::Button::cross, "Select"};
    if (back)
        h[n++] = {hui::ui::Button::circle, back_label};
    if (n == 0)
        return;
    hui::ui::HintLayout layout;
    layout.size = 36.0f;
    layout.text_size = 24.0f;
    layout.item_gap = 40.0f;
    layout.cy = cy;
    layout.font = &env.fonts.regular;
    const float w = hui::ui::measure_hints(env.fonts, h, n, layout);
    list.bordered_rect({cx - w * 0.5f - 34.0f, cy - 32.0f, w + 68.0f, 64.0f}, 32.0f, Color::rgb(0x0d0b16, 0.97f), 1.5f, theme::hairline);
    hui::ui::draw_hints(list, env.fonts, hui::ui::GlyphStyle::dark(), h, n, cx - w * 0.5f, false, layout);
}

} // namespace

void draw_update(hui::gfx::DrawList &list, const Env &env, const UpdateState &s, float clock, float t)
{
    using Phase = UpdateState::Phase;
    constexpr float kW = 880.0f, kPad = 48.0f, kRow = 76.0f, kGap = 12.0f;
    list.rounded_rect({0, 0, theme::kScreenW, theme::kScreenH}, 0, theme::ground.with_alpha(0.94f * t));

    const char *title = s.storage ? (s.phase == Phase::offer        ? "Free up storage"
                                     : s.phase == Phase::installing ? "Saving your settings"
                                     : s.phase == Phase::closing    ? "Freeing up storage"
                                                                    : "The storage was not freed")
                        : s.phase == Phase::offer        ? "Update available"
                        : s.phase == Phase::downloading  ? "Downloading the update"
                        : s.phase == Phase::installing   ? "Getting it ready"
                        : s.phase == Phase::closing      ? "Updating"
                        : s.phase == Phase::failed       ? "The update did not finish"
                                                         : "You are up to date";
    const bool failed = s.phase == Phase::failed;
    const hui::gfx::Font &regular = *env.fonts.regular.font;
    constexpr float kLogo = 92.0f, kText = kLogo + 32.0f, kInner = kW - 2.0f * kPad;
    // The line under the title: what it is about, in every state at the same place.
    const std::string about = s.phase == Phase::offer          ? (s.storage ? "Stremio keeps " + s.size + " of your console's storage" : "Version " + s.version + ", " + s.size)
                              : s.phase == Phase::downloading  ? "Version " + s.version
                              : s.phase == Phase::installing   ? (s.storage ? "Making a safe copy first" : "Checking the new version")
                              : s.phase == Phase::closing      ? "Stremio closes now and opens again by itself."
                              : failed                         ? "Nothing was changed."
                                                               : "Version " + s.current + " is the newest one.";
    // What is new: whole points only, as many as fit in six lines. A line and whether a point starts there.
    std::vector<std::pair<std::string, bool>> notes;
    for (const std::string &note : s.storage ? std::vector<std::string>{"This version needs less than 1 GB of it.", "Stremio closes and opens again by itself.",
                                                                        "You stay signed in."}
                                             : s.notes)
    {
        const std::vector<std::string> wrapped = regular.wrap(note, 26.0f, kInner - 28.0f);
        if (notes.size() + wrapped.size() > 6)
            break;
        for (std::size_t i = 0; i < wrapped.size(); ++i)
            notes.emplace_back(wrapped[i], i == 0);
    }
    // What went wrong, then what to do about it.
    std::vector<std::string> cause, advice;
    if (failed)
    {
        const std::size_t end = s.message.find(". ");
        cause = regular.wrap(s.message.substr(0, end == std::string::npos ? end : end + 1), 30.0f, kInner);
        if (end != std::string::npos)
            advice = regular.wrap(s.message.substr(end + 2), 26.0f, kInner);
        cause.resize(std::min<std::size_t>(cause.size(), 3));
        advice.resize(std::min<std::size_t>(advice.size(), 3));
    }
    float body = 0.0f;
    switch (s.phase)
    {
    case Phase::offer:
        body = (notes.empty() ? 0.0f : 36.0f + static_cast<float>(notes.size()) * 38.0f) + (s.test_build ? 52.0f : 0.0f) + 40.0f + 2.0f * kRow + kGap;
        break;
    case Phase::downloading: // one size for the three steps, so the window stays still from the first to the last
    case Phase::installing:
    case Phase::closing:
        body = 48.0f + 12.0f + 46.0f;
        break;
    case Phase::failed:
        body = 36.0f + 42.0f * static_cast<float>(cause.size()) + (advice.empty() ? 0.0f : 10.0f + 38.0f * static_cast<float>(advice.size())) + 40.0f + kRow;
        break;
    case Phase::current:
        body = 44.0f + kRow;
        break;
    }
    const float h = kPad + kLogo + body + kPad;
    const Rect r{(theme::kScreenW - kW) * 0.5f, (theme::kScreenH - h) * 0.5f - 34.0f, kW, h};
    list.push_opacity(t);
    list.push_transform(0.96f + 0.04f * t, r.cx(), r.cy(), 0.0f, (1.0f - t) * 12.0f);
    panel(list, r, 46.0f);

    // The mark, the title and what it is about.
    if (env.icons.logo != 0)
        list.image(env.icons.logo, {r.x + kPad, r.y + kPad, kLogo, kLogo}, kFullUv, Color::rgb(0xffffff));
    text(list, env.fonts.display, title, r.x + kPad + kText, r.y + kPad + 40.0f, 42.0f, theme::ink, Align::left, -0.8f);
    text(list, env.fonts.regular, regular.fit(about, 28.0f, kInner - kText), r.x + kPad + kText, r.y + kPad + 84.0f, 28.0f, theme::ink_2);

    const float x = r.x + kPad, w = kInner;
    float y = r.y + kPad + kLogo;
    switch (s.phase)
    {
    case Phase::offer:
    {
        if (!notes.empty())
        {
            y += 36.0f;
            for (const auto &[line, first] : notes)
            {
                if (first)
                    list.rounded_rect({x + 2.0f, y + 14.0f, 8.0f, 8.0f}, 4.0f, theme::accent_soft);
                text(list, env.fonts.regular, line, x + 28.0f, y + 27.0f, 26.0f, theme::ink_2);
                y += 38.0f;
            }
        }
        if (s.test_build)
        {
            text(list, env.fonts.regular, "Test build: this installs the published release over it.", x, y + 42.0f, 24.0f, theme::accent_soft);
            y += 52.0f;
        }
        y += 40.0f;
        const float pos = std::clamp(s.pos >= 0.0f ? s.pos : static_cast<float>(s.selected), 0.0f, 1.0f);
        const Rect at{x, y + pos * (kRow + kGap), w, kRow};
        glow(list, at, pos < 0.5f);
        button(list, env, {x, y, w, kRow}, s.storage ? "Free it up now" : "Update now", true, 1.0f - pos, Color::rgb(0xffffff));
        button(list, env, {x, y + kRow + kGap, w, kRow}, "Later", false, pos, theme::ink_2);
        ring(list, at);
        hint(list, env, r.cx(), r.y + r.h + 62.0f, true, false, "");
        break;
    }
    case Phase::downloading:
    case Phase::installing:
    case Phase::closing:
    {
        const bool download = s.phase == Phase::downloading, closing = s.phase == Phase::closing;
        bar(list, {x, y + 48.0f, w, 12.0f}, s.progress, clock, s.phase == Phase::installing);
        const float base = y + 48.0f + 12.0f + 40.0f;
        text(list, env.fonts.regular, closing ? "You don't need to press anything." : download ? s.detail.c_str() : "This takes a few seconds.", x, base, 26.0f, theme::ink_2);
        text(list, env.fonts.regular, closing ? (s.storage ? "about half a minute" : "a few seconds") : download ? s.left.c_str() : "", x + w, base, 26.0f, theme::ink_3,
             Align::right);
        hint(list, env, r.cx(), r.y + r.h + 62.0f, false, download, "Cancel");
        break;
    }
    case Phase::failed:
    case Phase::current:
    {
        y += 36.0f;
        for (const std::string &line : cause)
        {
            text(list, env.fonts.regular, line, x, y + 31.0f, 30.0f, theme::ink);
            y += 42.0f;
        }
        y += 10.0f;
        for (const std::string &line : advice)
        {
            text(list, env.fonts.regular, line, x, y + 27.0f, 26.0f, theme::ink_2);
            y += 38.0f;
        }
        const Rect at{x, r.y + r.h - kPad - kRow, w, kRow};
        glow(list, at, false);
        button(list, env, at, "Close", false, 1.0f, theme::ink);
        ring(list, at);
        hint(list, env, r.cx(), r.y + r.h + 62.0f, true, false, "");
        break;
    }
    }
    list.pop_transform();
    list.pop_opacity();
}

} // namespace sx
