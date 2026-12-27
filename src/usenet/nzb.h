// The NZB file: an XML list of the files in a Usenet release and, for each, the articles that carry its pieces.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace usenet {

struct NzbSegment {
	std::string id;     // message id, without the <>; empty when the NZB lists no article for this piece
	int64_t bytes = 0;  // size of the article (encoded, a little more than the piece itself)
};

struct NzbFile {
	std::string subject;
	std::string name;  // the file name in the subject, or empty (obfuscated posts have none)
	std::vector<NzbSegment> segments;  // in order; segments[i] is part i + 1
	int64_t bytes = 0;                 // sum of the articles
};

struct Nzb {
	std::vector<NzbFile> files;
	std::vector<std::string> passwords;  // of the archives inside: <meta type="password">, or {{...}} in the name
};

// False when the text is not an NZB with at least one usable file.
bool parse_nzb(const std::string& xml, Nzb* out);
std::string name_from_subject(const std::string& subject);

}  // namespace usenet
