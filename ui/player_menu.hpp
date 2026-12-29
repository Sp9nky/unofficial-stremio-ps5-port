// The player's row of buttons, the small menu above it, and how fast the stick moves through the film.
// Plain logic on PlayerState, tested by tools/tests/run_player_menu_test.sh.

#pragma once

#include "content.hpp"

#include <algorithm>

namespace sx
{

// The buttons, left to right (PlayerState::focus).
enum PlayerButton
{
    kButtonRestart,
    kButtonBack,
    kButtonPlay,
    kButtonForward,
    kButtonNext, // only for a series with an episode left
    kButtonAspect,
    kButtonVolume,
    kButtonAudio,
    kButtonSubtitles,
    kButtonCount
};
constexpr int kFocusOffer = kButtonCount; // the cursor is on "Skip intro" or the next episode's card, above the buttons

// The menu over each of the last two buttons (PlayerState::menu_column).
enum PlayerTab
{
    kTabAudio,
    kTabSubtitles
};

// The column beside the subtitles; the first three are PlayerState::sub_size.
enum MenuSide
{
    kSideSmall,
    kSideMedium,
    kSideLarge,
    kSideEarlier,
    kSideLater,
    kSideReset,
    kSideCount
};

inline void focus_move(PlayerState &s, int step)
{
    if (s.focus == kFocusOffer)
    {
        s.focus = kButtonPlay;
        return;
    }
    int next = s.focus + step;
    if (next == kButtonNext && !s.has_next)
        next += step;
    s.focus = std::clamp(next, 0, kButtonCount - 1);
}

// Keeps the cursor and the offer together. A new offer gets it, unless the film is paused: Cross goes on playing then.
inline void focus_offer(PlayerState &s, bool is_new)
{
    const bool there = s.offer != PlayerState::Offer::none;
    if (there && is_new && !s.paused && !s.volume_open)
        s.focus = kFocusOffer;
    else if (!there && s.focus == kFocusOffer)
        s.focus = kButtonPlay;
}

// Whether Cross is for the offer.
inline bool offer_has_cross(const PlayerState &s)
{
    return s.offer != PlayerState::Offer::none && (!s.controls || s.focus == kFocusOffer);
}

inline int menu_tracks(const PlayerState &s)
{
    return static_cast<int>(s.menu_column == kTabAudio ? s.audio_tracks.size() : s.subtitle_tracks.size());
}

// One step wraps around, a page stops at the ends.
inline void menu_move(PlayerState &s, int step)
{
    int &row = s.menu_side ? s.menu_side_row : s.menu_row;
    const int last = std::max(0, (s.menu_side ? kSideCount : menu_tracks(s)) - 1);
    if (step == -1 && row == 0)
        row = last;
    else if (step == 1 && row >= last)
        row = 0;
    else
        row = std::clamp(row + step, 0, last);
}

// Right goes from any subtitle to size and timing, left back to the same subtitle.
inline void menu_to_side(PlayerState &s, bool side)
{
    if (side == s.menu_side || s.menu_column != kTabSubtitles)
        return;
    s.menu_side = side;
    if (side)
        s.menu_side_row = s.sub_size;
}

// Opens on the track in use, so its neighbour is one press away.
inline void menu_open(PlayerState &s, int tab)
{
    s.menu = true;
    s.menu_column = tab;
    s.menu_side = false;
    s.focus = kButtonAudio + tab;
    s.menu_row = tab == kTabAudio ? s.audio_active : s.subtitle_active;
    menu_move(s, 0);
}

// Its own button opens a menu and closes it again; the other one's switches.
inline void menu_toggle(PlayerState &s, int tab)
{
    if (s.menu && s.menu_column == tab)
        s.menu = false;
    else
        menu_open(s, tab);
}

// Moves the point to jump to; it starts from what is playing.
inline void scrub_by(PlayerState &s, double seconds)
{
    const double to = std::max(0.0, (s.scrub >= 0.0 ? s.scrub : s.position) + seconds);
    s.scrub = s.duration > 0.0 ? std::min(to, std::max(0.0, s.duration - 2.0)) : to;
}

// Seconds of film per second with the stick all the way over: gentle at first, then the whole film in about 12 s.
inline double scrub_speed(double held_s, double duration)
{
    const double top = std::max(60.0, duration / 12.0);
    return 20.0 + (top - 20.0) * std::clamp(held_s / 3.0, 0.0, 1.0);
}

} // namespace sx
