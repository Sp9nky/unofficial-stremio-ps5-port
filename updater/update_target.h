// Decides whether the helper can update the installed copy. It can only replace a
// .ffpfsc image. A folder install (ProsperoStore, or copied by hand) or a .pkg
// install has to be updated the way it was installed.
#pragma once

#include <string>
#include <sys/stat.h>

namespace sxu
{

// Empty when <dir>/<title>.ffpfsc is the copy to replace; otherwise what to tell the
// user. The app shows at most two lines and adds "Nothing was changed."
inline std::string update_blocker(const std::string &dir, const std::string &title)
{
    struct stat st;
    const bool image = stat((dir + "/" + title + ".ffpfsc").c_str(), &st) == 0;
    const bool folder = stat((dir + "/" + title + "/eboot.bin").c_str(), &st) == 0;
    if (image && folder)
        return "Two copies are installed. Delete the folder or the .ffpfsc in " + dir + ".";
    if (image)
        return {};
    if (folder)
        return "Installed as a folder. Update it with ProsperoStore, or copy the new folder.";
    return "Update this copy the way you installed it (ProsperoStore or the new .pkg).";
}

} // namespace sxu
