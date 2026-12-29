// What the screens show: plain data, no graphics code. The console fills it
// from the user's addons; the preview tool fills it with invented samples.

#pragma once

#include "stream_filter.hpp"
#include "title_colour.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace sx
{

struct Title
{
    std::string id;
    std::string type;      // "movie", "series": what the addons call it
    std::string name;
    std::string year;
    std::string runtime;   // "2h 08m"
    std::string genres;    // "Drama, Mystery"
    std::string imdb;      // "7.8", empty when unknown
    std::string synopsis;
    std::string badge;     // "S2 E5" on a series being watched
    float progress = -1.0f; // 0..1 when it can be resumed, negative when not
    bool watched = false;   // finished: a green check on its poster
    std::uint32_t poster = 0;   // GL texture, 0 until the artwork has arrived
    std::uint32_t backdrop = 0; // GL texture, 0 until the artwork has arrived
};

struct Row
{
    std::string title; // "Continue Watching", "Popular - Movie"
    std::vector<Title> items;
    std::string key;   // which catalog it is, so a row keeps the cursor when others appear above it
};

struct BoardContent
{
    std::vector<Row> rows;
    std::string status; // what to say while there are no rows: "Loading your catalogs..."
};

// A drop-down choice at the top of Discover and Library: "Type  Movie".
struct Filter
{
    std::string label; // "Type", "Catalog", "Genre"
    std::string value; // "Movie", "Popular", "All genres"
};

struct DiscoverContent
{
    std::vector<Filter> filters;
    std::vector<Title> items;
    std::string status; // while there are no items: "Loading...", "Nothing here."
};

struct LibraryContent
{
    std::vector<Filter> filters;
    std::vector<Title> items;
    std::string count; // "128 titles"
    std::string status; // while there are no items
};

struct Addon
{
    std::string name;
    std::string version;     // "v2.4.1"
    std::string types;       // "movie  series  tv"
    std::string description;
    std::string initial;     // shown when the addon has no logo
    std::uint32_t logo = 0;  // GL texture, 0 until it has arrived
    std::uint32_t colour = 0x7b5bf5; // the tile's colour while there is no logo
    bool local = false;      // runs on this console, not on a server
};

struct AddonsContent
{
    std::vector<Addon> items;
};

struct SettingRow
{
    enum class Kind
    {
        value,  // opens a list of choices
        toggle, // on or off
        action, // does something: sign out, reload
    };
    Kind kind = Kind::value;
    std::string label;
    std::string value; // shown on the right
    bool on = false;   // for toggles
    std::string help;  // what it does, shown beside the list
};

struct SettingsContent
{
    std::string account; // "alex@example.com"
    std::vector<SettingRow> rows;
};

struct Episode
{
    int number = 0;
    std::string title;
    std::string info;         // "Oct 4  ·  52m"
    bool watched = false;
    float progress = -1.0f;   // 0..1 when it can be resumed
    std::uint32_t thumb = 0;  // GL texture, 0 until it has arrived
};

// One way to watch: a file from an addon.
struct Stream
{
    std::string resolution; // "4K", "1080p", "720p", "SD"
    std::string name;       // the addon or release: "Stream Finder"
    std::string detail;     // the file name
    std::string tags;       // "HDR10  ·  Dolby Atmos"
    std::string size;       // "18.4 GB"
    std::string seeds;      // "142 seeds", empty for direct links
    std::string source;     // where a Usenet stream is from: "NZBgeek", "Easynews", "Usenet"
    enum class Test
    {
        none,
        testing,
        there,
    } test = Test::none;    // whether the Usenet provider has it
};

struct DetailContent
{
    Title title;
    // The page's own pictures: the name as artwork (840 x 225, bottom centre) and the backdrop out of focus.
    bool has_logo = false; // one is known, and may still be on its way
    std::uint32_t logo = 0;
    std::uint32_t blur = 0;
    Palette palette;       // from the artwork; grey until it is here
    bool series = false;
    std::vector<std::string> seasons; // "Season 1", ...
    int season = 0;
    std::vector<Episode> episodes;
    std::vector<Stream> streams;      // the ones the two pickers leave
    StreamFilter addon_filter;
    StreamFilter quality_filter;
    std::string stream_heading; // "Streams", or the episode they are for
    std::string stream_date;    // of that episode: "Nov 1, 2023"
    std::string stream_synopsis;
    // What the lists say while they are empty: "Loading streams...", "No streams found".
    std::string episodes_status;
    std::string streams_status;
    // Asks the page to put its episode cursor on `episode_hint` when this changes.
    int episode_hint = 0;
    int hint_serial = 0;
    // Asks the page to show the streams of the episode that was just loaded, when this changes.
    int streams_serial = 0;
};

struct PlayerState
{
    std::string title;
    std::uint32_t logo = 0;  // the title's name as artwork, instead of `title`; and the part of the texture it is in (uv)
    hui::gfx::Rect logo_uv{};
    Palette palette;         // the title's, as on its page and the loading screen
    std::string subtitle;   // "S2 E5  ·  The Long Night"
    double position = 0.0;  // seconds
    double duration = 0.0;
    double buffered = 0.0;  // seconds, how far ahead is ready
    bool paused = false;
    int buffering = -1;     // percent while stalled, negative when playing
    std::string net;        // "8.4 MB/s  ·  32 peers"
    std::string audio;      // "English  5.1"
    std::string subs;       // "Greek", "Off"
    std::string line;       // the subtitle on screen
    enum class Offer
    {
        none,
        skip_intro,
        next_episode,
    } offer = Offer::none;      // what Cross does: with the buttons up only while it has the cursor (kFocusOffer)
    std::string next_title;     // "In Perpetuity"
    std::string next_number;    // "S1 E3"
    std::uint32_t next_thumb = 0;
    bool controls = true;   // shown on a button press, hidden after a few seconds
    int focus = 2;          // the button under the cursor (PlayerButton in player_menu.hpp)
    bool has_next = false;  // there is a next episode
    bool series = false;    // an episode with more to come; a film and the very last episode have their own layout
    double scrub = -1.0;    // where the film will jump to, negative when not moving through it
    bool menu = false;      // the menu over the last two buttons
    bool volume_open = false; // the slider over the volume button
    int volume = 100;         // percent, 0-200
    int aspect = 0;           // sx::AspectMode
    std::vector<std::string> audio_tracks;
    std::vector<std::string> subtitle_tracks;
    int audio_active = 0;
    int subtitle_active = 0;
    int menu_column = 0;    // whose menu it is (PlayerTab)
    int menu_row = 0;
    bool menu_side = false; // the cursor is in the column beside the subtitles
    int menu_side_row = 0;  // MenuSide
    std::string stats;           // "H264 1920x800 (hardware) · 24 fps · buffered 12.0s · dropped 0 of 450"
    int sub_size = 1;            // 0 small, 1 medium, 2 large
    std::string subtitle_delay;  // "+0.25 s"
};

// Starting a stream: what is being started, how far it has got, and what the
// torrent engine is doing.
struct LaunchState
{
    std::string title;
    std::string subtitle; // "S2 E5  Â·  The Long Night" for an episode
    std::string source;   // the addon: "Stream Finder"
    std::string quality;  // "4K  Â·  HDR10  Â·  21.3 GB"
    std::vector<std::string> stages; // "Finding sources", "Connecting to peers", ...
    int stage = 0;                   // the one in progress; earlier ones are done
    float progress = -1.0f;          // how full the buffer is, negative when not known yet
    bool torrent = true;
    std::string peers; // "32"
    std::string speed; // "8.4 MB/s"
    std::string done;  // "12%"
    std::string hash;  // the torrent's info hash
    std::uint32_t blur = 0;   // the title's artwork out of focus, as behind its page
    Palette palette;
    std::uint32_t poster = 0;
};
struct SearchContent
{
    std::string query;
    BoardContent results; // rows: "Movies", "Series"
};

// The five pages of the left rail, in Stremio's order.
enum class Page
{
    board,
    discover,
    library,
    addons,
    settings,
};

} // namespace sx
