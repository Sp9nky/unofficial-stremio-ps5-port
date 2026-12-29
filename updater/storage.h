// Giving back the storage older versions reserved. The console sets an app's storage aside when the app is registered
// (downloadDataSize) and keeps that size, 19 GB until version 1.3.1, however small a newer version asks for. Only
// registering the app again changes it, which also empties it. So: keep the settings in the app's own folder, have
// ShadowMountPlus unregister the app (its folder stays) and register it again, and let the app put the settings back at
// its next start (Session::restore_settings).
//
// Talks to ShadowMountPlus' HTTP API on this console. No console-specific calls, so tools/tests/run_storage_test.sh can
// run it on a PC against a stand-in.
#pragma once

#include "install.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cstdlib>
#include <functional>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <utility>

namespace sxu
{

using Files = std::vector<std::pair<std::string, std::string>>; // name inside the app's storage, contents

struct Storage
{
    int port = 10101;
    std::string downloads = "/user/download";
    std::string console = "/system_tmp/shadowmount.sock"; // where the console tells ShadowMountPlus about starts
    int step_ms = 2000; // between two looks at how far the console is
    std::function<bool()> open = [] { return false; }; // is the app running? Then its mounts are in use
    std::function<void()> tidy = [] {}; // clear_leftovers, on the console
    std::function<void(const std::string &)> log = [](const std::string &) {};

    // The answer's JSON, or nothing.
    std::string ask(const std::string &route, const std::string &body) const
    {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0)
            return {};
        timeval tv{30, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(static_cast<std::uint16_t>(port));
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        std::string answer;
        if (connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof(to)) == 0)
        {
            const std::string text = "POST /api/v1/" + route + " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: " +
                                     std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            std::size_t sent = 0;
            while (sent < text.size())
            {
                const ssize_t n = send(fd, text.data() + sent, text.size() - sent, 0);
                if (n <= 0)
                    break;
                sent += static_cast<std::size_t>(n);
            }
            char part[4096];
            ssize_t n;
            while (answer.size() < (1u << 20) && (n = recv(fd, part, sizeof(part), 0)) > 0)
                answer.append(part, static_cast<std::size_t>(n));
        }
        close(fd);
        const std::size_t at = answer.find("\r\n\r\n");
        return at == std::string::npos ? std::string() : answer.substr(at + 4);
    }

    // The first value of a key: a string without its quotes, or the bare word or number. The answers read here are flat.
    static std::string value(const std::string &json, const std::string &key)
    {
        std::size_t at = json.find("\"" + key + "\"");
        if (at == std::string::npos)
            return {};
        at = json.find_first_not_of(" \t\r\n:", at + key.size() + 2);
        if (at == std::string::npos)
            return {};
        if (json[at] == '"')
        {
            std::string out;
            for (++at; at < json.size() && json[at] != '"'; ++at)
            {
                if (json[at] == '\\' && at + 1 < json.size())
                    ++at; // "\/"
                out += json[at];
            }
            return out;
        }
        return json.substr(at, json.find_first_of(",}] \t\r\n", at) - at);
    }

    std::string info(const std::string &title) const
    {
        return ask("games/info", "{\"title_id\":\"" + title + "\"}");
    }
    std::string file(const std::string &title) const
    {
        return downloads + "/" + title + "/download0.dat";
    }
    std::uint64_t size(const std::string &title) const
    {
        struct stat st;
        return lstat(file(title).c_str(), &st) == 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
    }

    // When the app is opened within ten seconds of closing, ShadowMountPlus books the new start on the closed session
    // (launch_pending in its sm_shellcore_service.c). That blocks its own clean-up for good: it refuses every request,
    // and after its mounts are gone also the next starts of the app. Only the console telling it that a start failed
    // clears it, so with the app closed this says so, over the socket the console uses. True when it took the message.
    // Measured on a console with 1.17beta13b: healthy within a second, and the next start works.
    bool unstick(const std::string &title) const
    {
        if (open())
            return false;
        struct
        {
            std::uint32_t magic = 0x534d5343;
            std::uint16_t version = 1, operation = 2; // "launch failed"
            char title[32] = {};
        } request;
        static_assert(sizeof(request) == 40);
        std::memcpy(request.title, title.data(), std::min(title.size(), sizeof(request.title) - 1));
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0)
            return false;
        timeval tv{15, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        sockaddr_un to{};
        to.sun_family = AF_UNIX;
        std::snprintf(to.sun_path, sizeof(to.sun_path), "%s", console.c_str());
        std::int32_t status = -1;
        const bool ok = connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof(to)) == 0 &&
                        send(fd, &request, sizeof(request), 0) == static_cast<ssize_t>(sizeof(request)) &&
                        recv(fd, &status, sizeof(status), MSG_WAITALL) == static_cast<ssize_t>(sizeof(status)) && status == 0;
        close(fd);
        log(std::string("ShadowMountPlus was stuck; told it that the start failed: ") + (ok ? "ok" : "no answer"));
        return ok;
    }

    static void remove_empty(const std::string &path, dev_t disk)
    {
        struct stat st; // something mounted is another disk: never step into it
        if (lstat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_dev != disk)
            return;
        if (DIR *d = opendir(path.c_str()))
        {
            std::vector<std::string> inside;
            while (const dirent *e = readdir(d))
                if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0 && (e->d_type == DT_DIR || e->d_type == DT_UNKNOWN))
                    inside.push_back(path + "/" + e->d_name);
            closedir(d);
            for (const std::string &p : inside)
                remove_empty(p, disk);
        }
        rmdir(path.c_str()); // never takes anything that holds a file
    }

    // The empty folders earlier runs left in the sandbox: while one is there, ShadowMountPlus waits ten seconds after the app has
    // closed instead of one. Not where something is mounted: that one is in use.
    static void clear_leftovers(const std::string &sandbox, const std::string &title, const std::vector<std::string> &mounts)
    {
        std::vector<std::string> found;
        if (DIR *d = opendir(sandbox.c_str()))
        {
            while (const dirent *e = readdir(d))
                if (std::strncmp(e->d_name, (title + "_").c_str(), title.size() + 1) == 0)
                    found.push_back(sandbox + "/" + e->d_name);
            closedir(d);
        }
        struct stat top;
        if (lstat(sandbox.c_str(), &top) != 0)
            return;
        for (const std::string &path : found)
            if (std::none_of(mounts.begin(), mounts.end(), [&](const std::string &m) { return (m + "/").compare(0, path.size() + 1, path + "/") == 0; }))
                remove_empty(path, top.st_dev);
    }

    // With the app closed: until ShadowMountPlus has put it away, helping it if it is stuck. Nothing to do without it.
    // False when it is still stuck, or at once when the app is open.
    bool settle(const std::string &title) const
    {
        for (int i = 0, stuck = 0; i < 25; ++i)
        {
            if (open())
                return false;
            tidy();
            const bool prepared = value(ask("scan", "{}"), "scan_deferred_reason") == "runtime_prepared";
            // Still mounted for about ten seconds after the app has closed. Opening it then is what makes it stick.
            if (!prepared && value(info(title), "mounted") != "true")
                return true;
            if (prepared && ++stuck == 8)
                unstick(title);
            usleep(static_cast<useconds_t>(step_ms) * 1000);
        }
        return false;
    }

    // The app's folder, if ShadowMountPlus can register it again from there. Otherwise why not.
    std::string folder(const std::string &title, std::string *path) const
    {
        const std::string about = info(title);
        if (about.empty())
            return "ShadowMountPlus did not answer.";
        const std::string at = value(about, "path");
        if (value(about, "can_uninstall") != "true" || value(about, "source_available") != "true" || value(about, "source_type") != "folder")
            return "ShadowMountPlus cannot register this copy again.";
        const std::string tail = "/" + title;
        if (at.size() <= tail.size() || at[0] != '/' || at.compare(at.size() - tail.size(), tail.size(), tail) != 0 ||
            at.find("/..") != std::string::npos || !is_file(at + "/eboot.bin"))
            return "The app's folder was not found.";
        *path = at;
        return {};
    }

    static bool valid_name(const std::string &name)
    {
        if (name == "profiles.json")
            return true;
        if (name.compare(0, 9, "profiles/") != 0 || name.size() > 100 || name.compare(name.size() - 5, 5, ".json") != 0)
            return false;
        int slashes = 0;
        for (std::size_t i = 0; i < name.size(); ++i)
        {
            const char c = name[i];
            slashes += c == '/';
            const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '/';
            if (!plain && !(c == '.' && i == name.size() - 5))
                return false;
        }
        return slashes == 2 && name[9] != '/';
    }

    // Writes the settings to <folder>/restore and reads them back. Nothing is removed unless this worked.
    static std::string keep(const std::string &app, const Files &files)
    {
        const std::string part = app + "/restore.part", done = app + "/restore";
        remove_tree(part, app);
        if (!remove_tree(done, app) || mkdir(part.c_str(), 0777) != 0)
            return "The settings could not be saved.";
        chmod(part.c_str(), 0777);
        bool ok = !files.empty() && files[0].first == "profiles.json";
        for (const auto &[name, data] : files)
        {
            if (!valid_name(name))
                return "The settings could not be saved.";
            for (std::size_t slash = name.find('/'); slash != std::string::npos; slash = name.find('/', slash + 1))
            {
                mkdir((part + "/" + name.substr(0, slash)).c_str(), 0777);
                chmod((part + "/" + name.substr(0, slash)).c_str(), 0777);
            }
            const std::string path = part + "/" + name;
            FILE *f = std::fopen(path.c_str(), "wb");
            ok = ok && f && std::fwrite(data.data(), 1, data.size(), f) == data.size() && std::fflush(f) == 0 && fsync(fileno(f)) == 0;
            if (f)
                ok = std::fclose(f) == 0 && ok;
            chmod(path.c_str(), 0666); // the app's own user reads and removes it
            std::string back;
            if (FILE *r = std::fopen(path.c_str(), "rb"))
            {
                char piece[4096];
                std::size_t n;
                while ((n = std::fread(piece, 1, sizeof(piece), r)) > 0)
                    back.append(piece, n);
                std::fclose(r);
            }
            ok = ok && back == data;
        }
        if (!ok || rename(part.c_str(), done.c_str()) != 0)
        {
            remove_tree(part, app);
            return "The settings could not be saved.";
        }
        return {};
    }

    // Unregisters the app and registers it again. The app has closed. Empty when it is back; `removed` says how far it got.
    std::string renew(const std::string &title, const std::string &app, bool *removed) const
    {
        *removed = false;
        const auto wait = [&] { usleep(static_cast<useconds_t>(step_ms) * 1000); };
        // Refused while the console is still putting the closed app away, which takes it about ten seconds.
        int stuck = 0;
        for (int i = 0; i < 45 && !*removed; ++i)
        {
            // The app removes its copy of the settings when it starts: it was opened again, so leave it alone.
            if (!is_file(app + "/restore/profiles.json"))
                return "Stremio was opened again.";
            if (open())
            {
                wait();
                continue;
            }
            tidy();
            const std::string answer = ask("games/uninstall", "{\"title_id\":\"" + title + "\"}");
            log("uninstall: " + answer);
            *removed = value(answer, "status") == "0";
            if (*removed)
                break;
            // Longer than that with nothing running: stuck.
            stuck = value(answer, "error_reason") == "runtime_busy" ? stuck + 1 : 0;
            if (stuck == 7)
            {
                unstick(title);
                stuck = 0;
            }
            wait();
        }
        if (!*removed)
            return "ShadowMountPlus did not unregister the app.";
        struct stat st;
        for (int i = 0; i < 30 && lstat(file(title).c_str(), &st) == 0; ++i)
            wait();
        // Usually seconds, but not while another game runs: ShadowMountPlus scans when that has closed.
        for (int i = 0; i < 900; ++i)
        {
            if (i % 5 == 0)
                log("scan: " + ask("scan", "{\"reset_attempts\":true}"));
            wait();
            if (value(info(title), "installed") == "true")
            {
                for (int k = 0; k < 15 && size(title) == 0; ++k)
                    wait(); // the new storage follows a moment later
                return {};
            }
        }
        return "ShadowMountPlus did not add the app again.";
    }
};

} // namespace sxu
