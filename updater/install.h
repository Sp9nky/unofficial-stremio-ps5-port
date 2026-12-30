// What an update does to the files: decide what is installed, unpack the release's
// .zip, check it, and swap it in. The app itself runs this (in_place.h), and the helper
// (main.cpp). Tested on a PC by tools/tests/update_test.cpp.
//
// <home> is /data/homebrew. <work> is the helper's own folder, outside <home> so
// that ShadowMountPlus never sees a half-unpacked copy.
#pragma once

#include "../src/dir_list.h"

#include <minizip/unzip.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace sxu
{

inline bool is_file(const std::string &path)
{
    struct stat st;
    return look(path, &st) == 0 && S_ISREG(st.st_mode);
}

inline bool is_dir(const std::string &path)
{
    struct stat st;
    return look(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// One update at a time: a second one would empty the folder the first is about to put in place. False while another
// holds the lock; it is given back when `fd` is closed or the program ends.
inline bool take_lock(const std::string &path, int *fd)
{
    *fd = open(path.c_str(), O_CREAT | O_RDWR, 0666);
    for (int i = 0; *fd >= 0 && flock(*fd, LOCK_EX | LOCK_NB) != 0; ++i)
    {
        if (errno != EWOULDBLOCK)
            break; // no locks here: go on without
        if (i == 25) // one that was cancelled needs a moment to end
        {
            close(*fd);
            *fd = -1;
            return false;
        }
        usleep(200 * 1000);
    }
    return true;
}
constexpr const char *kBusy = "Stremio is still busy with the last update. Close it: it opens again by itself.";

// Empty when there is exactly one copy the helper can replace: a .ffpfsc image or a
// folder. Otherwise what to tell the user (the app shows two lines and adds
// "Nothing was changed.").
inline std::string update_blocker(const std::string &home, const std::string &title)
{
    const bool image = is_file(home + "/" + title + ".ffpfsc");
    const bool folder = is_file(home + "/" + title + "/eboot.bin");
    if (image && folder)
        return "Two copies are installed. Delete the folder or the .ffpfsc in " + home + ".";
    if (image || folder)
        return {};
    return "Update this copy the way you installed it (for example through ProsperoStore).";
}

// Deletes path and everything in it, but only inside root. Links are removed, never
// followed.
inline bool remove_tree(const std::string &path, const std::string &root)
{
    if (root.empty() || path.size() <= root.size() + 1 || path.compare(0, root.size() + 1, root + "/") != 0 ||
        path.find("/..") != std::string::npos)
        return false;
    if (unlink(path.c_str()) == 0 || errno == ENOENT)
        return true; // a file or a link, or nothing there; a folder is refused
    bool ok = true;
    for (const auto &[name, folder] : names_in(path))
        ok = (folder ? remove_tree(path + "/" + name, root) : unlink((path + "/" + name).c_str()) == 0) && ok;
    return rmdir(path.c_str()) == 0 && ok;
}

// The same permissions the build gives the folder, so eboot.bin can be started.
inline void open_permissions(const std::string &path)
{
    struct stat st;
    if (look(path, &st) != 0 || S_ISLNK(st.st_mode))
        return;
    chmod(path.c_str(), 0777);
    if (!S_ISDIR(st.st_mode))
        return;
    for (const auto &[name, folder] : names_in(path))
        open_permissions(path + "/" + name);
}

// Unpacks zip, whose entries must all be inside "<title>/", to <work>/new/<title>.
// Returns why it failed, or an empty string.
inline std::string unpack(const std::string &zip, const std::string &work, const std::string &title)
{
    constexpr std::uint64_t kMaxUnpacked = 1ull << 30;
    const std::string out_root = work + "/new";
    const std::string prefix = title + "/";
    remove_tree(out_root, work);
    if (mkdir(out_root.c_str(), 0777) != 0 || mkdir((out_root + "/" + title).c_str(), 0777) != 0)
        return "The update could not be unpacked (no folder).";

    unzFile z = unzOpen64(zip.c_str());
    if (!z)
        return "The downloaded file is not a zip.";
    std::string error;
    std::uint64_t total = 0;
    std::vector<char> piece(1 << 16);
    int rc = unzGoToFirstFile(z);
    while (rc == UNZ_OK && error.empty())
    {
        char name_buf[1024];
        unz_file_info64 info;
        if (unzGetCurrentFileInfo64(z, &info, name_buf, sizeof(name_buf), nullptr, 0, nullptr, 0) != UNZ_OK ||
            info.size_filename >= sizeof(name_buf))
        {
            error = "The downloaded zip is damaged.";
            break;
        }
        const std::string name(name_buf, info.size_filename);
        const bool is_link = ((info.external_fa >> 16) & S_IFMT) == S_IFLNK;
        if (name.compare(0, prefix.size(), prefix) != 0 || name.find("..") != std::string::npos ||
            name.find('\\') != std::string::npos || name.find('\0') != std::string::npos || is_link)
        {
            error = "The downloaded zip has a file in an unexpected place.";
            break;
        }
        total += info.uncompressed_size;
        if (total > kMaxUnpacked)
        {
            error = "The downloaded zip is too large.";
            break;
        }
        // make the folders on the way
        for (std::size_t slash = name.find('/'); slash != std::string::npos; slash = name.find('/', slash + 1))
            mkdir((out_root + "/" + name.substr(0, slash)).c_str(), 0777);
        if (name.back() != '/')
        {
            const int fd = open((out_root + "/" + name).c_str(), O_WRONLY | O_CREAT | O_EXCL, 0777);
            if (fd < 0 || unzOpenCurrentFile(z) != UNZ_OK)
            {
                error = "A file of the update could not be written.";
                if (fd >= 0)
                    close(fd);
                break;
            }
            for (;;)
            {
                const int n = unzReadCurrentFile(z, piece.data(), static_cast<unsigned>(piece.size()));
                if (n == 0)
                    break;
                if (n < 0 || write(fd, piece.data(), static_cast<std::size_t>(n)) != n)
                {
                    error = "A file of the update could not be written.";
                    break;
                }
            }
            if (unzCloseCurrentFile(z) != UNZ_OK && error.empty()) // checks the CRC
                error = "The downloaded zip is damaged.";
            fsync(fd); // on the disk before it is put in place: a power cut right after must not leave empty files
            if (close(fd) != 0 && error.empty())
                error = "A file of the update could not be written.";
        }
        rc = unzGoToNextFile(z);
    }
    unzClose(z);
    if (error.empty() && rc != UNZ_END_OF_LIST_OF_FILE)
        error = "The downloaded zip is damaged.";
    return error;
}

// Is the unpacked folder this app?
inline std::string check_unpacked(const std::string &folder, const std::string &title)
{
    if (!is_file(folder + "/eboot.bin"))
        return "The update has no program in it.";
    std::string text;
    if (FILE *f = std::fopen((folder + "/sce_sys/param.json").c_str(), "rb"))
    {
        char buf[4096];
        std::size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0 && text.size() < (1u << 20))
            text.append(buf, n);
        std::fclose(f);
    }
    std::size_t at = text.find("\"titleId\"");
    if (at != std::string::npos)
        at = text.find('"', text.find(':', at));
    if (at == std::string::npos || text.compare(at + 1, title.size() + 1, title + "\"") != 0)
        return "The update is for a different app.";
    return {};
}

// Puts <work>/new/<title> in place of the installed image or folder. The old copy
// is kept as <work>/previous.ffpfsc or <work>/previous (one only). On failure the
// old copy is back where it was.
inline std::string swap_in(const std::string &home, const std::string &work, const std::string &title)
{
    const std::string fresh = work + "/new/" + title;
    const std::string image = home + "/" + title + ".ffpfsc";
    const std::string folder = home + "/" + title;
    if (!check_unpacked(fresh, title).empty())
        return "the unpacked update is missing";

    const bool had_image = is_file(image);
    const std::string from = had_image ? image : folder;
    const std::string kept = had_image ? work + "/previous.ffpfsc" : work + "/previous";

    if (!remove_tree(work + "/previous.ffpfsc", work) || !remove_tree(work + "/previous", work))
        return "the older backup could not be removed";
    if (rename(from.c_str(), kept.c_str()) != 0)
        return std::string("the old version could not be moved aside: ") + std::strerror(errno);
    // an empty folder may be left beside an image; rename() replaces only empty ones
    if (rename(fresh.c_str(), folder.c_str()) != 0)
    {
        const std::string why = std::strerror(errno);
        rename(kept.c_str(), from.c_str());
        return "the new version could not be put in place: " + why;
    }
    open_permissions(folder);
    remove_tree(work + "/new", work);
    return {};
}

// The same for a folder whose app is running: the folder stays, what is in it changes places. The console and
// ShadowMountPlus hold on to that folder, so what they start next is the new version. If the folder itself were moved, it
// would be the old one, until the console restarts.
inline std::string swap_inside(const std::string &home, const std::string &work, const std::string &title)
{
    const std::string fresh = work + "/new/" + title, folder = home + "/" + title, kept = work + "/previous";
    if (!check_unpacked(fresh, title).empty())
        return "the unpacked update is missing";
    if (!remove_tree(work + "/previous.ffpfsc", work) || !remove_tree(kept, work) || mkdir(kept.c_str(), 0777) != 0)
        return "the older backup could not be removed";
    std::vector<std::pair<std::string, std::string>> moved;
    const auto move_all = [&](const std::string &from, const std::string &to) {
        for (const auto &[name, is_folder] : names_in(from))
        {
            if (rename((from + "/" + name).c_str(), (to + "/" + name).c_str()) != 0)
                return false;
            moved.emplace_back(from + "/" + name, to + "/" + name);
        }
        return names_in(from).empty();
    };
    // The second half only once all of the old version is out of the way: nothing of it may be overwritten.
    if (!move_all(folder, kept) || !is_file(kept + "/eboot.bin") || !move_all(fresh, folder) || !is_file(folder + "/eboot.bin"))
    {
        const std::string why = std::strerror(errno);
        for (auto m = moved.rbegin(); m != moved.rend(); ++m)
            rename(m->second.c_str(), m->first.c_str());
        return "the new version could not be put in place: " + why;
    }
    open_permissions(folder);
    remove_tree(work + "/new", work);
    return {};
}

} // namespace sxu
