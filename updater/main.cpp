// The update helper: a payload that the app sends to the console's payload loader (loopback port 9021) when
// you press "Update now". The loader runs it outside the app's sandbox and gives it the connection as its
// standard input and output; the app and the helper talk over that connection.
//
// The app cannot replace itself: its sandbox cannot write to /data/homebrew. This program can. It receives
// the new release's .zip, checks and unpacks it, waits until the app has closed, and puts the folder in place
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
// helper answers applying, the app closes. SXC1, title id: removes the kept settings once the app has them back.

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
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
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
std::vector<std::string> title_mounts(const std::string &title, bool log_all, bool log_ours = true)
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
        if (log_all || (ours && log_ours))
            say("mount: %s on %s (%s)%s", from.c_str(), on.c_str(), list[static_cast<std::size_t>(i)].f_fstypename, ours ? "  <- this app" : "");
        if (ours)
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
bool app_open(const std::string &title)
{
    const std::string box = "/mnt/sandbox/" + title + "_";
    for (const std::string &on : title_mounts(title, false, false))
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
    s.log = [](const std::string &line) { say("%s", line.c_str()); };
    return s;
}

std::string gigabytes(std::uint64_t bytes)
{
    char t[32];
    std::snprintf(t, sizeof(t), "%.1f GB", static_cast<double>(bytes) / 1e9);
    return t;
}

int free_storage()
{
    std::string title, pid_text, count_text;
    if (!read_line(title) || !read_line(pid_text) || !read_line(count_text) || !valid_title(title))
        return 1;
    const long pid = std::strtol(pid_text.c_str(), nullptr, 10), count = std::strtol(count_text.c_str(), nullptr, 10);
    say("free storage requested for %s (app pid %ld, %ld settings files)", title.c_str(), pid, count);
    sxu::Files files;
    std::size_t total = 0;
    for (long i = 0; i < count && count <= 200; ++i)
    {
        std::string line;
        if (!read_line(line))
            return 1;
        const std::size_t space = line.find(' ');
        const std::size_t size = space == std::string::npos ? 0 : std::strtoull(line.c_str() + space, nullptr, 10);
        total += size;
        if (space == std::string::npos || total > (32u << 20))
        {
            fail("The settings could not be saved.");
            return 1;
        }
        std::string data(size, '\0');
        if (size > 0 && !read_exact(&data[0], size))
            return 1;
        files.emplace_back(line.substr(0, space), std::move(data));
    }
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
        notify("Stremio's storage was not freed: the app did not close in time. Nothing was changed.");
        return 1;
    }
    bool removed = false;
    why = s.renew(title, app, &removed);
    if (!why.empty())
    {
        say("%s", why.c_str());
        if (!removed)
            sxu::remove_tree(app + "/restore", app);
        notify(removed ? "Stremio's storage is free, but Stremio is not back on the home screen yet. Press Scan in ShadowMountPlus or restart "
                         "the console. Your settings are kept."
                       : "Stremio's storage was not freed and nothing was changed. Open Stremio and it will ask again.");
        return 1;
    }
    say("done: the storage was %llu bytes and is %llu now", static_cast<unsigned long long>(before),
        static_cast<unsigned long long>(s.size(title)));
    notify("Stremio gave back " + gigabytes(before - std::min(before, s.size(title))) + " of storage. You can open it again.");
    return 0;
}

int remove_kept_settings()
{
    std::string title, app;
    if (!read_line(title) || !valid_title(title) || !storage(title).folder(title, &app).empty())
        return 1;
    say("kept settings removed: %d", sxu::remove_tree(app + "/restore", app));
    return 0;
}

} // namespace

int main()
{
    std::signal(SIGPIPE, SIG_IGN);
    std::string magic, title, pid_text, size_text, sha, version;
    if (!read_line(magic))
        return 1;
    if (magic == "SXF1")
        return free_storage();
    if (magic == "SXC1")
        return remove_kept_settings();
    if (magic != "SXU2" || !read_line(title) || !read_line(pid_text) || !read_line(size_text) || !read_line(sha) ||
        !read_line(version))
    {
        say("bad request");
        return 1;
    }
    const long pid = std::strtol(pid_text.c_str(), nullptr, 10);
    const std::uint64_t size = std::strtoull(size_text.c_str(), nullptr, 10);
    say("update to %s requested for %s (app pid %ld, %llu bytes)", version.c_str(), title.c_str(), pid, static_cast<unsigned long long>(size));
    if (!valid_title(title) || sha.size() != 64 || size == 0 || size > kMaxDownload || pid <= 1)
    {
        fail("The update request was not valid");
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
        fail("There is not enough free space on the console for the update");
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
            fail("The download could not be saved");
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
        fail("The download does not match its checksum");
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
        fail(error);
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
    title_mounts(title, true);

    if (!wait_for_app(pid))
    {
        discard();
        notify("Stremio was not updated: it did not close in time. Nothing was changed.");
        return 1;
    }
    usleep(2000 * 1000);
    storage(title).settle(title); // or the first starts of the new version would fail

    // Still mounted? Ask for it to be unmounted (a plain request: it fails if anything is using it).
    std::vector<std::string> mounted = title_mounts(title, false);
    for (int attempt = 0; attempt < 5 && !mounted.empty(); ++attempt)
    {
        for (const std::string &on : mounted)
        {
            const int rc = unmount(on.c_str(), 0);
            say("unmount %s -> %d (%s)", on.c_str(), rc, rc == 0 ? "ok" : std::strerror(errno));
        }
        usleep(1000 * 1000);
        mounted = title_mounts(title, false);
    }

    error = sxu::swap_in(kDir, kWork, title);
    if (!error.empty())
    {
        say("swap failed: %s", error.c_str());
        discard();
        notify("Stremio was not updated: " + error + ". The old version is still installed.");
        return 1;
    }
    say("done: %s/%s is now version %s (old version kept in %s)", kDir, title.c_str(), version.c_str(), kWork);
    title_mounts(title, true);
    notify("Stremio was updated to " + version + ". Wait a moment, then open it. If it does not start, restart the console.");
    return 0;
}
