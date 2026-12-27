#include "player.hpp"

#include "cards.hpp"
#include "player_menu.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

constexpr float kTimelineX = 110.0f, kTimelineW = 1700.0f, kTimelineY = 800.0f, kButtonsY = 942.0f;
constexpr int kMenuRows = 7; // tracks on screen; longer lists scroll
constexpr float kRowH = 62.0f;

float menu_first(const PlayerState &state)
{
    const int tracks = menu_tracks(state);
    // The cursor may be on the settings under the list: the list then stays at its nearer end.
    const int row = std::min(state.menu_row, tracks - 1);
    return static_cast<float>(std::max(0, std::min(row - kMenuRows / 2, tracks - kMenuRows)));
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
    controls_.target = state.controls ? 1.0f : 0.0f;
    controls_.update(dt, 16.0f);
    menu_.target = state.menu ? 1.0f : 0.0f;
    menu_.update(dt, 18.0f);
    if (menu_tab_ != state.menu_column || menu_.value < 0.01f)
        menu_scroll_.snap(menu_first(state)); // another list: nothing to slide from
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
    // Subtitles rise out of the way of the controls, and aside for a menu: size and timing are judged by them.
    const float aside = tween::smoothstep(menu_.value);
    const float raise = 220.0f * tween::smoothstep(controls_.value);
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
            for (std::string &part : wrap_line(*env_.fonts.semibold.font, line, size, aside > 0.5f ? 1000.0f : theme::kScreenW * 0.84f))
                wrapped.push_back(std::move(part));
        lines = std::move(wrapped);
    }
    const float leading = size * 1.16f;
    float baseline = 960.0f - raise - leading * static_cast<float>(lines.size() - 1);
    for (const std::string &line : lines)
    {
        draw_outlined_text(list, env_.fonts.semibold, line, theme::kScreenW * 0.5f - 330.0f * aside, baseline, size, Color::rgb(0xffffff),
                           Align::center);
        baseline += leading;
    }
}

// One round button: white under the cursor with its name below, otherwise with the shortcut that does the same.
void PlayerUi::draw_button(hui::gfx::DrawList &list, int button) const
{
    static const float kX[kButtonCount] = {720.0f, 834.0f, 960.0f, 1086.0f, 1200.0f, 1538.0f, 1652.0f, 1766.0f};
    const bool on = state.focus == button;
    const float x = kX[button], y = kButtonsY, r = button == kButtonPlay ? 56.0f : 44.0f;
    const Color ink = on ? theme::ground : theme::ink, back = on ? Color::rgb(0xffffff) : Color::rgb(0x35323f, 0.9f);
    list.circle(x, y, r, back);

    constexpr float kRightAngle = 1.5708f;
    std::string label;
    hui::ui::Button shortcut = hui::ui::Button::none;
    switch (button)
    {
    case kButtonRestart:
        label = "Start over";
        list.rounded_rect({x - 15.0f, y - 14.0f, 4.0f, 28.0f}, 2.0f, ink);
        list.triangle({x - 11.0f, y - 11.0f, 26.0f, 22.0f}, ink, 0.0f, -kRightAngle);
        break;
    case kButtonBack:
    case kButtonForward:
    {
        // A turning arrow with the number of seconds in it.
        const bool forward = button == kButtonForward;
        label = forward ? "Forward 10 s" : "Back 10 s";
        list.arc(x, y, 21.0f, 3.6f, forward ? 1.0f : 0.25f, 5.03f, ink);
        list.triangle({x + (forward ? -9.0f : -5.0f), y - 26.0f, 14.0f, 13.0f}, ink, 0.0f, forward ? kRightAngle : -kRightAngle);
        text(list, env_.fonts.semibold, "10", x, y + 7.0f, 18.0f, ink, Align::center);
        break;
    }
    case kButtonPlay:
        label = state.paused ? "Play" : "Pause";
        if (state.paused)
            list.triangle({x - 15.0f, y - 18.0f, 38.0f, 36.0f}, ink, 0.0f, kRightAngle);
        else
        {
            list.rounded_rect({x - 14.0f, y - 18.0f, 10.0f, 36.0f}, 3.0f, ink);
            list.rounded_rect({x + 4.0f, y - 18.0f, 10.0f, 36.0f}, 3.0f, ink);
        }
        break;
    case kButtonNext:
        label = "Next episode";
        list.triangle({x - 15.0f, y - 11.0f, 26.0f, 22.0f}, ink, 0.0f, kRightAngle);
        list.rounded_rect({x + 11.0f, y - 14.0f, 4.0f, 28.0f}, 2.0f, ink);
        break;
    case kButtonAudio:
        label = "Audio: " + split_label(state.audio).first;
        shortcut = hui::ui::Button::triangle;
        list.rounded_rect({x - 20.0f, y - 6.0f, 12.0f, 12.0f}, 2.0f, ink);
        list.triangle({x - 21.0f, y - 9.0f, 28.0f, 18.0f}, ink, 0.0f, -kRightAngle);
        list.arc(x, y, 15.0f, 3.2f, 0.95f, 1.24f, ink);
        list.arc(x, y, 23.0f, 3.2f, 0.95f, 1.24f, ink);
        break;
    case kButtonSubtitles:
        label = "Subtitles: " + split_label(state.subs).first;
        shortcut = hui::ui::Button::square;
        list.bordered_rect({x - 20.0f, y - 15.0f, 40.0f, 30.0f}, 7.0f, ink.with_alpha(0.0f), 3.2f, ink);
        list.line(x - 11.0f, y + 6.0f, x + 2.0f, y + 6.0f, 3.2f, ink);
        list.line(x + 8.0f, y + 6.0f, x + 11.0f, y + 6.0f, 3.2f, ink);
        list.line(x - 11.0f, y - 2.0f, x - 7.0f, y - 2.0f, 3.2f, ink);
        list.line(x - 1.0f, y - 2.0f, x + 11.0f, y - 2.0f, 3.2f, ink);
        break;
    default:
        label = "Settings";
        shortcut = hui::ui::Button::options;
        list.line(x - 17.0f, y - 8.0f, x + 17.0f, y - 8.0f, 3.2f, ink);
        list.line(x - 17.0f, y + 8.0f, x + 17.0f, y + 8.0f, 3.2f, ink);
        list.circle(x + 6.0f, y - 8.0f, 6.0f, ink);
        list.circle(x - 6.0f, y + 8.0f, 6.0f, ink);
    }
    if (on)
    {
        // The three on the right end at the timeline's edge, however long the track's name is.
        const bool edge = button >= kButtonAudio;
        text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(label, 26.0f, 480.0f), edge ? 1810.0f : x, 1036.0f, 26.0f,
             theme::ink, edge ? Align::right : Align::center);
    }
    else if (shortcut != hui::ui::Button::none && state.focus < kButtonAudio)
        hui::ui::draw_button(list, env_.fonts, hui::ui::GlyphStyle::dark(), shortcut,
                             x - 0.5f * hui::ui::button_width(shortcut, 32.0f), 1026.0f, 32.0f);
}

// Where the film will jump to, above the timeline.
void PlayerUi::draw_scrub(hui::gfx::DrawList &list) const
{
    const float at = kTimelineX + kTimelineW * static_cast<float>(std::clamp(state.scrub / std::max(1.0, state.duration), 0.0, 1.0));
    const Rect r{std::clamp(at - 130.0f, kTimelineX, kTimelineX + kTimelineW - 260.0f), 640.0f, 260.0f, 126.0f};
    list.rounded_rect(r, 16.0f, Color::rgb(0x14121a, 0.94f));
    text(list, env_.fonts.semibold, clock_text(state.scrub), r.cx(), r.y + 62.0f, 52.0f, theme::ink, Align::center);
    const long by = std::lround(state.scrub - state.position);
    const std::string amount = std::labs(by) < 60 ? std::to_string(std::labs(by)) + " s" : clock_text(static_cast<double>(std::labs(by)));
    text(list, env_.fonts.regular, (by < 0 ? "-" : "+") + amount, r.cx(), r.y + 104.0f, 28.0f, theme::ink_2, Align::center);
}

void PlayerUi::draw_controls(hui::gfx::DrawList &list, float amount) const
{
    list.push_opacity(amount);
    list.gradient_rect({0, 520.0f, theme::kScreenW, 330.0f}, 0, Color::rgb(0x060509, 0.0f), Color::rgb(0x060509, 0.84f));
    list.rounded_rect({0, 850.0f, theme::kScreenW, 230.0f}, 0, Color::rgb(0x060509, 0.84f));

    // The timeline. While moving through the film it also shows the way from here to there.
    const float x = kTimelineX, w = kTimelineW, y = kTimelineY;
    const double duration = std::max(1.0, state.duration);
    const bool scrubbing = state.scrub >= 0.0;
    const float played = static_cast<float>(std::clamp(state.position / duration, 0.0, 1.0));
    const float ready = static_cast<float>(std::clamp((state.position + state.buffered) / duration, 0.0, 1.0));
    const float head = scrubbing ? static_cast<float>(std::clamp(state.scrub / duration, 0.0, 1.0)) : played;
    list.rounded_rect({x, y, w, 8.0f}, 4.0f, Color::rgb(0xffffff, 0.22f));
    list.rounded_rect({x, y, w * std::max(ready, played), 8.0f}, 4.0f, Color::rgb(0xffffff, 0.28f));
    list.rounded_rect({x, y, w * played, 8.0f}, 4.0f, theme::accent_soft);
    if (scrubbing)
        list.rounded_rect({x + w * std::min(played, head), y - 2.0f, w * std::fabs(head - played), 12.0f}, 4.0f, Color::rgb(0xffffff, 0.8f));
    list.circle(x + w * head, y + 4.0f, scrubbing ? 18.0f : 14.0f, Color::rgb(0xffffff));
    text(list, env_.fonts.semibold, clock_text(state.position), x, y + 52.0f, 26.0f, theme::ink);
    text(list, env_.fonts.regular, "-" + clock_text(state.duration - state.position), x + w, y + 52.0f, 26.0f, theme::ink_2,
         Align::right);
    if (scrubbing)
        draw_scrub(list);

    hui::ui::HintLayout layout;
    layout.size = 32.0f;
    layout.text_size = 22.0f;
    layout.cy = y + 44.0f;
    layout.item_gap = 34.0f;
    layout.font = &env_.fonts.regular;
    const hui::ui::Hint moving[] = {{hui::ui::Button::cross, "Jump now"}, {hui::ui::Button::circle, "Cancel"}};
    const hui::ui::Hint usual[] = {{hui::ui::Button::left_stick, "Move through the film"},
                                   {hui::ui::Button::l1, "1 min", hui::ui::Button::r1},
                                   {hui::ui::Button::l2, "Subtitle timing", hui::ui::Button::r2}};
    const hui::ui::Hint in_menu[] = {{hui::ui::Button::cross, "Choose"},
                                     {hui::ui::Button::l1, "Page", hui::ui::Button::r1},
                                     {hui::ui::Button::l2, "Subtitle timing", hui::ui::Button::r2},
                                     {hui::ui::Button::circle, "Close"}};
    const hui::ui::Hint *hints = scrubbing ? moving : state.menu ? in_menu : usual;
    const int count = scrubbing ? 2 : state.menu ? 4 : 3;
    hui::ui::draw_hints(list, env_.fonts, hui::ui::GlyphStyle::dark(), hints, count,
                        960.0f - 0.5f * hui::ui::measure_hints(env_.fonts, hints, count, layout), false, layout);

    text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(state.title, 36.0f, 530.0f), x, 936.0f, 36.0f, theme::ink);
    if (!state.subtitle.empty())
        text(list, env_.fonts.regular, env_.fonts.regular.font->fit(state.subtitle, 26.0f, 530.0f), x, 974.0f, 26.0f, theme::ink_2);
    for (int button = 0; button < kButtonCount; ++button)
        if (button != kButtonNext || state.has_next)
            draw_button(list, button);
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

// The menu over the audio, subtitles or settings button: tracks, then what is changed with left and right.
void PlayerUi::draw_menu(hui::gfx::DrawList &list, float amount) const
{
    const auto &fonts = env_.fonts;
    const std::vector<std::string> none;
    const std::vector<std::string> &tracks = state.menu_column == kTabAudio       ? state.audio_tracks
                                             : state.menu_column == kTabSubtitles ? state.subtitle_tracks
                                                                                  : none;
    const int active = state.menu_column == kTabAudio ? state.audio_active : state.subtitle_active;
    const int total = static_cast<int>(tracks.size()), settings = menu_count(state) - total;

    // How it is being decoded, and the download: only in the settings menu.
    std::vector<std::string> facts;
    if (state.menu_column == kTabSettings)
    {
        for (std::string rest = state.stats; !rest.empty();)
        {
            auto [fact, more] = split_label(rest);
            facts.push_back(std::move(fact));
            rest = std::move(more);
        }
        if (!state.net.empty())
            facts.push_back(state.net);
    }

    const float list_h = kRowH * static_cast<float>(std::min(total, kMenuRows));
    const bool rule = settings > 0 && (total > 0 || !facts.empty());
    const float h = 28.0f + list_h + kRowH * static_cast<float>(settings) + (rule ? 21.0f : 0.0f) + 38.0f * static_cast<float>(facts.size()) +
                    (menu_count(state) == 0 ? kRowH : 0.0f);
    const Rect panel{1190.0f, 770.0f - h, 620.0f, h};
    const float left = panel.x + 14.0f, width = panel.w - 28.0f;

    list.push_opacity(amount);
    list.push_transform(0.96f + 0.04f * amount, panel.x + panel.w, panel.y + panel.h, 0.0f, 0.0f); // grows from its button
    list.shadow({panel.x + 10.0f, panel.y + 24.0f, panel.w - 20.0f, panel.h - 16.0f}, 18.0f, 40.0f, Color::rgb(0x000000, 0.5f));
    list.rounded_rect(panel, 18.0f, Color::rgb(0x14121b));

    if (menu_count(state) == 0)
        text(list, fonts.regular, "No audio in this video", left + 20.0f, panel.y + 54.0f, 27.0f, theme::ink_2);
    list.push_clip({panel.x, panel.y + 14.0f, panel.w, list_h});
    for (int i = 0; i < total; ++i)
    {
        const Rect r{left, panel.y + 14.0f + kRowH * (static_cast<float>(i) - menu_scroll_.value), width, kRowH};
        if (r.y + r.h < panel.y || r.y > panel.y + 14.0f + list_h)
            continue;
        const bool focused = i == state.menu_row, on = i == active;
        if (focused)
            list.rounded_rect(r, 14.0f, Color::rgb(0xffffff));
        const Color mark = on ? (focused ? theme::accent : theme::accent_soft) : (focused ? theme::ground : theme::ink).with_alpha(0.42f);
        list.ring(r.x + 34.0f, r.cy(), 12.0f, 2.6f, mark);
        if (on)
            list.circle(r.x + 34.0f, r.cy(), 6.0f, mark);
        const auto [name, note] = split_label(tracks[static_cast<std::size_t>(i)]);
        // The name keeps its room, the note gives way.
        const auto &face = on || focused ? fonts.semibold : fonts.regular;
        const float room = r.w - 62.0f - 20.0f;
        const std::string shown = face.font->fit(name, 27.0f, note.empty() ? room : room * 0.62f);
        text(list, face, shown, r.x + 62.0f, r.cy() + 9.0f, 27.0f, focused ? theme::ground : theme::ink);
        if (!note.empty())
            text(list, fonts.regular, fonts.regular.font->fit(note, 22.0f, room - face.measure(shown, 27.0f) - 20.0f), r.x + r.w - 20.0f,
                 r.cy() + 8.0f, 22.0f, focused ? theme::ground.with_alpha(0.74f) : theme::ink_2, Align::right);
    }
    list.pop_clip();

    float y = panel.y + 14.0f + list_h;
    const auto draw_rule = [&] {
        list.rounded_rect({left + 20.0f, y + 10.0f, width - 40.0f, 1.0f}, 0.0f, Color::rgb(0xffffff, 0.16f));
        y += 21.0f;
    };
    if (rule && total > 0)
        draw_rule();
    static const char *const kSizes[] = {"Small", "Medium", "Large"};
    for (int k = 0; k < settings; ++k, y += kRowH)
    {
        const bool focused = total + k == state.menu_row;
        const Rect r{left, y, width, kRowH};
        if (focused)
            list.rounded_rect(r, 14.0f, Color::rgb(0xffffff));
        const Color ink = focused ? theme::ground : theme::ink, soft = ink.with_alpha(0.7f);
        const std::string name = k == kSetSize ? "Subtitle size" : k == kSetTiming ? "Subtitle timing" : "Autoplay next episode";
        const std::string value = k == kSetSize     ? kSizes[std::clamp(state.sub_size, 0, 2)]
                                  : k == kSetTiming ? state.subtitle_delay
                                  : state.autoplay  ? "On"
                                                    : "Off";
        text(list, fonts.regular, name, r.x + 20.0f, r.cy() + 9.0f, 27.0f, ink);
        const float mid = r.x + r.w - 126.0f;
        text(list, fonts.semibold, value, mid, r.cy() + 9.0f, 27.0f, ink, Align::center);
        for (const float side : {-1.0f, 1.0f})
        {
            const float tip = mid + side * 96.0f;
            list.line(tip, r.cy(), tip - side * 8.0f, r.cy() - 9.0f, 3.2f, soft);
            list.line(tip, r.cy(), tip - side * 8.0f, r.cy() + 9.0f, 3.2f, soft);
        }
    }
    if (rule && total == 0)
        draw_rule();
    for (const std::string &fact : facts)
    {
        text(list, fonts.regular, fonts.regular.font->fit(fact, 23.0f, width - 40.0f), left + 20.0f, y + 27.0f, 23.0f, theme::ink_2);
        y += 38.0f;
    }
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
    if (buffering_.value < 0.5f && state.scrub < 0.0)
        draw_subtitle(list); // over the shade
}

} // namespace sx
