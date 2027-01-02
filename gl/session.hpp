// The app's state and everything that goes out to the network for it: the
// account, the addons, the catalogs, the library, a title's details and
// streams. It turns all of that into the plain content the screens draw
// (ui/content.hpp) and changes it in place as answers arrive; the shell reads
// what changed and tells the screens.
//
// One thread owns it (the one that draws). Blocking work runs on the task
// pool and its answers are delivered back to that thread in update().

#pragma once

#include "art.hpp"
#include "stream_pick.hpp"
#include "stream_tests.hpp"
#include "content.hpp"
#include "ime.hpp"
#include "model.hpp"
#include "overlays.hpp"
#include "player.h"
#include "subtitles.h"
#include "tasks.h"
#include "watched.hpp"
#include "debrid.h"
#include "hdr_out.hpp"
#include "update.hpp"
#include "audio/cues.hpp"
#include "core/input.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace sx
{

// How a stream from an addon is listed: resolution badge, size, seeds, tags.
Stream stream_view(const ::Stream &stream);

class Session
{
  public:
    // Where the cursor is on each screen, so the artwork around it is fetched first.
    struct Cursor
    {
        int board_row = 0, board_col = 0;
        int discover = 0;
        int library = 0;
        int episode = 0;
        int search_row = 0, search_col = 0;
    };

    // What changed since take_changed() last said. kDiscoverNew / kLibraryNew mean
    // the list is a different one (a filter changed): the screen starts at the top.
    enum Changed : unsigned
    {
        kBoard = 1,
        kDiscover = 2,
        kLibrary = 4,
        kAddons = 8,
        kSettings = 16,
        kDetail = 32,
        kDiscoverNew = 64,
        kLibraryNew = 128,
        kSearch = 256,
        kSearchNew = 512,
    };

    bool init(const std::string &base_dir, const std::string &data_dir, hui::gfx::Renderer *renderer);
    void shutdown();
    void update(float dt, const Cursor &cursor);

    unsigned take_changed()
    {
        const unsigned c = changed_;
        changed_ = 0;
        return c;
    }
    // A page the app wants shown (after "See all" on the Board).
    bool take_goto(Page *page)
    {
        if (!goto_)
            return false;
        *page = *goto_;
        goto_.reset();
        return true;
    }
    // The sounds the screens should make, in the order things happened (the shell plays them).
    void cue(hui::audio::Cue c)
    {
        if (cues_.size() < 16)
            cues_.push_back(c);
    }
    std::vector<hui::audio::Cue> take_cues()
    {
        std::vector<hui::audio::Cue> v;
        v.swap(cues_);
        return v;
    }
    bool ui_sounds() const
    {
        return prefs_.ui_sounds;
    }
    bool wants_restart() const // into the version that is in the app's folder now
    {
        return restart_;
    }
    bool wants_exit() const
    {
        return exit_;
    }

    // ---- what the screens draw ----
    BoardContent board;
    DiscoverContent discover;
    LibraryContent library;
    AddonsContent addons;
    SettingsContent settings;
    DetailContent detail;
    BoardContent search; // the results of a search, rows like the Board's
    std::string search_query;
    bool search_open = false; // the results are on show
    std::string clock; // "21:45"

    // ---- playing ----
    // The launch screen while a stream starts, then the player over the video.
    bool launch_open = false;
    LaunchState launch;
    bool watching = false; // the player is up (also during the launch screen)
    PlayerState playing;
    std::uint32_t video_texture = 0; // the current picture, 0 until the first one
    int video_w = 0, video_h = 0;
    // HDR output (gl/hdr_out.cpp): the picture on show is a 10-bit PQ one in its own texture. The shell leaves it
    // out of the draw list and puts its rectangle (1920 x 1080 layout) in hdr_rect; the HDR pass draws it.
    bool video_hdr = false;
    std::uint32_t video_texture_hdr = 0; // the CPU-made 10-bit picture...
    int video_hdr_w = 0, video_hdr_h = 0;
    bool video_gpu = false;              // ...or the planes below, converted in the HDR pass
    std::uint32_t video_plane_y = 0, video_plane_uv = 0;
    hdr::SdrTarget sdr_target_;      // 10-bit SDR pictures converted on the GPU: video_texture is its texture
    bool video_sdr_gpu_ = false;
    int video_plane_w = 0, video_plane_h = 0;
    bool video_high = false, video_hlg = false;
    int video_disp_w = 0, video_disp_h = 0; // the size the HDR picture is shown at
    hui::gfx::Rect hdr_rect;
    // Whether HDR output should be wanted now (an HDR10 or HLG video is playing; hdr::update also needs the link to run in HDR), and the
    // main loop telling back whether the screen really is in HDR.
    bool hdr_wanted() const;
    void set_hdr_scanout(bool on);
    // Refresh-rate matching (gl/vrr.cpp): the setting, and the frame rate of the video playing now (0: none).
    bool vrr_enabled() const;
    double video_fps() const;
    void hdr_status_changed(const std::string &text); // the HDR output's state changed (log only, no pop-up)
    bool typing() const
    {
        return ime_.active();
    }
    // What is being typed for a search; null when nothing is.
    const std::string *typed() const
    {
        return ime_.typed();
    }

    // ---- pop-ups ----
    bool dropdown_open = false;
    DropdownState dropdown;
    bool sign_in_open = false;
    SignInState sign_in;
    // The sign-in is the screen before the Board (start-up, no account) rather than the dialog. `wall`: the posters
    // behind it (GL textures in small copies, 0 while one is on its way).
    bool sign_in_screen = false;
    std::vector<std::uint32_t> wall;
    // Opens that screen's sign-in if the loaded profile has no account; false when it has one.
    bool start_sign_in_screen();
    bool toast_open = false;
    ToastState toast;
    bool update_open = false; // the update dialog (session_update.cpp)
    UpdateState update_dialog;

    // ---- what the screens ask for ----
    void page_opened(Page page);
    // streams_video: for a series, the episode whose streams are shown at once (Continue Watching).
    void open_title(const Title &title, const std::string &streams_video = std::string());
    void close_detail();
    void detail_pick_episode(int index);
    void detail_change_season(int delta);
    void detail_toggle_watched(int index);
    void detail_play(int index);
    void detail_filter(int picker, int option); // 0 the addon, 1 the resolution; option 0 is all of them
    void cancel_autoplay()
    {
        autoplay_pending_ = false;
    }
    void filter_activate(Page page, int filter);
    void settings_activate(int row);
    void addons_reload();
    // Cross on an addon: one added by URL can be removed; the account's are managed in Stremio.
    void addon_activate(int index);
    // Square on the Board: "See all" (a catalog opens in Discover, Continue Watching in the Library).
    void board_square(int row, int col);
    // Whether a row of the Board is Continue Watching.
    bool board_is_continue(int row) const;
    // Cross on a card of Continue Watching: what was playing plays again (after asking), or the
    // streams of the next episode are shown.
    void continue_press(int row, int col);
    // Continue Watching asks for a title's page to be opened (the shell does it).
    bool take_open(Title *title, std::string *streams_video)
    {
        if (!open_req_)
            return false;
        *title = open_req_->first;
        *streams_video = open_req_->second;
        open_req_.reset();
        return true;
    }
    // Options on a card of Continue Watching: a menu, then a question, before it is removed.
    // False when the card has no options (the caller then treats the button as search).
    bool board_options(int row, int col);
    // True once the first screen has its catalogs and the posters in view (or has waited long enough).
    bool boot_ready() const
    {
        return boot_done_;
    }
    // The sign-in screen is over (signed in, or no account): is the Board ready to show, with this account's own
    // catalogs and the first pictures? If not, the start-up waits again (boot_ready() is false until it is).
    // Returns true when the Board can be shown at once.
    bool board_ready_or_wait();
    void dropdown_confirm();
    void dropdown_cancel();
    void sign_in_cancel();
    // The buttons while a stream starts or plays.
    void watch_input(const hui::InputFrame &input);
    // Asks for a search with the console's keyboard.
    void begin_search();
    void start_search(const std::string &query); // searches for a text already typed
    void close_search();
    void say(const std::string &message, double seconds = 4.0, bool error = false);

    // ---- updating the app (session_update.cpp) ----
    // Asks GitHub for the newest release. At start it is silent unless there is something to install;
    // from Settings (manual) it always answers.
    void update_check(bool manual);
    void update_confirm(); // Cross on the dialog
    void update_back();    // Circle on the dialog

    // ---- profiles (session_profiles.cpp) ----
    // One Stremio account per person: each profile has its own sign-in, library, Continue Watching, addons
    // and settings, kept in its own folder. Only one is loaded at a time.
    struct ProfileInfo
    {
        std::string id, name;
        std::uint32_t colour = 0x7b5bf5;
    };
    const std::vector<ProfileInfo> &profiles() const
    {
        return profiles_;
    }
    int profile_active() const
    {
        return active_;
    }
    // Bumps whenever a profile was added, changed or removed.
    unsigned profiles_revision() const
    {
        return profiles_rev_;
    }
    std::string profile_email(int index) const; // empty when that profile is not signed in
    void profile_select(int index);             // loads that profile's account and library
    int profile_add(const std::string &name, std::uint32_t colour);
    void profile_update(int index, const std::string &name, std::uint32_t colour);
    void profile_remove_ask(int index);         // asks, then removes (at least one always stays)
    void profile_sign_in();                     // the QR sign-in, for the profile that is loaded
    void profile_ask_name(const std::function<void(const std::string &)> &done)
    {
        ask_text(done);
    }
    // Settings > Change profile asks for the picker (the shell shows it).
    bool take_profile_picker()
    {
        const bool r = profile_picker_req_;
        profile_picker_req_ = false;
        return r;
    }

  private:
    template <typename T> void bg(std::function<T()> work, std::function<void(T &)> done);
    template <typename T> void bg_now(std::function<T()> work, std::function<void(T &)> done); // tasks.h, g_tasks_now

    struct UpdateJob;
    struct UpdateOffer;
    void update_start();
    void update_poll();
    void restore_settings();
    void welcome();           // after an update or freeing the storage: says so, once
    std::string welcome_;
    void storage_check();
    void storage_start();
    std::uint64_t storage_size_ = 0; // to ask about: what the console has set aside for the app
    std::shared_ptr<UpdateJob> update_job_;
    std::shared_ptr<UpdateOffer> update_offer_;
    bool update_offer_pending_ = false, update_manual_ = false, update_checked_ = false;

    // profiles
    void load_profiles();
    void save_profiles() const;
    void reset_for_profile();
    std::string profile_dir(const std::string &id) const;
    std::string profile_file(const char *name) const; // in the loaded profile's folder
    std::string profile_name(int index) const;
    static json prefs_json(const Prefs &p);

    // persistence and account
    void load_prefs();
    void save_prefs();
    void load_progress();
    void save_progress();
    bool signed_in() const
    {
        return !prefs_.auth_key.empty();
    }
    void load_addons();
    void on_addons_loaded();
    void load_library();
    const ::Addon *find_addon(const std::string &url) const;
    std::vector<Item> continue_watching() const;

    // board
    void build_board();
    void refresh_board();
    void continue_remove(const Item &item);
    void resume_play(const Title &title, const Item &item);
    void start_remembered_stream();
    bool saved_stream(const std::string &item_id, const std::string &video_id, ::Stream *out) const;
    SavedSource saved_source_for(const std::string &item_id) const;
    std::string next_episode_id() const;
    bool boot_check(double seconds) const;
    // discover
    void enter_discover();
    void discover_build_chips();
    void discover_load(bool more);
    // library
    void refresh_library();
    // addons, settings
    void refresh_addons();
    void refresh_settings();
    void look_at_cache(bool clear = false); // how much there is, or away with it
    void open_dropdown(const std::string &title, const std::vector<std::string> &options, int active,
                       std::function<void(int)> chosen);
    void login_start();
    void login_poll();
    // Real-Debrid and Torbox (session_debrid.cpp)
    debrid::Credentials debrid_creds() const;
    void debrid_settings_press(int service); // 1 Real-Debrid, 2 Torbox
    void debrid_connect_torbox();
    void debrid_poll();
    void login_done(const std::string &auth_key);
    void sign_out();
    // detail
    void detail_apply_meta();
    void detail_set_season(int index);
    void detail_load_streams(const std::string &video_id, const std::string &heading);
    void detail_refresh_streams();
    void detail_fill_title();
    Palette palette_for(const std::string &background, const std::string &logo);
    bool watched(const std::string &video_id) const;
    // artwork
    void refresh_art(const Cursor &cursor);

    // search and typing
    void ask_text(const std::function<void(const std::string &)> &done, bool live = false); // live: typed() follows it
    void refresh_search();
    void poll_typing();

    // playing (session_watch.cpp)
    struct WatchSub
    {
        std::string label, lang;
        int embedded = -1;      // stream index in the file, or
        std::string url;        // an addon's subtitle file
        std::vector<Cue> cues;  // once loaded
        bool loading = false, failed = false;
    };
    void play_stream(const ::Stream &stream);
    void watch_start(const std::string &url, const std::vector<std::string> &headers, double start,
                     const std::string &title, const std::string &subtitle);
    void watch_update();
    void watch_stop(bool ended);
    void watch_save_progress(bool final, bool force_finished = false);
    // The account's library item, kept the way stremio-core's Player model keeps it (session_watch.cpp).
    json &library_ensure(const Item &item);
    void library_begin();                          // a video is selected: a different one than the item's resets its offset
    void library_time_changed(bool force);         // once a second while playing (core: TimeChanged)
    void library_seek(double target_s);            // core: Seek
    void library_finish(bool force_finished);      // core: Unload (and NextVideo)
    void library_push(const char *why, const std::string &id);           // core: UpdateLibraryItem, at most every 90 s while playing
    void library_mark_video(const std::string &video_id, bool is_watched); // core: MarkVideoAsWatched
    bool library_set_watched_bit(json &state, const std::string &item_id, const std::string &video_id, bool on);
    bool account_watched(const std::string &video_id) const;
    void watch_seek(double target_s);              // a seek the viewer asked for
    void watch_show_info();
    void watch_launch_progress(Player::State state);
    void watch_build_menu();
    void watch_menu_confirm();
    void watch_menu_side(int row);
    void watch_press(int button);
    void watch_scrub(double seconds);
    void watch_scrub_stick(const hui::InputFrame &input);
    void watch_scrub_commit();
    void watch_select_sub(int index);
    void watch_load_addon_subtitles();
    void watch_auto_subtitles();
    void watch_next_episode();
    void watch_find_skips(); // asks IntroDB about the episode
    void watch_take_offer(bool take);
    void upload_video();
    void torrent_stats_start(const std::string &url, const std::string &info_hash);
    void torrent_stats_poll();
    std::vector<std::string> pref_langs(const std::string &list) const;
    std::string server() const;
    bool uses_server() const; // torrents play through it: it is set and turned on in Settings
    void ask_server();

    Title make_title(const Item &item, bool with_progress) const;
    // The library's items carry no backdrop or description: both are asked of the
    // addons for the title under the cursor, kept here and filled in everywhere.
    void apply_meta(Item &item) const;
    void want_meta(const Item &item);

    std::vector<ProfileInfo> profiles_;
    int active_ = 0;
    unsigned profiles_rev_ = 0;
    bool profile_picker_req_ = false;
    std::string base_dir_, data_dir_;
    hui::gfx::Renderer *renderer_ = nullptr;
    TexCache tex_;
    Prefs prefs_;
    std::map<std::string, Progress> progress_;
    std::set<std::string> watched_;
    unsigned changed_ = 0;
    Page page_ = Page::board; // the page on show
    std::optional<Page> goto_;
    bool exit_ = false, restart_ = false;
    std::int64_t cache_bytes_ = -1; // the pictures and torrent files on disk; negative: not looked yet
    std::vector<hui::audio::Cue> cues_;
    std::optional<std::pair<Title, std::string>> open_req_;
    std::string want_streams_video_; // open_title: show these streams as soon as the details are in
    bool resume_play_ = false;       // open_title: play the remembered stream as soon as the details are in
    bool resuming_ = false;          // the launch screen is up before play_stream has been called
    bool resumed_from_board_ = false; // the title's page is open behind the Board only for playing
    std::string resume_video_;
    double clock_ = 0;
    Cursor last_cursor_;
    double last_art_ = 0;
    bool art_dirty_ = true;
    double toast_until_ = 0;

    // addons and library
    std::vector<std::unique_ptr<::Addon>> addons_;
    bool addons_loading_ = false;
    bool board_loading_ = false; // some catalog of the Board has not answered yet
    bool boot_done_ = false;
    std::vector<std::string> wall_urls_; // the sign-in screen's posters, in the order they were first seen
    bool boot_again_ = false; // waiting again, after the sign-in screen, for the account's own Board
    double boot_start_ = 0.0;
    int addons_gen_ = 0;
    std::map<std::string, json> library_; // library items by _id
    bool library_loaded_ = false;

    // details of titles the library listed without them, by "type:id"
    std::map<std::string, Item> meta_cache_;
    std::set<std::string> meta_asked_;

    // board
    std::vector<BoardRow> board_;
    std::vector<int> board_map_; // content row -> board_ index
    int home_gen_ = 0;

    // discover
    struct DiscCatalog
    {
        const ::Addon *addon;
        const Catalog *catalog;
    };
    std::vector<std::string> disc_types_;
    std::string disc_type_;
    std::vector<DiscCatalog> disc_catalogs_;
    int disc_catalog_ = 0;
    std::string disc_genre_;
    std::vector<Item> disc_items_;
    bool disc_loading_ = false, disc_end_ = false;
    int disc_gen_ = 0;

    // library
    std::vector<Item> lib_items_;
    std::string lib_type_;
    int lib_sort_ = 0; // 0 recent, 1 A-Z, 2 most watched

    // dropdown
    std::function<void(int)> dropdown_chosen_;

    // sign-in
    std::string login_code_raw_, login_qr_url_;
    double login_next_poll_ = 0, login_expires_ = 0;
    bool login_polling_ = false;
    bool login_failed_ = false; // no code could be got (tried again shortly while the sign-in screen is up)
    double login_retry_at_ = 0;
    int login_gen_ = 0;
    int debrid_confirm_ = 0;                     // 1 or 2: the press that disconnects is pending
    bool dl_active_ = false;                     // the sign-in dialog is showing a Torbox code
    std::string dl_device_code_;
    double dl_next_poll_ = 0, dl_expires_ = 0;
    int dl_interval_ = 5;
    bool dl_polling_ = false;
    bool confirm_sign_out_ = false;

    // detail
    Item d_item_;
    ::Meta d_meta_;
    bool d_meta_loaded_ = false;
    std::vector<int> d_seasons_;
    int d_season_idx_ = 0;
    std::vector<const ::Video *> d_season_videos_;
    std::string d_video_id_;
    std::string d_stream_heading_;
    std::vector<::Stream> d_streams_; // in the order the screen shows them
    std::vector<::Stream> d_found_;   // as the addons sent them
    std::vector<std::string> d_sources_; // the addons asked, in the order they are installed
    std::vector<std::string> d_waiting_; // the ones that have not answered yet
    // The colours picked last (palette_for): what they were picked from, and since when a logo is waited for.
    Palette palette_;
    std::string palette_key_, palette_wait_key_;
    double palette_wait_ = 0;
    std::string d_addon_, d_quality_;    // chosen in the pickers, empty for all; kept from title to title
    // Usenet releases asked for at the provider (stream_tests.hpp), by the address of their NZB, for this run of the app.
    std::map<std::string, Tested> d_tested_;
    std::shared_ptr<std::atomic<bool>> d_test_cancel_;
    bool d_test_off_ = false; // the indexer's limit is reached
    Tested tested(const ::Stream &st) const;
    void detail_test(const std::vector<::Stream> &shown);
    void detail_test_stop();
    int d_gen_ = 0, d_pending_ = 0, d_answered_ = 0, d_meta_gen_ = 0;
    bool d_open_ = false;

    // search
    Ime ime_;
    std::function<void(const std::string &)> text_done_;
    std::vector<BoardRow> search_;
    std::vector<int> search_map_;
    int search_gen_ = 0, search_pending_ = 0;

    // playing
    Player player_;
    Item w_item_;
    std::string w_video_id_;
    ::Stream w_stream_;
    std::vector<WatchSub> w_subs_;
    int w_sub_active_ = -1; // index in w_subs_, -1 off
    double w_sub_delay_ = 0;
    double w_scrub_at_ = 0;     // the last push while moving through the film
    double w_stick_since_ = -1; // when the stick was pushed over, -1 at rest
    double w_stick_tick_ = 0;
    double w_info_until_ = 0, w_last_save_ = 0, w_last_saved_pos_ = -1;
    double w_lib_tick_ = 0, w_lib_push_ = 0;
    bool w_lib_watched_sent_ = false;
    mutable std::string d_bits_src_;
    mutable watched::Bits d_bits_;
    bool hdr_scanout_ = false;
    SkipOffers w_offers_;
    bool w_look_done_ = false; // the player has its colours and logo
    SkipTimes w_introdb_;
    bool w_skips_dirty_ = false;
    double w_offer_tick_ = 0;
    double w_intro_seen_ = -1; // when its button was last up
    std::string w_next_thumb_; // the next episode's picture
    bool w_started_ = false, w_menu_built_ = false, w_auto_sub_done_ = false, w_heavy_warned_ = false, w_colour_warned_ = false;
    bool w_menu_dirty_ = false;
    double w_stats_at_ = 0, w_stats_logged_ = 0;
    int w_gen_ = 0;
    std::shared_ptr<std::atomic<bool>> launch_cancel_;
    std::string subtitle_shown_;
    // the torrent's statistics while it starts or buffers
    double t_logged_ = 0;
    std::string t_stats_url_;
    int t_gen_ = 0;
    double t_next_poll_ = 0;
    bool t_polling_ = false, t_visible_ = false;
    int t_peers_ = 0, t_known_ = -1;
    double t_speed_ = 0;
    bool t_has_meta_ = false;
    int t_unchoked_ = 0;
    float launch_goal_ = 0.0f; // where the ring is going
    int64_t launch_have_ = 0;
    double launch_logged_ = 0;
    // the next episode, picked once its streams are in
    bool autoplay_pending_ = false;
    int autoplay_tier_ = 0; // 0 = explicit user pick, 1..5 = match_saved_source tier, 6 = weak fallback
    SavedSource autoplay_saved_;
    std::string autoplay_binge_, autoplay_addon_;

    // "See all" on the Board: which catalog Discover should open on.
    std::string see_all_addon_, see_all_catalog_, see_all_type_;
    std::vector<std::string> addon_logos_;
};

template <typename T> void Session::bg(std::function<T()> work, std::function<void(T &)> done)
{
    g_tasks.run<T>(std::move(work), std::move(done));
}

template <typename T> void Session::bg_now(std::function<T()> work, std::function<void(T &)> done)
{
    g_tasks_now.run<T>(std::move(work), std::move(done));
}

} // namespace sx
