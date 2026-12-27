#include "nzb.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

#include "../util.h"

namespace usenet {
namespace {

const size_t kMaxSegments = 200000;  // of one file (over 100 GB); a larger number is a broken NZB

void append_utf8(std::string& out, unsigned long c) {
	if (c == 0 || c > 0x10FFFF) return;
	if (c < 0x80) out += char(c);
	else if (c < 0x800) {
		out += char(0xC0 | (c >> 6));
		out += char(0x80 | (c & 63));
	} else if (c < 0x10000) {
		out += char(0xE0 | (c >> 12));
		out += char(0x80 | ((c >> 6) & 63));
		out += char(0x80 | (c & 63));
	} else {
		out += char(0xF0 | (c >> 18));
		out += char(0x80 | ((c >> 12) & 63));
		out += char(0x80 | ((c >> 6) & 63));
		out += char(0x80 | (c & 63));
	}
}

std::string unescape(const std::string& s) {
	if (s.find('&') == std::string::npos) return s;
	std::string out;
	for (size_t i = 0; i < s.size(); i++) {
		size_t end;
		if (s[i] != '&' || (end = s.find(';', i)) == std::string::npos || end - i > 10) {
			out += s[i];
			continue;
		}
		const std::string e = s.substr(i + 1, end - i - 1);
		if (e == "amp") out += '&';
		else if (e == "lt") out += '<';
		else if (e == "gt") out += '>';
		else if (e == "quot") out += '"';
		else if (e == "apos") out += '\'';
		else if (e.size() > 1 && e[0] == '#')
			append_utf8(out, e[1] == 'x' || e[1] == 'X' ? strtoul(e.c_str() + 2, nullptr, 16) : strtoul(e.c_str() + 1, nullptr, 10));
		else {
			out += s[i];
			continue;
		}
		i = end;
	}
	return out;
}

// One attribute of a tag's text ("file poster=\"..\" subject='..'").
std::string attribute(const std::string& tag, const char* name) {
	const size_t len = strlen(name);
	size_t i = 0;
	while (i < tag.size() && !isspace((unsigned char)tag[i])) i++;  // the tag's own name
	while (i < tag.size()) {
		while (i < tag.size() && isspace((unsigned char)tag[i])) i++;
		const size_t key = i;
		while (i < tag.size() && tag[i] != '=' && !isspace((unsigned char)tag[i])) i++;
		const size_t key_len = i - key;
		while (i < tag.size() && isspace((unsigned char)tag[i])) i++;
		if (i >= tag.size() || tag[i] != '=') continue;
		i++;
		while (i < tag.size() && isspace((unsigned char)tag[i])) i++;
		if (i >= tag.size() || (tag[i] != '"' && tag[i] != '\'')) return "";
		const char q = tag[i++];
		const size_t end = tag.find(q, i);
		if (end == std::string::npos) return "";
		if (key_len == len && tag.compare(key, len, name) == 0) return unescape(tag.substr(i, end - i));
		i = end + 1;
	}
	return "";
}

// The end of the tag that starts at '<' (a '>' inside quotes does not end it).
size_t tag_end(const std::string& x, size_t i) {
	char q = 0;
	for (; i < x.size(); i++) {
		if (q) {
			if (x[i] == q) q = 0;
		} else if (x[i] == '"' || x[i] == '\'') q = x[i];
		else if (x[i] == '>') return i;
	}
	return std::string::npos;
}

}  // namespace

std::string name_from_subject(const std::string& s) {
	// The usual form: [12/57] - "the.file.name.part12.rar" yEnc (1/139)
	const size_t a = s.find('"');
	if (a != std::string::npos) {
		const size_t b = s.rfind('"');
		if (b > a + 1) return trim(s.substr(a + 1, b - a - 1));
	}
	// Without quotes: the last word with an extension before "yEnc".
	size_t end = s.find("yEnc");
	if (end == std::string::npos) end = s.size();
	std::string best;
	size_t i = 0;
	while (i < end) {
		while (i < end && isspace((unsigned char)s[i])) i++;
		size_t j = i;
		while (j < end && !isspace((unsigned char)s[j])) j++;
		const std::string w = s.substr(i, j - i);
		const size_t dot = w.rfind('.');
		if (dot != std::string::npos && dot > 0 && w.size() - dot >= 3 && w.size() - dot <= 6) best = w;
		i = j;
	}
	return best;
}

// "The.Release.Name{{password}}", as indexers write it.
static std::string braced(const std::string& s) {
	const size_t a = s.find("{{"), b = s.rfind("}}");
	return a != std::string::npos && b != std::string::npos && b > a + 2 ? s.substr(a + 2, b - a - 2) : "";
}

static void add_password(const std::string& p, Nzb* out) {
	if (!p.empty() && p.size() < 512 && out->passwords.size() < 8 && std::find(out->passwords.begin(), out->passwords.end(), p) == out->passwords.end())
		out->passwords.push_back(p);
}

bool parse_nzb(const std::string& x, Nzb* out) {
	*out = Nzb();
	NzbFile file;
	std::vector<std::pair<size_t, NzbSegment>> segs;
	bool in_file = false;
	size_t i = 0;
	while ((i = x.find('<', i)) != std::string::npos) {
		if (x.compare(i, 4, "<!--") == 0) {
			i = x.find("-->", i);
			if (i == std::string::npos) break;
			continue;
		}
		const size_t end = tag_end(x, i);
		if (end == std::string::npos) break;
		size_t n = i + 1;
		while (n < end && !isspace((unsigned char)x[n]) && x[n] != '/') n++;
		if (x[i + 1] == '/') {
			if (x.compare(i, 6, "</file") == 0 && in_file) {
				in_file = false;
				size_t last = 0;
				for (auto& s : segs) last = std::max(last, s.first);
				if (last > 0 && last <= kMaxSegments) {
					file.segments.resize(last);
					for (auto& s : segs) {
						NzbSegment& slot = file.segments[s.first - 1];
						if (!slot.id.empty()) continue;  // listed twice
						file.bytes += s.second.bytes;
						slot = std::move(s.second);
					}
					out->files.push_back(std::move(file));
				}
			}
			i = end + 1;
			continue;
		}
		const std::string name = x.substr(i + 1, n - i - 1);
		if (name == "file") {
			file = NzbFile();
			segs.clear();
			in_file = true;
			file.subject = attribute(x.substr(i + 1, end - i - 1), "subject");
			file.name = name_from_subject(file.subject);
		} else if (name == "segment" && in_file) {
			const std::string tag = x.substr(i + 1, end - i - 1);
			const size_t close = x.find('<', end);
			if (close == std::string::npos) break;
			NzbSegment s;
			s.id = trim(unescape(x.substr(end + 1, close - end - 1)));
			if (s.id.size() > 2 && s.id.front() == '<' && s.id.back() == '>') s.id = s.id.substr(1, s.id.size() - 2);
			s.bytes = std::max(0ll, atoll(attribute(tag, "bytes").c_str()));
			const long number = atol(attribute(tag, "number").c_str());
			// The id goes into a command line: nothing in it may end that line.
			const bool clean = !s.id.empty() && s.id.size() < 500 &&
			                   std::all_of(s.id.begin(), s.id.end(), [](unsigned char c) { return c > 32 && c != 127; });
			if (clean && number > 0 && size_t(number) <= kMaxSegments) segs.emplace_back(size_t(number), std::move(s));
			i = close;
			continue;
		} else if (name == "meta") {
			const std::string type = lower(attribute(x.substr(i + 1, end - i - 1), "type"));
			std::string text;
			if (x.compare(end + 1, 9, "<![CDATA[") == 0) {
				const size_t close = x.find("]]>", end);
				if (close != std::string::npos) text = x.substr(end + 10, close - end - 10);
			} else {
				const size_t close = x.find('<', end);
				if (close != std::string::npos) text = unescape(x.substr(end + 1, close - end - 1));
			}
			if (type == "password") add_password(trim(text), out);
			else if (type == "name" || type == "title") add_password(braced(text), out);
		}
		i = end + 1;
	}
	return !out->files.empty();
}

}  // namespace usenet
