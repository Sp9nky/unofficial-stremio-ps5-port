// What is in a folder. Inside a PS5 title opendir and lstat are always refused (a payload may use them), so there the kernel's
// own listing and stat take their place.
#pragma once

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <string>
#include <utility>
#include <vector>

#ifdef PLATFORM_PS5_NATIVE
extern "C" int sceKernelGetdents(int fd, char* data, int size);
#endif

// lstat where it is allowed, else stat.
inline int look(const std::string& path, struct stat* st) {
#ifdef PLATFORM_PS5_NATIVE
	return stat(path.c_str(), st);
#else
	return lstat(path.c_str(), st);
#endif
}

// Each name, and whether it is a folder itself (a link to one is not).
inline std::vector<std::pair<std::string, bool>> names_in(const std::string& path) {
	std::vector<std::pair<std::string, bool>> out;
	const auto add = [&](const dirent* e) {
		if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0) return;
		struct stat st;
		out.emplace_back(e->d_name, e->d_type == DT_DIR || (e->d_type == DT_UNKNOWN && look(path + "/" + e->d_name, &st) == 0 && S_ISDIR(st.st_mode)));
	};
#ifdef PLATFORM_PS5_NATIVE
	const int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY);
	std::vector<char> part(1 << 16);  // less than a block of the disk is refused
	for (int n; fd >= 0 && (n = sceKernelGetdents(fd, part.data(), int(part.size()))) > 0;)
		for (int at = 0; at < n;) {
			const dirent* e = reinterpret_cast<const dirent*>(part.data() + at);
			if (e->d_reclen == 0) break;
			add(e);
			at += e->d_reclen;
		}
	if (fd >= 0) close(fd);
#else
	if (DIR* d = opendir(path.c_str())) {
		while (const dirent* e = readdir(d)) add(e);
		closedir(d);
	}
#endif
	return out;
}
