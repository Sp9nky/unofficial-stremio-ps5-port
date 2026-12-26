// Which install the update helper may replace, and which release counts as newer.
#include "../../updater/update_target.h"
#include "version_compare.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

static int failures = 0;

static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failures += ok ? 0 : 1;
}

static bool says(const std::string &message, const char *part) { return message.find(part) != std::string::npos; }

int main()
{
    char root[] = "/tmp/update_test.XXXXXX";
    if (!mkdtemp(root))
        return 2;
    const std::string dir = root, title = "PPSA77711", image = dir + "/" + title + ".ffpfsc", folder = dir + "/" + title,
                      eboot = folder + "/eboot.bin";

    check(says(sxu::update_blocker(dir, title), "way you installed it"), "nothing in the folder: a .pkg or unknown install");
    std::ofstream(image) << "x";
    check(sxu::update_blocker(dir, title).empty(), "image install updates as before");
    mkdir(folder.c_str(), 0777);
    check(sxu::update_blocker(dir, title).empty(), "an empty folder beside the image changes nothing");
    std::ofstream(eboot) << "x";
    check(says(sxu::update_blocker(dir, title), "Two copies"), "image and folder together are refused");
    unlink(image.c_str());
    check(says(sxu::update_blocker(dir, title), "Installed as a folder"), "folder install points to ProsperoStore");

    for (const char *t : {"Two copies are installed. Delete the folder or the .ffpfsc in /data/homebrew.",
                          "Installed as a folder. Update it with ProsperoStore, or copy the new folder.",
                          "Update this copy the way you installed it (ProsperoStore or the new .pkg)."})
        check(std::string(t).size() <= 90, "message is short enough for the dialog");

    using sx::version_newer;
    check(version_newer("1.3", "1.2"), "1.3 is newer than 1.2");
    check(!version_newer("1.2", "1.2"), "1.2 is not newer than itself");
    check(!version_newer("1.2", "1.3-beta"), "a beta is not offered the previous release");
    check(version_newer("1.3", "1.3-beta"), "a beta is offered the finished version");
    check(!version_newer("1.3-beta", "1.3-beta"), "a beta is not newer than itself");
    check(version_newer("1.3.1", "1.3"), "1.3.1 is newer than 1.3");

    unlink(eboot.c_str());
    rmdir(folder.c_str());
    rmdir(root);
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
