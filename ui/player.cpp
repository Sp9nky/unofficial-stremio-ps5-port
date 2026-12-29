#include "video_fit.hpp"
#include <ctime>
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

constexpr float kTimelineX = 110.0f, kTimelineW = 1700.0f, kTimelineY = 862.0f, kButtonsY = 970.0f;
constexpr int kMenuRows = 7; // tracks on screen; longer lists scroll
constexpr float kRowH = 58.0f;
constexpr float kMenuBottom = 808.0f, kMenuRight = 1810.0f;
// "Skip intro" and the next episode: dark glass at the bottom right, clear of the edge (approved mock-up:
// tools/mockups/skip.py, A). With the buttons up they rise above the timeline, in line with
// its end.
constexpr float kOfferRight = 1860.0f, kOfferIn = 50.0f, kOfferBottom = 984.0f, kOfferRise = 162.0f, kNextW = 660.0f;

// The menu's left edge: the subtitles have a second column.
float menu_left(const PlayerState &state)
{
    return state.menu_column == kTabSubtitles ? 990.0f : 1190.0f;
}

float menu_first(const PlayerState &state)
{
    const int tracks = menu_tracks(state);
    return static_cast<float>(std::max(0, std::min(state.menu_row - kMenuRows / 2, tracks - kMenuRows)));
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

Color PlayerUi::shade(float alpha) const
{
    return hui::gfx::mix(palette_.deep, Color::rgb(0x000000), 0.35f).with_alpha(alpha);
}

Color PlayerUi::raised(float alpha) const
{
    return hui::gfx::mix(palette_.deep, palette_.light, 0.22f).with_alpha(alpha);
}

void PlayerUi::snap()
{
    palette_ = state.palette;
    controls_.snap(state.controls ? 1.0f : 0.0f);
    menu_.snap(state.menu ? 1.0f : 0.0f);
    menu_scroll_.snap(menu_first(state));
    menu_tab_ = state.menu_column;
    focus_button_ = state.focus;
    focus_.snap(1.0f);
    paused_.snap(state.paused ? 1.0f : 0.0f);
    buffering_.snap(state.buffering >= 0 ? 1.0f : 0.0f);
    skip_.snap(state.offer == PlayerState::Offer::skip_intro ? 1.0f : 0.0f);
    next_.snap(state.offer == PlayerState::Offer::next_episode ? 1.0f : 0.0f);
}

void PlayerUi::update(float dt)
{
    clock_ += dt;
    palette_ = mix(palette_, state.palette, 1.0f - std::exp(-dt * 7.0f));
    controls_.target = state.controls ? 1.0f : 0.0f;
    controls_.update(dt, 16.0f);
    menu_.target = state.menu ? 1.0f : 0.0f;
    menu_.update(dt, 18.0f);
    if (menu_tab_ != state.menu_column || menu_.value < 0.01f)
        menu_scroll_.snap(menu_first(state)); // another list: nothing to slide from
    if (menu_tab_ != state.menu_column)
        menu_.value = std::min(menu_.value, 0.4f); // and it opens anew over its own button
    if (focus_button_ != state.focus)
        focus_.snap(0.0f);
    focus_button_ = state.focus;
    focus_.target = 1.0f;
    focus_.update(dt, 26.0f);
    menu_tab_ = state.menu_column;
    menu_scroll_.target = menu_first(state);
    menu_scroll_.update(dt, 22.0f);
    paused_.target = state.paused ? 1.0f : 0.0f;
    paused_.update(dt, 20.0f);
    if (state.buffering >= 0)
        buffered_percent_ = state.buffering; // stays while the circle fades out
    buffering_.target = state.buffering >= 0 ? 1.0f : 0.0f;
    buffering_.update(dt, 14.0f);
    skip_.target = state.offer == PlayerState::Offer::skip_intro ? 1.0f : 0.0f;
    skip_.update(dt, 16.0f);
    next_.target = state.offer == PlayerState::Offer::next_episode ? 1.0f : 0.0f;
    next_.update(dt, 16.0f);
}

void PlayerUi::draw_subtitle(hui::gfx::DrawList &list) const
{
    if (state.line.empty())
        return;
    // Subtitles rise out of the way of the controls, and aside for what is at the right: a menu (size and timing are judged
    // by them), "Skip intro" or the next episode.
    const float aside = tween::smoothstep(std::max({menu_.value, next_.value, skip_.value}));
    const float right = menu_.value > 0.01f && menu_.value >= std::max(next_.value, skip_.value) ? menu_left(state)
                        : next_.value >= skip_.value ? kOfferRight - kOfferIn * controls_.value - kNextW : kOfferRight - kOfferIn * controls_.value - skip_width();
    const float room = right - 30.0f - kTimelineX;
    const float raise = 156.0f * tween::smoothstep(controls_.value);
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
            for (std::string &part : wrap_line(*env_.fonts.semibold.font, line, size, aside > 0.5f ? room : theme::kScreenW * 0.84f))
                wrapped.push_back(std::move(part));
        lines = std::move(wrapped);
    }
    const float leading = size * 1.16f;
    float baseline = 960.0f - raise - leading * static_cast<float>(lines.size() - 1);
    for (const std::string &line : lines)
    {
        draw_outlined_text(list, env_.fonts.semibold, line, theme::kScreenW * 0.5f + (kTimelineX + room * 0.5f - theme::kScreenW * 0.5f) * aside, baseline, size, Color::rgb(0xffffff),
                           Align::center);
        baseline += leading;
    }
}

// One round button: white under the cursor, with its name below. A badge shows the controller button that does the same.
void PlayerUi::draw_button(hui::gfx::DrawList &list, int button) const
{
    static const float kX[kButtonCount] = {776.0f, 862.0f, 960.0f, 1058.0f, 1144.0f, 1494.0f, 1588.0f, 1682.0f, 1776.0f};
    const bool on = state.focus == button;
    // A film, or the last episode, has no next one to balance "start over", which goes to the left corner instead.
    const float x = button == kButtonRestart && !state.series ? 144.0f : kX[button], y = kButtonsY, r = button == kButtonPlay ? 42.0f : 34.0f;
    const Color ink = on ? theme::ground : theme::ink, back = on ? Color::rgb(0xffffff) : raised(0.92f);
    list.circle(x, y, on ? r * (0.86f + 0.14f * focus_.value) : r, back);
    list.push_transform(0.78f, x, y, 0.0f, 0.0f); // the icons are drawn for a radius of 44

    constexpr float kRightAngle = 1.5708f;
    std::string label;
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
    case kButtonAspect:
        label = std::string("Aspect: ") + aspect_name(state.aspect);
        list.bordered_rect({x - 20.0f, y - 14.0f, 40.0f, 28.0f}, 5.0f, Color::rgb(0x000000, 0.0f), 3.0f, ink);
        break;
    case kButtonVolume:
        label = "Volume " + std::to_string(state.volume) + "%";
        for (int i = 0; i < 4; ++i)
        {
            const float h = 10.0f + 9.0f * static_cast<float>(i);
            list.rounded_rect({x - 19.0f + 11.0f * static_cast<float>(i), y + 18.0f - h, 7.0f, h}, 2.0f, ink);
        }
        break;
    case kButtonAudio:
        label = "Audio: " + split_label(state.audio).first;
        list.rounded_rect({x - 20.0f, y - 6.0f, 12.0f, 12.0f}, 2.0f, ink);
        list.triangle({x - 21.0f, y - 9.0f, 28.0f, 18.0f}, ink, 0.0f, -kRightAngle);
        list.arc(x, y, 15.0f, 3.2f, 0.95f, 1.24f, ink);
        list.arc(x, y, 23.0f, 3.2f, 0.95f, 1.24f, ink);
        break;
    default:
        label = "Subtitles: " + split_label(state.subs).first;
        list.bordered_rect({x - 20.0f, y - 15.0f, 40.0f, 30.0f}, 7.0f, ink.with_alpha(0.0f), 3.2f, ink);
        list.line(x - 11.0f, y + 6.0f, x + 2.0f, y + 6.0f, 3.2f, ink);
        list.line(x + 8.0f, y + 6.0f, x + 11.0f, y + 6.0f, 3.2f, ink);
        list.line(x - 11.0f, y - 2.0f, x - 7.0f, y - 2.0f, 3.2f, ink);
        list.line(x - 1.0f, y - 2.0f, x + 11.0f, y - 2.0f, 3.2f, ink);
        break;
    }
    list.pop_transform();
    if (button == kButtonVolume && state.volume_open)
    {
        // The slider: the fill rises with the loudness, the line marks the film's own (100%).
        const Rect panel{x - 52.0f, 560.0f, 104.0f, 350.0f};
        const float top = panel.y + 74.0f, height = 250.0f;
        const float filled = height * static_cast<float>(std::clamp(state.volume, 0, 200)) / 200.0f;
        list.rounded_rect(panel, 20.0f, shade(0.96f));
        text(list, env_.fonts.semibold, std::to_string(state.volume) + "%", x, panel.y + 46.0f, 28.0f, theme::ink,
             Align::center);
        list.rounded_rect({x - 7.0f, top, 14.0f, height}, 7.0f, raised(1.0f));
        if (filled > 0.0f)
            list.rounded_rect({x - 7.0f, top + height - filled, 14.0f, filled}, 7.0f, Color::rgb(0xffffff));
        list.line(x - 18.0f, top + height * 0.5f, x + 18.0f, top + height * 0.5f, 2.0f, theme::ink_2);
        list.circle(x, top + height - filled, 15.0f, Color::rgb(0xffffff));
    }
    if (button >= kButtonAudio)
    {
        const float bx = x + 24.0f, by = y + 24.0f;
        list.circle(bx, by, 18.0f, Color::rgb(0x0b0a10));
        if (button == kButtonAudio)
            list.triangle({bx - 9.0f, by - 9.5f, 18.0f, 16.0f}, Color::rgb(0x4fd8b8), 2.8f);
        else
            list.bordered_rect({bx - 7.5f, by - 7.5f, 15.0f, 15.0f}, 1.5f, Color::rgb(0xe59ad6, 0.0f), 2.8f, Color::rgb(0xe59ad6));
    }
    if (on)
    {
        // The two on the right end at the timeline's edge, however long the track's name is.
        const bool edge = button >= kButtonAudio;
        text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(label, 24.0f, 480.0f), edge ? 1810.0f : x, 1042.0f, 24.0f,
             theme::ink, edge ? Align::right : Align::center);
    }
}

// Where the film will jump to, above the timeline.
void PlayerUi::draw_scrub(hui::gfx::DrawList &list) const
{
    const float at = kTimelineX + kTimelineW * static_cast<float>(std::clamp(state.scrub / std::max(1.0, state.duration), 0.0, 1.0));
    const Rect r{std::clamp(at - 130.0f, kTimelineX, kTimelineX + kTimelineW - 260.0f), kTimelineY - 160.0f, 260.0f, 126.0f};
    list.rounded_rect(r, 16.0f, shade(0.94f));
    text(list, env_.fonts.semibold, clock_text(state.scrub), r.cx(), r.y + 62.0f, 52.0f, theme::ink, Align::center);
    const long by = std::lround(state.scrub - state.position);
    const std::string amount = std::labs(by) < 60 ? std::to_string(std::labs(by)) + " s" : clock_text(static_cast<double>(std::labs(by)));
    text(list, env_.fonts.regular, (by < 0 ? "-" : "+") + amount, r.cx(), r.y + 104.0f, 28.0f, theme::ink_2, Align::center);
}

// The title at the top left: its logo, or its name, and the episode under it.
void PlayerUi::draw_name(hui::gfx::DrawList &list) const
{
    const float x = kTimelineX, w = kTimelineW;
    const bool logo = state.logo != 0 && state.logo_uv.w > 0.0f;
    list.gradient_rect({0, 0, theme::kScreenW, logo ? 280.0f : 216.0f}, 0, shade(0.82f), shade(0.0f));
    float under = 125.0f;
    if (logo)
    {
        const float lw = state.logo_uv.w * 840.0f, lh = state.logo_uv.h * 225.0f, k = std::min(430.0f / lw, 112.0f / lh); // gl/art.cpp
        list.image(state.logo, {x, 52.0f, lw * k, lh * k}, state.logo_uv, Color::rgb(0xffffff));
        under = 52.0f + lh * k + 44.0f;
    }
    else
        text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(state.title, 34.0f, w), x, 88.0f, 34.0f, theme::ink);
    if (!state.subtitle.empty())
        text(list, env_.fonts.regular, env_.fonts.regular.font->fit(state.subtitle, 25.0f, w), x, under, 25.0f, theme::ink_2);
}

void PlayerUi::draw_controls(hui::gfx::DrawList &list, float amount) const
{
    list.push_opacity(amount);
    list.gradient_rect({0, 600.0f, theme::kScreenW, 300.0f}, 0, shade(0.0f), shade(0.86f));
    list.bordered_rect({70.0f, 826.0f, 1780.0f, 240.0f}, 48.0f, theme::panel.with_alpha(0.92f), 1.5f, theme::hairline);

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
    text(list, env_.fonts.semibold, clock_text(state.position) + " / " + clock_text(state.duration), x, y + 46.0f, 25.0f, theme::ink);
    // When the film will end by the clock, and how much is left.
    const double left = std::max(0.0, state.duration - state.position);
    std::string ending = clock_text(left) + " left";
    const std::time_t at_end = std::time(nullptr) + static_cast<std::time_t>(left);
    std::tm tm{};
    char hm[8];
    if (state.duration > 0.0 && localtime_r(&at_end, &tm) && std::strftime(hm, sizeof(hm), "%H:%M", &tm))
        ending = std::string("Ends at ") + hm + "  \u2022  " + ending;
    text(list, env_.fonts.regular, ending, x + w, y + 46.0f, 25.0f, theme::ink_2, Align::right);
    if (scrubbing)
        draw_scrub(list);

    if (scrubbing)
    {
        hui::ui::HintLayout layout;
        layout.size = 32.0f;
        layout.text_size = 22.0f;
        layout.cy = y + 38.0f;
        layout.item_gap = 34.0f;
        layout.font = &env_.fonts.regular;
        const hui::ui::Hint hints[] = {{hui::ui::Button::cross, "Jump now"}, {hui::ui::Button::circle, "Cancel"}};
        hui::ui::draw_hints(list, env_.fonts, hui::ui::GlyphStyle::dark(), hints, 2,
                            960.0f - 0.5f * hui::ui::measure_hints(env_.fonts, hints, 2, layout), false, layout);
    }
    draw_name(list);
    for (int button = 0; button < kButtonCount; ++button)
        if (button != kButtonNext || state.has_next)
            draw_button(list, button);
    list.ring(960.0f, kButtonsY, 46.0f, 4.0f, theme::accent_soft); // round play / pause
    list.pop_opacity();
}

void PlayerUi::draw_buffering(hui::gfx::DrawList &list, float amount) const
{
    list.push_opacity(amount);
    list.rounded_rect({0, 0, theme::kScreenW, theme::kScreenH}, 0, Color::rgb(0x000000, 0.38f));
    const float cx = theme::kScreenW * 0.5f, cy = 470.0f;
    list.ring(cx, cy, 52.0f, 7.0f, Color::rgb(0xffffff, 0.18f));
    list.arc(cx, cy, 55.0f, 8.0f, clock_ * 5.2f, 1.7f, palette_.ring);
    char label[48];
    std::snprintf(label, sizeof(label), "Buffering  %d%%", buffered_percent_);
    text(list, env_.fonts.semibold, label, cx, cy + 128.0f, 36.0f, theme::ink, Align::center);
    if (!state.net.empty())
        text(list, env_.fonts.regular, state.net, cx, cy + 172.0f, 26.0f, theme::ink_2, Align::center);
    list.pop_opacity();
}

// The menu over the audio or subtitles button. Subtitles have their size and timing in a column beside them.
void PlayerUi::draw_menu(hui::gfx::DrawList &list, float amount) const
{
    const auto &fonts = env_.fonts;
    const bool subtitles = state.menu_column == kTabSubtitles;
    const std::vector<std::string> &tracks = subtitles ? state.subtitle_tracks : state.audio_tracks;
    const int active = subtitles ? state.subtitle_active : state.audio_active;
    const int total = static_cast<int>(tracks.size());

    const float list_h = kRowH * static_cast<float>(subtitles ? kMenuRows : std::clamp(total, 1, kMenuRows));
    const float h = list_h + 28.0f, x = menu_left(state);
    const Rect panel{x, kMenuBottom - h, kMenuRight - x, h};
    const float left = panel.x + 14.0f, width = subtitles ? 510.0f : panel.w - 28.0f;

    list.push_opacity(amount);
    list.push_transform(0.96f + 0.04f * amount, panel.x + panel.w, panel.y + panel.h, 0.0f, 0.0f); // grows from its button
    list.shadow({panel.x + 10.0f, panel.y + 24.0f, panel.w - 20.0f, panel.h - 16.0f}, 18.0f, 40.0f, Color::rgb(0x000000, 0.5f));
    list.rounded_rect(panel, 18.0f, shade(1.0f));

    // The ring in front of a choice, filled for the one in use.
    const auto draw_radio = [&](const Rect &r, bool on, bool focused) {
        const Color mark = on ? (focused ? hui::gfx::mix(palette_.ring, Color::rgb(0x000000), 0.45f) : palette_.ring) : (focused ? theme::ground : theme::ink).with_alpha(0.42f);
        list.ring(r.x + 32.0f, r.cy(), 12.0f, 2.6f, mark);
        if (on)
            list.circle(r.x + 32.0f, r.cy(), 6.0f, mark);
    };

    if (total == 0)
        text(list, fonts.regular, "No audio in this video", left + 20.0f, panel.y + 52.0f, 26.0f, theme::ink_2);
    list.push_clip({panel.x, panel.y + 14.0f, panel.w, list_h});
    for (int i = 0; i < total; ++i)
    {
        const Rect r{left, panel.y + 14.0f + kRowH * (static_cast<float>(i) - menu_scroll_.value), width, kRowH};
        if (r.y + r.h < panel.y || r.y > panel.y + 14.0f + list_h)
            continue;
        const bool focused = i == state.menu_row && !state.menu_side, on = i == active;
        if (focused)
            list.rounded_rect(r, 13.0f, Color::rgb(0xffffff));
        draw_radio(r, on, focused);
        const auto [name, note] = split_label(tracks[static_cast<std::size_t>(i)]);
        // The name keeps its room, the note gives way.
        const auto &face = on || focused ? fonts.semibold : fonts.regular;
        const float room = r.w - 60.0f - 18.0f;
        const std::string shown = face.font->fit(name, 26.0f, note.empty() ? room : room * 0.62f);
        text(list, face, shown, r.x + 60.0f, r.cy() + 9.0f, 26.0f, focused ? theme::ground : theme::ink);
        if (!note.empty())
            text(list, fonts.regular, fonts.regular.font->fit(note, 21.0f, room - face.measure(shown, 26.0f) - 20.0f), r.x + r.w - 18.0f,
                 r.cy() + 7.0f, 21.0f, focused ? theme::ground.with_alpha(0.74f) : theme::ink_2, Align::right);
    }
    list.pop_clip();

    if (subtitles)
    {
        static const char *const kNames[kSideCount] = {"Small", "Medium", "Large", "Earlier", "Later", "Reset"};
        const float sx = panel.x + 552.0f, sw = 254.0f;
        list.rounded_rect({panel.x + 538.0f, panel.y + 24.0f, 1.0f, panel.h - 48.0f}, 0.0f, Color::rgb(0xffffff, 0.16f));
        text(list, fonts.semibold, "Size", sx + 18.0f, panel.y + 38.0f, 23.0f, theme::ink_2);
        text(list, fonts.semibold, "Timing", sx + 18.0f, panel.y + 248.0f, 23.0f, theme::ink_2);
        text(list, fonts.semibold, state.subtitle_delay, sx + sw - 18.0f, panel.y + 248.0f, 23.0f, theme::ink, Align::right);
        for (int i = 0; i < kSideCount; ++i)
        {
            const bool sizes = i <= kSideLarge, focused = state.menu_side && i == state.menu_side_row, on = sizes && i == state.sub_size;
            const Rect r{sx, panel.y + (sizes ? 52.0f : 112.0f) + 50.0f * static_cast<float>(i), sw, 50.0f};
            if (focused)
                list.rounded_rect(r, 13.0f, Color::rgb(0xffffff));
            if (sizes)
                draw_radio(r, on, focused);
            text(list, on || focused ? fonts.semibold : fonts.regular, kNames[i], r.x + (sizes ? 60.0f : 18.0f), r.cy() + 9.0f, 26.0f,
                 focused ? theme::ground : theme::ink);
        }
    }
    list.pop_transform();
    list.pop_opacity();
}

// `cursor`: the buttons are up and it is on this.
static void offer_panel(hui::gfx::DrawList &list, const Rect &r, float radius, bool cursor, Color back)
{
    list.shadow(r, radius, 30.0f, Color::rgb(0x000000, 0.35f));
    list.bordered_rect(r, radius, back, cursor ? 3.0f : 1.5f, Color::rgb(0xffffff, cursor ? 1.0f : 0.16f));
}

// Faded while Cross is for another button.
void PlayerUi::draw_offer_cross(hui::gfx::DrawList &list, float x, float cy, float size) const
{
    list.push_opacity(offer_has_cross(state) || state.offer == PlayerState::Offer::none ? 1.0f : 0.35f);
    hui::ui::draw_button(list, env_.fonts, hui::ui::GlyphStyle::dark(), hui::ui::Button::cross, x, cy, size);
    list.pop_opacity();
}

float PlayerUi::skip_width() const
{
    return 24.0f + 42.0f + 18.0f + env_.fonts.semibold.measure("Skip intro", 30.0f) + 34.0f;
}

void PlayerUi::draw_skip_intro(hui::gfx::DrawList &list, float amount) const
{
    const float w = skip_width();
    const Rect r{kOfferRight - kOfferIn * controls_.value - w, kOfferBottom - kOfferRise * controls_.value - 84.0f, w, 84.0f};
    list.push_opacity(amount);
    list.push_transform(1.0f, r.cx(), r.cy(), 0.0f, (1.0f - amount) * 18.0f);
    offer_panel(list, r, 42.0f, state.controls && state.focus == kFocusOffer, shade(0.80f));
    draw_offer_cross(list, r.x + 24.0f, r.cy(), 42.0f);
    text(list, env_.fonts.semibold, "Skip intro", r.x + 84.0f, r.cy() + 10.5f, 30.0f, theme::ink);
    list.pop_transform();
    list.pop_opacity();
}

void PlayerUi::draw_next_episode(hui::gfx::DrawList &list, float amount) const
{
    const hui::ui::Fonts &fonts = env_.fonts;
    const Rect r{kOfferRight - kOfferIn * controls_.value - kNextW, kOfferBottom - kOfferRise * controls_.value - 240.0f, kNextW, 240.0f};
    list.push_opacity(amount);
    list.push_transform(1.0f, r.cx(), r.cy(), 0.0f, (1.0f - amount) * 18.0f);
    offer_panel(list, r, 30.0f, state.controls && state.focus == kFocusOffer, shade(0.80f));
    const Rect picture{r.x + 22.0f, r.y + 22.0f, 248.0f, 140.0f};
    if (state.next_thumb != 0)
        list.image(state.next_thumb, picture, hui::gfx::kFullUv, Color::rgb(0xffffff), 16.0f);
    else
        list.gradient_rect(picture, 16.0f, raised(1.0f), shade(1.0f));
    const float x = picture.x + picture.w + 26.0f;
    text(list, fonts.regular, "Next episode", x, r.y + 58.0f, 22.0f, theme::ink_2);
    text(list, fonts.semibold, fonts.semibold.font->fit(state.next_title, 32.0f, r.x + r.w - 26.0f - x), x, r.y + 102.0f, 32.0f, theme::ink);
    text(list, fonts.regular, state.next_number, x, r.y + 140.0f, 23.0f, theme::ink_2);
    const hui::ui::GlyphStyle dark = hui::ui::GlyphStyle::dark();
    const float cy = r.y + 200.0f;
    draw_offer_cross(list, r.x + 22.0f, cy, 36.0f);
    const float w = text(list, fonts.semibold, "Play now", r.x + 70.0f, cy + 8.5f, 24.0f, theme::ink);
    hui::ui::draw_button(list, fonts, dark, hui::ui::Button::circle, r.x + 70.0f + w + 50.0f, cy, 36.0f);
    text(list, fonts.regular, "Keep watching", r.x + 70.0f + w + 98.0f, cy + 8.5f, 24.0f, theme::ink_2);
    list.pop_transform();
    list.pop_opacity();
}

void PlayerUi::draw(hui::gfx::DrawList &list) const
{
    if (controls_.value > 0.01f)
        draw_controls(list, controls_.value);
    if (skip_.value > 0.01f)
        draw_skip_intro(list, skip_.value);
    if (next_.value > 0.01f)
        draw_next_episode(list, next_.value);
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
