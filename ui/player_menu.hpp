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
    kButtonAudio,
    kButtonSubtitles,
    kButtonSettings,
    kButtonCount
};

// The menu over each of the last three buttons (PlayerState::menu_column).
enum PlayerTab
{
    kTabAudio,
    kTabSubtitles,
    kTabSettings
};

// Rows that are changed with left and right; they follow the tracks.
enum MenuSetting
{
    kSetNone = -1, // a track
    kSetSize,
    kSetTiming,
    kSetAutoplay
};

inline void focus_move(PlayerState &s, int step)
{
    int next = s.focus + step;
    if (next == kButtonNext && !s.has_next)
        next += step;
    s.focus = std::clamp(next, 0, kButtonCount - 1);
}

inline int menu_tracks(const PlayerState &s)
{
    return static_cast<int>(s.menu_column == kTabAudio       ? s.audio_tracks.size()
                            : s.menu_column == kTabSubtitles ? s.subtitle_tracks.size()
                                                             : 0);
}

inline int menu_count(const PlayerState &s)
{
    return menu_tracks(s) + (s.menu_column == kTabSettings ? 3 : s.menu_column == kTabSubtitles ? 2 : 0);
}

inline int menu_setting(const PlayerState &s, int row)
{
    return row < menu_tracks(s) ? kSetNone : row - menu_tracks(s);
}

// One step wraps, so size and timing are one press up from the top of a long list; a page stops at the ends.
inline void menu_move(PlayerState &s, int step)
{
    const int last = std::max(0, menu_count(s) - 1);
    if (step == -1 && s.menu_row == 0)
        s.menu_row = last;
    else if (step == 1 && s.menu_row >= last)
        s.menu_row = 0;
    else
        s.menu_row = std::clamp(s.menu_row + step, 0, last);
}

// Opens on the track in use, so its neighbour is one press away.
inline void menu_open(PlayerState &s, int tab)
{
    s.menu = true;
    s.menu_column = tab;
    s.focus = kButtonAudio + tab;
    s.menu_row = tab == kTabAudio ? s.audio_active : tab == kTabSubtitles ? s.subtitle_active : 0;
    menu_move(s, 0);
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
