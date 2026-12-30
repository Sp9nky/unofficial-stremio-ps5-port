// An update as the app does it itself, while it runs: it puts the new version into its own folder and starts again from it
// (Session::update_start). That needs nothing else on the console: no payload loader, no helper, whatever the firmware.
// It can where ShadowMountPlus lets the apps it starts write to /data (since 1.7beta4, October 2026) and the app was
// installed as a folder there. Everywhere else the helper does it (main.cpp).
#pragma once

#include "install.h"

namespace sxu
{

// The same file under two paths. The console gives a disk another number at each place it shows it, so that is left out.
inline bool same_file(const std::string &a, const std::string &b)
{
    struct stat x, y;
    return look(a, &x) == 0 && look(b, &y) == 0 && x.st_ino == y.st_ino && x.st_size == y.st_size && x.st_mtime == y.st_mtime;
}

// Each step gives an empty text, or why it did not work. Nothing is changed before swap(); what is left over is removed.
class InPlace
{
  public:
    // `running`: the program of the app that is running, which has to be the one in <home>.
    InPlace(std::string home, std::string work, std::string lock, std::string title, std::string running)
        : home_(std::move(home)), work_(std::move(work)), lock_path_(std::move(lock)), title_(std::move(title)), running_(std::move(running)), zip_path_(work_ + "/download.zip")
    {
    }
    InPlace(const InPlace &) = delete;
    InPlace &operator=(const InPlace &) = delete;
    ~InPlace()
    {
        if (zip_ >= 0)
            close(zip_);
        if (lock_ >= 0)
        {
            clear();
            close(lock_);
        }
    }

    std::string begin()
    {
        const std::string blocker = update_blocker(home_, title_);
        if (!blocker.empty())
            return blocker;
        if (!same_file(running_, home_ + "/" + title_ + "/eboot.bin"))
            return "The app runs from another place than " + home_ + ".";
        if (!take_lock(lock_path_, &lock_))
            return kBusy;
        mkdir(work_.c_str(), 0777);
        clear();
        zip_ = open(zip_path_.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
        return lock_ >= 0 && zip_ >= 0 ? std::string() : "The app can not write to " + work_ + ".";
    }

    bool write(const char *data, std::size_t size)
    {
        while (size > 0)
        {
            const ssize_t n = ::write(zip_, data, size);
            if (n <= 0)
                return false;
            data += n;
            size -= static_cast<std::size_t>(n);
        }
        return true;
    }

    std::string unpack()
    {
        const bool saved = fsync(zip_) == 0;
        close(zip_);
        zip_ = -1;
        std::string error = saved ? sxu::unpack(zip_path_, work_, title_) : "The download could not be saved.";
        if (error.empty())
            error = check_unpacked(work_ + "/new/" + title_, title_);
        if (!error.empty())
            clear(); // never half of it in place
        return error;
    }

    std::string swap() { return swap_inside(home_, work_, title_); }

  private:
    void clear()
    {
        unlink(zip_path_.c_str());
        remove_tree(work_ + "/new", work_);
    }

    std::string home_, work_, lock_path_, title_, running_, zip_path_;
    int lock_ = -1, zip_ = -1;
};

} // namespace sxu
