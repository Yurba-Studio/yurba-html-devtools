#include <yurba/html/devtools/devtools.h>
#include <yurba/html/json.h>

namespace yurba::html::devtools
{
	namespace
	{
		void write_headers(json::writer& w, const net::header_list& headers)
		{
			w.begin_array();
			for(const auto& h : headers)
				w.begin_array().value(h.first).value(h.second).end_array();
			w.end_array();
		}
	} // namespace

	static const size_t max_body = 16 * 1024 * 1024;    // larger bodies aren't kept
	static const size_t max_bodies = 160 * 1024 * 1024; // total for all kept bodies
	static const size_t max_entries = 2000;             // oldest finished requests are dropped past this

	void net_log::emit(const std::string& json)
	{
		if(auto b = m_owner.lock()) b->emit(json);
	}

	void net_log::on_start(uint64_t id, const net::request& req)
	{
		{
			std::lock_guard<std::mutex> guard(m_lock);
			entry& e = m_entries[id];
			e.url = req.url;
			e.kind = req.kind;

			// ids increase, so the map is in request order
			for(auto it = m_entries.begin(); m_entries.size() > max_entries && it != m_entries.end();)
			{
				if(it->second.done)
				{
					m_kept -= it->second.body.size();
					it = m_entries.erase(it);
				}
				else
				{
					++it;
				}
			}
		}

		json::writer w;
		w.begin_object().prop("method", "Network.request").key("params").begin_object();
		w.prop("id", (unsigned long long) id).prop("url", req.url).prop("method", req.method.empty() ? "GET" : req.method);
		w.prop("kind", req.kind.empty() ? "other" : req.kind).prop("time", now_ms());

		w.key("headers");
		write_headers(w, req.headers);
		if(!req.body.empty()) w.prop("postData", req.body.size() > 256 * 1024 ? req.body.substr(0, 256 * 1024) : req.body);
		if(!req.referer.empty()) w.prop("referer", req.referer);

		w.end_object().end_object();
		emit(w.take());
	}

	void net_log::on_send(uint64_t id, const std::string& url, const net::header_list& headers)
	{
		json::writer w;
		w.begin_object().prop("method", "Network.sent").key("params").begin_object();
		w.prop("id", (unsigned long long) id).prop("url", url).prop("time", now_ms());

		w.key("headers");
		write_headers(w, headers);

		w.end_object().end_object();
		emit(w.take());
	}

	void net_log::on_head(uint64_t id, const net::response_head& head)
	{
		{
			std::lock_guard<std::mutex> guard(m_lock);
			entry& e = m_entries[id];
			e.mime = head.content_type;
			if(!head.url.empty()) e.url = head.url;
		}

		json::writer w;
		w.begin_object().prop("method", "Network.response").key("params").begin_object();
		w.prop("id", (unsigned long long) id).prop("status", head.status).prop("statusText", head.status_text);
		w.prop("url", head.url).prop("mime", head.content_type).prop("fromCache", head.from_cache);
		w.prop("redirected", head.redirected).prop("time", now_ms());

		w.key("headers");
		write_headers(w, head.headers);

		w.end_object().end_object();
		emit(w.take());
	}

	void net_log::on_data(uint64_t id, const char* data, size_t len)
	{
		std::lock_guard<std::mutex> guard(m_lock);
		auto it = m_entries.find(id);
		if(it == m_entries.end()) return;

		entry& e = it->second;
		e.size += len;
		if(!e.keep) return;

		if(e.body.size() + len > max_body || m_kept + len > max_bodies)
		{
			e.keep = false;
			m_kept -= e.body.size();
			std::string().swap(e.body);
			return;
		}

		e.body.append(data, len);
		m_kept += len;
	}

	void net_log::ws_start(uint64_t id, const std::string& url, const std::vector<std::string>& protocols)
	{
		{
			std::lock_guard<std::mutex> guard(m_lock);
			entry& e = m_entries[id];
			e.url = url;
			e.kind = "websocket";
			e.keep = false;
		}

		json::writer w;
		w.begin_object().prop("method", "Network.request").key("params").begin_object();
		w.prop("id", (unsigned long long) id).prop("url", url).prop("method", "GET").prop("kind", "websocket").prop("time", now_ms());

		net::header_list headers = {{"Connection", "Upgrade"}, {"Upgrade", "websocket"}, {"Sec-WebSocket-Version", "13"}};
		std::string list;
		for(const auto& p : protocols)
			list += (list.empty() ? "" : ", ") + p;
		if(!list.empty()) headers.push_back({"Sec-WebSocket-Protocol", list});

		w.key("headers");
		write_headers(w, headers);

		w.end_object().end_object();
		emit(w.take());
	}

	void net_log::ws_open(uint64_t id, const std::string& protocol, const std::string& extensions)
	{
		json::writer w;
		w.begin_object().prop("method", "Network.response").key("params").begin_object();
		w.prop("id", (unsigned long long) id)
			.prop("status", 101)
			.prop("statusText", "Switching Protocols")
			.prop("mime", "")
			.prop("time", now_ms());

		net::header_list headers = {{"Connection", "Upgrade"}, {"Upgrade", "websocket"}};
		if(!protocol.empty()) headers.push_back({"Sec-WebSocket-Protocol", protocol});
		if(!extensions.empty()) headers.push_back({"Sec-WebSocket-Extensions", extensions});

		w.key("headers");
		write_headers(w, headers);

		w.end_object().end_object();
		emit(w.take());
	}

	void net_log::ws_frame(uint64_t id, bool sent, const std::string& data, bool binary)
	{
		{
			std::lock_guard<std::mutex> guard(m_lock);
			auto it = m_entries.find(id);
			if(it == m_entries.end()) return;
			it->second.size += data.size();
		}

		std::string shown;
		if(binary)
		{
			static const char hex[] = "0123456789abcdef";
			for(size_t i = 0; i < data.size() && i < 64; i++)
			{
				shown += hex[(unsigned char) data[i] >> 4];
				shown += hex[(unsigned char) data[i] & 15];
				shown += ' ';
			}
			if(data.size() > 64) shown += "...";
		}
		else
		{
			shown = data.size() > 65536 ? data.substr(0, 65536) : data;
		}

		json::writer w;
		w.begin_object().prop("method", "Network.wsFrame").key("params").begin_object();
		w.prop("id", (unsigned long long) id).prop("sent", sent).prop("binary", binary).prop("size", (unsigned long long) data.size());
		w.prop("data", shown).prop("time", now_ms());

		w.end_object().end_object();
		emit(w.take());
	}

	void net_log::ws_close(uint64_t id, int code, const std::string& reason, const std::string& error)
	{
		size_t size = 0;
		{
			std::lock_guard<std::mutex> guard(m_lock);
			auto it = m_entries.find(id);
			if(it == m_entries.end() || it->second.done) return;

			it->second.done = true;
			size = it->second.size;
		}

		json::writer w;
		w.begin_object().prop("method", "Network.finished").key("params").begin_object();
		w.prop("id", (unsigned long long) id)
			.prop("time", now_ms())
			.prop("size", (unsigned long long) size)
			.prop("received", (long long) size);
		if(!error.empty()) w.prop("error", error);
		w.prop("closeCode", code).prop("closeReason", reason);

		w.end_object().end_object();
		emit(w.take());
	}

	void net_log::on_finish(uint64_t id, const std::string& error, const net::timing& t)
	{
		size_t size = 0;
		{
			std::lock_guard<std::mutex> guard(m_lock);
			auto it = m_entries.find(id);
			if(it == m_entries.end() || it->second.done) return;

			it->second.done = true;
			size = it->second.size;

			if(!error.empty() && it->second.keep)
			{
				m_kept -= it->second.body.size();
				std::string().swap(it->second.body);
				it->second.keep = false;
			}
		}

		json::writer w;
		w.begin_object().prop("method", "Network.finished").key("params").begin_object();
		w.prop("id", (unsigned long long) id).prop("time", now_ms()).prop("size", (unsigned long long) size);
		w.prop("received", (long long) t.received);
		if(!error.empty()) w.prop("error", error);

		w.key("timing").begin_object().prop("queued", t.queued).prop("dns", t.dns).prop("connect", t.connect).prop("tls", t.tls);
		w.prop("wait", t.wait).prop("receive", t.receive).end_object();

		w.end_object().end_object();
		emit(w.take());
	}

	bool net_log::body(uint64_t id, std::string& body, std::string& mime)
	{
		std::lock_guard<std::mutex> guard(m_lock);
		auto it = m_entries.find(id);
		if(it == m_entries.end() || !it->second.done || !it->second.keep) return false;

		body = it->second.body;
		mime = it->second.mime;
		return true;
	}

	bool net_log::body_of_url(const std::string& url, std::string& body, std::string& mime)
	{
		std::lock_guard<std::mutex> guard(m_lock);

		for(auto it = m_entries.rbegin(); it != m_entries.rend(); ++it)
		{
			if(it->second.url != url || !it->second.done || !it->second.keep) continue;

			body = it->second.body;
			mime = it->second.mime;
			return true;
		}
		return false;
	}

	std::vector<std::pair<std::string, std::string>> net_log::resources()
	{
		std::vector<std::pair<std::string, std::string>> ret;
		std::lock_guard<std::mutex> guard(m_lock);
		for(const auto& e : m_entries)
			ret.emplace_back(e.second.url, e.second.kind);

		return ret;
	}

	void net_log::clear()
	{
		std::lock_guard<std::mutex> guard(m_lock);

		for(auto it = m_entries.begin(); it != m_entries.end();)
		{
			if(it->second.done)
			{
				m_kept -= it->second.body.size();
				it = m_entries.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

} // namespace yurba::html::devtools
