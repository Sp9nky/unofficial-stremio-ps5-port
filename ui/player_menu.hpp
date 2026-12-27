// Where the cursor goes in the player's settings bar: tabs along the top (menu_column), cards below (menu_row).
// Plain logic on PlayerState, tested by tools/tests/run_player_menu_test.sh.

#pragma once

#include "content.hpp"

#include <algorithm>

namespace sx
{

enum PlayerTab
{
    kTabAudio,
    kTabSubtitles,
    kTabAppearance,
    kTabInfo,
    kTabCount
};

// The cards of the Appearance tab; the first three are PlayerState::sub_size.
enum AppearanceCard
{
    kSizeSmall,
    kSizeMedium,
    kSizeLarge,
    kDelayEarlier,
    kDelayLater,
    kAppearanceCount
};

inline int menu_count(const PlayerState &s)
{
    switch (s.menu_column)
    {
    case kTabAudio:
        return static_cast<int>(s.audio_tracks.size());
    case kTabSubtitles:
        return static_cast<int>(s.subtitle_tracks.size());
    case kTabAppearance:
        return kAppearanceCount;
    default:
        return 0; // Info is only read
    }
}

inline void menu_move(PlayerState &s, int step)
{
    s.menu_row = std::clamp(s.menu_row + step, 0, std::max(0, menu_count(s) - 1));
}

// A tab opens on the card in use, so the neighbour is one press away.
inline void menu_set_tab(PlayerState &s, int tab)
{
    s.menu_column = (tab + kTabCount) % kTabCount;
    s.menu_row = s.menu_column == kTabAudio        ? s.audio_active
                 : s.menu_column == kTabSubtitles  ? s.subtitle_active
                 : s.menu_column == kTabAppearance ? s.sub_size
                                                   : 0;
    menu_move(s, 0);
}

inline void menu_open(PlayerState &s)
{
    s.menu = true;
    // subtitle_tracks always holds "Off"
    menu_set_tab(s, s.subtitle_tracks.size() < 2 && s.audio_tracks.size() > 1 ? kTabAudio : kTabSubtitles);
}

} // namespace sx
