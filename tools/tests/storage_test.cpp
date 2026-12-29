// The helper's "free up storage" against a stand-in for ShadowMountPlus (tools/tests/mock_shadowmount.py).
#undef NDEBUG
#include "../../updater/storage.h"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>

int main(int argc, char **argv)
{
    assert(argc == 4); // port, folder for everything, what the stand-in does
    const std::string root = argv[2], mode = argv[3], title = "PPSA77711", app = root + "/homebrew/" + title;
    sxu::Storage s;
    s.port = std::atoi(argv[1]);
    s.downloads = root + "/download";
    s.console = root + "/console.sock";
    s.step_ms = 5;

    using S = sxu::Storage;
    assert(S::value(R"({"status":0, "path" : "\/data\/x", "can_uninstall": true})", "path") == "/data/x");
    assert(S::value(R"({"status":0,"can_uninstall": true})", "can_uninstall") == "true" && S::value("{\"status\":16}", "status") == "16");
    assert(S::valid_name("profiles.json") && S::valid_name("profiles/p1/settings.json"));
    for (const char *bad : {"", "x", "profiles/", "profiles/../x.json", "profiles/p1/a/b.json", "/etc/passwd", "profiles//x.json", "profiles/p1/x.bin"})
        assert(!S::valid_name(bad));

    const std::string box = root + "/box-" + mode;
    for (const char *d : {"", "/PPSA77711_000", "/PPSA77711_000/a", "/PPSA77711_000/a/b", "/PPSA77711_001", "/PPSA77711_002", "/PPSA77711_002/app0", "/PPSA77712_000"})
        mkdir((box + d).c_str(), 0777);
    std::ofstream(box + "/PPSA77711_001/file") << "x";
    S::clear_leftovers(box, title, {box + "/PPSA77711_002/app0"});
    assert(!sxu::is_dir(box + "/PPSA77711_000") && sxu::is_file(box + "/PPSA77711_001/file")); // a file is never taken
    assert(sxu::is_dir(box + "/PPSA77711_002/app0") && sxu::is_dir(box + "/PPSA77712_000"));  // in use; another app

    std::string path;
    const std::string why = s.folder(title, &path);
    if (mode == "image")
    {
        assert(!why.empty());
        std::puts("ok   an image install is refused");
        return 0;
    }
    assert(why.empty() && path == app);
    const sxu::Files files = {{"profiles.json", "{\"active\":\"p1\"}"}, {"profiles/p1/settings.json", std::string("a\0b", 3)}};
    assert(!S::keep(app, {{"profiles/p1/settings.json", "x"}}).empty()); // without the list of profiles it is worth nothing
    assert(!S::keep(app, {{"profiles.json", "x"}, {"../out.json", "x"}}).empty() && !sxu::is_file(root + "/homebrew/out.json"));
    assert(S::keep(app, files).empty() && S::keep(app, files).empty()); // also over an older copy
    std::stringstream back;
    back << std::ifstream(app + "/restore/profiles/p1/settings.json").rdbuf();
    assert(back.str() == files[1].second && !sxu::is_dir(app + "/restore.part"));

    if (mode == "stuck")
        assert(s.settle(title)); // what an update does: frees it, too
    if (mode == "works")
        assert(s.settle(title) && S::value(s.info(title), "mounted") == "false"); // "ready" only once it is put away
    assert(s.size(title) == 5000);
    bool removed = false;
    if (mode == "reopened") // the app started again and removed its copy
    {
        assert(sxu::remove_tree(app + "/restore", app));
        assert(!s.renew(title, app, &removed).empty() && !removed && s.size(title) == 5000);
        std::puts("ok   left alone when the app was opened again");
        return 0;
    }
    const std::string result = s.renew(title, app, &removed);
    if (mode == "busy")
        assert(!result.empty() && !removed && s.size(title) == 5000);
    else if (mode == "lost")
        assert(!result.empty() && removed);
    else
        assert(result.empty() && removed && s.size(title) == 100);
    assert(sxu::is_file(app + "/eboot.bin") && sxu::is_file(app + "/restore/profiles.json"));
    std::printf("ok   %s\n", mode.c_str());
}
