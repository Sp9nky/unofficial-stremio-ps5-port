// The player's settings bar: which tab and card the buttons land on.
#undef NDEBUG
#include "player_menu.hpp"

#include <cassert>
#include <cstdio>

using namespace sx;

int main()
{
    PlayerState s;
    s.audio_tracks = {"English", "Greek"};
    s.subtitle_tracks = {"Off", "Greek", "English"};
    s.audio_active = 1;
    s.subtitle_active = 2;
    s.sub_size = 2;

    menu_open(s);
    assert(s.menu && s.menu_column == kTabSubtitles && s.menu_row == 2);
    menu_move(s, 1); // stops at the end
    assert(s.menu_row == 2);
    menu_move(s, -1);
    assert(s.menu_row == 1);
    menu_set_tab(s, s.menu_column + 1);
    assert(s.menu_column == kTabAppearance && s.menu_row == kSizeLarge);
    menu_move(s, 1);
    assert(s.menu_row == kDelayEarlier);
    menu_set_tab(s, s.menu_column + 1);
    menu_move(s, 1); // nothing to move to
    assert(s.menu_column == kTabInfo && s.menu_row == 0);
    menu_set_tab(s, s.menu_column + 1); // wraps
    assert(s.menu_column == kTabAudio && s.menu_row == 1);
    menu_set_tab(s, s.menu_column - 1);
    assert(s.menu_column == kTabInfo);

    // No subtitles: open on audio when there is a choice there.
    s.subtitle_tracks = {"Off"};
    s.subtitle_active = 0;
    menu_open(s);
    assert(s.menu_column == kTabAudio);
    s.audio_tracks = {"English"};
    menu_open(s);
    assert(s.menu_column == kTabSubtitles && s.menu_row == 0);

    // The list got shorter, or is empty.
    s.menu_row = 9;
    menu_move(s, 0);
    assert(s.menu_row == 0);
    s.audio_tracks.clear();
    menu_set_tab(s, kTabAudio);
    assert(s.menu_row == 0);
    std::puts("player menu: all checks passed");
}
