// The update helper: a payload that the app sends to the console's payload loader (loopback port 9021) for what it can not
// do itself: freeing its storage, and updating where it can not write to its own folder (updater/in_place.h). The
// loader runs it outside the app's sandbox and gives it the connection as its standard input and output; the app and
// the helper talk over that connection. It only starts on a firmware that its start code knows (gl/build.sh).
//
// For an update it receives the new release's .zip, checks and unpacks it, waits until the app has closed, and puts the folder in place
// of the installed .ffpfsc image or folder (updater/install.h). The old version is kept in
// /data/stremio-update/. It writes what it does to /data/stremio-update.log, and tells you the result in a
// console notification.
//
// What the app sends (lines end with \n):    SXU2, title id, the app's process id, size, SHA-256, version name
// What the helper answers:                    ready  (or: fail <why>)
// The app then sends the zip as pieces: a 4-byte big-endian length, then that many bytes; length 0 ends.
// The helper answers:                         staged  (or: fail <why>)
// The app sends:                              apply
// The helper answers:                         applying
// ...the app closes, and the helper does the swap.
//
// "Free up storage" (updater/storage.h) is another request, with lines: SXF1, title id, process id, number of files; then
// each settings file as a line "<name> <size>" and its bytes. Answer: saved (or: fail <why>). The app sends apply, the
// helper answers applying, the app closes. SXC1, title id: removes the kept settings once the app has them back; answer: removed.
//
// SXR1, title id: the app has updated itself, the console's copies of its name and pictures follow. Answer: refreshed.

#include "../src/sha256.h"
#include "install.h"
#include "storage.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <string>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <vector>

extern "C"
{
    int sceKernelSendNotificationRequest(int device, void *request, std::size_t size, int blocking);
    int klog_puts(const char *text);
}

namespace
{

// The folders can be overridden to run the helper on a PC (tools/tests).
#ifndef SXU_HOME_DIR
#define SXU_HOME_DIR "/data/homebrew"
#define SXU_WORK_DIR "/data/stremio-update"
#define SXU_LOG_PATH "/data/stremio-update.log"
#endif
constexpr const char *kDir = SXU_HOME_DIR;
constexpr const char *kWork = SXU_WORK_DIR;
constexpr const char *kLogPath = SXU_LOG_PATH;
constexpr std::uint64_t kMaxDownload = 600ull << 20;
#ifndef SXU_API_PORT
#define SXU_API_PORT 10101
#define SXU_DOWNLOADS "/user/download"
#endif

void say(const char *fmt, ...)
{
    char line[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    std::string text = std::string("[stremio-update] ") + line + "\n";
    klog_puts(text.c_str());
    if (FILE *f = std::fopen(kLogPath, "a"))
    {
        std::fputs(text.c_str(), f);
        std::fclose(f);
    }
}

struct NotificationRequest
{
    std::uint8_t reserved[45];
    char message[3075];
};

void notify(const std::string &message)
{
    static NotificationRequest request;
    std::memset(&request, 0, sizeof(request));
    std::snprintf(request.message, sizeof(request.message), "%s", message.c_str());
    (void)sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}

bool read_exact(void *data, std::size_t size)
{
    unsigned char *p = static_cast<unsigned char *>(data);
    while (size > 0)
    {
        const ssize_t n = read(STDIN_FILENO, p, size);
        if (n <= 0)
            return false;
        p += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}

bool write_all(int fd, const void *data, std::size_t size)
{
    const unsigned char *p = static_cast<const unsigned char *>(data);
    while (size > 0)
    {
        const ssize_t n = write(fd, p, size);
        if (n <= 0)
            return false;
        p += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}

bool read_line(std::string &out)
{
    out.clear();
    for (;;)
    {
        char c;
        if (!read_exact(&c, 1))
            return false;
        if (c == '\n')
            return true;
        if (out.size() > 512)
            return false;
        out += c;
    }
}

void reply(const std::string &line)
{
    const std::string text = line + "\n";
    (void)write_all(STDOUT_FILENO, text.data(), text.size());
}

void fail(const std::string &why)
{
    say("fail: %s", why.c_str());
    reply("fail " + why);
    // Ending with something still unread would reset the connection, and the app might lose this answer.
    shutdown(STDOUT_FILENO, SHUT_WR);
    const timeval tv{1, 0};
    setsockopt(STDIN_FILENO, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    char rest[65536];
    for (const std::time_t until = std::time(nullptr) + 5; std::time(nullptr) < until && read(STDIN_FILENO, rest, sizeof(rest)) > 0;)
        ;
}

int cut_off()
{
    fail("The update could not be started. Please try again.");
    return 1;
}

bool valid_title(const std::string &t)
{
    if (t.size() != 9 || t.compare(0, 4, "PPSA") != 0)
        return false;
    for (std::size_t i = 4; i < 9; ++i)
        if (t[i] < '0' || t[i] > '9')
            return false;
    return true;
}

// Every mounted file system that mentions the title, written to the log. Returns their mount points.
std::vector<std::string> title_mounts(const std::string &title, bool log = true)
{
    std::vector<std::string> found;
    const int count = getfsstat(nullptr, 0, MNT_NOWAIT);
    if (count <= 0)
        return found;
    std::vector<struct statfs> list(static_cast<std::size_t>(count));
    const int got = getfsstat(list.data(), static_cast<long>(list.size() * sizeof(struct statfs)), MNT_NOWAIT);
    for (int i = 0; i < got; ++i)
    {
        const std::string from = list[static_cast<std::size_t>(i)].f_mntfromname;
        const std::string on = list[static_cast<std::size_t>(i)].f_mntonname;
        const bool ours = from.find(title) != std::string::npos || on.find(title) != std::string::npos;
        if (!ours)
            continue;
        if (log)
            say("mount: %s on %s (%s)", from.c_str(), on.c_str(), list[static_cast<std::size_t>(i)].f_fstypename);
        found.push_back(on);
    }
    return found;
}

// Until the app's process is gone, and with it, hopefully, its mount.
bool wait_for_app(long pid)
{
    say("waiting for the app (pid %ld) to close", pid);
    int waited_ms = 0;
    while (kill(static_cast<pid_t>(pid), 0) == 0 || errno != ESRCH)
    {
        if (waited_ms >= 120000)
        {
            say("the app did not close");
            return false;
        }
        usleep(200 * 1000);
        waited_ms += 200;
    }
    say("the app closed after %d ms", waited_ms);
    return true;
}

// While the app runs, its folder is mounted in its sandbox as app0.
struct LaunchContext
{
    std::uint32_t size = sizeof(LaunchContext), user = 0, option = 0;
    std::uint64_t crash_report = 0;
    std::uint32_t check = 0;
};
bool app_open(const std::string &title)
{
    const std::string box = "/mnt/sandbox/" + title + "_";
    for (const std::string &on : title_mounts(title, false))
        if (on.compare(0, box.size(), box) == 0 && on.size() > 5 && on.compare(on.size() - 5, 5, "/app0") == 0)
            return true;
    return false;
}

sxu::Storage storage(const std::string &title)
{
    sxu::Storage s;
    s.port = SXU_API_PORT;
    s.downloads = SXU_DOWNLOADS;
    s.open = [title] { return app_open(title); };
    s.tidy = [title] { sxu::Storage::clear_leftovers("/mnt/sandbox", title, title_mounts(title, false)); };
    s.log = [](const std::string &line) { say("%s", line.c_str()); };
    return s;
}

std::string gigabytes(std::uint64_t bytes)
{
    char t[32];
    std::snprintf(t, sizeof(t), "%.1f GB", static_cast<double>(bytes) / 1e9);
    return t;
}

// The settings the app sends: "<name> <size>", then the file. False when they did not arrive whole or are too big.
bool read_files(long count, sxu::Files *files)
{
    std::size_t total = 0;
    for (long i = 0; i < count && count <= 200; ++i)
    {
        std::string line;
        if (!read_line(line))
            return false;
        const std::size_t space = line.find(' ');
        const std::size_t size = space == std::string::npos ? 0 : std::strtoull(line.c_str() + space, nullptr, 10);
        total += size;
        if (space == std::string::npos || total > (32u << 20))
            return false;
        std::string data(size, '\0');
        if (size > 0 && !read_exact(&data[0], size))
            return false;
        files->emplace_back(line.substr(0, space), std::move(data));
    }
    return true;
}

// Opens the app again, the way Nuvio PS5 does (nuvio_debug_launch_app): never while another app or game is running,
// starting one on top of it can bring the console down.
bool open_again(const std::string &title)
{
    // Loaded only here: the helper must start and swap the files also where one of these is missing.
    void *system = dlopen("libSceSystemService.sprx", RTLD_LAZY), *users = dlopen("libSceUserService.sprx", RTLD_LAZY);
    const auto running_app = reinterpret_cast<int (*)()>(system ? dlsym(system, "sceSystemServiceGetAppIdOfRunningBigApp") : nullptr);
    const auto launch = reinterpret_cast<int (*)(const char *, char **, LaunchContext *)>(system ? dlsym(system, "sceSystemServiceLaunchApp") : nullptr);
    const auto start_users = reinterpret_cast<int (*)(void *)>(users ? dlsym(users, "sceUserServiceInitialize") : nullptr);
    const auto user = reinterpret_cast<int (*)(std::uint32_t *)>(users ? dlsym(users, "sceUserServiceGetForegroundUser") : nullptr);
    if (!running_app || !launch || !start_users || !user)
    {
        say("not opened: the system's functions are missing");
        return false;
    }
    LaunchContext context;
    (void)start_users(nullptr);
    if (const int rc = user(&context.user); rc != 0)
    {
        say("not opened: no user (0x%x)", rc);
        return false;
    }
    // Refused while ShadowMountPlus is still taking note of the change, as when an image has become a folder: tried again.
    for (int attempt = 0; attempt < 6; ++attempt)
    {
        if (attempt > 0)
            usleep(3000 * 1000);
        if (const int running = running_app(); running > 0)
        {
            say("not opened: app 0x%x is running", running);
            return app_open(title);
        }
        const int rc = launch(title.c_str(), nullptr, &context);
        bool open = false;
        for (int i = 0; rc >= 0 && i < 30 && !(open = app_open(title)); ++i)
            usleep(500 * 1000);
        say("opened again: 0x%x, %s", rc, open ? "it runs" : "it does not run");
        if (rc >= 0)
            return open;
    }
    return false;
}

// The app says itself what was done when it is open again. Otherwise a message on the console does.
void finish(const std::string &title, const std::string &what, bool ready)
{
    say("ready: %d", ready);
    if (!ready)
        notify(what + " Please restart the console before you open it.");
    else if (!open_again(title))
        notify(what + " You can open it now.");
}

// The console shows its own copies of the app's name, version and pictures, made when it was registered. Those that exist
// are brought up to date, like ProsperoStore does. The update is in place whether or not this works.
void refresh_registered(const std::string &title)
{
    const std::string from = std::string(kDir) + "/" + title + "/sce_sys/";
    for (const std::string &to : {"/user/appmeta/" + title + "/", "/user/app/" + title + "/sce_sys/", "/user/app/" + title + "/"})
        for (const char *name : {"param.json", "icon0.png", "pic0.dds", "pic1.dds"})
        {
            struct stat st;
            FILE *in = stat((to + name).c_str(), &st) == 0 ? std::fopen((from + name).c_str(), "rb") : nullptr;
            if (!in)
                continue;
            const std::string part = to + name + ".new";
            FILE *out = std::fopen(part.c_str(), "wb");
            std::vector<char> piece(1 << 20);
            bool ok = out != nullptr;
            for (std::size_t n; ok && (n = std::fread(piece.data(), 1, piece.size(), in)) > 0;)
                ok = std::fwrite(piece.data(), 1, n, out) == n;
            ok = ok && !std::ferror(in);
            std::fclose(in);
            if (out)
                ok = std::fclose(out) == 0 && ok;
            chmod(part.c_str(), st.st_mode & 0777);
            if (!ok || rename(part.c_str(), (to + name).c_str()) != 0)
            {
                unlink(part.c_str());
                say("not refreshed: %s%s", to.c_str(), name);
            }
        }
}

int refresh()
{
    std::string title;
    if (!read_line(title) || !valid_title(title))
        return cut_off();
    refresh_registered(title);
    say("the home screen's copies are up to date");
    reply("refreshed");
    return 0;
}

int free_storage()
{
    std::string title, pid_text, count_text;
    if (!read_line(title) || !read_line(pid_text) || !read_line(count_text) || !valid_title(title))
        return cut_off();
    const long pid = std::strtol(pid_text.c_str(), nullptr, 10), count = std::strtol(count_text.c_str(), nullptr, 10);
    say("free storage requested for %s (app pid %ld, %ld settings files)", title.c_str(), pid, count);
    sxu::Files files;
    if (!read_files(count, &files))
        return cut_off();
    const sxu::Storage s = storage(title);
    std::string app, why = pid <= 1 || files.empty() ? "The request was not valid." : s.folder(title, &app);
    if (why.empty())
        why = sxu::Storage::keep(app, files);
    if (!why.empty())
    {
        fail(why);
        return 1;
    }
    const std::uint64_t before = s.size(title);
    say("settings kept in %s/restore; the storage is %llu bytes", app.c_str(), static_cast<unsigned long long>(before));
    reply("saved");
    std::string command;
    if (!read_line(command) || command != "apply")
    {
        sxu::remove_tree(app + "/restore", app);
        return 0;
    }
    reply("applying");
    if (!wait_for_app(pid))
    {
        sxu::remove_tree(app + "/restore", app);
        notify("The storage was not freed, because Stremio did not close. Nothing was changed.");
        return 1;
    }
    notify("Freeing up storage. Stremio opens again by itself in about half a minute.");
    bool removed = false;
    why = s.renew(title, app, &removed);
    if (!why.empty())
    {
        say("%s", why.c_str());
        if (!removed)
            sxu::remove_tree(app + "/restore", app);
        notify(removed ? "The storage is free, but Stremio is not back on the home screen yet. Close any other game and press Scan in "
                         "ShadowMountPlus, or restart the console. Your settings are kept."
                       : "The storage was not freed. Nothing was changed. Open Stremio to try again.");
        return 1;
    }
    say("done: the storage was %llu bytes and is %llu now", static_cast<unsigned long long>(before),
        static_cast<unsigned long long>(s.size(title)));
    finish(title, "Stremio gave back " + gigabytes(before - std::min(before, s.size(title))) + " of storage.", s.settle(title));
    return 0;
}

int remove_kept_settings()
{
    std::string title, app;
    if (!read_line(title) || !valid_title(title))
        return cut_off();
    const std::string why = storage(title).folder(title, &app);
    if (!why.empty())
    {
        fail(why);
        return 1;
    }
    const bool gone = sxu::remove_tree(app + "/restore", app);
    say("kept settings removed: %d", gone);
    reply(gone ? "removed" : "fail they could not be removed");
    return 0;
}

} // namespace

int main()
{
    std::signal(SIGPIPE, SIG_IGN);
    char now[32] = "";
    const std::time_t t = std::time(nullptr);
    if (const std::tm *utc = std::gmtime(&t))
        std::strftime(now, sizeof(now), "%Y-%m-%d %H:%M", utc);
    say("started, %s UTC", now); // tells "the loader never ran it" from "it ran and failed"
    reply("hello"); // the app asks only after this, so a loader that reads too much can not swallow the question
    std::string magic, title, pid_text, size_text, sha, version;
    if (!read_line(magic))
    {
        say("nothing was asked"); // the app only looked whether the helper starts
        return 0;
    }
    if (magic == "SXC1")
        return remove_kept_settings();
    if (magic == "SXR1")
        return refresh();
    int lock = -1; // held until this program ends
    if (!sxu::take_lock(kLogPath, &lock))
    {
        fail(sxu::kBusy);
        return 1;
    }
    if (magic == "SXF1")
        return free_storage();
    if (magic != "SXU2" || !read_line(title) || !read_line(pid_text) || !read_line(size_text) || !read_line(sha) ||
        !read_line(version))
    {
        return cut_off();
    }
    const long pid = std::strtol(pid_text.c_str(), nullptr, 10);
    const std::uint64_t size = std::strtoull(size_text.c_str(), nullptr, 10);
    say("update to %s requested for %s (app pid %ld, %llu bytes)", version.c_str(), title.c_str(), pid, static_cast<unsigned long long>(size));
    if (!valid_title(title) || sha.size() != 64 || size == 0 || size > kMaxDownload || pid <= 1)
    {
        fail("The update could not be started.");
        return 1;
    }
    const std::string blocker = sxu::update_blocker(kDir, title);
    if (!blocker.empty())
    {
        say("cannot update %s in %s", title.c_str(), kDir);
        fail(blocker);
        return 1;
    }
    mkdir(kWork, 0777);
    const std::string staged = std::string(kWork) + "/download.zip";
    const std::string unpacked = std::string(kWork) + "/new";
    const auto discard = [&]() {
        unlink(staged.c_str());
        sxu::remove_tree(unpacked, kWork);
    };
    discard();
    // room for the zip, the unpacked folder and the kept old version
    struct statfs fs;
    if (statfs(kWork, &fs) == 0 &&
        static_cast<std::uint64_t>(fs.f_bavail) * static_cast<std::uint64_t>(fs.f_bsize) < size * 6 + (64ull << 20))
    {
        fail("There is not enough free space on the console.");
        return 1;
    }
    const int out = open(staged.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (out < 0)
    {
        fail(std::string("Could not write to ") + kWork + " (" + std::strerror(errno) + ")");
        return 1;
    }
    reply("ready");

    Sha256 hash;
    std::uint64_t got = 0;
    std::vector<unsigned char> piece(1 << 20);
    for (;;)
    {
        unsigned char head[4];
        if (!read_exact(head, 4))
        {
            say("the app went away during the download");
            close(out);
            discard();
            return 1;
        }
        const std::uint32_t length = (std::uint32_t(head[0]) << 24) | (std::uint32_t(head[1]) << 16) | (std::uint32_t(head[2]) << 8) | head[3];
        if (length == 0)
            break;
        if (length > piece.size() || got + length > size || !read_exact(piece.data(), length) || !write_all(out, piece.data(), length))
        {
            fail("The download could not be saved.");
            close(out);
            discard();
            return 1;
        }
        hash.add(piece.data(), length);
        got += length;
    }
    fsync(out);
    close(out);
    const std::string digest = hash.finish();
    if (got != size || digest != sha)
    {
        fail("The download arrived damaged. Please try again.");
        discard();
        return 1;
    }
    say("received and verified: %llu bytes, sha256 %s", static_cast<unsigned long long>(got), digest.c_str());

    std::string error = sxu::unpack(staged, kWork, title);
    if (error.empty())
        error = sxu::check_unpacked(unpacked + "/" + title, title);
    unlink(staged.c_str());
    if (!error.empty())
    {
        say("%s", error.c_str());
        fail("The new version could not be prepared. Please try again.");
        discard();
        return 1;
    }
    say("unpacked and checked");
    reply("staged");

    std::string command;
    if (!read_line(command) || command != "apply")
    {
        say("cancelled before apply");
        discard();
        return 0;
    }
    reply("applying");
    title_mounts(title);

    if (!wait_for_app(pid))
    {
        discard();
        notify("Stremio was not updated, because it did not close. Nothing was changed.");
        return 1;
    }
    notify("Updating Stremio. It opens again by itself in a few seconds.");
    usleep(1000 * 1000);
    // Until the console has put the app away, or the first starts of the new version would fail.
    bool settled = false;
    for (int waited = 0; !(settled = storage(title).settle(title)) && app_open(title); ++waited)
    {
        // Opened again too early: its files must not be swapped while it runs.
        if (waited == 120)
        {
            say("opened again, and it stayed open");
            discard();
            notify("The update was stopped, because Stremio stayed open. Nothing was changed. You can start it again.");
            return 1;
        }
        if (waited == 0)
            say("the app was opened again");
        if (waited % 20 == 0)
            notify("Stremio is still updating. Please close it: it opens again by itself.");
        usleep(1000 * 1000);
    }

    // Still mounted? Ask for it to be unmounted (a plain request: it fails if anything is using it).
    std::vector<std::string> mounted = title_mounts(title);
    for (int attempt = 0; attempt < 5 && !mounted.empty(); ++attempt)
    {
        for (const std::string &on : mounted)
        {
            const int rc = unmount(on.c_str(), 0);
            say("unmount %s -> %d (%s)", on.c_str(), rc, rc == 0 ? "ok" : std::strerror(errno));
        }
        usleep(1000 * 1000);
        mounted = title_mounts(title);
    }

    error = sxu::swap_in(kDir, kWork, title);
    if (!error.empty())
    {
        say("swap failed: %s", error.c_str());
        discard();
        notify("Stremio was not updated: " + error + ". You still have the old version.");
        return 1;
    }
    say("done: %s/%s is now version %s (old version kept in %s)", kDir, title.c_str(), version.c_str(), kWork);
    title_mounts(title);
    refresh_registered(title);
    finish(title, "Stremio was updated to " + version + ".", settled && storage(title).settle(title));
    return 0;
}
