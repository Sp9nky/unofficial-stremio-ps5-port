// Playing: starting a stream (the app's own torrent engine, a streaming server or a
// direct link), the player's state for the screens, tracks, subtitles, and what
// was watched.

#include "video_fit.hpp"
#include "session.hpp"

#include "hdr_out.hpp"
#include "player_menu.hpp"
#include "stream_json.hpp"
#include "system_status.hpp"

#include "http.h"
#include "torrent/engine.h"
#include "torrent/torrent_stream.h"
#include "usenet/usenet_stream.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <thread>

namespace sx
{

namespace
{

constexpr double kInfoSeconds = 5.0;
constexpr double kSaveEvery = 30.0;

// A cue's markup (<em>, <strong>, <br/>, entities) as the plain lines the player draws.
std::string plain_cue(const std::string &rml)
{
    std::string out;
    for (std::size_t i = 0; i < rml.size();)
    {
        if (rml[i] == '<')
        {
            const std::size_t end = rml.find('>', i);
            if (end == std::string::npos)
                break;
            if (rml.compare(i, 3, "<br") == 0)
                out += '\n';
            i = end + 1;
        }
        else if (rml[i] == '&')
        {
            const std::size_t end = rml.find(';', i);
            const std::string entity = end == std::string::npos ? "" : rml.substr(i, end - i + 1);
            if (entity == "&amp;")
                out += '&';
            else if (entity == "&lt;")
                out += '<';
            else if (entity == "&gt;")
                out += '>';
            else if (entity == "&quot;")
                out += '"';
            else if (entity == "&apos;" || entity == "&#39;")
                out += '\'';
            else if (entity == "&#123;")
                out += '{';
            else if (entity == "&#125;")
                out += '}';
            else
            {
                out += rml[i];
                ++i;
                continue;
            }
            i = end + 1;
        }
        else
        {
            out += rml[i++];
        }
    }
    return out;
}

} // namespace

std::string Session::server() const
{
    std::string s = trim(prefs_.server_url);
    while (!s.empty() && s.back() == '/')
        s.pop_back();
    if (!s.empty() && !starts_with(s, "http://") && !starts_with(s, "https://"))
        s = "http://" + s;
    return s;
}

bool Session::uses_server() const
{
    return !prefs_.builtin_torrents && !server().empty();
}

std::vector<std::string> Session::pref_langs(const std::string &list) const
{
    std::vector<std::string> out;
    for (const auto &part : split(list, ','))
    {
        const std::string p = trim(part);
        if (p.empty() || p == "-")
            continue;
        out.push_back(language_to_iso639_2(p));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Starting a stream

void Session::detail_play(int index)
{
    if (index < 0 || index >= static_cast<int>(d_streams_.size()))
        return;
    autoplay_pending_ = false;
    play_stream(d_streams_[static_cast<std::size_t>(index)]);
}

void Session::play_stream(const ::Stream &st)
{
    const bool was_resuming = resuming_;
    const auto refuse = [&](const char *message) {
        if (was_resuming)
        {
            resuming_ = false;
            resumed_from_board_ = false;
            watch_stop(false);
        }
        say(message, 6.0, true);
    };
    const std::string srv = server();
    // Real-Debrid / Torbox (src/debrid.cpp): a stream they can resolve is turned into a link first and then plays as
    // a direct link. Without a key nothing here changes.
    int debrid_season = -1, debrid_episode = -1;
    if (detail.series)
        for (const auto &v : d_meta_.videos)
            if (v.id == d_video_id_)
            {
                debrid_season = v.season;
                debrid_episode = v.episode;
            }
    const debrid::Credentials debrid_keys = debrid_creds();
    const debrid::Service debrid_service = debrid::service_for(st, debrid_keys, debrid_season, debrid_episode);
    const bool debrid_play = debrid_service != debrid::Service::none;
    const bool usenet = !debrid_play && st.usenet();
    if (st.url.empty() && st.info_hash.empty() && !debrid_play && !usenet)
    {
        refuse("Connect Real-Debrid or Torbox in Settings to play this stream.");
        return;
    }
    const bool torrent = !debrid_play && st.url.empty() && !st.info_hash.empty();
    // Settings decides: torrents play through the streaming server when it is on, else with the app's own engine.
    const bool builtin = torrent && !uses_server();
    if (watching && !resuming_)
        return;
    resuming_ = false;

    // What is being played, for progress and the player's titles.
    w_item_ = d_item_;
    if (d_meta_loaded_)
    {
        w_item_.name = d_meta_.name.empty() ? d_item_.name : d_meta_.name;
        w_item_.type = d_meta_.type.empty() ? d_item_.type : d_meta_.type;
        if (!d_meta_.poster.empty())
            w_item_.poster = d_meta_.poster;
        if (!d_meta_.background.empty())
            w_item_.background = d_meta_.background;
        if (!d_meta_.logo.empty())
            w_item_.logo = d_meta_.logo;
    }
    w_video_id_ = d_video_id_;
    w_stream_ = st;
    // Remembered, so that Continue Watching can play this same stream again.
    {
        Progress &p = progress_[w_item_.id];
        p.type = w_item_.type;
        p.name = w_item_.name;
        p.poster = w_item_.poster;
        p.stream_json = stream_to_json(st).dump();
        p.stream_video_id = w_video_id_;
        save_progress();
    }

    std::string title = w_item_.name, subtitle;
    int season = -1, episode = -1;
    if (detail.series)
    {
        for (const auto &v : d_meta_.videos)
            if (v.id == w_video_id_)
            {
                season = v.season;
                episode = v.episode;
                subtitle = "S" + std::to_string(v.season) + " E" + std::to_string(v.episode) +
                           (v.title.empty() ? "" : "  \xC2\xB7  " + v.title);
            }
    }

    // Resume where it was left.
    double start = 0;
    for (const Item &cw : continue_watching())
    {
        if (cw.id != w_item_.id)
            continue;
        const bool same_video = cw.video_id.empty() || cw.video_id == w_video_id_ || !detail.series;
        if (same_video && cw.offset > 5 && (cw.duration <= 0 || cw.offset < cw.duration * 0.95))
            start = cw.offset;
    }

    const int gen = ++w_gen_;
    launch = LaunchState();
    launch.title = title;
    launch.subtitle = subtitle.empty() ? detail.title.year : subtitle; // a film's year: here, not in the player
    launch.source = st.addon;
    {
        const Stream v = stream_view(st);
        launch.quality = v.resolution;
        if (!v.tags.empty())
            launch.quality += "  \xC2\xB7  " + v.tags;
        if (!v.size.empty())
            launch.quality += "  \xC2\xB7  " + v.size;
    }
    launch.stages = {"Finding sources", "Connecting to peers", "Filling the buffer", "Starting"};
    if (debrid_play)
        launch.stages[1] = std::string("Getting the link from ") + debrid::service_name(debrid_service);
    if (usenet)
    {
        launch.stages[0] = "Finding the video on Usenet";
        launch.stages[1] = "Opening the video";
    }
    launch.stage = 0;
    launch.progress = -1.0f;
    launch_goal_ = 0.0f;
    launch_have_ = 0;
    ++t_gen_;      // the last torrent's numbers, until this one reports
    t_known_ = -1;
    t_peers_ = t_unchoked_ = 0;
    t_speed_ = 0;
    t_has_meta_ = false;
    launch.torrent = torrent;
    launch.hash = st.info_hash;
    launch_open = true;
    detail_test_stop(); // the connections and threads are for the video now
    cue(hui::audio::Cue::launch);
    watching = true;
    playing = PlayerState();
    playing.title = title;
    playing.subtitle = subtitle;
    playing.controls = true;
    art_dirty_ = true;

    struct Res
    {
        std::string url, error;
        std::vector<std::string> headers;
        int file_idx = -1;
    };
    if (builtin)
        torrent_stats_start(TorrentStream::make_url(st.info_hash, -1), st.info_hash);
    else if (torrent)
        torrent_stats_start(srv + "/" + st.info_hash + "/stats.json", st.info_hash);
    else
        t_visible_ = false;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    launch_cancel_ = cancel;
    const ::Stream s = st;
    bg_now<Res>(
        [s, srv, torrent, builtin, usenet, season, episode, cancel, debrid_play, debrid_keys, debrid_service]() {
            Res r;
            if (usenet)
            {
                std::string err;
                r.url = UsenetStream::open(s.nzb_url, s.nzb_servers, season, episode, s.file_must_include, cancel.get(), &err);
                if (r.url.empty())
                    r.error = err == "cancelled" ? err : "Can't play this from Usenet: " + err + ".";
                return r;
            }
            std::string media = s.url;
            if (!s.url.empty())
                r.headers = s.request_headers;
            if (debrid_play)
            {
                const debrid::Outcome o = debrid::resolve(s, debrid_keys, season, episode, cancel.get());
                if (!o.ok())
                {
                    dlog("debrid: %s: %s %s", debrid::service_name(debrid_service), o.status.c_str(), o.detail.c_str());
                    r.error = cancel->load() ? "cancelled" : debrid::explain(o, debrid_service);
                    return r;
                }
                dlog("debrid: %s link for %s (%lld MB)", debrid::service_name(debrid_service), o.filename.c_str(), o.size >> 20);
                media = o.url;
            }
            if (builtin)
            {
                // The app's own engine: start it, wait for the file list (the peers
                // send it when the addon gave only the hash), pick the file and play
                // it from the engine.
                bt::Engine &eng = bt::Engine::get();
                eng.start(s.info_hash, s.sources);
                std::vector<bt::FileInfo> files;
                std::string err;
                if (!eng.wait_metadata(s.info_hash, files, cancel.get(), 900, &err))
                {
                    if (err == "cancelled")
                        r.error = "cancelled";
                    else if (err == "timed out")
                        r.error = "No peers sent this torrent's file list in 15 minutes. Try another stream.";
                    else
                        r.error = "The torrent couldn't start (" + err + ").";
                    return r;
                }
                int idx = s.file_idx;
                if (idx < 0 || static_cast<std::size_t>(idx) >= files.size())
                    idx = bt::Engine::guess_file(files, season, episode, s.file_must_include);
                if (idx < 0)
                {
                    r.error = "This torrent has no video file.";
                    return r;
                }
                dlog("torrent %s: playing file %d, %s", s.info_hash.c_str(), idx, files[static_cast<std::size_t>(idx)].path.c_str());
                eng.select_file(s.info_hash, idx);
                r.url = TorrentStream::make_url(s.info_hash, idx);
                r.file_idx = idx;
                return r;
            }
            if (torrent)
            {
                // As Stremio's own player does: with no trackers from the addon and a
                // known file, play the file URL straight away and let the server find
                // peers its own way. Only otherwise ask it to /create the torrent first.
                int idx = s.file_idx;
                std::vector<std::string> sources;
                for (const auto &x : s.sources)
                {
                    const std::string src = starts_with(x, "tracker:") || starts_with(x, "dht:") ? x : "tracker:" + x;
                    if (std::find(sources.begin(), sources.end(), src) == sources.end())
                        sources.push_back(src);
                }
                if (!sources.empty() || idx < 0)
                {
                    json body;
                    body["torrent"] = {{"infoHash", s.info_hash}};
                    if (!sources.empty())
                    {
                        std::vector<std::string> all = {"dht:" + s.info_hash};
                        for (const auto &x : sources)
                            if (x != all[0])
                                all.push_back(x);
                        sources = all;
                        body["peerSearch"] = {{"sources", sources}, {"min", 40}, {"max", 200}};
                    }
                    if (idx < 0)
                    {
                        json guess = json::object();
                        if (season >= 0)
                            guess["season"] = season;
                        if (episode >= 0)
                            guess["episode"] = episode;
                        body["guessFileIdx"] = guess;
                    }
                    else
                    {
                        body["guessFileIdx"] = false;
                    }
                    // With few seeders the server may need minutes to get the torrent's
                    // metadata: wait 15 minutes (Circle cancels). A proxy in front of the
                    // server answers 502/503/504 when it tires of waiting: that means
                    // "not yet", so ask again.
                    const double deadline = now_seconds() + 900;
                    HttpResponse h;
                    for (;;)
                    {
                        const long left = static_cast<long>(deadline - now_seconds());
                        h = http_post_json(srv + "/" + s.info_hash + "/create", body.dump(), std::max(left, 1L), cancel.get());
                        const bool not_yet = h.error.empty() && h.status >= 502 && h.status <= 504;
                        if (!not_yet || cancel->load() || now_seconds() + 3 >= deadline)
                            break;
                        dlog("torrent: server answered HTTP %ld to /create, asking again", h.status);
                        for (int i = 0; i < 20 && !cancel->load(); ++i)
                            std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                    if (cancel->load())
                        h.error = "cancelled";
                    if (!h.error.empty() || !h.ok())
                    {
                        if (h.error == "cancelled")
                            r.error = "cancelled";
                        else if (h.error.find("timed out") != std::string::npos)
                            r.error = "Your streaming server found no peers for this torrent in 15 minutes. Try another stream.";
                        else
                            r.error = "Your streaming server: " + h.describe();
                        return r;
                    }
                    if (idx < 0 && s.file_must_include.empty())
                    {
                        const json j = json::parse(h.body, nullptr, false);
                        idx = static_cast<int>(jnum(j, "guessedFileIdx", 0));
                    }
                }
                // No fileIdx but fileMustInclude: as stremio-core does, the URL says -1 and carries the regexes as "f"
                // parameters; the server picks the file that matches them.
                media = srv + "/" + s.info_hash + "/" + std::to_string(idx);
                std::string query;
                for (const auto &x : sources)
                    query += (query.empty() ? "?tr=" : "&tr=") + url_encode(x);
                if (idx < 0)
                    for (const auto &x : s.file_must_include)
                        query += (query.empty() ? "?f=" : "&f=") + url_encode(x);
                media += query;
                r.file_idx = idx;
                r.headers.clear();
            }
            r.url = media;
            return r;
        },
        [this, gen, start, title, subtitle, srv, s, builtin](Res &r) {
            if (gen != w_gen_ || !launch_open)
            {
                UsenetStream::discard(r.url); // left while it was opening
                return;
            }
            if (!r.error.empty())
            {
                if (s.usenet() && r.error.find("no longer on Usenet") != std::string::npos)
                    d_tested_[s.nzb_url] = Tested::gone;
                watch_stop(false);
                if (r.error != "cancelled")
                    say(r.error, 8.0, true);
                return;
            }
            if (builtin)
                t_stats_url_ = r.url;
            else if (r.file_idx >= 0)
                t_stats_url_ = srv + "/" + s.info_hash + "/" + std::to_string(r.file_idx) + "/stats.json";
            watch_start(r.url, r.headers, start, title, subtitle);
        });
}

void Session::watch_start(const std::string &url, const std::vector<std::string> &headers, double start,
                          const std::string &title, const std::string &subtitle)
{
    Player::Options o;
    o.url = url;
    o.parallel = true; // several connections and the long read-ahead
    o.headers = headers;
    o.start = start;
    o.audio_langs = pref_langs(prefs_.audio_langs);
    player_.set_volume(prefs_.volume);
    player_.open(o);

    playing.title = title;
    playing.subtitle = subtitle;
    playing.position = start;
    playing.duration = 0;
    playing.paused = false;
    playing.buffering = -1;
    playing.sub_size = prefs_.sub_size == "sub-s" ? 0 : prefs_.sub_size == "sub-l" ? 2 : 1;
    w_started_ = false;
    w_heavy_warned_ = false;
    w_colour_warned_ = false;
    w_menu_built_ = false;
    w_auto_sub_done_ = false;
    w_subs_.clear();
    w_sub_active_ = -1;
    w_sub_delay_ = 0;
    playing.scrub = -1;
    playing.menu = false;
    w_stick_since_ = -1;
    subtitle_shown_.clear();
    w_last_save_ = now_seconds();
    w_last_saved_pos_ = -1;
    library_begin();
    w_info_until_ = now_seconds() + kInfoSeconds;
    launch.stage = 1;
    watch_load_addon_subtitles();
    watch_find_skips();
}

// ---------------------------------------------------------------------------
// The torrent's statistics (peers, speed, how much of the file is there)

void Session::torrent_stats_start(const std::string &url, const std::string &info_hash)
{
    ++t_gen_;
    t_stats_url_ = url;
    t_peers_ = 0;
    t_known_ = -1;
    t_speed_ = 0;
    t_has_meta_ = false;
    t_unchoked_ = 0;
    t_visible_ = true;
    t_next_poll_ = 0;
    t_polling_ = false;
    launch.hash = info_hash;
}

void Session::torrent_stats_poll()
{
    if (t_polling_ || now_seconds() < t_next_poll_)
        return;
    t_polling_ = true;
    const int gen = t_gen_;
    const std::string url = t_stats_url_;
    struct Stats
    {
        bool ok = false;
        double peers = 0, speed = 0, progress = -1;
        int known = -1; // the app's own engine only
        bool has_meta = false;
        int unchoked = 0;
        std::string log; // the server's stats.json names, for the log
    };
    bg<Stats>(
        [url]() {
            Stats s;
            if (TorrentStream::is_url(url))
            { // the app's own engine
                const bt::Stats es = bt::Engine::get().stats(url.substr(10, 40));
                s.ok = es.found;
                s.peers = es.peers;
                s.speed = es.download_rate;
                s.progress = es.file_progress;
                s.known = es.known_peers;
                s.has_meta = es.has_metadata;
                s.unchoked = es.unchoked;
                char b[256];
                snprintf(b, sizeof b,
                         "peers=%d unchoked=%d queued=%d known=%d swarmPaused=%d peerSearchRunning=%d stable=%d "
                         "downloadSpeed=%.0f streamProgress=%.3f",
                         es.peers, es.unchoked, es.queued, es.known_peers, es.swarm_paused, es.peer_search_running,
                         es.stable, es.download_rate, es.file_progress);
                s.log = b;
                return s;
            }
            const HttpResponse h = http_get(url, 5);
            if (!h.ok())
                return s;
            const json j = json::parse(h.body, nullptr, false);
            if (!j.is_object())
                return s;
            s.ok = true;
            s.peers = jnum(j, "peers");
            s.speed = jnum(j, "downloadSpeed");
            if (j.contains("streamProgress"))
                s.progress = jnum(j, "streamProgress");
            char b[256];
            snprintf(b, sizeof b,
                     "peers=%.0f unchoked=%.0f queued=%.0f swarmPaused=%d peerSearchRunning=%d downloadSpeed=%.0f "
                     "streamProgress=%.3f",
                     s.peers, jnum(j, "unchoked"), jnum(j, "queued"), jbool(j, "swarmPaused"),
                     jbool(j, "peerSearchRunning"), s.speed, s.progress);
            s.log = b;
            return s;
        },
        [this, gen](Stats &s) {
            t_polling_ = false;
            t_next_poll_ = now_seconds() + 1;
            if (gen != t_gen_ || !s.ok)
                return;
            t_peers_ = static_cast<int>(s.peers);
            t_speed_ = s.speed;
            t_known_ = s.known;
            t_has_meta_ = s.has_meta;
            t_unchoked_ = s.unchoked;
            if (now_seconds() - t_logged_ >= 10.0)
            {
                t_logged_ = now_seconds();
                dlog("torrent stats: %s", s.log.c_str());
            }
        });
}

// ---------------------------------------------------------------------------
// While it plays

void Session::watch_show_info()
{
    w_info_until_ = now_seconds() + kInfoSeconds;
}

// The ring: the way to the first picture. For a torrent the first 30% is finding people to download from (addresses,
// connections, the film's details, someone who agrees to send), the rest what has arrived of the bytes it takes to start. It never goes back; when nothing arrives it stands still.
void Session::watch_launch_progress(Player::State st)
{
    if (launch.torrent)
    {
        launch.peers = std::to_string(t_peers_);
        char speed[32];
        std::snprintf(speed, sizeof(speed), "%.1f MB/s", t_speed_ / (1024.0 * 1024.0));
        launch.speed = speed;
    }
    float found = 0.10f;
    if (launch.torrent)
        found = (t_known_ > 0 ? 0.06f : 0.0f) + 0.02f * static_cast<float>(std::clamp(t_peers_, 0, 5)) + (t_has_meta_ ? 0.07f : 0.0f) +
                (t_unchoked_ > 0 ? 0.07f : 0.0f);
    int64_t have = 0, need = 0;
    if (st != Player::State::Idle)
        player_.start_progress(&have, &need);
    if (need > 0)
    {
        have = std::min(have, need);
        if (have > 0)
            launch.stage = std::max(launch.stage, 2);
        launch_goal_ = std::max(launch_goal_, found + (1.0f - found) * static_cast<float>(have) / static_cast<float>(need));
        launch_have_ = std::max(launch_have_, have);
        char text[48];
        std::snprintf(text, sizeof(text), "%lld of %lld MB", static_cast<long long>(std::min(launch_have_, need) >> 20),
                      static_cast<long long>(std::max<int64_t>(1, need >> 20)));
        launch.done = text;
    }
    else if (launch.torrent)
        launch_goal_ = std::max(launch_goal_, found);
    if (now_seconds() - launch_logged_ > 2.0)
    {
        launch_logged_ = now_seconds();
        dlog("launch: ring at %.0f%%, step %d, %s", launch_goal_ * 100.0f, launch.stage, launch.done.c_str());
    }
    if (launch_goal_ > 0.0f) // glides there: the numbers come a few times a second
        launch.progress = std::max(launch.progress, 0.0f) + (launch_goal_ - std::max(launch.progress, 0.0f)) * 0.12f;
}

void Session::watch_update()
{
    const double now = now_seconds();
    const Player::State st = player_.state();
    player_.log_stats();
    // The PlayStation's menu is over the app (the PS button), or the app is in the background: pause.
    // It stays paused until Cross.
    {
        const SystemStatus sys = read_system_status();
        if (sys.valid && (sys.overlaid || sys.background) && w_started_ && !player_.paused())
        {
            player_.set_paused(true);
            dlog("playback paused: the system menu is over the app");
        }
    }

    if (st == Player::State::Failed)
    {
        const std::string err = player_.error();
        watch_stop(false);
        say("Playback failed: " + err +
                (w_stream_.info_hash.empty() ? "" : ". The torrent may have no seeders; try another stream."),
            8.0, true);
        return;
    }
    if (st == Player::State::Ended)
    {
        watch_save_progress(true, true); // it played to the end
        const bool next = prefs_.autoplay_next && detail.series;
        watch_stop(true);
        if (next)
            watch_next_episode();
        return;
    }

    int pct = 0;
    const bool buffering = player_.buffering(&pct);
    if (t_visible_ && (launch_open || buffering))
        torrent_stats_poll();

    if (launch_open)
    {
        // Say what is going on. Before the file is requested the torrent engine
        // knows how far it has got; then the player opens it and fills its buffer.
        if (st == Player::State::Idle)
        {
            launch.stage = t_known_ <= 0 ? 0 : (t_has_meta_ ? 2 : 1);
        }
        else if (st == Player::State::Opening)
        {
            launch.stage = 1;
        }
        else if (buffering)
        {
            launch.stage = 2;
        }
        else
        {
            launch.stage = 3;
            launch_open = false;
            w_started_ = true;
            if (!toast.error)
                toast_open = false; // what the loading screen said is not for the film
        }
    }
    if (launch_open)
        watch_launch_progress(st);

    if (st == Player::State::Playing && !w_menu_built_)
    {
        // The file is open: its own subtitle tracks go first.
        w_menu_built_ = true;
        std::vector<WatchSub> embedded;
        for (const auto &t : player_.subtitle_tracks())
        {
            WatchSub s;
            s.label = t.label + " (in file)";
            s.lang = t.lang;
            s.embedded = t.stream;
            embedded.push_back(s);
        }
        w_subs_.insert(w_subs_.begin(), embedded.begin(), embedded.end());
        if (w_sub_active_ >= 0)
            w_sub_active_ += static_cast<int>(embedded.size());
        watch_auto_subtitles();
        w_menu_dirty_ = true;
        w_skips_dirty_ = true;
    }

    const double pos = player_.position();
    const double dur = player_.duration();

    // The subtitle on screen.
    std::string sub;
    if (w_sub_active_ >= 0 && w_sub_active_ < static_cast<int>(w_subs_.size()))
    {
        WatchSub &ws = w_subs_[static_cast<std::size_t>(w_sub_active_)];
        const double t = pos - w_sub_delay_;
        if (ws.embedded >= 0)
            sub = player_.embedded_subtitle(ws.embedded, t);
        else if (!ws.cues.empty())
            sub = cues_at(ws.cues, t);
    }
    if (sub != subtitle_shown_)
    {
        subtitle_shown_ = sub;
        playing.line = plain_cue(sub);
    }

    playing.position = pos;
    playing.duration = dur;
    playing.paused = player_.paused();
    playing.aspect = prefs_.aspect;
    playing.volume = prefs_.volume;
    playing.buffering = (buffering && w_started_) ? pct : -1;
    {
        char buf[96];
        if (t_visible_)
        {
            std::snprintf(buf, sizeof(buf), "%.1f MB/s  \xC2\xB7  %d peers", t_speed_ / (1024.0 * 1024.0), t_peers_);
            playing.net = buf;
        }
        else
        {
            playing.net.clear();
        }
    }
    std::string audio_label;
    for (const auto &t : player_.audio_tracks())
        if (t.stream == player_.audio_stream())
            audio_label = t.label;
    playing.audio = audio_label.empty() ? "-" : audio_label;
    playing.subs = (w_sub_active_ >= 0 && w_sub_active_ < static_cast<int>(w_subs_.size()))
                       ? w_subs_[static_cast<std::size_t>(w_sub_active_)].label
                       : "Off";
    // The decoder, frame rate and buffer: on the controls, and in the log every 10 seconds.
    if (now - w_stats_at_ > 0.5)
    {
        w_stats_at_ = now;
        playing.stats = player_.stats();
    }
    if (now - w_stats_logged_ > 10.0 && st == Player::State::Playing)
    {
        w_stats_logged_ = now;
        dlog("player: %s", playing.stats.c_str());
    }
    playing.has_next = !next_episode_id().empty();
    // The last episode of all is laid out like a film; until the list of episodes is known, assume there are more.
    const bool episodes_known = d_open_ && d_meta_loaded_ && d_item_.id == w_item_.id;
    playing.series = playing.has_next || (w_item_.type == "series" && !episodes_known);
    playing.controls = now < w_info_until_ || playing.paused || playing.menu || playing.volume_open || playing.scrub >= 0;
    {
        const bool free = w_started_ && !playing.menu && playing.scrub < 0 && !buffering && st == Player::State::Playing;
        if (w_skips_dirty_ && w_menu_built_)
        {
            w_skips_dirty_ = false;
            w_offers_.times = skip_times(player_.chapters(), w_introdb_, dur);
            const SkipTimes &t = w_offers_.times;
            dlog("skip: intro %.0f to %.0f s, credits at %.0f of %.0f s", t.intro_from, t.intro_to, t.credits, dur);
        }
        const PlayerState::Offer was = playing.offer;
        const Offer o = prefs_.skip_buttons ? w_offers_.at(pos, playing.has_next, free, playing.controls, std::min(0.1, now - w_offer_tick_)) : Offer::None;
        w_offer_tick_ = now;
        playing.offer = o == Offer::Intro ? PlayerState::Offer::skip_intro : o == Offer::Next ? PlayerState::Offer::next_episode : PlayerState::Offer::none;
        focus_offer(playing, was == PlayerState::Offer::none);
        if (playing.offer == PlayerState::Offer::skip_intro && offer_has_cross(playing))
            w_intro_seen_ = now;
        if (playing.offer != was && playing.offer == PlayerState::Offer::next_episode)
            for (const ::Video &v : d_meta_.videos)
                if (v.id == next_episode_id())
                {
                    playing.next_number = "S" + std::to_string(v.season) + " E" + std::to_string(v.episode);
                    playing.next_title = v.title.empty() ? "Episode " + std::to_string(v.episode) : v.title;
                    w_next_thumb_ = v.thumbnail;
                    playing.next_thumb = 0;
                }
    }
    if (playing.menu && w_menu_dirty_)
        watch_build_menu();

    if (w_started_ && now - w_last_save_ > kSaveEvery)
    {
        w_last_save_ = now;
        watch_save_progress(false);
    }
    if (w_started_ && st == Player::State::Playing && now - w_lib_tick_ >= 1.0)
    {
        w_lib_tick_ = now;
        library_time_changed(false);
    }
    if (!w_colour_warned_ && !player_.colour_warning().empty() && player_.state() == Player::State::Playing)
    {
        w_colour_warned_ = true;
        say(player_.colour_warning(), 12.0, true);
    }
    if (player_.too_heavy() && !w_heavy_warned_)
    {
        w_heavy_warned_ = true;
        say("This video is too heavy to decode smoothly. Pick a 1080p stream.",
            10.0);
    }
}

void Session::upload_video()
{
    const Player::Picture *pic = player_.present();
    if (!pic)
        return;
    if (pic->hdr)
    {
        // A 10-bit PQ picture for the HDR output. If the screen is not in HDR (it was switched back a moment ago),
        // it is skipped: the SDR pictures take over.
        if (!hdr_scanout_)
            return;
        if (pic->gpu)
        {
            // The decoder's planes, as they are (the pass converts them: native size, no CPU work)
            hdr::VideoPlanes planes;
            planes.y = video_plane_y;
            planes.uv = video_plane_uv;
            planes.w = video_plane_w;
            planes.h = video_plane_h;
            const std::size_t y_bytes = static_cast<std::size_t>(pic->w) * static_cast<std::size_t>(pic->h) * 2;
            if (!hdr::planes_upload(&planes, pic->w, pic->h, pic->rgba, pic->rgba + y_bytes))
            {
                // the driver refused the planes: from now on the CPU makes the 10-bit pictures
                player_.set_hdr_gpu(false);
                video_hdr = false;
                return;
            }
            video_plane_y = planes.y;
            video_plane_uv = planes.uv;
            video_plane_w = planes.w;
            video_plane_h = planes.h;
            video_high = pic->high_aligned;
            video_hlg = pic->hlg;
            video_disp_w = pic->dw;
            video_disp_h = pic->dh;
            video_gpu = true;
            video_hdr = true;
            return;
        }
        video_gpu = false;
        video_hdr = hdr::video_upload(&video_texture_hdr, &video_hdr_w, &video_hdr_h, pic->w, pic->h, pic->rgba);
        video_disp_w = pic->w;
        video_disp_h = pic->h;
        return;
    }
    video_hdr = false;
    if (pic->gpu)
    {
        // 10-bit SDR planes, converted on the GPU into an ordinary texture (Nuvio's p010_sdr pipeline)
        hdr::VideoPlanes planes;
        planes.y = video_plane_y;
        planes.uv = video_plane_uv;
        planes.w = video_plane_w;
        planes.h = video_plane_h;
        const std::size_t y_bytes = static_cast<std::size_t>(pic->w) * static_cast<std::size_t>(pic->h) * 2;
        planes.high_aligned = pic->high_aligned;
        if (!hdr::planes_upload(&planes, pic->w, pic->h, pic->rgba, pic->rgba + y_bytes))
        {
            player_.set_sdr_gpu(false); // the driver refused the planes: the CPU makes these pictures from now on
            return;
        }
        video_plane_y = planes.y;
        video_plane_uv = planes.uv;
        video_plane_w = planes.w;
        video_plane_h = planes.h;
        if (!hdr::sdr_convert(&sdr_target_, planes, pic->dw, pic->dh, pic->bt601))
        {
            player_.set_sdr_gpu(false);
            return;
        }
        if (video_texture != 0 && !video_sdr_gpu_)
        {
            const GLuint old = video_texture;
            glDeleteTextures(1, &old);
        }
        video_texture = sdr_target_.texture;
        video_w = pic->dw;
        video_h = pic->dh;
        video_sdr_gpu_ = true;
        return;
    }
    if (video_sdr_gpu_)
    {
        video_texture = 0; // it is the GPU target's: that keeps it
        video_w = video_h = 0;
        video_sdr_gpu_ = false;
    }
    if (video_texture == 0 || pic->w != video_w || pic->h != video_h)
    {
        if (video_texture != 0)
        {
            const GLuint old = video_texture;
            glDeleteTextures(1, &old);
        }
        video_texture = renderer_->batch().create_texture(pic->w, pic->h, pic->rgba);
        video_w = pic->w;
        video_h = pic->h;
    }
    else
    {
        renderer_->batch().update_texture(video_texture, pic->w, pic->h, pic->rgba);
    }
}

bool Session::vrr_enabled() const
{
    return prefs_.match_refresh;
}

double Session::video_fps() const
{
    return watching && !launch_open && player_.state() == Player::State::Playing ? player_.fps() : 0.0;
}

bool Session::hdr_wanted() const
{
    // Start in SDR; HDR only while an HDR10 or HLG video plays (hdr::update also needs the link to run in HDR)
    return watching && !launch_open && player_.hdr_capable();
}

void Session::hdr_status_changed(const std::string &)
{
    // The state is in the log ("[HDR] status: ..."); there is no Settings row and no pop-up for it.
}

void Session::set_hdr_scanout(bool on)
{
    if (on == hdr_scanout_)
        return;
    hdr_scanout_ = on;
    player_.set_hdr_output(on); // from the next picture on, HDR video is made for the HDR output (or tone mapped again)
    if (!on)
        video_hdr = video_gpu = false;
}

void Session::watch_stop(bool ended)
{
    if (watching)
        toast_open = false; // a message about the video does not follow to the page behind it
    resume_play_ = false;
    resuming_ = false;
    if (w_started_ && !ended)
        watch_save_progress(true);
    if (ended && !w_video_id_.empty())
    {
        watched_.insert(w_video_id_);
        save_progress();
    }
    ++w_gen_;
    if (launch_cancel_)
        *launch_cancel_ = true;
    player_.close();
    watching = false;
    launch_open = false;
    t_visible_ = false;
    playing = PlayerState();
    subtitle_shown_.clear();
    if (video_sdr_gpu_)
    {
        hdr::sdr_release(&sdr_target_);
        video_texture = 0;
        video_w = video_h = 0;
        video_sdr_gpu_ = false;
    }
    if (video_texture != 0)
    {
        const GLuint old = video_texture;
        glDeleteTextures(1, &old);
        video_texture = 0;
        video_w = video_h = 0;
    }
    if (video_texture_hdr != 0)
    {
        const GLuint old = video_texture_hdr;
        glDeleteTextures(1, &old);
        video_texture_hdr = 0;
        video_hdr_w = video_hdr_h = 0;
    }
    if (video_plane_y != 0)
    {
        const GLuint old[2] = {video_plane_y, video_plane_uv};
        glDeleteTextures(2, old);
        video_plane_y = video_plane_uv = 0;
        video_plane_w = video_plane_h = 0;
    }
    video_hdr = video_gpu = false;
    // Back on the title's page: what was watched shows there.
    if (d_open_)
        for (std::size_t i = 0; i < detail.episodes.size() && i < d_season_videos_.size(); ++i)
            detail.episodes[i].watched = watched(d_season_videos_[i]->id);
    changed_ |= kDetail;
    refresh_board();
    refresh_library();
    if (d_open_ && !autoplay_pending_ && !d_sources_.empty())
        detail_refresh_streams(); // what was found out about the streams, and the tests go on
}

void Session::watch_save_progress(bool final, bool force_finished)
{
    const double pos = player_.position(), dur = player_.duration();
    if (dur <= 0 || w_item_.id.empty())
        return; // live streams
    const bool finished = force_finished || pos > dur * 0.9;
    if (!final && pos < 1)
        return;

    Progress &p = progress_[w_item_.id];
    p.type = w_item_.type;
    p.name = w_item_.name;
    p.poster = w_item_.poster;
    p.video_id = w_video_id_;
    p.time = finished ? 0 : pos;
    // Finished: Continue Watching goes on to the next episode (and shows its streams); else it is the one being watched.
    p.up_next = finished ? next_episode_id() : std::string();
    p.duration = dur;
    p.updated = now_epoch_ms();
    if (finished)
        watched_.insert(w_video_id_);
    save_progress();

    if (!signed_in())
        return;
    if (final)
        library_finish(finished);
    else
        library_time_changed(false);
}

// ---------------------------------------------------------------------------
// The account's library item, the way stremio-core's Player model keeps it: TimeChanged once a second, Seek, the
// video changing, Unload; the item is sent to the account at most every 90 seconds while playing (and at the end).

namespace
{
constexpr double kPushEvery = 90.0;       // core: PUSH_TO_LIBRARY_EVERY
constexpr double kWatchedThreshold = 0.7; // core: WATCHED_THRESHOLD_COEF
constexpr double kCreditsThreshold = 0.9; // core: CREDITS_THRESHOLD_COEF
} // namespace

json &Session::library_ensure(const Item &item)
{
    auto it = library_.find(item.id);
    if (it == library_.end())
    {
        const std::string now = iso8601_now();
        it = library_
                 .emplace(item.id,
                          json{{"_id", item.id},
                               {"name", item.name},
                               {"type", item.type},
                               {"poster", item.poster},
                               {"posterShape", "poster"},
                               {"removed", true},
                               {"temp", true},
                               {"_ctime", now},
                               {"state", json::object()},
                               {"behaviorHints",
                                {{"defaultVideoId", nullptr}, {"featuredVideoId", nullptr}, {"hasScheduledVideos", false}}}})
                 .first;
    }
    json &state = it->second["state"];
    if (!state.is_object())
        state = json::object();
    for (const auto &kv : {std::pair<const char *, json>{"timeWatched", 0},
                           {"overallTimeWatched", 0},
                           {"timesWatched", 0},
                           {"flaggedWatched", 0},
                           {"timeOffset", 0},
                           {"duration", 0},
                           {"noNotif", false},
                           {"watched", nullptr}})
        if (!state.contains(kv.first))
            state[kv.first] = kv.second;
    return it->second;
}

// A video is selected for playing (core: the item's video_id is the one being watched; a different video starts at 0).
void Session::library_begin()
{
    w_lib_tick_ = 0;
    w_lib_push_ = now_seconds();
    w_last_saved_pos_ = -1;
    w_lib_watched_sent_ = false;
    if (!signed_in() || w_item_.id.empty())
        return;
    json &state = library_ensure(w_item_)["state"];
    if (jstr(state, "video_id") != w_video_id_)
    {
        state["video_id"] = w_video_id_;
        state["timeOffset"] = 0;
        state["timeWatched"] = 0; // core: reset together with the offset when the video changes
    }
}

void Session::library_time_changed(bool force)
{
    const double pos = player_.position(), dur = player_.duration();
    if (!signed_in() || dur <= 0 || w_item_.id.empty() || pos < 1)
        return;
    json &item = library_ensure(w_item_);
    json &s = item["state"];
    const std::string now = iso8601_now();
    // Time watched grows with playing time, not with seeks.
    const double delta = w_last_saved_pos_ >= 0 ? pos - w_last_saved_pos_ : 0;
    w_last_saved_pos_ = pos;
    if (delta > 0 && delta < 5)
    {
        s["timeWatched"] = static_cast<std::int64_t>(jnum(s, "timeWatched") + delta * 1000);
        s["overallTimeWatched"] = static_cast<std::int64_t>(jnum(s, "overallTimeWatched") + delta * 1000);
    }
    s["lastWatched"] = now;
    s["timeOffset"] = static_cast<std::int64_t>(pos * 1000);
    s["duration"] = static_cast<std::int64_t>(dur * 1000);
    s["video_id"] = w_video_id_;
    // Past the watched threshold: counted once per play, and the account is told (core: send_watched).
    if (!w_lib_watched_sent_ && pos > dur * kWatchedThreshold)
    {
        w_lib_watched_sent_ = true;
        s["timesWatched"] = static_cast<int>(jnum(s, "timesWatched")) + 1;
        if (w_item_.type == "movie")
            s["flaggedWatched"] = 1;
        library_set_watched_bit(s, w_item_.id, w_video_id_, true);
        const std::string key = prefs_.auth_key, id = w_item_.id, type = w_item_.type;
        bg<bool>([key, id, type]() { return api_send_watched(key, id, type); },
                 [](bool &ok) { dlog("library: send watched %s", ok ? "ok" : "failed"); });
    }
    item["_mtime"] = now;
    if (force || now_seconds() - w_lib_push_ >= kPushEvery)
        library_push(force ? "forced" : "every 90 s", w_item_.id);
}

void Session::library_seek(double target_s)
{
    w_last_saved_pos_ = target_s; // the jump does not count as time watched
    if (!signed_in() || w_item_.id.empty())
        return;
    json &s = library_ensure(w_item_)["state"];
    s["timeOffset"] = static_cast<std::int64_t>(std::max(0.0, target_s) * 1000);
}

// Unload (or the end): past the credits threshold the item goes on to the next video, offset 0.
void Session::library_finish(bool force_finished)
{
    const double pos = player_.position(), dur = player_.duration();
    if (!signed_in() || dur <= 0 || w_item_.id.empty())
        return;
    json &item = library_ensure(w_item_);
    json &s = item["state"];
    const bool credits = force_finished || pos > dur * kCreditsThreshold;
    s["lastWatched"] = iso8601_now();
    s["duration"] = static_cast<std::int64_t>(dur * 1000);
    s["video_id"] = w_video_id_;
    s["timeOffset"] = static_cast<std::int64_t>(credits ? 0 : pos * 1000);
    if (credits)
    {
        if (!w_lib_watched_sent_)
        {
            s["timesWatched"] = static_cast<int>(jnum(s, "timesWatched")) + 1;
            if (w_item_.type == "movie")
                s["flaggedWatched"] = 1;
        }
        library_set_watched_bit(s, w_item_.id, w_video_id_, true);
        const std::string next = next_episode_id();
        if (!next.empty())
        {
            s["video_id"] = next; // core: NextVideo
            s["timeWatched"] = 0;
        }
    }
    item["_mtime"] = s["lastWatched"];
    library_push("stop", w_item_.id);
}

void Session::library_push(const char *why, const std::string &id)
{
    w_lib_push_ = now_seconds();
    const auto it = library_.find(id);
    if (it == library_.end() || !signed_in())
        return;
    if (!library_loaded_)
    {
        // The entry was made here and knows nothing of the account's: sending it would wipe the series' watched episodes.
        dlog("library: not loaded yet, %s is not sent (%s)", id.c_str(), why);
        load_library();
        return;
    }
    dlog("library: push %s (%s)", id.c_str(), why);
    const std::string key = prefs_.auth_key;
    const json changes = json::array({it->second});
    bg<ApiResult>([key, changes]() { return api_library_put(key, changes); },
                  [](ApiResult &r) {
                      if (!r.ok)
                          dlog("library put: %s", r.error.c_str());
                  });
}

// The account's watched field is a bit per video of the series (stremio-core's WatchedField).
bool Session::library_set_watched_bit(json &state, const std::string &item_id, const std::string &video_id, bool on)
{
    if (!d_meta_loaded_ || d_meta_.videos.empty() || d_meta_.id != item_id || video_id.empty())
        return false;
    const auto ids = watched::sorted_ids(d_meta_.videos);
    // Null in a new entry (library_ensure) and in the account's: json::value() throws on that.
    watched::Bits bits = watched::construct(jstr(state, "watched"), ids);
    if (!bits.set_video(video_id, on))
        return false;
    state["watched"] = bits.to_string();
    return true;
}

// Marking an episode watched or not from its page (core: MarkVideoAsWatched).
void Session::library_mark_video(const std::string &video_id, bool is_watched)
{
    if (!signed_in() || !d_open_)
        return;
    const Item &item = d_item_;
    if (!d_meta_loaded_ || d_meta_.videos.empty())
        return;
    json &entry = library_ensure(item);
    if (library_set_watched_bit(entry["state"], item.id, video_id, is_watched))
    {
        entry["_mtime"] = iso8601_now();
        library_push("mark video", item.id);
    }
}

void Session::watch_seek(double target_s)
{
    player_.seek(target_s);
    library_seek(target_s);
}

// ---------------------------------------------------------------------------
// The buttons

void Session::watch_input(const hui::InputFrame &in)
{
    using hui::Action;
    using hui::Direction;
    if (!watching)
        return;
    if (launch_open)
    {
        // The stream is still starting: only a way out.
        if (in.is_pressed(Action::back))
            watch_stop(false);
        return;
    }
    // Pressed as the intro's button went away: still meant for it, not to pause.
    const bool late = playing.offer == PlayerState::Offer::none && !playing.menu && !playing.volume_open && playing.scrub < 0 && !w_offers_.dismissed && now_seconds() - w_intro_seen_ < 0.7;
    if (in.is_pressed(Action::confirm) && (late || offer_has_cross(playing)))
    {
        if (late)
            playing.offer = PlayerState::Offer::skip_intro;
        return watch_take_offer(true);
    }
    if (playing.offer == PlayerState::Offer::next_episode && !playing.volume_open && in.is_pressed(Action::back))
        return watch_take_offer(false);
    // Aspect works at any time and leaves the controls as they are.
    if (in.is_pressed(Action::r3))
        return watch_next_aspect();
    const bool hidden = !playing.controls;
    if (in.pressed != 0 || in.nav != Direction::none)
        watch_show_info();
    if (hidden)
        playing.focus = playing.offer != PlayerState::Offer::none ? static_cast<int>(kFocusOffer) : kButtonPlay;

    // The same everywhere, menu or not.
    if (in.is_pressed(Action::touch))
        player_.set_paused(!player_.paused());
    if (in.is_pressed(Action::north) || in.is_pressed(Action::west))
    {
        playing.scrub = -1;
        playing.volume_open = false;
        watch_build_menu();
        menu_toggle(playing, in.is_pressed(Action::north) ? kTabAudio : kTabSubtitles);
        return;
    }

    if (playing.menu)
    {
        if (in.nav == Direction::up)
            menu_move(playing, -1);
        else if (in.nav == Direction::down)
            menu_move(playing, 1);
        else if (in.nav == Direction::left || in.nav == Direction::right)
            menu_to_side(playing, in.nav == Direction::right);
        else if (in.is_pressed(Action::page_prev))
            menu_move(playing, -7);
        else if (in.is_pressed(Action::page_next))
            menu_move(playing, 7);
        else if (in.is_pressed(Action::confirm))
            watch_menu_confirm();
        else if (in.is_pressed(Action::back))
            playing.menu = false;
        if (playing.menu)
            watch_build_menu();
        return;
    }

    if (playing.volume_open)
    {
        if (in.nav == Direction::up || in.nav == Direction::right)
            watch_set_volume(10);
        else if (in.nav == Direction::down || in.nav == Direction::left)
            watch_set_volume(-10);
        else if (in.is_pressed(Action::confirm) || in.is_pressed(Action::back))
            playing.volume_open = false;
        return;
    }

    watch_scrub_stick(in);
    const bool dpad = !in.nav_from_stick; // the stick moves through the film, the D-pad between the buttons
    if (in.is_pressed(Action::back))
    {
        if (playing.scrub >= 0)
            playing.scrub = -1; // stay where we are
        else
            watch_stop(false);
    }
    else if (in.is_pressed(Action::confirm))
    {
        if (playing.scrub >= 0 && playing.focus != kButtonBack && playing.focus != kButtonForward)
            watch_scrub_commit();
        else
            watch_press(playing.focus);
    }
    else if (in.is_pressed(Action::page_prev))
        watch_scrub(-60);
    else if (in.is_pressed(Action::page_next))
        watch_scrub(60);
    else if (dpad && !hidden && in.nav == Direction::left)
        focus_move(playing, -1);
    else if (dpad && !hidden && in.nav == Direction::right)
        focus_move(playing, 1);
    else if (dpad && !hidden && in.nav == Direction::up && (playing.focus == kButtonVolume || playing.focus == kButtonAudio || playing.focus == kButtonSubtitles))
        watch_press(playing.focus);
    else if (dpad && !hidden && in.nav == Direction::up && playing.offer != PlayerState::Offer::none)
        playing.focus = kFocusOffer;
    else if (dpad && !hidden && in.nav == Direction::down && playing.focus == kFocusOffer)
        playing.focus = kButtonPlay;
    else if (dpad && !hidden && in.nav == Direction::down)
        w_info_until_ = 0;
}

void Session::watch_note(const std::string &message)
{
    toast.message = message;
    toast.error = false;
    toast_open = true;
    toast_until_ = now_seconds() + 1.5;
}

void Session::watch_set_volume(int step)
{
    prefs_.volume = std::clamp(prefs_.volume + step, 0, 200);
    player_.set_volume(prefs_.volume);
    playing.volume = prefs_.volume;
    save_prefs();
}

void Session::watch_next_aspect()
{
    prefs_.aspect = (prefs_.aspect + 1) % kAspectCount;
    save_prefs();
    watch_note(std::string("Aspect: ") + aspect_name(prefs_.aspect));
}

// Skip intro, or the card of the next episode.
void Session::watch_take_offer(bool take)
{
    const bool next = playing.offer == PlayerState::Offer::next_episode;
    playing.offer = PlayerState::Offer::none;
    w_offers_.dismissed = true;
    focus_offer(playing, false);
    if (!take)
        return;
    if (!next)
    {
        dlog("skip: intro, to %.0f s", w_offers_.times.intro_to);
        w_intro_seen_ = -1;
        watch_seek(std::max(w_offers_.times.intro_to, player_.position()));
        return;
    }
    dlog("skip: credits, on to the next episode");
    watch_save_progress(true, true); // as when it has played to the end
    watch_stop(true);
    watch_next_episode();
}

void Session::watch_find_skips()
{
    w_offers_ = SkipOffers();
    w_look_done_ = false;
    w_introdb_ = SkipTimes();
    w_intro_seen_ = -1;
    playing.offer = PlayerState::Offer::none;
    const std::string url = prefs_.skip_buttons && w_item_.type == "series" ? introdb_url(w_video_id_) : "";
    if (url.empty())
        return;
    const int gen = w_gen_;
    bg<SkipTimes>(
        [url]() {
            const HttpResponse r = http_get(url, 10);
            return r.ok() ? skip_from_introdb(json::parse(r.body, nullptr, false)) : SkipTimes();
        },
        [this, gen](SkipTimes &t) {
            if (gen != w_gen_ || !watching)
                return;
            w_introdb_ = t;
            w_skips_dirty_ = true;
        });
}

void Session::watch_press(int button)
{
    switch (button)
    {
    case kButtonRestart:
        playing.scrub = -1;
        watch_seek(0);
        break;
    case kButtonBack:
        watch_scrub(-10);
        break;
    case kButtonPlay:
        player_.set_paused(!player_.paused());
        break;
    case kButtonForward:
        watch_scrub(10);
        break;
    case kButtonNext:
        if (next_episode_id().empty())
            break;
        watch_stop(false);
        watch_next_episode();
        break;
    case kButtonAspect:
        watch_next_aspect();
        break;
    case kButtonVolume:
        playing.scrub = -1;
        playing.volume = prefs_.volume;
        playing.volume_open = true;
        break;
    default:
        playing.scrub = -1;
        watch_build_menu();
        menu_open(playing, button - kButtonAudio);
    }
}

// Presses add up and the film jumps once, when they stop: every jump has to fill the buffer again.
void Session::watch_scrub(double seconds)
{
    scrub_by(playing, seconds);
    w_scrub_at_ = now_seconds();
    watch_show_info();
}

void Session::watch_scrub_commit()
{
    const double target = playing.scrub;
    playing.scrub = -1;
    watch_seek(target);
}

// The left stick: a flick is 10 seconds, holding it runs through the film, faster the further and longer.
void Session::watch_scrub_stick(const hui::InputFrame &in)
{
    const double now = now_seconds();
    if (std::fabs(in.stick_x) < 0.3f)
        w_stick_since_ = -1;
    else if (w_stick_since_ < 0)
    {
        if (in.nav_from_stick && (in.nav == hui::Direction::left || in.nav == hui::Direction::right))
        {
            w_stick_since_ = now;
            watch_scrub(in.nav == hui::Direction::right ? 10 : -10);
        }
    }
    else if (const double held = now - w_stick_since_ - 0.35; held > 0)
        watch_scrub(in.stick_x * scrub_speed(held, playing.duration) * std::min(0.1, now - w_stick_tick_));
    w_stick_tick_ = now;
    if (playing.scrub >= 0 && now - w_scrub_at_ > 0.45)
        watch_scrub_commit();
}

void Session::watch_menu_confirm()
{
    const int row = playing.menu_row;
    if (playing.menu_side)
        watch_menu_side(playing.menu_side_row);
    else if (playing.menu_column == kTabSubtitles)
        watch_select_sub(row - 1);
    else
    {
        const auto tracks = player_.audio_tracks();
        if (row < static_cast<int>(tracks.size()) &&
            tracks[static_cast<std::size_t>(row)].stream != player_.audio_stream())
            player_.select_audio(tracks[static_cast<std::size_t>(row)].stream);
    }
}

void Session::watch_menu_side(int row)
{
    if (row == kSideReset)
        w_sub_delay_ = 0;
    else if (row >= kSideEarlier)
        w_sub_delay_ += row == kSideLater ? 0.25 : -0.25;
    else
    {
        static const char *sizes[] = {"sub-s", "sub-m", "sub-l"};
        playing.sub_size = row;
        prefs_.sub_size = sizes[row];
        save_prefs();
        refresh_settings();
    }
}

void Session::watch_build_menu()
{
    w_menu_dirty_ = false;
    playing.audio_tracks.clear();
    playing.audio_active = 0;
    const auto tracks = player_.audio_tracks();
    for (std::size_t i = 0; i < tracks.size(); ++i)
    {
        playing.audio_tracks.push_back(tracks[i].label);
        if (tracks[i].stream == player_.audio_stream())
            playing.audio_active = static_cast<int>(i);
    }
    playing.subtitle_tracks.clear();
    playing.subtitle_tracks.push_back("Off");
    for (const WatchSub &s : w_subs_)
    {
        std::string label = s.label;
        if (s.loading)
            label += "  (loading)";
        if (s.failed)
            label += "  (failed)";
        playing.subtitle_tracks.push_back(label);
    }
    playing.subtitle_active = w_sub_active_ + 1;
    menu_move(playing, 0); // the lists may have changed under the cursor
    char delay[48];
    std::snprintf(delay, sizeof(delay), "%+.2f s", w_sub_delay_);
    playing.subtitle_delay = delay;
}

// ---------------------------------------------------------------------------
// Subtitles

void Session::watch_select_sub(int index)
{
    if (index < 0 || index >= static_cast<int>(w_subs_.size()))
    {
        w_sub_active_ = -1;
        w_menu_dirty_ = true;
        return;
    }
    w_sub_active_ = index;
    WatchSub &ws = w_subs_[static_cast<std::size_t>(index)];
    if (launch_open) // chosen by the app while the stream starts; in the player the menu shows it
        say("Subtitles: " + ws.label);
    if (ws.embedded < 0 && ws.cues.empty() && !ws.loading)
    {
        ws.loading = true;
        ws.failed = false;
        const std::string url = ws.url, lang = ws.lang;
        const int gen = w_gen_;
        struct Res
        {
            std::vector<Cue> cues;
            std::string error;
        };
        bg<Res>(
            [url, lang]() {
                Res r;
                const HttpResponse h = http_get(url, 30);
                if (!h.ok())
                {
                    r.error = h.describe();
                    return r;
                }
                r.cues = parse_subtitle_file(to_utf8(h.body, lang));
                if (r.cues.empty())
                    r.error = "That subtitle file is empty or unreadable";
                return r;
            },
            [this, gen, url](Res &r) {
                if (gen != w_gen_)
                    return;
                for (WatchSub &s : w_subs_)
                {
                    if (s.url != url)
                        continue;
                    s.loading = false;
                    s.cues = std::move(r.cues);
                    s.failed = !r.error.empty();
                }
                if (!r.error.empty())
                    say("Could not download the subtitles: " + r.error, 5.0, true);
                w_menu_dirty_ = true;
            });
    }
    w_menu_dirty_ = true;
}

void Session::watch_load_addon_subtitles()
{
    const std::string type = w_item_.type, vid = w_video_id_;
    std::vector<std::pair<std::string, std::string>> sources;
    for (const auto &a : addons_)
        if (a->supports("subtitles", type, vid))
            sources.push_back({a->name, a->resource_url("subtitles", type, vid)});
    const int gen = w_gen_;
    for (const auto &src : sources)
    {
        const std::string name = src.first, url = src.second;
        bg<std::vector<SubtitleTrack>>(
            [name, url]() {
                json j;
                std::string err;
                if (!fetch_json(url, j, err, 25))
                    return std::vector<SubtitleTrack>();
                return parse_subtitles(j, name);
            },
            [this, gen](std::vector<SubtitleTrack> &tracks) {
                if (gen != w_gen_)
                    return;
                // Preferred languages first, then the rest, at most 80.
                const auto prefs = pref_langs(prefs_.subtitle_langs);
                const auto rank = [&](const std::string &lang) {
                    const std::string l = language_to_iso639_2(lang);
                    for (std::size_t i = 0; i < prefs.size(); ++i)
                        if (prefs[i] == l)
                            return static_cast<int>(i);
                    return static_cast<int>(prefs.size());
                };
                std::stable_sort(tracks.begin(), tracks.end(),
                                 [&](const SubtitleTrack &a, const SubtitleTrack &b) { return rank(a.lang) < rank(b.lang); });
                std::map<std::string, int> per_lang;
                for (const auto &t : tracks)
                {
                    if (w_subs_.size() >= 80)
                        break;
                    int &n = per_lang[t.lang];
                    ++n;
                    WatchSub s;
                    s.label = t.label + " " + std::to_string(n) + "  \xC2\xB7  " + t.addon;
                    s.lang = language_to_iso639_2(t.lang);
                    s.url = t.url;
                    w_subs_.push_back(s);
                }
                watch_auto_subtitles();
                w_menu_dirty_ = true;
            });
    }
}

void Session::watch_auto_subtitles()
{
    if (!prefs_.auto_subtitles || w_auto_sub_done_ || w_sub_active_ >= 0)
        return;
    for (const auto &lang : pref_langs(prefs_.subtitle_langs))
    {
        // As Nuvio does (auto_select_subtitles): the first preferred language that has a track, whatever the audio's
        // language is.
        for (std::size_t i = 0; i < w_subs_.size(); ++i)
        {
            if (w_subs_[i].lang != lang)
                continue;
            w_auto_sub_done_ = true;
            dlog("subtitles: turned on %s", lang.c_str());
            watch_select_sub(static_cast<int>(i));
            return;
        }
    }
    dlog("subtitles: %zu tracks listed, none in the preferred languages yet (%s)", w_subs_.size(), prefs_.subtitle_langs.c_str());
}

// ---------------------------------------------------------------------------
// The next episode

void Session::watch_next_episode()
{
    const auto &vids = d_meta_.videos;
    std::size_t cur = vids.size();
    for (std::size_t i = 0; i < vids.size(); ++i)
        if (vids[i].id == w_video_id_)
            cur = i;
    if (cur + 1 >= vids.size())
        return;
    const ::Video &next = vids[cur + 1];
    if (next.season == 0 && vids[cur].season != 0)
        return; // do not roll into the specials

    for (std::size_t i = 0; i < d_seasons_.size(); ++i)
        if (d_seasons_[i] == next.season && static_cast<int>(i) != d_season_idx_)
            detail_set_season(static_cast<int>(i));
    for (std::size_t i = 0; i < d_season_videos_.size(); ++i)
        if (d_season_videos_[i]->id == next.id)
        {
            detail.episode_hint = static_cast<int>(i);
            ++detail.hint_serial;
        }

    autoplay_pending_ = true;
    autoplay_binge_ = w_stream_.binge_group;
    autoplay_addon_ = w_stream_.addon;
    std::string heading = "S" + std::to_string(next.season) + " E" + std::to_string(next.episode);
    if (!next.title.empty())
        heading += "  \xC2\xB7  " + next.title;
    detail_load_streams(next.id, heading);
    say("Next: " + heading);
}

} // namespace sx
