#pragma once
#include <yurba/html/devtools/devtools.h>

namespace yurba::html::devtools
{
	// tag#id.class
	std::string short_name(const element::ptr& el);

	// the page can tamper with the agent's output: forward only a re-serialized object
	bool clean_object(const json::value& v, std::string& out);
	bool clean_object(const std::string& text, std::string& out);

	bool is_text_mime(const std::string& mime);
	bool looks_like_text(const std::string& body);
} // namespace yurba::html::devtools
