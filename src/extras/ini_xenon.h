#ifndef MINI_INI_XENON_H
#define MINI_INI_XENON_H

// mINI's stand-in for the Xbox 360. ini.h is C++11 throughout - alias templates, range-based
// for, initializer lists - and VS2010 has none of them, so the 360 was built with
// LOAD_INI_SETTINGS off, which also took CUSTOM_FRONTEND_OPTIONS and half the menu with it.
//
// Only re3.cpp talks to this: read, write, get/has/size/remove and cfg[section][key]. The names
// and the value semantics are mINI's, so that file needs no change. Two deliberate differences:
// keys are always case sensitive (re3.cpp defines MINI_CASE_SENSITIVE anyway), and write()
// rewrites the file instead of patching it in place, so comments and blank lines are not kept.
// Nothing writes comments into reVC.ini on the console - the game creates the file itself.

#include <string>
#include <vector>
#include <stdio.h>

namespace mINI
{

template<typename T>
class INIMap
{
public:
	typedef std::pair<std::string, T> Entry;
	typedef std::vector<Entry> Data;
	typedef typename Data::const_iterator const_iterator;

	bool has(const std::string &key) const { return find(key) >= 0; }

	T get(const std::string &key) const
	{
		int i = find(key);
		return i < 0 ? T() : m_data[i].second;
	}

	// Inserts an empty value when the key is new, as mINI's operator[] does.
	T &operator[](const std::string &key)
	{
		int i = find(key);
		if(i < 0){
			m_data.push_back(Entry(key, T()));
			i = (int)m_data.size() - 1;
		}
		return m_data[i].second;
	}

	void set(const std::string &key, const T &value) { (*this)[key] = value; }

	void remove(const std::string &key)
	{
		int i = find(key);
		if(i >= 0)
			m_data.erase(m_data.begin() + i);
	}

	size_t size(void) const { return m_data.size(); }
	const_iterator begin(void) const { return m_data.begin(); }
	const_iterator end(void) const { return m_data.end(); }

private:
	int find(const std::string &key) const
	{
		for(size_t i = 0; i < m_data.size(); i++)
			if(m_data[i].first == key)
				return (int)i;
		return -1;
	}

	Data m_data;	// a vector, not a map: the file keeps the order the keys were written in
};

typedef INIMap<INIMap<std::string> > INIStructure;

class INIFile
{
public:
	INIFile(const std::string &filename) : m_path(filename) {}

	bool read(INIStructure &out) const
	{
		FILE *f = fopen(m_path.c_str(), "r");
		if(f == NULL)
			return false;

		INIMap<std::string> *section = NULL;
		char line[512];
		while(fgets(line, sizeof(line), f) != NULL){
			std::string text = trim(line);
			if(text.empty() || text[0] == ';' || text[0] == '#')
				continue;
			if(text[0] == '['){
				std::string::size_type end = text.find(']');
				if(end == std::string::npos)
					continue;
				section = &out[trim(text.substr(1, end - 1))];
				continue;
			}
			std::string::size_type eq = text.find('=');
			if(eq == std::string::npos || section == NULL)
				continue;
			(*section)[trim(text.substr(0, eq))] = trim(text.substr(eq + 1));
		}
		fclose(f);
		return true;
	}

	bool write(const INIStructure &in) const
	{
		FILE *f = fopen(m_path.c_str(), "w");
		if(f == NULL)
			return false;

		for(INIStructure::const_iterator s = in.begin(); s != in.end(); ++s){
			fprintf(f, "[%s]\n", s->first.c_str());
			for(INIMap<std::string>::const_iterator k = s->second.begin(); k != s->second.end(); ++k)
				fprintf(f, "%s=%s\n", k->first.c_str(), k->second.c_str());
			fprintf(f, "\n");
		}
		fclose(f);
		return true;
	}

	bool generate(const INIStructure &in) const { return write(in); }

private:
	static std::string trim(const std::string &s)
	{
		std::string::size_type first = s.find_first_not_of(" \t\r\n");
		if(first == std::string::npos)
			return std::string();
		std::string::size_type last = s.find_last_not_of(" \t\r\n");
		return s.substr(first, last - first + 1);
	}

	std::string m_path;
};

}

#endif
