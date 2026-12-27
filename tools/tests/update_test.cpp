// The in-app update: which release is chosen (src/update_pick.h) and what the helper
// does to the files (updater/install.h). Works on real files in a temporary folder.
#include "../../updater/install.h"
#include "update_pick.h"

#include <minizip/zip.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <utility>

static int failures = 0;

static void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += ok ? 0 : 1;
}

static bool says(const std::string &message, const char *part) { return message.find(part) != std::string::npos; }
static void put(const std::string &path, const std::string &text) { std::ofstream(path, std::ios::binary) << text; }
static std::string get(const std::string &path)
{
    std::ostringstream s;
    s << std::ifstream(path, std::ios::binary).rdbuf();
    return s.str();
}

static void make_zip(const std::string &path, const std::vector<std::pair<std::string, std::string>> &files)
{
    zipFile z = zipOpen64(path.c_str(), APPEND_STATUS_CREATE);
    for (const auto &f : files)
    {
        zip_fileinfo info{};
        zipOpenNewFileInZip64(z, f.first.c_str(), &info, nullptr, 0, nullptr, 0, nullptr, Z_DEFLATED, Z_DEFAULT_COMPRESSION, 0);
        zipWriteInFileInZip(z, f.second.data(), static_cast<unsigned>(f.second.size()));
        zipCloseFileInZip(z);
    }
    zipClose(z, nullptr);
}

static std::vector<std::pair<std::string, std::string>> app_files(const std::string &program)
{
    return {{"PPSA77711/", ""},
            {"PPSA77711/eboot.bin", program},
            {"PPSA77711/sce_sys/param.json", "{\n  \"titleId\": \"PPSA77711\"\n}"},
            {"PPSA77711/fonts/a.ttf", std::string(200000, 'f')}};
}

static nlohmann::json release(const char *tag, std::vector<std::string> assets, bool prerelease = false, bool draft = false)
{
    nlohmann::json list = nlohmann::json::array();
    for (const std::string &name : assets)
        list.push_back({{"name", name}, {"browser_download_url", std::string("https://x/") + tag + "/" + name}, {"size", 10u},
                        {"digest", "sha256:" + std::string(64, 'A')}});
    return {{"tag_name", tag}, {"prerelease", prerelease}, {"draft", draft}, {"body", "notes"}, {"assets", list}};
}

int main()
{
    char root[] = "/tmp/update_test.XXXXXX";
    if (!mkdtemp(root))
        return 2;
    const std::string home = std::string(root) + "/homebrew", work = std::string(root) + "/work", title = "PPSA77711";
    const std::string image = home + "/" + title + ".ffpfsc", folder = home + "/" + title, zip = work + "/download.zip";
    mkdir(home.c_str(), 0777);
    mkdir(work.c_str(), 0777);

    std::puts("-- which release");
    using sx::pick_release;
    const std::string asset = "PPSA77711.zip";
    nlohmann::json list = {release("v1.5", {"PPSA77711.ffpfsc"}), release("v1.3", {"PPSA77711.ffpfsc", asset}),
                           release("v1.4", {asset, "other.pkg"}), release("v1.9", {asset}, true), release("v2.0", {asset}, false, true),
                           release("v1.2", {"PPSA77711.ffpfsc"})};
    const sx::ReleasePick p = pick_release(list, asset);
    check(p.found && p.version == "1.4", "highest version that has the zip: not a pre-release, draft or image-only one");
    check(p.url == "https://x/v1.4/PPSA77711.zip" && p.sha256 == std::string(64, 'a') && p.size == 10, "its link, checksum and size");
    check(!pick_release({release("v1.2", {"PPSA77711.ffpfsc"})}, asset).found, "no zip anywhere: nothing to offer");
    check(!pick_release(nlohmann::json{{"message", "rate limited"}}, asset).found, "an error answer: nothing to offer");
    check(sx::version_newer("1.3", "1.3-beta") && !sx::version_newer("1.3-beta", "1.3"), "a beta is offered the finished version");
    check(!sx::version_newer("1.2", "1.3-beta") && sx::version_newer("1.4", "1.3"), "older releases are not offered, newer are");
    check(sx::version_newer("1.3.1", "1.3") && !sx::version_newer("1.3", "1.3.1") && sx::version_newer("1.4", "1.3.1"), "1.3.1 sits between 1.3 and 1.4");

    std::puts("-- what can be updated");
    check(says(sxu::update_blocker(home, title), "way you installed it"), "nothing there: a .pkg or unknown install");
    put(image, "old image");
    check(sxu::update_blocker(home, title).empty(), "a .ffpfsc image");

    std::puts("-- image install becomes a folder");
    make_zip(zip, app_files("program 1.4"));
    check(sxu::unpack(zip, work, title).empty(), "unpacks");
    check(sxu::check_unpacked(work + "/new/" + title, title).empty(), "is this app");
    check(sxu::swap_in(home, work, title).empty(), "swaps");
    check(get(folder + "/eboot.bin") == "program 1.4" && get(folder + "/fonts/a.ttf").size() == 200000, "new files are in place");
    check(!sxu::is_file(image) && get(work + "/previous.ffpfsc") == "old image", "the old image is kept aside");
    struct stat st;
    check(stat((folder + "/eboot.bin").c_str(), &st) == 0 && (st.st_mode & 0111) == 0111, "eboot.bin can be started");
    check(sxu::update_blocker(home, title).empty(), "a folder install can be updated");

    std::puts("-- folder install updates");
    make_zip(zip, app_files("program 1.5"));
    check(sxu::unpack(zip, work, title).empty() && sxu::swap_in(home, work, title).empty(), "unpacks and swaps");
    check(get(folder + "/eboot.bin") == "program 1.5" && get(work + "/previous/eboot.bin") == "program 1.4", "old folder kept aside");
    check(!sxu::is_file(work + "/previous.ffpfsc"), "only one old version is kept");

    std::puts("-- failures change nothing");
    check(!sxu::swap_in(home, work, title).empty() && get(folder + "/eboot.bin") == "program 1.5", "nothing unpacked: refused");
    put(image, "x");
    check(says(sxu::update_blocker(home, title), "Two copies"), "image and folder together are refused");
    unlink(image.c_str());
    make_zip(zip, {{"PPSA77711/eboot.bin", "x"}, {"PPSA77711/../../escaped", "bad"}});
    check(says(sxu::unpack(zip, work, title), "unexpected place") && !sxu::is_file(std::string(root) + "/escaped"), "'..' in a zip is refused");
    make_zip(zip, {{"/tmp/absolute", "bad"}});
    check(says(sxu::unpack(zip, work, title), "unexpected place"), "an absolute path is refused");
    make_zip(zip, {{"PPSA00000/eboot.bin", "x"}});
    check(says(sxu::unpack(zip, work, title), "unexpected place"), "another folder name is refused");
    put(zip, "not a zip at all");
    check(!sxu::unpack(zip, work, title).empty(), "a broken file is refused");
    auto other = app_files("x");
    other[2].second = "{\"titleId\": \"PPSA11111\"}";
    make_zip(zip, other);
    check(sxu::unpack(zip, work, title).empty() && says(sxu::check_unpacked(work + "/new/" + title, title), "different app"),
          "another app's param.json is refused");

    std::puts("-- deleting stays inside the helper's folder");
    put(std::string(root) + "/keep", "keep");
    mkdir((work + "/d").c_str(), 0777);
    check(symlink(home.c_str(), (work + "/d/link").c_str()) == 0 && sxu::remove_tree(work + "/d", work), "removes a folder holding a link");
    check(get(folder + "/eboot.bin") == "program 1.5", "without following the link");
    check(!sxu::remove_tree(std::string(root) + "/keep", work) && !sxu::remove_tree(work + "/../keep", work) &&
              !sxu::remove_tree(work, work) && get(std::string(root) + "/keep") == "keep",
          "refuses anything outside it, or the folder itself");

    const std::string tmp = root;
    sxu::remove_tree(tmp, "/tmp");
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
