#pragma once
#include <string>
#include <vector>

// Just enough XML for WebDAV request bodies (PROPFIND, PROPPATCH, LOCK): elements with resolved
// namespaces, their parents and the raw text between their tags. No DTDs, no entities beyond the five.

struct XmlElem {
	std::string ns, name;	// namespace URI and local name
	int parent;	// index, -1 for the root
	size_t innerStart, innerEnd;	// the raw content between the start and the end tag
};

// False on malformed input.
bool xml_parse(const char *doc, size_t len, std::vector<XmlElem> &out);
// The first child of `parent` (or of nothing: the root) named ns:name, or -1.
int xml_child(const std::vector<XmlElem> &e, int parent, const char *ns, const char *name);
std::string xml_text(const char *doc, const XmlElem &e);	// inner content, entities decoded, trimmed
