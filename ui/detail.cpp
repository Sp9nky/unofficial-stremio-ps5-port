#include "detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sx
{

using hui::Action;
using hui::Direction;
using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::kFullUv;
using hui::gfx::Rect;
using hui::ui::text;
namespace tween = hui::tween;

namespace
{

constexpr Rect kPanel{1040.0f, 84.0f, 820.0f, 912.0f};
constexpr float kListTop = 214.0f;
constexpr float kEpisodeH = 116.0f;
constexpr float kEpisodePitch = 128.0f;
constexpr float kStreamH = 124.0f;
constexpr float kStreamPitch = 136.0f;
constexpr float kListViewH = 770.0f;
// The streams start under their two pickers.
constexpr float kPickerTop = 112.0f;
constexpr float kPickerH = 72.0f;
constexpr float kStreamTop = 204.0f;
constexpr float kStreamViewH = 780.0f;
constexpr float kMenuRowH = 66.0f;
constexpr int kMenuRows = 9; // seen at once; more scroll

Rect picker_rect(int picker)
{
    return picker == 0 ? Rect{kPanel.x + 28.0f, kPickerTop, 446.0f, kPickerH}
                       : Rect{kPanel.x + 486.0f, kPickerTop, 306.0f, kPickerH};
}

} // namespace

Rect Detail::episode_rect(int index, bool final_position) const
{
    const float scroll = final_position ? episode_scroll_.position.target : episode_scroll_.offset();
    return {kPanel.x + 28.0f, kListTop + static_cast<float>(index) * kEpisodePitch - scroll, kPanel.w - 56.0f,
            kEpisodeH};
}

Rect Detail::stream_rect(int index, bool final_position) const
{
    const float scroll = final_position ? stream_scroll_.position.target : stream_scroll_.offset();
    return {kPanel.x + 28.0f, kStreamTop + static_cast<float>(index) * kStreamPitch - scroll, kPanel.w - 56.0f,
            kStreamH};
}

Rect Detail::focus_rect(bool final_position) const
{
    if (mode_ == Mode::episodes)
        return episode_rect(episode_, final_position);
    return picker_ >= 0 ? picker_rect(picker_) : stream_rect(stream_, final_position);
}

const StreamFilter &Detail::filter(int picker) const
{
    return picker == 0 ? content_->addon_filter : content_->quality_filter;
}

void Detail::move_menu(int row)
{
    const auto &options = filter(picker_).options;
    menu_row_ = std::clamp(row, 0, std::max(0, static_cast<int>(options.size()) - 1));
    menu_name_ = options.empty() ? std::string() : options[static_cast<std::size_t>(menu_row_)].first;
    const float y = static_cast<float>(menu_row_) * kMenuRowH;
    menu_scroll_.reveal(y, y + kMenuRowH, kMenuRowH * kMenuRows, 0.0f);
}

void Detail::open_menu(int picker)
{
    if (!menu_open_)
        from_list_ = picker_ < 0;
    picker_ = picker;
    menu_open_ = true;
    menu_scroll_.position.snap(0.0f);
    move_menu(filter(picker_).active);
    menu_scroll_.position.snap(menu_scroll_.position.target);
}

void Detail::close_menu()
{
    menu_open_ = false;
    if (from_list_)
        picker_ = -1;
}

bool Detail::take_choice(int *picker, int *option)
{
    if (chosen_ < 0)
        return false;
    *picker = chosen_picker_;
    *option = chosen_;
    chosen_ = -1;
    return true;
}

// White with a touch of the title's colour: the rows and the pickers.
Color Detail::tint(float alpha) const
{
    return mix(palette_.light, Color::rgb(0xffffff), 0.35f).with_alpha(alpha);
}

void Detail::set_content(const DetailContent *content)
{
    content_ = content;
    episode_ = 0;
    stream_ = 0;
    streams_wanted_ = false;
    palette_ = content ? content->palette : Palette{};
    hint_serial_ = content ? content->hint_serial : 0;
    streams_serial_ = content ? content->streams_serial : 0;
    episode_scroll_.position.snap(0.0f);
    stream_scroll_.position.snap(0.0f);
    set_mode(content && content->series ? Mode::episodes : Mode::streams);
}

void Detail::set_mode(Mode mode)
{
    mode_ = mode;
    swap_.start(0.3f);
    picker_ = -1;
    menu_open_ = false;
    chosen_ = -1;
    ring_.snap(focus_rect(true));
}

void Detail::enter()
{
    age_ = 0.0f;
}

void Detail::refresh()
{
    if (!content_)
        return;
    const int episodes = static_cast<int>(content_->episodes.size());
    const int streams = static_cast<int>(content_->streams.size());
    if (content_->hint_serial != hint_serial_)
    {
        hint_serial_ = content_->hint_serial;
        episode_ = std::clamp(content_->episode_hint, 0, std::max(0, episodes - 1));
        episode_scroll_.position.snap(0.0f);
    }
    episode_ = std::min(episode_, std::max(0, episodes - 1));
    stream_ = std::min(stream_, std::max(0, streams - 1));
    if (menu_open_)
    {
        const auto &options = filter(picker_).options;
        const auto at = std::find_if(options.begin(), options.end(), [this](const auto &o) { return o.first == menu_name_; });
        move_menu(at == options.end() ? filter(picker_).active : static_cast<int>(at - options.begin()));
    }
    // The streams of an episode were asked for from outside (Continue Watching): show them.
    if (content_->streams_serial != streams_serial_)
    {
        streams_serial_ = content_->streams_serial;
        if (content_->series)
        {
            set_mode(Mode::streams);
            streams_wanted_ = true;
        }
    }
    // The details arrived and it is a film after all: there are no episodes to show.
    if (!content_->series && mode_ == Mode::episodes)
        set_mode(Mode::streams);
    else if (content_->series && mode_ == Mode::streams && !streams_wanted_)
        set_mode(Mode::episodes);
}

void Detail::update(const hui::InputFrame &input, float dt)
{
    age_ += dt;
    clock_ += dt;
    if (!content_)
        return;
    palette_ = mix(palette_, content_->palette, 1.0f - std::exp(-dt * 7.0f));
    if (mode_ == Mode::episodes)
    {
        const int count = static_cast<int>(content_->episodes.size());
        if (input.nav == Direction::up)
            episode_ = std::max(0, episode_ - 1);
        else if (input.nav == Direction::down)
            episode_ = std::min(std::max(0, count - 1), episode_ + 1);
        if (input.is_pressed(Action::confirm) && count > 0)
        {
            set_mode(Mode::streams);
            streams_wanted_ = true;
        }
    }
    else
    {
        update_streams(input);
    }
    const float e = static_cast<float>(episode_) * kEpisodePitch;
    episode_scroll_.reveal(e, e + kEpisodeH, kListViewH, 12.0f);
    const float s = static_cast<float>(stream_) * kStreamPitch;
    stream_scroll_.reveal(s, s + kStreamH, kStreamViewH, 12.0f);
    episode_scroll_.update(dt, 18.0f);
    stream_scroll_.update(dt, 18.0f);
    menu_scroll_.update(dt, 18.0f);
    ring_.target(focus_rect(true));
    ring_.update(dt, 22.0f);
    swap_.update(dt);
}

void Detail::update_streams(const hui::InputFrame &input)
{
    const int count = static_cast<int>(content_->streams.size());
    // Square and Triangle open the pickers from anywhere, and close them again.
    const int button = input.is_pressed(Action::west) ? 0 : input.is_pressed(Action::north) ? 1 : -1;
    if (button >= 0 && content_->addon_filter.options.size() > 1)
    {
        if (menu_open_ && picker_ == button)
            close_menu();
        else
            open_menu(button);
        return;
    }
    if (menu_open_)
    {
        if (input.nav == Direction::up)
            move_menu(menu_row_ - 1);
        else if (input.nav == Direction::down)
            move_menu(menu_row_ + 1);
        if (input.is_pressed(Action::confirm))
        {
            chosen_ = menu_row_;
            chosen_picker_ = picker_;
            stream_ = 0;
            stream_scroll_.position.snap(0.0f);
        }
        if (input.is_pressed(Action::confirm) || input.is_pressed(Action::back))
            close_menu();
        return;
    }
    if (input.is_pressed(Action::back) && content_->series)
    {
        set_mode(Mode::episodes);
        streams_wanted_ = false;
        return;
    }
    if (picker_ >= 0)
    {
        if (input.nav == Direction::left)
            picker_ = 0;
        else if (input.nav == Direction::right)
            picker_ = 1;
        else if (input.nav == Direction::down && count > 0)
            picker_ = -1;
        else if (input.is_pressed(Action::confirm))
            open_menu(picker_);
    }
    // From the first stream, up goes to the pickers once there is something to pick from.
    else if (input.nav == Direction::up && stream_ == 0 && content_->addon_filter.options.size() > 1)
        picker_ = 0;
    else if (input.nav == Direction::up)
        stream_ = std::max(0, stream_ - 1);
    else if (input.nav == Direction::down)
        stream_ = std::min(std::max(0, count - 1), stream_ + 1);
}

// The left side, on one centre line: the title's logo, its picture, and under it the episode the streams are for or the
// title's own story. The picture never moves.
void Detail::draw_info(hui::gfx::DrawList &list) const
{
    constexpr Rect kCard{140.0f, 292.0f, 760.0f, 428.0f};
    constexpr float cx = kCard.x + kCard.w * 0.5f, kLogoBottom = kCard.y - 34.0f, kLogoW = 520.0f, kLogoH = kLogoW * 225.0f / 840.0f;
    const Title &t = content_->title;
    list.push_opacity(tween::stagger(age_, 0, 0.0f, 0.6f));
    list.shadow({kCard.x + 8.0f, kCard.y + 24.0f, kCard.w - 16.0f, kCard.h - 16.0f}, 28.0f, 56.0f, Color::rgb(0x000000, 0.45f));
    list.rounded_rect(kCard, 28.0f, mix(palette_.deep, Color::rgb(0xffffff), 0.06f));
    if (t.backdrop != 0)
        list.image(t.backdrop, kCard, kFullUv, Color::rgb(0xffffff), 28.0f);
    if (content_->logo != 0)
    {
        list.image(content_->logo, {cx - kLogoW * 0.5f, kLogoBottom - kLogoH, kLogoW, kLogoH}, kFullUv, Color::rgb(0xffffff));
    }
    else if (!content_->has_logo || age_ > 2.0f) // a logo on its way gets a moment, so the name does not flash first
    {
        const hui::ui::FontRef &display = env_.fonts.display;
        std::vector<std::string> lines = display.font->wrap(t.name, 54.0f, kCard.w);
        if (lines.size() > 2)
        {
            lines.resize(2);
            lines[1] = display.font->fit(lines[1] + " \xE2\x80\xA6", 54.0f, kCard.w);
        }
        float baseline = kLogoBottom - 12.0f - 62.0f * static_cast<float>(lines.size() - 1);
        for (const std::string &line : lines)
        {
            text(list, display, display.font->fit(line, 54.0f, kCard.w), cx, baseline, 54.0f, theme::ink, Align::center, -1.0f);
            baseline += 62.0f;
        }
    }

    const bool episode = content_->series && mode_ == Mode::streams;
    float baseline = 786.0f;
    if (episode)
    {
        text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(content_->stream_heading, 34.0f, 860.0f), cx, 792.0f, 34.0f,
             theme::ink, Align::center);
        baseline = 840.0f;
    }
    // The rating and the facts, centred as one line. An episode has its own date.
    std::string meta = episode && !content_->stream_date.empty() ? content_->stream_date : t.year;
    for (const std::string &part : {t.runtime, t.genres})
        if (!part.empty())
            meta += (meta.empty() ? "" : "   \xC2\xB7   ") + part;
    const float badge = t.imdb.empty() ? 0.0f : 74.0f + env_.fonts.semibold.measure(t.imdb, theme::kBody + 2.0f) + 22.0f;
    meta = env_.fonts.regular.font->fit(meta, 25.0f, 860.0f - badge);
    const float x = cx - (badge + env_.fonts.regular.measure(meta, 25.0f)) * 0.5f;
    draw_imdb(list, env_, t.imdb, x, baseline);
    text(list, env_.fonts.regular, meta, x + badge, baseline, 25.0f, theme::ink_2);
    baseline += 52.0f;

    // An episode without a story of its own has the series' one. The lines are made about equally long.
    const std::string &story = episode && !content_->stream_synopsis.empty() ? content_->stream_synopsis : t.synopsis;
    const hui::ui::FontRef &face = env_.fonts.regular;
    const std::size_t most = episode ? 3 : 4;
    std::vector<std::string> lines = face.font->wrap(story, 26.0f, 680.0f);
    if (lines.size() > most)
    {
        lines.resize(most);
        lines.back() = face.font->fit(lines.back() + " \xE2\x80\xA6", 26.0f, 680.0f);
    }
    else
    {
        for (float w = 660.0f; w > 340.0f; w -= 20.0f)
        {
            std::vector<std::string> narrower = face.font->wrap(story, 26.0f, w);
            if (narrower.size() > lines.size())
                break;
            lines = std::move(narrower);
        }
    }
    for (const std::string &line : lines)
    {
        text(list, face, line, cx, baseline, 26.0f, theme::ink_2, Align::center);
        baseline += 39.0f;
    }
    list.pop_opacity();
}

void Detail::draw_episodes(hui::gfx::DrawList &list) const
{
    // The season bar: L1 and R1 turn the pages.
    const Rect bar{kPanel.x + 28.0f, 112.0f, kPanel.w - 56.0f, 76.0f};
    list.rounded_rect(bar, 26.0f, tint(0.10f));
    const std::string season =
        content_->seasons.empty() ? "Episodes" : content_->seasons[std::min<std::size_t>(content_->season, content_->seasons.size() - 1)];
    char count[48];
    std::snprintf(count, sizeof(count), "%zu episodes", content_->episodes.size());
    const float sw = env_.fonts.semibold.measure(season, 30.0f);
    const float cw = env_.fonts.regular.measure(count, 24.0f);
    const float start = bar.cx() - (sw + 22.0f + cw) * 0.5f;
    text(list, env_.fonts.semibold, season, start, bar.cy() + 11.0f, 30.0f, theme::ink);
    text(list, env_.fonts.regular, count, start + sw + 22.0f, bar.cy() + 10.0f, 24.0f, theme::ink_3);
    hui::ui::draw_button(list, env_.fonts, hui::ui::GlyphStyle::dark(), hui::ui::Button::l1, bar.x + 22.0f, bar.cy(),
                         40.0f);
    hui::ui::draw_button(list, env_.fonts, hui::ui::GlyphStyle::dark(), hui::ui::Button::r1, bar.x + bar.w - 66.0f,
                         bar.cy(), 40.0f);

    list.push_clip({kPanel.x, kListTop - 8.0f, kPanel.w, kListViewH + 16.0f});
    const Rect ring = ring_.value();
    if (!content_->episodes.empty())
        list.glow(ring, 22.0f, 24.0f, palette_.row.with_alpha(0.30f));
    for (int i = 0; i < static_cast<int>(content_->episodes.size()); ++i)
    {
        const Rect r = episode_rect(i, false);
        if (r.y > 1080.0f || r.y + r.h < 0.0f)
            continue;
        const Episode &e = content_->episodes[i];
        const bool focused = i == episode_;
        const float enter = tween::stagger(age_, i, 0.04f, 0.4f);
        list.push_opacity(enter);
        list.rounded_rect(r, 22.0f, focused ? palette_.row.with_alpha(0.55f) : tint(0.065f));
        const Rect thumb{r.x + 12.0f, r.y + 11.0f, 168.0f, 94.0f};
        if (e.thumb != 0)
            list.image(e.thumb, thumb, kFullUv, Color::rgb(0xffffff), 12.0f);
        else
            list.gradient_rect(thumb, 12.0f, Color::rgb(0x2a2540), Color::rgb(0x14111f));
        if (e.progress >= 0.0f)
        {
            list.rounded_rect({thumb.x + 8.0f, thumb.y + thumb.h - 14.0f, thumb.w - 16.0f, 5.0f}, 2.5f,
                              Color::rgb(0xffffff, 0.30f));
            list.rounded_rect({thumb.x + 8.0f, thumb.y + thumb.h - 14.0f, (thumb.w - 16.0f) * e.progress, 5.0f}, 2.5f,
                              palette_.light);
        }
        const float tx = thumb.x + thumb.w + 22.0f;
        const float room = r.x + r.w - tx - 74.0f;
        char number[16];
        std::snprintf(number, sizeof(number), "%d", e.number);
        const float nw = text(list, env_.fonts.semibold, number, tx, r.y + 50.0f, 26.0f, theme::ink_3) + 14.0f;
        text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(e.title, 26.0f, room - nw), tx + nw, r.y + 50.0f,
             26.0f, e.watched ? theme::ink_3 : theme::ink);
        text(list, env_.fonts.regular, e.info, tx, r.y + 86.0f, 22.0f, theme::ink_3);
        if (e.watched)
        {
            const float cx = r.x + r.w - 40.0f, cy = r.cy();
            list.circle(cx, cy, 17.0f, theme::watched);
            list.line(cx - 7.0f, cy + 1.0f, cx - 2.0f, cy + 6.5f, 3.4f, Color::rgb(0xffffff));
            list.line(cx - 2.0f, cy + 6.5f, cx + 8.0f, cy - 6.0f, 3.4f, Color::rgb(0xffffff));
        }
        list.pop_opacity();
    }
    if (!content_->episodes.empty())
        list.bordered_rect(ring, 22.0f, Color::rgb(0xffffff, 0.0f), 4.0f, Color::rgb(0xffffff));
    list.pop_clip();
    if (content_->episodes.empty())
        hui::ui::paragraph(list, env_.fonts.regular, content_->episodes_status, kPanel.x + 44.0f, kListTop + 56.0f, 26.0f,
                           kPanel.w - 88.0f, 38.0f, theme::ink_3, 5);
}

void Detail::draw_pickers(hui::gfx::DrawList &list) const
{
    for (int i = 0; i < 2; ++i)
    {
        const Rect r = picker_rect(i);
        const StreamFilter &f = filter(i);
        const bool focused = i == picker_;
        if (focused)
            list.glow(ring_.value(), 22.0f, 24.0f, palette_.row.with_alpha(0.30f));
        list.rounded_rect(r, 22.0f, focused ? palette_.row.with_alpha(0.55f) : tint(0.13f));
        const float label = text(list, env_.fonts.regular, i == 0 ? "Add-on" : "Quality", r.x + 24.0f, r.cy() + 8.0f, 22.0f,
                                 theme::ink_3);
        const std::string value = f.options.empty() ? "All" : f.options[static_cast<std::size_t>(f.active)].first;
        const float x = r.x + 24.0f + label + 14.0f;
        text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(value, 26.0f, r.x + r.w - 72.0f - x), x, r.cy() + 9.0f,
             26.0f, theme::ink);
        // The button that opens it, as in the player.
        const float bx = r.x + r.w - 36.0f, by = r.cy();
        list.circle(bx, by, 21.0f, Color::rgb(0x0b0a10));
        if (i == 0)
            list.bordered_rect({bx - 8.0f, by - 8.0f, 16.0f, 16.0f}, 1.0f, Color::rgb(0xffffff, 0.0f), 2.8f, Color::rgb(0xe59ad6));
        else
            list.triangle({bx - 9.0f, by - 9.5f, 18.0f, 16.0f}, Color::rgb(0x4fd8b8), 2.8f);
    }
    if (picker_ >= 0)
        list.bordered_rect(ring_.value(), 22.0f, Color::rgb(0xffffff, 0.0f), 4.0f, Color::rgb(0xffffff));
}

// The open picker: its choices under it, over the streams.
void Detail::draw_menu(hui::gfx::DrawList &list) const
{
    const StreamFilter &f = filter(picker_);
    const Rect from = picker_rect(picker_);
    const int count = static_cast<int>(f.options.size());
    const Rect r{from.x, from.y + from.h + 8.0f, from.w, 20.0f + kMenuRowH * static_cast<float>(std::min(count, kMenuRows))};
    list.push_clip({kPanel.x, kStreamTop - 14.0f, kPanel.w, kPanel.y + kPanel.h - kStreamTop + 12.0f});
    list.rounded_rect({kPanel.x + 2.0f, kPanel.y, kPanel.w - 4.0f, kPanel.h - 2.0f}, 34.0f, palette_.deep.with_alpha(0.66f));
    list.pop_clip();
    list.shadow({r.x + 8.0f, r.y + 20.0f, r.w - 16.0f, r.h - 10.0f}, 24.0f, 50.0f, Color::rgb(0x000000, 0.6f));
    list.bordered_rect(r, 24.0f, mix(palette_.deep, palette_.light, 0.08f), 1.5f, theme::hairline);
    list.push_clip({r.x, r.y + 10.0f, r.w, r.h - 20.0f});
    for (int i = 0; i < count; ++i)
    {
        const Rect row{r.x + 10.0f, r.y + 10.0f + static_cast<float>(i) * kMenuRowH - menu_scroll_.offset(), r.w - 20.0f, kMenuRowH};
        if (row.y > r.y + r.h || row.y + row.h < r.y)
            continue;
        const auto &[name, streams] = f.options[static_cast<std::size_t>(i)];
        const bool focused = i == menu_row_, active = i == f.active;
        if (focused)
            list.rounded_rect(row, 16.0f, Color::rgb(0xffffff));
        const hui::ui::FontRef &face = focused || active ? env_.fonts.semibold : env_.fonts.regular;
        const float w = text(list, face, face.font->fit(name, 26.0f, row.w - 130.0f), row.x + 20.0f, row.cy() + 9.0f, 26.0f,
                             focused ? Color::rgb(0x111111) : theme::ink);
        if (active)
            list.circle(row.x + 20.0f + w + 18.0f, row.cy(), 5.5f, theme::watched);
        text(list, env_.fonts.regular, std::to_string(streams), row.x + row.w - 20.0f, row.cy() + 8.0f, 24.0f,
             focused ? Color::rgb(0x111111, 0.72f) : theme::ink_3, Align::right);
    }
    list.pop_clip();
}

// Where a Usenet stream is from, in the source's own colour, and before it whether it has been found to exist.
void Detail::draw_source(hui::gfx::DrawList &list, const Stream &s, float right, float cy) const
{
    const Color colour = s.source == "Easynews" ? Color::rgb(0x2fb67c) : s.source == "NZBgeek" ? Color::rgb(0xf0a030) : Color::rgb(0xd2cfe2);
    const float w = env_.fonts.semibold.measure(s.source, 19.0f) + 24.0f;
    const Rect pill{right - w, cy - 15.0f, w, 30.0f};
    list.bordered_rect(pill, 15.0f, colour.with_alpha(0.18f), 1.5f, colour.with_alpha(0.75f));
    text(list, env_.fonts.semibold, s.source, pill.cx(), cy + 6.5f, 19.0f, colour, Align::center);
    const float x = pill.x - 20.0f;
    if (s.test == Stream::Test::there)
    {
        list.circle(x, cy, 12.0f, theme::watched);
        list.line(x - 5.0f, cy + 0.5f, x - 1.5f, cy + 4.5f, 2.6f, Color::rgb(0xffffff));
        list.line(x - 1.5f, cy + 4.5f, x + 5.5f, cy - 4.5f, 2.6f, Color::rgb(0xffffff));
    }
    else if (s.test == Stream::Test::testing)
        for (int i = 0; i < 3; ++i)
            list.circle(x - 12.0f + 9.0f * static_cast<float>(i), cy, 3.2f,
                        Color::rgb(0xffffff, 0.35f + 0.45f * std::max(0.0f, std::sin(clock_ * 6.0f - 0.9f * static_cast<float>(i)))));
}

void Detail::draw_streams(hui::gfx::DrawList &list) const
{
    draw_pickers(list);
    list.push_clip({kPanel.x, kStreamTop - 8.0f, kPanel.w, kStreamViewH + 16.0f});
    const Rect ring = ring_.value();
    const bool in_list = picker_ < 0 && !content_->streams.empty();
    if (in_list)
        list.glow(ring, 22.0f, 24.0f, palette_.row.with_alpha(0.30f));
    for (int i = 0; i < static_cast<int>(content_->streams.size()); ++i)
    {
        const Rect r = stream_rect(i, false);
        if (r.y > 1080.0f || r.y + r.h < 0.0f)
            continue;
        const Stream &s = content_->streams[i];
        const bool focused = picker_ < 0 && i == stream_;
        const float enter = tween::stagger(age_, i, 0.04f, 0.4f);
        list.push_opacity(enter);
        list.rounded_rect(r, 22.0f, focused ? palette_.row.with_alpha(0.55f) : tint(0.065f));
        // The resolution: the better it is, the stronger its colour.
        const Rect badge{r.x + 18.0f, r.cy() - 31.0f, 108.0f, 62.0f};
        const bool best = s.resolution == "4K", good = s.resolution == "1440p" || s.resolution == "1080p";
        list.rounded_rect(badge, 16.0f, best ? palette_.fill : palette_.row.with_alpha(good ? 0.50f : 0.28f));
        text(list, env_.fonts.semibold, s.resolution, badge.cx(), badge.cy() + 10.0f, 28.0f, best ? palette_.ink : Color::rgb(0xffffff),
             Align::center);
        const float x = badge.x + badge.w + 24.0f;
        const float right = r.x + r.w - 28.0f;
        const float room = right - x - 150.0f;
        text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(s.name, 26.0f, room), x, r.y + 44.0f, 26.0f,
             focused ? theme::ink : theme::ink_2);
        text(list, env_.fonts.regular, env_.fonts.regular.font->fit(s.detail, 21.0f, room), x, r.y + 76.0f, 21.0f,
             theme::ink_3);
        if (!s.tags.empty())
            text(list, env_.fonts.semibold, env_.fonts.semibold.font->fit(s.tags, 20.0f, room), x, r.y + 106.0f, 20.0f,
                 focused ? theme::ink : palette_.light);
        text(list, env_.fonts.semibold, s.size, right, r.y + 54.0f, 26.0f, theme::ink, Align::right);
        if (!s.source.empty())
            draw_source(list, s, right, r.y + 82.0f);
        else if (!s.seeds.empty())
            text(list, env_.fonts.regular, s.seeds, right, r.y + 88.0f, 21.0f, theme::ink_3, Align::right);
        list.pop_opacity();
    }
    if (in_list)
        list.bordered_rect(ring, 22.0f, Color::rgb(0xffffff, 0.0f), 4.0f, Color::rgb(0xffffff));
    list.pop_clip();
    if (content_->streams.empty())
        hui::ui::paragraph(list, env_.fonts.regular, content_->streams_status, kPanel.x + 44.0f, kStreamTop + 56.0f, 26.0f,
                           kPanel.w - 88.0f, 38.0f, theme::ink_3, 5);
    if (menu_open_)
        draw_menu(list);
}

void Detail::draw_hints_row(hui::gfx::DrawList &list) const
{
    hui::ui::HintLayout layout;
    layout.size = 36.0f;
    layout.text_size = 24.0f;
    layout.cy = 1038.0f;
    layout.item_gap = 40.0f;
    layout.font = &env_.fonts.regular;
    if (mode_ == Mode::episodes)
    {
        const bool seen = episode_ < static_cast<int>(content_->episodes.size()) && content_->episodes[static_cast<std::size_t>(episode_)].watched;
        const hui::ui::Hint hints[] = {{hui::ui::Button::cross, "Streams"},
                                       {hui::ui::Button::triangle, seen ? "Mark as not watched" : "Mark as watched"},
                                       {hui::ui::Button::l1, "Season", hui::ui::Button::r1},
                                       {hui::ui::Button::circle, "Back"}};
        hui::ui::draw_hints(list, env_.fonts, hui::ui::GlyphStyle::dark(), hints, 4, theme::kRight, true, layout);
    }
    else
    {
        const hui::ui::Hint hints[] = {{hui::ui::Button::cross, picker_ >= 0 ? "Choose" : "Play"},
                                       {hui::ui::Button::circle, "Back"}};
        hui::ui::draw_hints(list, env_.fonts, hui::ui::GlyphStyle::dark(), hints, 2, theme::kRight, true, layout);
    }
}

void Detail::draw(hui::gfx::DrawList &list, hui::gfx::BackdropSpec &backdrop) const
{
    backdrop.mode = hui::gfx::BackdropMode::none;
    list.rounded_rect({0, 0, theme::kScreenW, theme::kScreenH}, 0, palette_.deep);
    if (!content_)
        return;
    const float intro = tween::stagger(age_, 0, 0.0f, 0.8f);
    // The artwork again, out of focus under the title's own dark, behind everything.
    if (content_->blur != 0)
        list.image(content_->blur, {0, 0, theme::kScreenW, theme::kScreenH}, kFullUv, Color::rgb(0xffffff, 0.38f * intro));

    list.push_opacity(intro);
    draw_logo(list, env_);
    list.pop_opacity();
    draw_info(list);

    // The panel.
    const float panel_in = tween::stagger(age_, 1, 0.08f, 0.5f);
    list.push_opacity(panel_in);
    list.shadow({kPanel.x + 8, kPanel.y + 26, kPanel.w - 16, kPanel.h - 20}, 34, 56, Color::rgb(0x000000, 0.45f));
    list.bordered_rect(kPanel, 36.0f, palette_.deep.with_alpha(0.90f), 1.5f, theme::hairline);
    const float swap = tween::smoothstep(swap_.progress());
    list.push_opacity(swap);
    if (mode_ == Mode::episodes)
        draw_episodes(list);
    else
        draw_streams(list);
    list.pop_opacity();
    list.pop_opacity();
    draw_hints_row(list);
}

} // namespace sx
