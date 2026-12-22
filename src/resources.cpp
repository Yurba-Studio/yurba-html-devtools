#include <yurba/html/devtools/devtools.h>
#include <yurba/html/json.h>
#include <yurba/html/net/cookies.h>
#include "devtools_internal.h"
#include <algorithm>
#include <set>

using namespace yurba::html;

namespace yurba::html::devtools
{
	bool is_text_mime(const std::string& mime)
	{
		std::string m = lowcase(mime);
		return m.starts_with("text/") || m.contains("javascript") || m.contains("json") || m.contains("xml") || m.contains("css") ||
		       m.contains("svg") || m.contains("ecmascript") || m.contains("x-www-form-urlencoded");
	}

	bool looks_like_text(const std::string& body)
	{
		size_t n = std::min<size_t>(body.size(), 4096);
		for(size_t i = 0; i < n; i++)
		{
			if(body[i] == 0) return false;
		}

		std::string head = body.substr(0, n);
		return !json::quote(head).contains("\xEF\xBF\xBD") || n == 4096;
	}

	namespace
	{
		bool has_scheme(const std::string& url, const char* scheme)
		{
			size_t n = strlen(scheme);
			return url.size() >= n && lowcase(url.substr(0, n)) == scheme;
		}

		bool is_web_url(const std::string& url)
		{
			return has_scheme(url, "http://") || has_scheme(url, "https://") || has_scheme(url, "data:");
		}
	} // namespace

	std::vector<std::pair<std::string, std::string>> backend::resource_list(page_info* page)
	{
		std::vector<std::pair<std::string, std::string>> ret;
		std::set<std::string> seen;

		auto add = [&](const std::string& url, const char* kind)
		{
			if(url.empty() || url.starts_with("data:") || !seen.insert(url).second) return;
			ret.emplace_back(url, kind);
		};

		add(page->m_url, "document");

		if(page->m_doc && page->m_doc->root())
		{
			auto root = page->m_doc->root();

			auto absolute = [&](const char* href)
			{
				std::string abs;
				page->make_url(href, page->m_base_path.c_str(), abs);
				return abs;
			};

			for(const auto& link : root->select_all("link"))
			{
				const char* rel = link->get_attr("rel");
				const char* href = link->get_attr("href");
				if(!rel || !href || !lowcase(rel).contains("stylesheet")) continue;

				add(absolute(href), "stylesheet");
			}

			for(const auto& script : root->select_all("script"))
			{
				if(const char* src = script->get_attr("src")) add(absolute(src), "script");
			}
		}

		if(m_net)
		{
			for(const auto& r : m_net->resources())
			{
				if(r.second == "script" || r.second == "stylesheet" || r.second == "document" || r.second == "fetch" || r.second == "xhr" ||
				   r.second == "image" || r.second == "font")
				{
					add(r.first, r.second.c_str());
				}
			}
		}

		return ret;
	}

	std::string backend::resources(page_info* page)
	{
		json::writer w;
		w.begin_object().key("resources").begin_array();
		for(const auto& r : resource_list(page))
			w.begin_object().prop("url", r.first).prop("kind", r.second).end_object();
		w.end_array().end_object();
		return w.take();
	}

	std::string backend::resource_content(page_info* page, const std::string& url, std::string& error)
	{
		std::string body;
		std::string mime;

		if(url == page->m_url || url == page->js_url())
		{
			body = page->m_source;
			mime = "text/html";
		}
		else if(!m_net || !m_net->body_of_url(url, body, mime))
		{
			// only the page's own files, and local paths only for local pages
			bool known = false;
			for(const auto& r : resource_list(page))
			{
				if(r.first == url)
				{
					known = true;
					break;
				}
			}

			bool local_page = !is_web_url(page->m_url) && !has_scheme(page->m_url, "about:") && !has_scheme(page->m_url, "blob:");
			if(!known || (!is_web_url(url) && (!local_page || has_scheme(url, "about:") || has_scheme(url, "blob:"))))
			{
				error = "The file does not belong to the page";
				return std::string();
			}

			std::string fetch_error;
			if(!m_host->fetch(url, page->m_url, body, mime, fetch_error))
			{
				error = fetch_error;
				return std::string();
			}
		}

		json::writer w;
		w.begin_object().prop("mime", mime);

		if(is_text_mime(mime) || (mime.empty() && looks_like_text(body)))
		{
			w.prop("content", body);
		}
		else
		{
			w.prop("binary", true).prop("size", (unsigned long long) body.size());
		}

		w.end_object();
		return w.take();
	}

	std::string backend::storage(page_info* page)
	{
		json::writer w;
		w.begin_object();

		std::string web;
		if(!page->m_js || !clean_object(page->m_js->devtools_call("storage", "{}"), web)) web = "{}";
		w.key("web").raw(web);

		w.key("cookies").begin_array();
		for(const auto& c : net::cookie_jar::instance().cookies_for(page->m_url))
		{
			w.begin_object().prop("name", c.name).prop("value", c.value).prop("domain", (c.host_only ? "" : ".") + c.domain);
			w.prop("rawDomain", c.domain).prop("path", c.path).prop("expires", (double) c.expires).prop("httpOnly", c.http_only);
			w.prop("secure", c.secure);

			const char* site = c.site == net::cookie_jar::same_site::none     ? "None"
			                   : c.site == net::cookie_jar::same_site::lax    ? "Lax"
			                   : c.site == net::cookie_jar::same_site::strict ? "Strict"
			                                                                  : "";

			w.prop("sameSite", site).end_object();
		}
		w.end_array().end_object();
		return w.take();
	}
} // namespace yurba::html::devtools
