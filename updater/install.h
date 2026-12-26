// What the update helper does to the files: decide what is installed, unpack the
// release's .zip, check it, and swap it in. No console-specific calls, so it can be
// tested on a PC (tools/tests/update_test.cpp).
//
// <home> is /data/homebrew. <work> is the helper's own folder, outside <home> so
// that ShadowMountPlus never sees a half-unpacked copy.
#pragma once

#include <minizip/unzip.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace sxu
{

inline bool is_file(const std::string &path)
{
    struct stat st;
    return lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

inline bool is_dir(const std::string &path)
{
    struct stat st;
    return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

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
    struct stat st;
    if (lstat(path.c_str(), &st) != 0)
        return errno == ENOENT;
    if (!S_ISDIR(st.st_mode))
        return unlink(path.c_str()) == 0;
    std::vector<std::string> names;
    if (DIR *d = opendir(path.c_str()))
    {
        while (const dirent *e = readdir(d))
            if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0)
                names.push_back(e->d_name);
        closedir(d);
    }
    bool ok = true;
    for (const std::string &name : names)
        ok = remove_tree(path + "/" + name, root) && ok;
    return rmdir(path.c_str()) == 0 && ok;
}

// The same permissions the build gives the folder, so eboot.bin can be started.
inline void open_permissions(const std::string &path)
{
    struct stat st;
    if (lstat(path.c_str(), &st) != 0 || S_ISLNK(st.st_mode))
        return;
    chmod(path.c_str(), 0777);
    if (!S_ISDIR(st.st_mode))
        return;
    if (DIR *d = opendir(path.c_str()))
    {
        while (const dirent *e = readdir(d))
            if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0)
                open_permissions(path + "/" + e->d_name);
        closedir(d);
    }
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
    if (!is_dir(fresh))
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

} // namespace sxu
