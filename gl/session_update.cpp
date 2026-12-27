// Updating the app. The check picks the newest release with the app's .zip (src/update_pick.h); on
// "Update now" the app downloads that zip and hands it, piece by piece, to a helper program that the
// console's payload loader runs outside the sandbox (updater/main.cpp). The helper checks and unpacks
// it and, once the app has closed, puts the folder in place of the installed image or folder in
// /data/homebrew.

#include "session.hpp"

#include "http.h"
#include "sha256.h"
#include "version.hpp"
#include "update_pick.h"
#include "version_compare.h"

#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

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
        if (!clean.empty())
            out.push_back(clean);
        if (out.size() >= 5)
            break;
    }
    return out;
}

bool send_all(int fd, const void *data, std::size_t size)
{
    const char *p = static_cast<const char *>(data);
    while (size > 0)
    {
        const ssize_t n = send(fd, p, size, 0);
        if (n <= 0)
            return false;
        p += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}

bool read_line(int fd, std::string *out)
{
    out->clear();
    for (;;)
    {
        char c;
        const ssize_t n = recv(fd, &c, 1, 0);
        if (n <= 0)
            return false;
        if (c == '\n')
            return true;
        if (out->size() > 600)
            return false;
        *out += c;
    }
}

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

// The payload loader, running the helper: a connection to it, or -1 and why.
int start_helper(const std::string &elf, std::string *why)
{
    std::string program;
    if (!read_file(elf, program) || program.size() < 64)
    {
        *why = "The update helper is missing from the app.";
        return -1;
    }
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        *why = "No network connection could be opened.";
        return -1;
    }
    timeval tv{60, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9021);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
        *why = "The payload loader did not answer (port 9021). Is it running?";
    // The loader reads the program, then hands the rest of this connection to it.
    else if (!send_all(fd, program.data(), program.size()))
        *why = "The update helper could not be started.";
    else
        return fd;
    close(fd);
    return -1;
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
    }
    // They hold the sign-in, so they don't stay in the app's folder. This sandbox may not write there: the helper does it.
    g_tasks.run([elf = base_dir_ + "/stremio-updater.bin"]() {
        std::string why;
        const int fd = start_helper(elf, &why);
        if (fd < 0)
            return dlog("storage: the kept settings stay for now: %s", why.c_str());
        const std::string text = std::string("SXC1\n") + kTitleId + "\n";
        send_all(fd, text.data(), text.size());
        std::string line;
        read_line(fd, &line); // it closes the connection when it is done
        close(fd);
    });
}

// Once per start: is the storage still the old size, and can ShadowMountPlus register the app again?
void Session::storage_check()
{
    std::string asked;
    if (read_file(data_dir_ + "/storage-asked", asked) && now_epoch_ms() - std::atoll(asked.c_str()) < 24ll * 3600 * 1000)
        return;
    bg<std::uint64_t>(
        []() -> std::uint64_t {
            const HttpResponse r = http_post_json("http://127.0.0.1:10101/api/v1/games/info", json{{"title_id", kTitleId}}.dump(), 5);
            const json j = r.ok() ? json::parse(r.body, nullptr, false) : json();
            if (!j.is_object())
                return 0;
            const json &game = j.contains("game") ? j["game"] : j;
            if (!jbool(game, "can_uninstall") || !jbool(game, "source_available") || jstr(game, "source_type") != "folder")
                return 0;
            const std::uint64_t size = static_cast<std::uint64_t>(jnum(game, "download_size_bytes"));
            return size > (2ull << 30) ? size : 0;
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
        const std::vector<std::string> names = settings_files(root);
        std::string text = std::string("SXF1\n") + kTitleId + "\n" + std::to_string(pid) + "\n" + std::to_string(names.size()) + "\n";
        for (const std::string &name : names)
        {
            std::string data;
            if (!read_file(root + "/" + name, data))
                return fail("Your settings could not be read.");
            text += name + " " + std::to_string(data.size()) + "\n" + data;
        }
        if (names.empty())
            return fail("Your settings could not be read.");
        std::string why, line;
        const int fd = start_helper(elf, &why);
        if (fd < 0)
            return fail(why);
        if (!send_all(fd, text.data(), text.size()) || !read_line(fd, &line) || line != "saved")
        {
            close(fd);
            return fail(starts_with(line, "fail ") ? line.substr(5) : "The helper did not answer.");
        }
        if (!send_all(fd, "apply\n", 6) || !read_line(fd, &line) || line != "applying")
        {
            close(fd);
            return fail("The helper stopped.");
        }
        // The connection stays open until the app has closed: the helper is waiting for that.
        job->closing_since = now_seconds();
        job->phase = UpdateJob::closing;
    });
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
    const std::string elf = base_dir_ + "/stremio-updater.bin";
    const long pid = static_cast<long>(getpid());
    g_tasks.run([job, offer, elf, pid]() {
        const auto fail = [&](const std::string &why) {
            std::lock_guard<std::mutex> g(job->lock);
            job->error = why;
            job->phase = UpdateJob::failed;
        };
        std::string why;
        const int fd = start_helper(elf, &why);
        if (fd < 0)
            return fail(why);
        char head[900];
        std::snprintf(head, sizeof(head), "SXU2\n%s\n%ld\n%llu\n%s\n%s\n", kTitleId, pid, static_cast<unsigned long long>(offer.size),
                      offer.sha256.c_str(), offer.version.c_str());
        std::string line;
        if (!send_all(fd, head, std::strlen(head)) || !read_line(fd, &line))
        {
            close(fd);
            return fail("The update helper did not answer.");
        }
        if (line != "ready")
        {
            close(fd);
            return fail(starts_with(line, "fail ") ? line.substr(5) : "The update helper refused the update.");
        }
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
            const bool ok = send_all(fd, len, 4) && send_all(fd, pending.data(), pending.size());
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
            return fail("The update helper stopped.");
        }
        if (!r.ok() || received != offer.size || hash.finish() != offer.sha256)
        {
            close(fd);
            return fail(!r.ok() ? "The download failed (" + r.describe() + ")." : "The download does not match the release's checksum.");
        }
        const unsigned char end[4] = {0, 0, 0, 0};
        job->phase = UpdateJob::installing;
        if (!send_all(fd, end, 4) || !read_line(fd, &line))
        {
            close(fd);
            return fail("The update helper stopped.");
        }
        if (line != "staged")
        {
            close(fd);
            return fail(starts_with(line, "fail ") ? line.substr(5) : "The update could not be prepared.");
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
            return fail("The update helper did not start the swap.");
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
        // The message is on screen for a moment, then the app closes; the helper takes over.
        if (now - job.closing_since > 2.0)
        {
            save_prefs();
            save_progress();
            exit_ = true;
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
