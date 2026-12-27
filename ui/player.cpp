#include "player.hpp"

#include "cards.hpp"
#include "player_menu.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace sx
{

using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::Rect;
using hui::ui::text;
namespace tween = hui::tween;

namespace
{

std::string clock_text(double seconds)
{
    const long total = static_cast<long>(std::max(0.0, seconds));
    char out[24];
    if (total >= 3600)
        std::snprintf(out, sizeof(out), "%ld:%02ld:%02ld", total / 3600, total / 60 % 60, total % 60);
    else
        std::snprintf(out, sizeof(out), "%ld:%02ld", total / 60, total % 60);
    return out;
}


bool no_break_before(std::uint32_t cp)
{
    return cp == 0x3001 || cp == 0x3002 || cp == 0x3005 || cp == 0x3009 || cp == 0x300b || cp == 0x300d ||
           cp == 0x300f || cp == 0x3011 || cp == 0x30fc || cp == 0xff01 || cp == 0xff09 || cp == 0xff0c ||
           cp == 0xff0e || cp == 0xff1a || cp == 0xff1b || cp == 0xff1f || cp == 0x2026 ||
           cp == 0x0e31 || (cp >= 0x0e34 && cp <= 0x0e3a) ||
           (cp >= 0x0e47 && cp <= 0x0e4e);
}

bool no_break_after(std::uint32_t cp)
{
    return cp == 0x3008 || cp == 0x300a || cp == 0x300c || cp == 0x300e || cp == 0x3010 || cp == 0xff08 ||
           (cp >= 0x0e40 && cp <= 0x0e44);
}

// Scripts written without spaces between words: a line may break between any two of their characters.
bool breaks_anywhere(std::uint32_t cp)
{
    return (cp >= 0x3040 && cp <= 0x9fff) || (cp >= 0xac00 && cp <= 0xd7af) || (cp >= 0xf900 && cp <= 0xfaff) ||
           (cp >= 0xff00 && cp <= 0xff60) || (cp >= 0x0e00 && cp <= 0x0e7f);
}

// One subtitle line cut into lines that fit `max_width`, in logical order (each is put in display order when drawn):
// at spaces, and between characters of scripts written without them, never in front of closing punctuation.
std::vector<std::string> wrap_line(const hui::gfx::Font &font, const std::string &line, float size, float max_width)
{
    if (font.measure(line, size) <= max_width)
        return {line};
    std::vector<std::pair<std::uint32_t, std::string>> chars;
    for (std::size_t i = 0; i < line.size();)
    {
        const unsigned char lead = static_cast<unsigned char>(line[i]);
        const std::size_t n = lead < 0x80 ? 1 : (lead >> 5) == 6 ? 2 : (lead >> 4) == 14 ? 3 : (lead >> 3) == 30 ? 4 : 1;
        std::uint32_t cp = n == 1 ? lead : n == 2 ? lead & 0x1f : n == 3 ? lead & 0x0f : lead & 0x07;
        for (std::size_t k = 1; k < n && i + k < line.size(); ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(line[i + k]) & 0x3f);
        chars.emplace_back(cp, line.substr(i, n));
        i += n;
    }
    std::vector<std::string> units;
    std::string unit;
    for (std::size_t i = 0; i < chars.size(); ++i)
    {
        unit += chars[i].second;
        const std::uint32_t cp = chars[i].first;
        const bool next_ok = i + 1 >= chars.size() || !no_break_before(chars[i + 1].first);
        if (next_ok && (cp == ' ' || (breaks_anywhere(cp) && !no_break_after(cp))))
        {
            units.push_back(unit);
            unit.clear();
        }
    }
    if (!unit.empty())
        units.push_back(unit);

    const auto trimmed = [](std::string text) {
        while (!text.empty() && text.back() == ' ')
            text.pop_back();
        return text;
    };
    std::vector<std::string> out;
    std::string current;
    for (const std::string &next : units)
    {
        if (!current.empty() && font.measure(trimmed(current + next), size) > max_width)
        {
            out.push_back(trimmed(current));
            current.clear();
        }
        current += next;
    }
    if (!current.empty() || out.empty())
        out.push_back(trimmed(current));
    return out;
}

// Wrapped to two lines at most; the second is cut short with an ellipsis.
std::vector<std::string> two_lines(const hui::gfx::Font &font, const std::string &value, float size, float max_width)
{
    std::vector<std::string> lines = wrap_line(font, value, size, max_width);
    for (std::size_t k = 2; k < lines.size(); ++k)
        lines[1] += " " + lines[k];
    if (lines.size() > 2)
        lines.resize(2);
    for (std::string &line : lines)
        line = font.fit(line, size, max_width);
    return lines;
}

constexpr int kMenuCards = 5; // whole cards on screen; longer rows scroll

float menu_first(const PlayerState &state)
{
    return static_cast<float>(std::max(0, std::min(state.menu_row - kMenuCards / 2, menu_count(state) - kMenuCards)));
}

// "Greek 1  (dot)  OpenSubtitles" is a name and where it comes from: cut at the first dot.
std::pair<std::string, std::string> split_label(const std::string &label)
{
    const std::size_t dot = label.find("\xC2\xB7");
    if (dot == std::string::npos)
        return {label, ""};
    const std::size_t end = label.find_last_not_of(' ', dot == 0 ? 0 : dot - 1);
    const std::size_t next = label.find_first_not_of(' ', dot + 2);
    return {label.substr(0, end + 1), next == std::string::npos ? "" : label.substr(next)};
}

} // namespace

void draw_outlined_text(hui::gfx::DrawList &list, const hui::ui::FontRef &font, const std::string &value, float x,
                        float baseline, float size, Color colour, Align align)
{
    const float r = std::max(2.0f, size * 0.055f);
    static const float kDir[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {0.7f, 0.7f}, {-0.7f, 0.7f}, {0.7f, -0.7f}, {-0.7f, -0.7f}};
    for (const auto &d : kDir)
        text(list, font, value, x + d[0] * r, baseline + d[1] * r, size, Color::rgb(0x000000, 0.92f * colour.a), align);
    text(list, font, value, x, baseline, size, colour, align);
}

void PlayerUi::snap()
{
    controls_.snap(state.controls ? 1.0f : 0.0f);
    menu_.snap(state.menu ? 1.0f : 0.0f);
    menu_scroll_.snap(menu_first(state));
    menu_tab_ = state.menu_column;
    paused_.snap(state.paused ? 1.0f : 0.0f);
    buffering_.snap(state.buffering >= 0 ? 1.0f : 0.0f);
}

void PlayerUi::update(float dt)
{
    clock_ += dt;
    controls_.target = state.controls || state.paused || state.menu ? 1.0f : 0.0f;
    controls_.update(dt, 16.0f);
    menu_.target = state.menu ? 1.0f : 0.0f;
    menu_.update(dt, 18.0f);
    if (menu_tab_ != state.menu_column || menu_.value < 0.01f)
        menu_scroll_.snap(menu_first(state)); // another row of cards: nothing to slide from
    menu_tab_ = state.menu_column;
    menu_scroll_.target = menu_first(state);
    menu_scroll_.update(dt, 22.0f);
    paused_.target = state.paused ? 1.0f : 0.0f;
    paused_.update(dt, 20.0f);
    buffering_.target = state.buffering >= 0 ? 1.0f : 0.0f;
    buffering_.update(dt, 14.0f);
}

void PlayerUi::draw_subtitle(hui::gfx::DrawList &list) const
{
    if (state.line.empty())
        return;
    // Subtitles rise out of the way of the controls, and further for the settings bar, which previews them.
    const float raise = 150.0f * tween::smoothstep(controls_.value) + 180.0f * tween::smoothstep(menu_.value);
    std::vector<std::string> lines;
    for (std::size_t start = 0; start <= state.line.size();)
    {
        std::size_t end = state.line.find('\n', start);
        if (end == std::string::npos)
            end = state.line.size();
        lines.push_back(state.line.substr(start, end - start));
        start = end + 1;
    }
    const float size = state.sub_size == 0 ? 42.0f : state.sub_size == 2 ? 60.0f : 50.0f;
    {
        // Long lines are wrapped to fit the screen.
        std::vector<std::string> wrapped;
        for (const std::string &line : lines)
            for (std::string &part : wrap_line(*env_.fonts.semibold.font, line, size, theme::kScreenW * 0.84f))
                wrapped.push_back(std::move(part));
        lines = std::move(wrapped);
    }
    const float leading = size * 1.16f;
    float baseline = 960.0f - raise - leading * static_cast<float>(lines.size() - 1);
    for (const std::string &line : lines)
    {
        draw_outlined_text(list, env_.fonts.semibold, line, theme::kScreenW * 0.5f, baseline, size, Color::rgb(0xffffff),
                           Align::center);
        baseline += leading;
    }
}

void PlayerUi::draw_controls(hui::gfx::DrawList &list, float amount) const
{
    list.push_opacity(amount);
    list.gradient_rect({0, 0, theme::kScreenW, 240.0f}, 0, Color::rgb(0x000000, 0.72f), Color::rgb(0x000000, 0.0f));
    list.gradient_rect({0, 640.0f, theme::kScreenW, 440.0f}, 0, Color::rgb(0x000000, 0.0f), Color::rgb(0x000000, 0.86f));

    text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(state.title, 42.0f, 1500.0f), 110.0f, 108.0f, 42.0f,
         theme::ink, Align::left, -0.4f);
    if (!state.subtitle.empty())
        text(list, env_.fonts.regular, state.subtitle, 110.0f, 152.0f, 28.0f, theme::ink_2);
    list.push_opacity(1.0f - menu_.value); // the settings bar takes the place of the rest
    // How it is being decoded: hardware or software, the frame rate, what was dropped.
    if (!state.stats.empty())
        text(list, env_.fonts.regular, env_.fonts.regular.font->fit(state.stats, 22.0f, 1700.0f), 110.0f,
             state.subtitle.empty() ? 152.0f : 192.0f, 22.0f, theme::ink_3);

    // The seek bar.
    const float x = 110.0f, w = 1700.0f, y = 862.0f;
    const double duration = std::max(1.0, state.duration);
    const float played = static_cast<float>(std::clamp(state.position / duration, 0.0, 1.0));
    const float ready = static_cast<float>(std::clamp((state.position + state.buffered) / duration, 0.0, 1.0));
    list.rounded_rect({x, y, w, 8.0f}, 4.0f, Color::rgb(0xffffff, 0.22f));
    list.rounded_rect({x, y, w * std::max(ready, played), 8.0f}, 4.0f, Color::rgb(0xffffff, 0.28f));
    list.glow({x, y, w * played, 8.0f}, 4.0f, 12.0f, theme::accent.with_alpha(0.55f));
    list.rounded_rect({x, y, w * played, 8.0f}, 4.0f, theme::accent_soft);
    list.circle(x + w * played, y + 4.0f, 14.0f, Color::rgb(0xffffff));
    text(list, env_.fonts.semibold, clock_text(state.position), x, y + 56.0f, 26.0f, theme::ink);
    text(list, env_.fonts.regular, "-" + clock_text(state.duration - state.position), x + w, y + 56.0f, 26.0f, theme::ink_2,
         Align::right);

    // Tracks on the left, buttons on the right.
    // Long track names share what room the buttons leave: the shorter one
    // keeps its full name, the longer one gives way.
    const std::string audio = "Audio  " + state.audio, subs = "Subtitles  " + state.subs;
    const float budget = 740.0f;
    const float na = env_.fonts.semibold.measure(audio.c_str(), theme::kBody);
    const float ns = env_.fonts.semibold.measure(subs.c_str(), theme::kBody);
    float ma = na, ms = ns;
    if (na + ns > budget)
    {
        if (na <= budget * 0.5f)
            ms = budget - na;
        else if (ns <= budget * 0.5f)
            ma = budget - ns;
        else
            ma = ms = budget * 0.5f;
    }
    float cx = x;
    cx += draw_chip(list, env_, hui::ui::Button::triangle, audio.c_str(), cx, 1010.0f, false, ma) + 14.0f;
    cx += draw_chip(list, env_, hui::ui::Button::square, subs.c_str(), cx, 1010.0f, false, ms) + 14.0f;
    draw_chip(list, env_, hui::ui::Button::options, "Settings", cx, 1010.0f);
    hui::ui::HintLayout layout;
    layout.size = 36.0f;
    layout.text_size = 24.0f;
    layout.cy = 1010.0f;
    layout.item_gap = 34.0f;
    layout.font = &env_.fonts.regular;
    const hui::ui::Hint hints[] = {{hui::ui::Button::cross, state.paused ? "Play" : "Pause"},
                                   {hui::ui::Button::dpad, "10 s"},
                                   {hui::ui::Button::l1, "1 min", hui::ui::Button::r1},
                                   {hui::ui::Button::circle, "Stop"}};
    hui::ui::draw_hints(list, env_.fonts, hui::ui::GlyphStyle::dark(), hints, 4, x + w, true, layout);
    list.pop_opacity();
    list.pop_opacity();
}

void PlayerUi::draw_buffering(hui::gfx::DrawList &list, float amount) const
{
    list.push_opacity(amount);
    list.rounded_rect({0, 0, theme::kScreenW, theme::kScreenH}, 0, Color::rgb(0x000000, 0.38f));
    const float cx = theme::kScreenW * 0.5f, cy = 470.0f;
    list.ring(cx, cy, 52.0f, 7.0f, Color::rgb(0xffffff, 0.18f));
    list.arc(cx, cy, 55.0f, 8.0f, clock_ * 5.2f, 1.7f, theme::accent_soft);
    char label[48];
    std::snprintf(label, sizeof(label), "Buffering  %d%%", state.buffering);
    text(list, env_.fonts.semibold, label, cx, cy + 128.0f, 36.0f, theme::ink, Align::center);
    if (!state.net.empty())
        text(list, env_.fonts.regular, state.net, cx, cy + 172.0f, 26.0f, theme::ink_2, Align::center);
    list.pop_opacity();
}

void PlayerUi::draw_menu(hui::gfx::DrawList &list, float amount) const
{
    const auto &fonts = env_.fonts;
    list.push_opacity(amount);
    list.gradient_rect({0, 500.0f, theme::kScreenW, 200.0f}, 0, theme::ground.with_alpha(0.0f), theme::ground.with_alpha(0.94f));
    list.rounded_rect({0, 700.0f, theme::kScreenW, 380.0f}, 0, theme::ground.with_alpha(0.94f));
    list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, 40.0f * (1.0f - amount)); // rises into place

    // The tabs, each with what is chosen in it.
    static const char *const kSizes[] = {"Small", "Medium", "Large"};
    const std::string size = kSizes[std::clamp(state.sub_size, 0, 2)];
    const std::pair<const char *, std::string> tabs[kTabCount] = {
        {"Audio", split_label(state.audio).first},
        {"Subtitles", split_label(state.subs).first},
        {"Appearance", size + ", " + state.subtitle_delay},
        {"Info", "Stream details"}};
    const hui::ui::GlyphStyle glyphs = hui::ui::GlyphStyle::dark();
    hui::ui::draw_button(list, fonts, glyphs, hui::ui::Button::l1, 110.0f, 722.0f, 40.0f);
    hui::ui::draw_button(list, fonts, glyphs, hui::ui::Button::r1,
                         1810.0f - hui::ui::button_width(hui::ui::Button::r1, 40.0f), 722.0f, 40.0f);
    for (int i = 0; i < kTabCount; ++i)
    {
        const bool on = i == state.menu_column;
        const float x = 200.0f + 385.0f * static_cast<float>(i);
        text(list, fonts.semibold, tabs[i].first, x, 720.0f, 34.0f, on ? theme::ink : theme::ink_3);
        text(list, fonts.regular, fonts.regular.font->fit(tabs[i].second, theme::kBody, 350.0f), x, 754.0f, theme::kBody,
             on ? theme::ink_2 : theme::ink_3);
        if (on)
            list.rounded_rect({x, 772.0f, fonts.semibold.measure(tabs[i].first, 34.0f), 5.0f}, 2.5f, theme::accent_soft);
    }

    if (state.menu_column == kTabInfo)
    {
        std::vector<std::string> facts;
        for (std::string rest = state.stats; !rest.empty();)
        {
            auto [fact, more] = split_label(rest);
            facts.push_back(std::move(fact));
            rest = std::move(more);
        }
        if (!state.net.empty())
            facts.push_back(state.net);
        if (facts.empty())
            facts.push_back("Nothing to show yet");
        for (std::size_t i = 0; i < facts.size() && i < 6; ++i)
            text(list, fonts.regular, fonts.regular.font->fit(facts[i], 28.0f, 800.0f), i % 2 ? 960.0f : 110.0f,
                 838.0f + 46.0f * static_cast<float>(i / 2), 28.0f, theme::ink);
    }
    else
    {
        const std::vector<std::string> appearance = {"Small  \xC2\xB7  Subtitle size", "Medium  \xC2\xB7  Subtitle size",
                                                     "Large  \xC2\xB7  Subtitle size", "Earlier  \xC2\xB7  Subtitles 0.25 s sooner",
                                                     "Later  \xC2\xB7  Subtitles 0.25 s later"};
        const std::vector<std::string> &cards = state.menu_column == kTabAudio       ? state.audio_tracks
                                                : state.menu_column == kTabSubtitles ? state.subtitle_tracks
                                                                                     : appearance;
        const int active = state.menu_column == kTabAudio       ? state.audio_active
                           : state.menu_column == kTabSubtitles ? state.subtitle_active
                                                                : state.sub_size;
        if (cards.empty())
            text(list, fonts.regular, "No audio in this video", 110.0f, 880.0f, 28.0f, theme::ink_2);
        for (int i = 0; i < static_cast<int>(cards.size()); ++i)
        {
            // Rows longer than the screen run off its edges, which shows there is more.
            const bool focused = i == state.menu_row, on = i == active;
            const Rect r{110.0f + 345.0f * (static_cast<float>(i) - menu_scroll_.value), focused ? 802.0f : 810.0f, 320.0f, 140.0f};
            if (r.x + r.w < 0.0f || r.x > theme::kScreenW)
                continue;
            if (focused)
                list.shadow({r.x + 6.0f, r.y + 16.0f, r.w - 12.0f, r.h - 8.0f}, 18.0f, 26.0f, Color::rgb(0x000000, 0.55f));
            list.rounded_rect(r, 18.0f, focused ? Color::rgb(0xffffff) : on ? theme::accent.with_alpha(0.34f) : theme::surface_hi);
            const Color name_ink = focused ? theme::ground : theme::ink;
            const Color note_ink = focused ? theme::ground.with_alpha(0.74f) : theme::ink_2;
            const float left = r.x + 24.0f, room = r.w - 48.0f, mark = on ? 36.0f : 0.0f;
            const auto [name, note] = split_label(cards[static_cast<std::size_t>(i)]);
            // A name with nothing under it may use two lines.
            std::vector<std::string> names{name};
            if (note.empty())
                names = two_lines(*fonts.semibold.font, name, 28.0f, room - mark);
            float baseline = r.y + 52.0f;
            if (on)
            {
                const Color tick = focused ? theme::accent : theme::accent_soft;
                list.line(left, baseline - 9.0f, left + 8.0f, baseline, 3.6f, tick);
                list.line(left + 8.0f, baseline, left + 23.0f, baseline - 19.0f, 3.6f, tick);
            }
            for (const std::string &line : names)
            {
                text(list, fonts.semibold, line, left + mark, baseline, 28.0f, name_ink);
                baseline += 36.0f;
            }
            std::vector<std::string> notes;
            if (!note.empty())
                notes = two_lines(*fonts.regular.font, note, 22.0f, room);
            for (const std::string &line : notes)
            {
                text(list, fonts.regular, line, left, baseline, 22.0f, note_ink);
                baseline += 28.0f;
            }
        }
    }

    hui::ui::HintLayout layout;
    layout.size = 36.0f;
    layout.text_size = 24.0f;
    layout.cy = 1010.0f;
    layout.item_gap = 34.0f;
    layout.font = &fonts.regular;
    const hui::ui::Hint hints[] = {{hui::ui::Button::dpad, "Move"},
                                   {hui::ui::Button::cross, "Choose"},
                                   {hui::ui::Button::l1, "Tab", hui::ui::Button::r1},
                                   {hui::ui::Button::l2, "Subtitle delay", hui::ui::Button::r2},
                                   {hui::ui::Button::square, "Reset delay"},
                                   {hui::ui::Button::circle, "Close"}};
    hui::ui::draw_hints(list, fonts, glyphs, hints, 6, 110.0f, false, layout);
    list.pop_transform();
    list.pop_opacity();
}

void PlayerUi::draw(hui::gfx::DrawList &list) const
{
    if (controls_.value > 0.01f)
        draw_controls(list, controls_.value);
    if (paused_.value > 0.01f && menu_.value < 0.5f)
    {
        list.push_opacity(paused_.value * (1.0f - menu_.value));
        const float cx = theme::kScreenW * 0.5f, cy = 470.0f;
        list.shadow({cx - 90, cy - 70, 180, 180}, 90, 40, Color::rgb(0x000000, 0.4f));
        list.circle(cx, cy, 90.0f, Color::rgb(0x000000, 0.55f));
        list.ring(cx, cy, 89.0f, 2.0f, Color::rgb(0xffffff, 0.22f));
        list.rounded_rect({cx - 34.0f, cy - 36.0f, 20.0f, 72.0f}, 7.0f, Color::rgb(0xffffff, 0.96f));
        list.rounded_rect({cx + 14.0f, cy - 36.0f, 20.0f, 72.0f}, 7.0f, Color::rgb(0xffffff, 0.96f));
        list.pop_opacity();
    }
    if (buffering_.value > 0.01f)
        draw_buffering(list, buffering_.value);
    if (menu_.value > 0.01f)
        draw_menu(list, menu_.value);
    if (buffering_.value < 0.5f)
        draw_subtitle(list); // over the settings bar's shade, to judge size and delay by
}

} // namespace sx
