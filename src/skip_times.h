// Where an episode's intro and end credits are: from the file's own chapters, else from IntroDB (introdb.app, no key).
// And when to offer skipping them. Plain logic, tested by tools/tests/run_skip_test.sh.
#pragma once

#include <string>
#include <vector>

#include "util.h"

struct Chapter {
	double start = 0, end = 0;  // seconds
	std::string title;
};

struct SkipTimes {
	double intro_from = -1, intro_to = -1;  // negative: not known
	double credits = -1;
	double credits_end = -1;  // IntroDB's: tells whether its times are for this cut
};

SkipTimes skip_from_chapters(const std::vector<Chapter>& chapters, double duration);
SkipTimes skip_from_introdb(const json& answer);
// The chapters' first: they are of this very file. What can't be right for a video this long is left out.
SkipTimes skip_times(const std::vector<Chapter>& chapters, const SkipTimes& introdb, double duration);
// IntroDB's address for a video id like "tt0903747:1:3"; empty for others.
std::string introdb_url(const std::string& video_id);

enum class Offer { None, Intro, Next };

struct SkipOffers {
	SkipTimes times;
	double shown = 0;  // seconds the intro button has been up
	bool dismissed = false;

	// What to offer at this moment. `free`: nothing is in its place (a menu, buffering). `buttons`: the player's are up,
	// and the intro's stays with them.
	Offer at(double pos, bool has_next, bool free, bool buttons, double dt);
};
