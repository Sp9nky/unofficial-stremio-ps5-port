// Plays small files with the real player to their end. The sound output is simulated at its real speed (pcm_out.cpp), so
// the clock is the console's. player_end_test <what> <url> <seconds the video lasts> <seconds the longer of the two lasts>
#include "http.h"
#include "player.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

int main(int argc, char **argv)
{
    using Clock = std::chrono::steady_clock;
    const std::string what = argv[1];
    if (argc != 5)
        return 2;
    const double length = std::atof(argv[3]), whole = std::atof(argv[4]);
    http_init("");
    Player player;
    Player::Options o;
    o.url = argv[2];
    player.open(o);
    const auto t0 = Clock::now();
    const auto now = [&] { return std::chrono::duration<double>(Clock::now() - t0).count(); };
    double started = -1, last_new = 0, extra = 0, held = -1;
    int shown = 0;
    bool acted = false;
    std::string wrong;
    while (now() < length + 14.0)
    {
        if (player.present())
        {
            ++shown;
            last_new = player.position();
        }
        const Player::State st = player.state();
        if (st == Player::State::Playing && started < 0 && shown > 0)
            started = now();
        if (st == Player::State::Ended || st == Player::State::Failed)
            break;
        // In the part that has no sound any more.
        if (!acted && what != "play" && player.position() > length - 1.0)
        {
            acted = true;
            if (what == "pause")
            {
                player.set_paused(true);
                held = player.position();
                std::this_thread::sleep_for(std::chrono::milliseconds(1200));
                if (player.position() > held + 0.1)
                    wrong = "the clock went on while paused";
                player.set_paused(false);
                extra = 1.2;
            }
            else
            {
                player.seek(0.5);
                extra = length - 1.5;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    const double took = now() - started;
    if (player.state() != Player::State::Ended)
        wrong = "it never ended: stuck at " + std::to_string(player.position()) + " s " + player.error();
    else if (what != "seek" && (took < whole + extra - 0.6 || took > whole + extra + 1.5)) // a seek also opens the file again
        wrong = "it took " + std::to_string(took) + " s";
    else if (last_new < length - 0.25)
        wrong = "the last picture shown was at " + std::to_string(last_new) + " s";
    std::printf("%s %-5s %5.2f s for %.1f + %.1f, %d pictures, the last at %.2f  %s\n", wrong.empty() ? "ok    " : "FAILED", what.c_str(), took, whole, extra,
                shown, last_new, wrong.c_str());
    std::fflush(stdout);
    player.close();
    std::_Exit(wrong.empty() ? 0 : 1);
}
