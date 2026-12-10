#include "xmlmini.h"
#include <string.h>

struct NsDecl {
	std::string prefix, uri;
	int depth;
};

static bool
is_space(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static std::string
resolve(const std::vector<NsDecl> &decls, const std::string &prefix)
{
	for(size_t i = decls.size(); i-- > 0;)
		if(decls[i].prefix == prefix)
			return decls[i].uri;
	return "";
}

bool
xml_parse(const char *doc, size_t len, std::vector<XmlElem> &out)
{
	out.clear();
	std::vector<NsDecl> decls;
	std::vector<int> open;	// indices of the elements not yet closed
	std::vector<std::string> openQName;
	size_t i = 0;
	while(i < len){
		if(doc[i] != '<'){
			i++;
			continue;
		}
		if(strncmp(doc + i, "<?", 2) == 0){
			const char *e = strstr(doc + i, "?>");
			if(!e) return false;
			i = e - doc + 2;
			continue;
		}
		if(strncmp(doc + i, "<!--", 4) == 0){
			const char *e = strstr(doc + i, "-->");
			if(!e) return false;
			i = e - doc + 3;
			continue;
		}
		if(strncmp(doc + i, "<![CDATA[", 9) == 0){
			const char *e = strstr(doc + i, "]]>");
			if(!e) return false;
			i = e - doc + 3;
			continue;
		}
		if(doc[i + 1] == '!')	// a DOCTYPE: not for WebDAV bodies
			return false;
		size_t tagStart = i;
		bool closing = doc[i + 1] == '/';
		i += closing ? 2 : 1;
		size_t nameStart = i;
		while(i < len && !is_space(doc[i]) && doc[i] != '>' && doc[i] != '/')
			i++;
		std::string qname(doc + nameStart, i - nameStart);
		if(qname.empty())
			return false;
		if(closing){
			while(i < len && doc[i] != '>')
				i++;
			if(i >= len || open.empty() || openQName.back() != qname)
				return false;
			out[open.back()].innerEnd = tagStart;
			while(!decls.empty() && decls.back().depth == (int)open.size())
				decls.pop_back();
			open.pop_back();
			openQName.pop_back();
			i++;
			continue;
		}
		// Attributes: only namespace declarations matter.
		int depth = (int)open.size() + 1;
		bool selfClosing = false;
		for(;;){
			while(i < len && is_space(doc[i]))
				i++;
			if(i >= len)
				return false;
			if(doc[i] == '>'){
				i++;
				break;
			}
			if(doc[i] == '/' && i + 1 < len && doc[i + 1] == '>'){
				selfClosing = true;
				i += 2;
				break;
			}
			size_t an = i;
			while(i < len && doc[i] != '=' && !is_space(doc[i]) && doc[i] != '>')
				i++;
			std::string attr(doc + an, i - an);
			while(i < len && is_space(doc[i]))
				i++;
			if(i >= len || doc[i] != '=')
				return false;
			i++;
			while(i < len && is_space(doc[i]))
				i++;
			if(i >= len || (doc[i] != '"' && doc[i] != '\''))
				return false;
			char q = doc[i++];
			size_t vs = i;
			while(i < len && doc[i] != q)
				i++;
			if(i >= len)
				return false;
			std::string value(doc + vs, i - vs);
			i++;
			NsDecl d;
			d.depth = depth;
			d.uri = value;
			if(attr == "xmlns"){
				d.prefix = "";
				decls.push_back(d);
			}else if(attr.compare(0, 6, "xmlns:") == 0){
				d.prefix = attr.substr(6);
				if(value.empty())	// a prefix cannot be unbound (Namespaces in XML 1.0)
					return false;
				decls.push_back(d);
			}
		}
		XmlElem e;
		size_t colon = qname.find(':');
		std::string prefix = colon == std::string::npos ? "" : qname.substr(0, colon);
		e.name = colon == std::string::npos ? qname : qname.substr(colon + 1);
		e.ns = resolve(decls, prefix);
		if(!prefix.empty() && e.ns.empty())	// an undeclared prefix
			return false;
		e.parent = open.empty() ? -1 : open.back();
		e.innerStart = e.innerEnd = i;
		out.push_back(e);
		if(selfClosing){
			while(!decls.empty() && decls.back().depth == depth)
				decls.pop_back();
		}else{
			open.push_back((int)out.size() - 1);
			openQName.push_back(qname);
		}
	}
	return open.empty() && !out.empty();
}

int
xml_child(const std::vector<XmlElem> &e, int parent, const char *ns, const char *name)
{
	for(size_t i = 0; i < e.size(); i++)
		if(e[i].parent == parent && e[i].name == name && e[i].ns == ns)
			return (int)i;
	return -1;
}

std::string
xml_text(const char *doc, const XmlElem &e)
{
	std::string raw(doc + e.innerStart, e.innerEnd - e.innerStart), out;
	for(size_t i = 0; i < raw.size(); i++){
		if(raw[i] == '&'){
			static const char *ents[][2] = { { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&apos;", "'" } };
			bool done = false;
			for(int k = 0; k < 5 && !done; k++)
				if(raw.compare(i, strlen(ents[k][0]), ents[k][0]) == 0){
					out += ents[k][1];
					i += strlen(ents[k][0]) - 1;
					done = true;
				}
			if(!done)
				out += '&';
		}else
			out += raw[i];
	}
	size_t b = out.find_first_not_of(" \t\r\n"), f = out.find_last_not_of(" \t\r\n");
	return b == std::string::npos ? "" : out.substr(b, f - b + 1);
}
