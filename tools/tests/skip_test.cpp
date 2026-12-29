#include <cmath>
#include <cstdio>

#include "skip_times.h"

static int bad = 0;
#define CHECK(x) \
	do { \
		if (!(x)) printf("FAIL line %d: %s\n", __LINE__, #x), bad++; \
	} while (0)

int main() {
	// IntroDB, as it answered for Severance S1 E2
	const json a = json::parse(R"({"intro":{"start_sec":329,"end_sec":408},"recap":null,"outro":{"start_sec":3133.88,"end_sec":3202.2}})");
	const SkipTimes db = skip_from_introdb(a);
	SkipTimes t = skip_times({}, db, 3210);
	CHECK(t.intro_from == 329 && t.intro_to == 408 && std::fabs(t.credits - 3133.88) < 0.01);
	CHECK(skip_times({}, db, 2900).credits < 0);  // a shorter cut
	CHECK(skip_times({}, db, 3150).credits < 0);  // their credits end well after this file does
	CHECK(skip_times({}, db, 0).intro_to == 408);  // the length is not known yet
	for (const char* s : {R"({"intro":null,"outro":null})", R"({})", R"([])", R"({"intro":{"start_sec":"x"},"outro":7})", R"({"intro":{"start_sec":90,"end_sec":20}})"}) {
		t = skip_times({}, skip_from_introdb(json::parse(s)), 3000);
		CHECK(t.intro_from < 0 && t.credits < 0);
	}
	CHECK(introdb_url("tt0903747:1:3") == "https://api.introdb.app/segments?imdb_id=tt0903747&season=1&episode=3");
	for (const char* s : {"kitsu:1:2", "tt0903747", "tt0903747:1", "tt0903747:1:3&x=y", "tt12:a:b", ""}) CHECK(introdb_url(s).empty());

	// Chapters, as files name them
	t = skip_from_chapters({{0, 90, "Prologue"}, {90, 180, "Opening"}, {180, 1290, "Part A"}, {1290, 1380, "Ending"}, {1380, 1420, "Preview"}}, 1420);
	CHECK(t.intro_from == 90 && t.intro_to == 180 && t.credits == 1290);
	t = skip_from_chapters({{0, 60, "Opening Credits"}, {60, 2500, "Scene 2"}, {2500, 2600, "End Credits"}}, 2600);
	CHECK(t.intro_from == 0 && t.credits == 2500);
	t = skip_from_chapters({{0, 700, "Chapter 1"}, {700, 1400, "Introducing Ed's Credits Card"}, {1400, 2000, "The Edge"}}, 2000);
	CHECK(t.intro_from < 0 && t.credits < 0);
	t = skip_from_chapters({{0, 1200, "Intro"}}, 2000);  // far too long for one
	CHECK(t.intro_from < 0);
	t = skip_times({{10, 70, "Intro"}}, db, 3210);  // each from where it is known
	CHECK(t.intro_from == 10 && t.credits > 3133);

	// When it is offered
	SkipOffers o;
	o.times = skip_times({}, db, 3210);
	CHECK(o.at(100, true, true, false, 1) == Offer::None);
	CHECK(o.at(330, true, false, false, 1) == Offer::None && o.shown == 0);  // a menu is in its place: the time does not run
	int n = 0;
	for (double p = 330; p < 400; p++) n += o.at(p, true, true, false, 1) == Offer::Intro;
	CHECK(n == 10);
	CHECK(o.at(400, true, true, false, 1) == Offer::None && o.at(400, true, true, true, 1) == Offer::Intro);  // with the buttons it is back
	CHECK(o.at(100, true, true, false, 1) == Offer::None && o.at(331, true, true, false, 1) == Offer::Intro);  // gone back: again
	CHECK(o.at(406, true, true, false, 1) == Offer::None);  // nothing left to skip
	CHECK(o.at(3140, true, true, false, 1) == Offer::Next && o.at(3140, false, true, false, 1) == Offer::None);
	o.dismissed = true;
	CHECK(o.at(3150, true, true, false, 1) == Offer::None);
	CHECK(o.at(2000, true, true, false, 1) == Offer::None && o.at(3150, true, true, false, 1) == Offer::Next);
	CHECK(SkipOffers().at(50, true, true, false, 1) == Offer::None);
	printf(bad ? "skip: %d FAILED\n" : "skip: all checks passed\n", bad);
	return bad != 0;
}
