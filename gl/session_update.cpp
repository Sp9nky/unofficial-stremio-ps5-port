// Updating the app. The check picks the newest release with the app's .zip (src/update_pick.h). On
// "Update now" the app downloads that zip, checks and unpacks it, puts the new version into its own folder
// in /data/homebrew and starts again from it (updater/in_place.h). Where it can not write there, it hands the
// zip, piece by piece, to a helper program that the console's payload loader runs outside the sandbox
// (updater/main.cpp), which does the same once the app has closed, and opens it again.

#include "session.hpp"

#include "../updater/in_place.h"
#include "helper_link.h"
#include "http.h"
#include "sha256.h"
#include "version.hpp"
#include "update_pick.h"
#include "version_compare.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <sys/socket.h>
#include <unistd.h>
#ifdef PLATFORM_PS5_NATIVE
#include <sys/sysctl.h>
#endif

namespace sx
{

// What the worker thread tells the screen.
struct Session::UpdateJob
{
    enum Phase
    {
        starting,
        downloading,
        installing,
        closing,
        failed,
        cancelled,
    };
    std::atomic<int> phase{starting};
    std::atomic<std::uint64_t> done{0}, total{0};
    std::atomic<bool> cancel{false};
    std::mutex lock;
    std::string error;
    double started = 0.0;
    double closing_since = 0.0;
    bool restart = false; // the new version is in the app's folder: start again from it
};

namespace
{

std::string megabytes(std::uint64_t bytes)
{
    char t[32];
    std::snprintf(t, sizeof(t), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return t;
}

std::string time_left(double seconds)
{
    if (seconds < 3)
        return "a few seconds left";
    char t[48];
    if (seconds < 90)
        std::snprintf(t, sizeof(t), "about %d s left", static_cast<int>(seconds + 0.5));
    else
        std::snprintf(t, sizeof(t), "about %d min left", static_cast<int>(seconds / 60.0 + 0.5));
    return t;
}

// The lines of a release's text, without the markdown around them.
std::vector<std::string> note_lines(const std::string &body)
{
    std::vector<std::string> out;
    for (std::string line : split(body, '\n'))
    {
        line = trim(line);
        while (!line.empty() && (line[0] == '#' || line[0] == '-' || line[0] == '*' || line[0] == ' '))
            line.erase(0, 1);
        std::string clean;
        for (std::size_t i = 0; i < line.size(); ++i)
        {
            if (line[i] == '*' || line[i] == '`')
                continue;
            clean += line[i];
        }
        clean = trim(clean);
        if (!clean.empty() && !(out.empty() && starts_with(clean, "Version "))) // the window has that above it
            out.push_back(clean);
        if (out.size() >= 5)
            break;
    }
    return out;
}

using helper::read_line;
using helper::send_all;

} // namespace

struct Session::UpdateOffer
{
    std::string version, tag, url, sha256;
    std::uint64_t size = 0;
    std::vector<std::string> notes;
    std::string error; // the check failed
    bool found = false;
};

// ---------------------------------------------------------------------------

void Session::update_check(bool manual)
{
    if (update_job_ || update_open)
        return;
    if (manual)
        say("Checking for updates...", 3.0);
    update_manual_ = manual;
    bg<UpdateOffer>(
        []() {
            UpdateOffer o;
            const HttpResponse r = http_get(std::string("https://api.github.com/repos/") + kUpdateRepo + "/releases?per_page=30", 20, nullptr,
                                            {"Accept: application/vnd.github+json"});
            if (!r.ok())
            {
                o.error = r.describe();
                return o;
            }
            const json j = json::parse(r.body, nullptr, false);
            if (j.is_discarded() || !j.is_array())
            {
                o.error = "unreadable answer";
                return o;
            }
            const ReleasePick pick = pick_release(j, std::string(kTitleId) + ".zip");
            o.tag = pick.tag;
            o.version = pick.version;
            o.url = pick.url;
            o.sha256 = pick.sha256;
            o.size = pick.size;
            o.notes = note_lines(pick.body);
            o.found = pick.found;
            if (o.found && (o.sha256.size() != 64 || o.size == 0))
            {
                o.found = false;
                o.error = "the release has no checksum";
            }
            return o;
        },
        [this](UpdateOffer &o) {
            const bool manual = update_manual_;
            if (!o.error.empty() || !o.found)
            {
                dlog("update check: %s", o.error.empty() ? "no release with a zip found" : o.error.c_str());
                if (manual)
                {
                    update_dialog = UpdateState();
                    update_dialog.phase = UpdateState::Phase::failed;
                    update_dialog.message = o.error.empty() ? "No downloadable release was found." : "Could not check for updates (" + o.error + ").";
                    update_open = true;
                }
                return;
            }
            const bool is_newer = version_newer(o.version, kAppVersion);
            if (!is_newer && !(kUpdateOfferAnyVersion && o.version != kAppVersion))
            {
                dlog("update check: %s is the newest (latest release %s)", kAppVersion, o.version.c_str());
                if (manual)
                {
                    update_dialog = UpdateState();
                    update_dialog.phase = UpdateState::Phase::current;
                    update_dialog.current = kAppVersion;
                    update_open = true;
                }
                return;
            }
            update_offer_ = std::make_shared<UpdateOffer>(o);
            update_dialog = UpdateState();
            update_dialog.phase = UpdateState::Phase::offer;
            update_dialog.version = o.version;
            update_dialog.current = kAppVersion;
            update_dialog.size = megabytes(o.size);
            update_dialog.notes = o.notes;
            update_dialog.test_build = !is_newer;
            update_offer_pending_ = true;
        });
}

// ---------------------------------------------------------------------------
// Giving back the storage versions up to 1.3.1 reserved (updater/storage.h)

namespace
{

// As in updater/main.cpp.
constexpr const char *kHome = "/data/homebrew", *kWork = "/data/stremio-update", *kLog = "/data/stremio-update.log";

// Also to the helper's log, so that one file tells the whole story.
void update_log(const std::string &line)
{
    dlog("update: %s", line.c_str());
    if (FILE *f = std::fopen(kLog, "a"))
    {
        std::fprintf(f, "[stremio %s] %s\n", kAppVersion, line.c_str());
        std::fclose(f);
    }
}

std::string firmware()
{
    std::uint32_t v = 0; // 13.60 is 0x1360....
#ifdef PLATFORM_PS5_NATIVE
    std::size_t size = sizeof(v);
    sysctlbyname("kern.sdk_version", &v, &size, nullptr, 0);
#endif
    char text[16];
    std::snprintf(text, sizeof(text), "%x.%02x", v >> 24, (v >> 16) & 0xff);
    return text;
}

// Runs a helper and asks it something (src/helper_link.h).
int ask_helper(const std::string &file, const std::string &question, const char *expect, helper::No *no)
{
    std::string program;
    read_file(file, program);
    const int fd = helper::ask(program, question, expect, no);
    if (fd < 0 && !no->refused)
        update_log("no helper on firmware " + firmware() + ": " + no->why);
    return fd;
}

// The settings, as "profiles.json" and "profiles/<id>/<name>.json", the list of profiles first.
std::vector<std::string> settings_files(const std::string &root)
{
    std::vector<std::string> names{"profiles.json"};
    json j;
    if (!load_json(root + "/profiles.json", j))
        return {};
    const json &list = jobj(j, "profiles");
    if (list.is_array())
        for (const auto &p : list)
            for (const char *file : {"settings.json", "progress.json"})
            {
                const std::string name = "profiles/" + jstr(p, "id") + "/" + file;
                if (file_exists(root + "/" + name))
                    names.push_back(name);
            }
    return names;
}

// The settings as the helper takes them: "<name> <size>", then the file. The number of files, 0 when one can't be read.
std::size_t pack_settings(const std::string &root, std::string *out)
{
    const std::vector<std::string> names = settings_files(root);
    for (const std::string &name : names)
    {
        std::string data;
        if (!read_file(root + "/" + name, data))
            return 0;
        *out += name + " " + std::to_string(data.size()) + "\n" + data;
    }
    return names.size();
}

} // namespace

// At the start, before anything is read: the settings kept while the storage was made anew.
void Session::restore_settings()
{
    const std::string kept = base_dir_ + "/restore";
    if (!file_exists(kept + "/profiles.json"))
        return;
    const std::vector<std::string> names = settings_files(kept);
    if (!file_exists(data_dir_ + "/profiles.json"))
    {
        // The list of profiles last: without it the next start tries again.
        for (auto name = names.rbegin(); name != names.rend(); ++name)
        {
            std::string data;
            make_dirs(path_dir(data_dir_ + "/" + *name));
            if (!read_file(kept + "/" + *name, data) || !write_file(data_dir_ + "/" + *name, data))
            {
                dlog("storage: %s could not be put back", name->c_str());
                return;
            }
        }
        dlog("storage: %zu settings files put back", names.size());
        welcome_ = "The storage is free. You are still signed in.";
    }
    // They hold the sign-in, so they don't stay in the app's folder. Where the app may not write there, the helper does it.
    g_tasks.run([app = base_dir_]() {
        if (sxu::remove_tree(app + "/restore", app))
            return;
        helper::No no;
        const int fd = ask_helper(app + "/stremio-updater.bin", std::string("SXC1\n") + kTitleId + "\n", "removed", &no);
        if (fd < 0)
            return dlog("storage: the kept settings stay for now: %s", no.why.c_str());
        close(fd);
    });
}

// Once per start: is the storage still the old size, can ShadowMountPlus register the app again, and does the helper start?
// Only then it is offered: without the helper nothing can do it, and the next start looks again.
void Session::storage_check()
{
    std::string asked;
    if (read_file(data_dir_ + "/storage-asked", asked) && now_epoch_ms() - std::atoll(asked.c_str()) < 24ll * 3600 * 1000)
        return;
    bg<std::uint64_t>(
        [elf = base_dir_ + "/stremio-updater.bin"]() -> std::uint64_t {
            const HttpResponse r = http_post_json("http://127.0.0.1:10101/api/v1/games/info", json{{"title_id", kTitleId}}.dump(), 5);
            const json j = r.ok() ? json::parse(r.body, nullptr, false) : json();
            if (!j.is_object())
                return 0;
            const json &game = j.contains("game") ? j["game"] : j;
            if (!jbool(game, "can_uninstall") || !jbool(game, "source_available") || jstr(game, "source_type") != "folder")
                return 0;
            const std::uint64_t size = static_cast<std::uint64_t>(jnum(game, "download_size_bytes"));
            if (size <= (2ull << 30))
                return 0;
            helper::No no;
            const int fd = ask_helper(elf, "", "hello", &no);
            if (fd < 0)
                return 0;
            close(fd);
            return size;
        },
        [this](std::uint64_t &size) {
            if (size > 0)
                dlog("storage: %llu bytes to give back", static_cast<unsigned long long>(size));
            storage_size_ = size;
        });
}

void Session::storage_start()
{
    if (update_job_)
        return;
    save_prefs();
    save_progress();
    save_profiles();
    const std::shared_ptr<UpdateJob> job = std::make_shared<UpdateJob>();
    update_job_ = job;
    job->phase = UpdateJob::installing;
    g_tasks.run([job, elf = base_dir_ + "/stremio-updater.bin", root = data_dir_, pid = static_cast<long>(getpid())]() {
        const auto fail = [&](const std::string &why) {
            std::lock_guard<std::mutex> g(job->lock);
            job->error = why;
            job->phase = UpdateJob::failed;
        };
        std::string files;
        const std::size_t count = pack_settings(root, &files);
        if (count == 0)
            return fail("Your settings could not be read.");
        const std::string text = std::string("SXF1\n") + kTitleId + "\n" + std::to_string(pid) + "\n" + std::to_string(count) + "\n" + files;
        helper::No no;
        std::string line;
        const int fd = ask_helper(elf, text, "saved", &no);
        if (fd < 0)
            return fail(no.why);
        if (!send_all(fd, "apply\n", 6) || !read_line(fd, &line) || line != "applying")
        {
            close(fd);
            return fail("It stopped before it began. Please try again.");
        }
        // The connection stays open until the app has closed: the helper is waiting for that.
        job->closing_since = now_seconds();
        job->phase = UpdateJob::closing;
    });
}

void Session::welcome()
{
    const std::string path = data_dir_ + "/version";
    std::string before;
    (void)read_file(path, before);
    if (before != kAppVersion)
    {
        if (!before.empty() && welcome_.empty())
            welcome_ = std::string("Stremio was updated to version ") + kAppVersion;
        write_file(path, kAppVersion);
        // The home screen has its own copies of the app's version and pictures. Only the helper can write there.
        g_tasks.run([elf = base_dir_ + "/stremio-updater.bin"]() {
            helper::No no;
            close(ask_helper(elf, std::string("SXR1\n") + kTitleId + "\n", "refreshed", &no));
        });
    }
    if (!welcome_.empty())
        say(welcome_, 6.0);
    welcome_.clear();
}

void Session::update_start()
{
    if (!update_offer_ || update_job_)
        return;
    const std::shared_ptr<UpdateJob> job = std::make_shared<UpdateJob>();
    job->started = now_seconds();
    job->total = update_offer_->size;
    update_job_ = job;
    update_dialog.phase = UpdateState::Phase::downloading;
    update_dialog.progress = 0.0f;
    update_dialog.detail = "Starting...";
    update_dialog.left.clear();
    const UpdateOffer offer = *update_offer_;
    const long pid = static_cast<long>(getpid());
    g_tasks.run([job, offer, app = base_dir_, pid]() {
        const auto fail = [&](const std::string &why) {
            std::lock_guard<std::mutex> g(job->lock);
            job->error = why;
            job->phase = UpdateJob::failed;
        };
        auto own = std::make_unique<sxu::InPlace>(kHome, kWork, kLog, kTitleId, app + "/eboot.bin");
        int fd = -1;
        if (const std::string why = own->begin(); why == sxu::kBusy)
            return fail(why);
        else if (!why.empty())
        {
            update_log("not by the app itself: " + why);
            own.reset();
            helper::No no;
            char head[900];
            std::snprintf(head, sizeof(head), "SXU2\n%s\n%ld\n%llu\n%s\n%s\n", kTitleId, pid, static_cast<unsigned long long>(offer.size),
                          offer.sha256.c_str(), offer.version.c_str());
            fd = ask_helper(app + "/stremio-updater.bin", head, "ready", &no);
            if (fd < 0)
                return fail(no.refused ? no.why : no.why + " If that does not help, install the new version by hand.");
        }
        std::string line;
        job->phase = UpdateJob::downloading;
        Sha256 hash;
        std::uint64_t received = 0;
        std::string pending;
        bool lost = false;
        const auto flush = [&]() {
            if (pending.empty())
                return true;
            unsigned char len[4] = {static_cast<unsigned char>(pending.size() >> 24), static_cast<unsigned char>(pending.size() >> 16),
                                    static_cast<unsigned char>(pending.size() >> 8), static_cast<unsigned char>(pending.size())};
            const bool ok = own ? own->write(pending.data(), pending.size()) : send_all(fd, len, 4) && send_all(fd, pending.data(), pending.size());
            pending.clear();
            if (!ok)
                lost = true;
            return ok;
        };
        const HttpResponse r = http_download(
            offer.url,
            [&](const char *data, std::size_t n) {
                hash.add(data, n);
                received += n;
                job->done = received;
                pending.append(data, n);
                if (pending.size() >= (256u << 10))
                    return flush();
                return true;
            },
            &job->cancel);
        if (job->cancel)
        {
            close(fd);
            job->phase = UpdateJob::cancelled;
            return;
        }
        if (!flush() || lost)
        {
            close(fd);
            return fail(own ? "The update could not be saved. Is there enough free space on the console?" : "The update stopped. Please try again.");
        }
        if (!r.ok() || received != offer.size || hash.finish() != offer.sha256)
        {
            close(fd);
            return fail(!r.ok() ? "The download failed (" + r.describe() + ")." : "The download arrived damaged. Please try again.");
        }
        const unsigned char end[4] = {0, 0, 0, 0};
        job->phase = UpdateJob::installing;
        if (own)
        {
            std::string error = own->unpack();
            if (error.empty())
                error = own->swap();
            update_log(error.empty() ? "updated to " + offer.version + " by the app itself" : "not updated: " + error);
            if (!error.empty())
                return fail("The new version could not be installed. Please try again.");
            job->restart = true;
            job->closing_since = now_seconds();
            job->phase = UpdateJob::closing;
            return;
        }
        if (!send_all(fd, end, 4) || !read_line(fd, &line))
        {
            close(fd);
            return fail("The update stopped. Please try again.");
        }
        if (line != "staged")
        {
            close(fd);
            return fail(starts_with(line, "fail ") ? line.substr(5) : "The new version could not be prepared. Please try again.");
        }
        if (job->cancel)
        {
            send_all(fd, "cancel\n", 7);
            close(fd);
            job->phase = UpdateJob::cancelled;
            return;
        }
        if (!send_all(fd, "apply\n", 6) || !read_line(fd, &line) || line != "applying")
        {
            close(fd);
            return fail("The update could not be started. Please try again.");
        }
        // The connection stays open until the app has closed: the helper is waiting for that.
        job->closing_since = now_seconds();
        job->phase = UpdateJob::closing;
    });
}

void Session::update_poll()
{
    if (update_offer_pending_ && !watching && !update_open)
    {
        update_offer_pending_ = false;
        update_open = true;
    }
    // After an update offer, and only on a quiet screen.
    if (storage_size_ > 0 && !watching && !update_open && !update_job_ && !dropdown_open && !sign_in_open && !sign_in_screen)
    {
        update_dialog = UpdateState();
        update_dialog.storage = true;
        char size[32];
        std::snprintf(size, sizeof(size), "%.0f GB", static_cast<double>(storage_size_) / 1e9);
        update_dialog.size = size;
        storage_size_ = 0;
        update_open = true;
    }
    if (!update_job_)
        return;
    UpdateJob &job = *update_job_;
    const int phase = job.phase;
    const double now = now_seconds();
    if (phase == UpdateJob::downloading || phase == UpdateJob::starting)
    {
        const std::uint64_t done = job.done, total = job.total;
        update_dialog.progress = total > 0 ? static_cast<float>(done) / static_cast<float>(total) : 0.0f;
        update_dialog.detail = megabytes(done) + " of " + megabytes(total);
        const double elapsed = now - job.started;
        if (done > 0 && elapsed > 2.0)
            update_dialog.left = time_left(static_cast<double>(total - done) / (static_cast<double>(done) / elapsed));
    }
    else if (phase == UpdateJob::installing)
    {
        update_dialog.phase = UpdateState::Phase::installing;
    }
    else if (phase == UpdateJob::closing)
    {
        if (update_dialog.phase != UpdateState::Phase::closing)
        {
            update_dialog.phase = UpdateState::Phase::closing;
            cue(hui::audio::Cue::saved);
        }
        // The message is on screen long enough to read, then the app starts again, or closes and the helper takes over.
        const double shown = job.restart ? 3.0 : 5.0;
        update_dialog.progress = static_cast<float>(std::min(1.0, (now - job.closing_since) / (shown - 0.4))); // full as it closes
        if (now - job.closing_since > shown)
        {
            save_prefs();
            save_progress();
            (job.restart ? restart_ : exit_) = true;
        }
    }
    else if (phase == UpdateJob::failed)
    {
        {
            std::lock_guard<std::mutex> g(job.lock);
            update_dialog.message = job.error;
        }
        update_dialog.phase = UpdateState::Phase::failed;
        update_dialog.selected = 0;
        update_job_.reset();
    }
    else if (phase == UpdateJob::cancelled)
    {
        update_open = false;
        update_job_.reset();
        say("Update cancelled");
    }
}

void Session::update_confirm()
{
    switch (update_dialog.phase)
    {
    case UpdateState::Phase::offer:
        if (update_dialog.selected == 0 && update_dialog.storage)
            storage_start();
        else if (update_dialog.selected == 0)
            update_start();
        else
            update_back();
        break;
    case UpdateState::Phase::failed:
    case UpdateState::Phase::current:
        update_open = false;
        break;
    default:
        break;
    }
}

void Session::update_back()
{
    switch (update_dialog.phase)
    {
    case UpdateState::Phase::offer:
        if (update_dialog.storage) // not again today
            write_file(data_dir_ + "/storage-asked", std::to_string(now_epoch_ms()));
        update_open = false;
        break;
    case UpdateState::Phase::failed:
    case UpdateState::Phase::current:
        update_open = false;
        break;
    case UpdateState::Phase::downloading:
        if (update_job_)
            update_job_->cancel = true;
        break;
    default:
        break;
    }
}

} // namespace sx
