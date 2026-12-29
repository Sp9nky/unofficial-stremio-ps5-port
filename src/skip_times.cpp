#include "skip_times.h"

#include <algorithm>
#include <cstdio>

namespace {

const double kIntroShown = 10;  // seconds the button stays

// Whole words of a chapter's title, lower case.
bool has_word(const std::string& title, std::initializer_list<const char*> words) {
	std::string t = " ";
	for (const char c : lower(title)) t += (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : ' ';
	t += ' ';
	return std::any_of(words.begin(), words.end(), [&](const char* w) { return t.find(" " + std::string(w) + " ") != std::string::npos; });
}

void check_intro(SkipTimes* t, double duration) {
	const double n = t->intro_to - t->intro_from;
	if (t->intro_from < 0 || n < 5 || n > 300 || (duration > 0 && t->intro_to > duration * 0.6)) t->intro_from = t->intro_to = -1;
}

void check_credits(SkipTimes* t, double duration) {
	if (duration > 0 && (t->credits < duration * 0.6 || t->credits > duration - 5)) t->credits = -1;
}

}  // namespace

SkipTimes skip_from_chapters(const std::vector<Chapter>& chapters, double duration) {
	SkipTimes t;
	for (const Chapter& c : chapters) {
		if (t.intro_from < 0 && has_word(c.title, {"intro", "introduction", "opening", "op", "title sequence", "main title", "main titles"})) {
			t.intro_from = c.start;
			t.intro_to = c.end;
			check_intro(&t, duration);
		} else if (t.credits < 0 && !has_word(c.title, {"opening"}) && has_word(c.title, {"credits", "outro", "ending", "ed", "end titles"})) {
			t.credits = c.start;
			check_credits(&t, duration);
		}
	}
	return t;
}

SkipTimes skip_from_introdb(const json& answer) {
	SkipTimes t;
	const json &intro = jobj(answer, "intro"), &outro = jobj(answer, "outro");
	if (intro.is_object()) {
		t.intro_from = jnum(intro, "start_sec", -1);
		t.intro_to = jnum(intro, "end_sec", -1);
	}
	if (outro.is_object()) {
		t.credits = jnum(outro, "start_sec", -1);
		t.credits_end = jnum(outro, "end_sec", -1);
	}
	return t;
}

SkipTimes skip_times(const std::vector<Chapter>& chapters, const SkipTimes& introdb, double duration) {
	SkipTimes t = skip_from_chapters(chapters, duration), d = introdb;
	check_intro(&d, duration);
	check_credits(&d, duration);
	if (duration > 0 && d.credits_end > duration + 20) d.credits = -1;  // of a longer cut: they start elsewhere here
	if (t.intro_from < 0) t.intro_from = d.intro_from, t.intro_to = d.intro_to;
	if (t.credits < 0) t.credits = d.credits;
	return t;
}

std::string introdb_url(const std::string& video_id) {
	char id[16];
	int season = 0, episode = 0, used = 0;
	if (sscanf(video_id.c_str(), "tt%13[0-9]:%d:%d%n", id, &season, &episode, &used) != 3 || size_t(used) != video_id.size() || season < 0 || episode < 0)
		return "";
	return "https://api.introdb.app/segments?imdb_id=tt" + std::string(id) + "&season=" + std::to_string(season) + "&episode=" + std::to_string(episode);
}

Offer SkipOffers::at(double pos, bool has_next, bool free, bool buttons, double dt) {
	const bool intro = times.intro_from >= 0 && pos >= times.intro_from && pos < times.intro_to - 3;
	const bool credits = times.credits >= 0 && pos >= times.credits;
	if (!intro && !credits) {  // also after going back: it is offered again
		shown = 0;
		dismissed = false;
	}
	if (!free || dismissed) return Offer::None;
	if (intro && (buttons || shown < kIntroShown)) {
		if (!buttons) shown += dt;
		return Offer::Intro;
	}
	return credits && has_next ? Offer::Next : Offer::None;
}
