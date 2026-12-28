#include "util.h"

#include <cstdio>
#include <fstream>
#include <iterator>

static int failed = 0;
static void same(const std::string &in, const std::string &want)
{
    const std::string got = hide_addresses(in);
    if (got != want)
        ++failed, std::printf("FAILED: %s\n   got: %s\n  want: %s\n", in.c_str(), got.c_str(), want.c_str());
}

int main(int, char **argv)
{
    same("player: opening https://addon.example/resolve/service/SECRETKEY/abc/file.mkv", "player: opening https://addon.example/...");
    same("net: HTTPS://a.example/SECRET?k=1 -> HTTP 403; reconnecting", "net: HTTPS://a.example/... -> HTTP 403; reconnecting");
    same("https://a.example?token=SECRET and http://user:SECRET@b.example:8080/x", "https://a.example/... and http://b.example:8080/...");
    same("a \"https://a.example/SECRET\" b", "a \"https://a.example/...\" b");
    same("server http://192.168.1.20:11470", "server http://192.168.1.20:11470");
    same("https://a.example/", "https://a.example");
    same("HTTP 404 on 3 of 5, https:// alone", "HTTP 404 on 3 of 5, https:// alone");
    same("nothing here", "nothing here");
    log_open(argv[1]);
    dlog("player: opening %s", "https://addon.example/SECRETKEY/file.mkv");
    std::ifstream f(argv[1]);
    const std::string log((std::istreambuf_iterator<char>(f)), {});
    if (log != "player: opening https://addon.example/...\n")
        ++failed, std::printf("FAILED: the log file has: %s\n", log.c_str());
    // Subtitles in old encodings without a language (to_utf8).
    const auto guess = [](std::string bytes, const std::string &want) {
        std::string many, all;
        for (int i = 0; i < 12; ++i)
            many += bytes + " ", all += want + " ";
        if (to_utf8(many, "") != all)
            ++failed, std::printf("FAILED: wrong encoding: %.60s\n", to_utf8(many, "").c_str());
    };
    guess("\xB7\xD5\xE8\xB9\xD5\xE8 \xE0\xBE\xD7\xE8\xCD", "ที่นี่ เพื่อ");
    guess("\xCA\xE1\xEB\xE7\xEC\xDD\xF1\xE1", "Καλημέρα");
    guess("Sch\xF6ne Gr\xFC\xDF" "e", "Schöne Grüße");
    guess("\xBFQu\xE9 pas\xF3? \xA1V\xE1monos!", "¿Qué pasó? ¡Vámonos!");
    guess("\xABO\xF9 est-il?\xBB \xC7" "a va, d\xE9j\xE0", "«Où est-il?» Ça va, déjà");
    std::puts(failed ? "log: FAILED" : "log: all checks passed");
    return failed ? 1 : 0;
}
