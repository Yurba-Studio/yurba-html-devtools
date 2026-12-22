#include <yurba/html/devtools/devtools.h>
#include <yurba/html/json.h>
#include <yurba/html/codec.h>
#include <yurba/html/net/cookies.h>
#include "devtools_internal.h"
#include <cmath>
#include <functional>

using namespace yurba::html;

namespace yurba::html::devtools
{
	double now_ms()
	{
		FILETIME ft;
		GetSystemTimePreciseAsFileTime(&ft);

		ULARGE_INTEGER t;
		t.LowPart = ft.dwLowDateTime;
		t.HighPart = ft.dwHighDateTime;
		return (double) (t.QuadPart - 116444736000000000ULL) / 10000.0;
	}

	static std::atomic<uint64_t> s_console_seq{1};

	uint64_t next_console_seq()
	{
		return s_console_seq++;
	}

	namespace
	{
		const char* level_name(int level)
		{
			static const char* names[] = {"log", "info", "warning", "error", "debug"};
			return level >= 0 && level < 5 ? names[level] : "log";
		}

		// out-of-range numbers become null
		void write_clean(std::string& out, const json::value& v)
		{
			switch(v.kind)
			{
			case json::value::number:
				if(!std::isfinite(v.n))
				{
					out += "null";
					return;
				}
				break;
			case json::value::array:
				out += '[';
				for(size_t i = 0; i < v.items.size(); i++)
				{
					if(i) out += ',';
					write_clean(out, v.items[i]);
				}
				out += ']';
				return;
			case json::value::object:
				out += '{';
				for(size_t i = 0; i < v.members.size(); i++)
				{
					if(i) out += ',';
					json::quote(out, v.members[i].first);
					out += ':';
					write_clean(out, v.members[i].second);
				}
				out += '}';
				return;
			default:
				break;
			}

			json::stringify(out, v);
		}

		// as scripts count them: one per text run
		size_t count_nodes(const element::ptr& root)
		{
			size_t nodes = 0;
			std::function<void(const element::ptr&)> count = [&](const element::ptr& el)
			{
				nodes++;
				bool in_text = false;
				for(const auto& child : el->children())
				{
					string_id tag = child->tag();

					if(tag == __tag_before_ || tag == __tag_after_ || tag == __tag_field_text_ || tag == __tag_placeholder_)
					{
						in_text = false;
						continue;
					}

					if(child->is_text())
					{
						if(!in_text || child->script_data()) nodes++;
						in_text = true;
						continue;
					}

					in_text = false;
					count(child);
				}
			};

			count(root);
			return nodes;
		}
	} // namespace

	bool clean_object(const json::value& v, std::string& out)
	{
		if(v.kind != json::value::object) return false;

		out.clear();
		write_clean(out, v);
		return true;
	}

	bool clean_object(const std::string& text, std::string& out)
	{
		return clean_object(json::parse(text), out);
	}

	session::session(ends e) : m_ends(std::move(e))
	{
		if(m_ends.keep) m_ends.keep();
	}

	session::~session()
	{
		if(m_ends.drop) m_ends.drop();
	}

	void session::start()
	{
		auto self = shared_from_this();
		std::weak_ptr<session> weak = self;

		m_ends.post_frontend([self, weak] { self->m_ends.set_frontend(weak); });
		m_ends.post_target(
			[self]
			{
				if(!self->closed()) self->m_ends.attach(self);
			});
	}

	void session::close()
	{
		if(m_closed.exchange(true)) return;

		auto self = shared_from_this();
		// the target may already belong to a newer session
		m_ends.post_target([self] { self->m_ends.detach(self.get()); });
		m_ends.post_frontend([self] { self->m_ends.set_frontend(std::weak_ptr<session>()); });
	}

	void session::to_target(const std::string& json)
	{
		if(closed()) return;

		if(m_ends.send_target)
		{
			m_ends.send_target(json);
			return;
		}

		auto self = shared_from_this();
		m_ends.post_target(
			[self, json]
			{
				if(self->closed()) return;
				if(auto dt = self->m_ends.backend_of())
				{
					if(dt->owned_by(self.get())) dt->handle(json);
				}
			});
	}

	void session::to_frontend(const std::string& json)
	{
		if(closed()) return;

		auto self = shared_from_this();
		m_ends.post_frontend(
			[self, json]
			{
				if(!self->closed()) self->m_ends.deliver(json);
			});
	}

	backend::backend(host* h, std::weak_ptr<session> s) : m_host(h), m_session(std::move(s))
	{
	}

	page_info* backend::get_page()
	{
		m_page = page_info();
		return m_host->page(m_page) ? &m_page : nullptr;
	}

	void backend::start()
	{
		m_net = std::make_shared<net_log>(weak_from_this());
		m_console_seq = next_console_seq();
	}

	bool backend::owned_by(const session* s) const
	{
		auto mine = m_session.lock();
		return mine.get() == s;
	}

	void backend::detach()
	{
		if(page_info* page = get_page())
		{
			if(page->m_js) page->m_js->devtools_call("detach", "{}");
		}

		m_inspect = false;
		if(m_highlight)
		{
			m_highlight = 0;
			redraw();
		}

		m_host->rendering_tools(false, false);

		std::lock_guard<std::mutex> guard(m_emit_lock);
		m_ready = false;
		m_pending.clear();
		m_session.reset();
	}

	void backend::emit(const std::string& json)
	{
		std::lock_guard<std::mutex> guard(m_emit_lock);

		if(!m_ready)
		{
			if(m_pending.size() < 10000) m_pending.push_back(json);
			return;
		}

		if(auto s = m_session.lock()) s->to_frontend(json);
	}

	void backend::event(const char* method, const std::string& params_json)
	{
		std::string json = "{\"method\":";
		json::quote(json, method);
		json += ",\"params\":";
		json += params_json.empty() ? "{}" : params_json;
		json += '}';
		emit(json);
	}

	void backend::reply(int id, const std::string& result, const std::string& error)
	{
		std::string json = "{\"id\":" + std::to_string(id);

		if(!error.empty())
		{
			json += ",\"error\":";
			json::quote(json, error);
		}
		else
		{
			json += ",\"result\":";
			json += result.empty() ? "{}" : result;
		}

		json += '}';
		if(auto s = m_session.lock()) s->to_frontend(json);
	}

	static std::string console_json(int level, const std::string& text, double time)
	{
		json::writer w;
		w.begin_object().prop("method", "Console.message").key("params").begin_object();
		w.prop("level", level_name(level)).prop("text", text).prop("time", time).prop("source", "browser");
		w.end_object().end_object();
		return w.take();
	}

	void backend::console(int level, const std::string& text, const std::string& json)
	{
		std::string params;

		if(!json.empty() && clean_object(json, params))
		{
			event("Console.message", params);
		}
		else
		{
			emit(console_json(level, text, now_ms()));
		}
	}

	void backend::agent_event(const std::string& json)
	{
		json::value v = json::parse(json);
		std::string method = v["method"].str();

		if(method != "Console.cleared" && method != "Runtime.copy" && method != "DOM.inspect" && method != "Runtime.asyncResult") return;

		std::string params;
		if(!clean_object(v["params"], params)) params = "{}";

		event(method.c_str(), params);
	}

	void backend::frontend_ready(page_info* page)
	{
		std::vector<std::string> replay;
		if(page)
		{
			for(const auto& e : m_host->console_history())
			{
				if(e.seq < m_console_seq) replay.push_back(console_json(e.level, e.text, e.time));
			}
		}

		std::lock_guard<std::mutex> guard(m_emit_lock);
		auto s = m_session.lock();
		if(!s) return;

		m_ready = true;
		for(const auto& json : replay)
			s->to_frontend(json);
		for(const auto& json : m_pending)
			s->to_frontend(json);
		m_pending.clear();
	}

	void backend::on_navigation_start(const std::wstring& url)
	{
		m_highlight = 0;

		json::writer w;
		w.begin_object().prop("url", html::codec::wide_to_utf8(url)).prop("time", now_ms()).end_object();
		event("Page.navigating", w.str());
	}

	void backend::on_page_ready()
	{
		page_info* page = get_page();
		if(!page) return;

		if(page->m_js && m_live_console) page->m_js->devtools_call("attach", "{}");

		{
			std::lock_guard<std::mutex> guard(m_nodes_lock);
			for(auto it = m_nodes.begin(); it != m_nodes.end();)
			{
				if(it->second.expired())
					it = m_nodes.erase(it);
				else
					++it;
			}

			for(auto it = m_ids.begin(); it != m_ids.end();)
			{
				if(!m_nodes.contains(it->second))
					it = m_ids.erase(it);
				else
					++it;
			}
		}

		m_rules.clear();
		m_rule_ids.clear();
		m_selected.clear();

		json::writer w;
		w.begin_object().prop("url", page->m_url).prop("title", html::codec::wide_to_utf8(page->m_caption));
		w.prop("js", page->m_js != nullptr).prop("time", now_ms()).end_object();
		event("Page.loaded", w.str());
	}

	void backend::on_dom_changed()
	{
		m_dom_dirty = true;

		if(!m_timer)
		{
			m_host->timer(true);
			m_timer = true;
		}
	}

	void backend::on_timer()
	{
		m_host->timer(false);
		m_timer = false;

		if(!m_dom_dirty) return;

		m_dom_dirty = false;
		event("DOM.changed", "{}");
	}

	void backend::handle(const std::string& message)
	{
		json::value msg = json::parse(message);
		int id = msg["id"].integer();
		std::string method = msg["method"].str();
		const json::value& params = msg["params"];

		std::string error;
		page_info* page = get_page();
		std::string result = call(page, method, params, json::stringify(params), error);

		if(page) page->release();
		if(id) reply(id, result, error);
	}

	std::string backend::agent(page_info* page, const char* method, const std::string& params, std::string& error)
	{
		if(!page || !page->m_js)
		{
			error = "JavaScript is off on this page";
			return std::string();
		}

		std::string text = page->m_js->devtools_call(method, params.empty() || params == "null" ? "{}" : params);
		if(text.empty()) return "{}";

		json::value v = json::parse(text);
		if(v.kind == json::value::object && !v.members.empty() && v.members[0].first == "error")
		{
			error = v.members[0].second.str("error");
			return std::string();
		}

		std::string ret;
		if(!clean_object(v, ret))
		{
			error = "Invalid answer from the page's scripts";
			return std::string();
		}

		return ret;
	}

	std::string backend::performance_metrics(page_info* page)
	{
		const metrics c = m_host->perf();
		size_t nodes = 0;
		if(page && page->m_doc && page->m_doc->root()) nodes = count_nodes(page->m_doc->root());

		json::writer w;
		w.begin_object().prop("time", now_ms());
		w.prop("frames", (unsigned long long) c.frames).prop("paintUs", (unsigned long long) c.paint_us);
		w.prop("paintPx", (unsigned long long) c.paint_px).prop("layouts", (unsigned long long) c.layouts);
		w.prop("layoutUs", (unsigned long long) c.layout_us).prop("scriptUs", (unsigned long long) c.script_us);
		w.prop("animationUs", (unsigned long long) c.animation_us).prop("nodes", (unsigned long long) nodes);
		w.prop("jsHeap", (unsigned long long) (page && page->m_js ? page->m_js->memory_used() : 0));

		if(page && page->m_doc)
		{
			w.prop("docWidth", (float) page->m_doc->width()).prop("docHeight", (float) page->m_doc->height());
		}

		w.end_object();
		return w.take();
	}

	std::string backend::call(page_info* page, const std::string& method, const json::value& p, const std::string& params,
	                          std::string& error)
	{
		if(method == "DevTools.attach")
		{
			frontend_ready(page);
			json::writer w;
			w.begin_object();
			if(page) w.prop("url", page->m_url).prop("title", html::codec::wide_to_utf8(page->m_caption)).prop("js", page->m_js != nullptr);
			w.end_object();

			// a remote automation session gets the console's text only, until it asks for more
			m_live_console = !p["automation"].flag();
			if(m_live_console && page && page->m_js) page->m_js->devtools_call("attach", "{}");

			return w.take();
		}

		if(method == "Runtime.enable" || method == "Console.enable")
		{
			if(!m_live_console && page && page->m_js) page->m_js->devtools_call("attach", "{}");
			m_live_console = true;
			return "{}";
		}

		if(method == "Page.reload")
		{
			m_host->reload();
			return "{}";
		}

		if(method == "Page.goBack" || method == "Page.goForward")
		{
			m_host->history_go(method == "Page.goBack" ? -1 : 1);
			return "{}";
		}

		if(method == "Page.navigate")
		{
			m_host->navigate(html::codec::utf8_to_wide(p["url"].str()));
			return "{}";
		}

		if(method == "Overlay.setRenderingTools")
		{
			m_host->rendering_tools(p["paintFlashing"].flag(), p["layoutBorders"].flag());
			return "{}";
		}

		if(method == "Performance.getMetrics") return performance_metrics(page);

		if(method.starts_with("Input.") || method == "Page.captureScreenshot") return automation(page, method, p, error);

		if(!page || !page->m_doc)
		{
			error = "The page is not loaded yet";
			return std::string();
		}

		if(method == "DOM.querySelector" || method == "DOM.querySelectorAll" || method == "DOM.getBoxModel" ||
		   method == "Page.getLayoutMetrics")
		{
			return automation(page, method, p, error);
		}

		if(method == "Page.getResources") return resources(page);
		if(method == "Page.getResourceContent") return resource_content(page, p["url"].str(), error);

		if(method == "Runtime.evaluate")
		{
			json::writer w;
			w.begin_object().prop("expression", p["expression"].str()).prop("silent", p["silent"].flag());
			w.key("selected").begin_array();
			for(int id : m_selected)
				w.value(id);
			w.end_array().end_object();
			return agent(page, "evaluate", w.str(), error);
		}

		if(method == "Runtime.getProperties") return agent(page, "getProperties", params, error);
		if(method == "Runtime.getProperty") return agent(page, "getProperty", params, error);
		if(method == "Runtime.completions") return agent(page, "completions", params, error);

		if(method == "Runtime.storeGlobal" || method == "Runtime.copyValue" || method == "DOM.duplicate" || method == "DOM.toggleHidden" ||
		   method == "DOM.nodePaths")
		{
			if(!page->m_js)
			{
				error = "JavaScript is off on this page";
				return std::string();
			}

			return agent(page, method.c_str() + method.find('.') + 1, params, error);
		}

		if(method == "Runtime.release") return page->m_js ? agent(page, "release", "{}", error) : std::string("{}");

		if(method.starts_with("DOM.")) return dom_call(page, method, p, params, error);
		if(method.starts_with("CSS.")) return css_call(page, method, p, error);

		if(method == "Network.getResponseBody")
		{
			std::string body;
			std::string mime;
			uint64_t id = (uint64_t) p["id"].num();

			if(!m_net || !m_net->body(id, body, mime))
			{
				error = "The response body was not kept (too large, or the request was before the tools opened)";
				return std::string();
			}

			json::writer w;
			w.begin_object().prop("mime", mime).prop("size", (unsigned long long) body.size());

			if(is_text_mime(mime) || (mime.empty() && looks_like_text(body)))
				w.prop("body", body);
			else
				w.prop("binary", true);

			w.end_object();
			return w.take();
		}

		if(method == "Network.clear")
		{
			if(m_net) m_net->clear();
			return "{}";
		}

		if(method == "Storage.get") return storage(page);
		if(method == "Storage.setItem") return agent(page, "storageSet", params, error);
		if(method == "Storage.removeItem") return agent(page, "storageRemove", params, error);
		if(method == "Storage.clear") return agent(page, "storageClear", params, error);

		if(method == "Storage.deleteCookie")
		{
			net::cookie_jar::instance().remove(p["name"].str(), p["domain"].str(), p["path"].str());
			return "{}";
		}

		error = "Unknown method " + method;
		return std::string();
	}
} // namespace yurba::html::devtools
