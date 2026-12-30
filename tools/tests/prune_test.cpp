// Cleaning a cache folder (prune_files, src/util.cpp): the oldest files go first, folders and links stay.
#include "util.h"

#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int bad = 0;
static void check(bool ok, const char* what) {
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	bad += !ok;
}

int main() {
	char root[] = "/tmp/prune_test.XXXXXX";
	if (!mkdtemp(root)) return 2;
	const std::string dir = std::string(root) + "/cache", keep = std::string(root) + "/keep";
	mkdir(dir.c_str(), 0777);
	mkdir((dir + "/folder").c_str(), 0777);
	write_file(keep, "keep");
	for (int i = 0; i < 5; i++) {  // 1000 bytes each, "4" is the oldest
		const std::string f = dir + "/" + std::to_string(i);
		write_file(f, std::string(1000, 'x'));
		const timeval t[2] = {{1000000 - i * 100, 0}, {1000000 - i * 100, 0}};
		utimes(f.c_str(), t);
	}
	check(symlink(keep.c_str(), (dir + "/link").c_str()) == 0, "a link in it");
	check(prune_files(dir, INT64_MAX) == 5000 && file_exists(dir + "/4"), "only a look: 5000 bytes, nothing deleted");
	check(prune_files(dir, 5000) == 5000 && file_exists(dir + "/4"), "it fits: nothing deleted");
	check(prune_files(dir, 3500) == 3000 && !file_exists(dir + "/4") && !file_exists(dir + "/3") && file_exists(dir + "/2"), "too much: the oldest go");
	check(prune_files(dir, 0) == 0 && !file_exists(dir + "/0"), "cleared");
	check(file_exists(keep) && file_exists(dir + "/folder"), "what a link points to stays, and so does a folder");
	check(prune_files(dir + "/nothing", 0) == 0, "no such folder");
	printf(bad ? "prune: %d FAILED\n" : "prune: all checks passed\n", bad);
	return bad != 0;
}
