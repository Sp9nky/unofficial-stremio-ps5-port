// The player's buttons: where the cursor lands, and how the stick moves through the film.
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

    // The row of buttons skips "next episode" when there is none, both ways, and stops at its ends.
    assert(s.focus == kButtonPlay);
    focus_move(s, 1);
    focus_move(s, 1);
    assert(s.focus == kButtonAudio);
    focus_move(s, -1);
    assert(s.focus == kButtonForward);
    s.has_next = true;
    focus_move(s, 1);
    assert(s.focus == kButtonNext);
    for (int i = 0; i < 20; ++i)
        focus_move(s, 1);
    assert(s.focus == kButtonSubtitles);
    for (int i = 0; i < 20; ++i)
        focus_move(s, -1);
    assert(s.focus == kButtonRestart);

    // Subtitles: opens on the one in use; size and timing follow the list, and up from the top reaches them.
    menu_open(s, kTabSubtitles);
    assert(s.menu && s.focus == kButtonSubtitles && s.menu_row == 2 && menu_setting(s, 2) == kSetNone);
    menu_move(s, 1);
    assert(menu_setting(s, s.menu_row) == kSetSize);
    menu_move(s, 1);
    assert(menu_setting(s, s.menu_row) == kSetTiming);
    menu_move(s, 1);
    assert(s.menu_row == 0);
    menu_move(s, -1);
    assert(menu_setting(s, s.menu_row) == kSetTiming);
    menu_move(s, -7);
    assert(s.menu_row == 0);
    menu_move(s, 7);
    assert(s.menu_row == 4);

    menu_open(s, kTabAudio);
    assert(s.focus == kButtonAudio && s.menu_row == 1 && menu_count(s) == 2);
    menu_toggle(s, kTabSubtitles); // the other button switches
    assert(s.menu && s.menu_column == kTabSubtitles && s.menu_row == 2);
    menu_toggle(s, kTabSubtitles); // its own closes
    assert(!s.menu && s.focus == kButtonSubtitles);
    menu_toggle(s, kTabSubtitles);

    // The list got shorter, or is empty.
    s.menu_row = 9;
    menu_move(s, 0);
    assert(s.menu_row == 4);
    s.audio_tracks.clear();
    menu_open(s, kTabAudio);
    menu_move(s, 1);
    menu_move(s, -1);
    assert(s.menu_row == 0);

    // Moving through the film: presses add up, and stay inside it.
    s.position = 100;
    s.duration = 3600;
    scrub_by(s, 10);
    scrub_by(s, 10);
    assert(s.scrub == 120);
    s.position = 105; // it plays on meanwhile
    scrub_by(s, -200);
    assert(s.scrub == 0);
    scrub_by(s, 99999);
    assert(s.scrub == 3598);
    assert(scrub_speed(0, 7200) == 20 && scrub_speed(3, 7200) == 600 && scrub_speed(9, 7200) == 600);
    assert(scrub_speed(9, 60) == 60);
    std::puts("player buttons: all checks passed");
}
