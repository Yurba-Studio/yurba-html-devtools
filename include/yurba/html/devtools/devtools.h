#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <yurba/html/net/net.h>
#include <yurba/html/js/engine.h>
#include <yurba/html.h>
#include <yurba/display/draw.h>
#include <dwrite_3.h>
#include <wrl/client.h>
#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace yurba::html::json
{
	class writer;
	struct value;
} // namespace yurba::html::json

namespace yurba::html::devtools
{
	class backend;
	class session;

	struct console_entry
	{
			uint64_t seq;
			int level;
			std::string text;
			double time; // ms since 1970
	};

	// valid for one call, on the page thread
	struct page_info
	{
			std::shared_ptr<html::document> m_doc;
			js::engine* m_js = nullptr;
			std::string m_url;
			std::wstring m_caption;  // title
			std::string m_base_path; // base URL of relative links
			std::string m_source;    // HTML source for the Sources panel
			std::string m_js_url;    // location.href; empty if the same as m_url
			std::function<void(const char* href, const char* base, std::string& out)> make_url_fn;

			void make_url(const char* href, const char* base, std::string& out) const
			{
				if(make_url_fn)
					make_url_fn(href, base, out);
				else
					out = href ? href : "";
			}

			std::string js_url() const { return m_js_url.empty() ? m_url : m_js_url; }

			void release() {}
	};

	// cumulative
	struct metrics
	{
			uint64_t frames = 0;
			uint64_t paint_us = 0;
			uint64_t paint_px = 0;
			uint64_t layouts = 0;
			uint64_t layout_us = 0;
			uint64_t script_us = 0;
			uint64_t animation_us = 0;
	};

	// called on the inspected page's thread
	class host
	{
		public:
			virtual ~host() = default;
			virtual bool page(page_info& out) = 0;

			virtual std::vector<console_entry> console_history() { return {}; }

			virtual void relayout() = 0;
			// device px; everything for null
			virtual void redraw(const RECT* device_area) = 0;
			// document CSS px
			virtual void redraw_box(const html::position& box) = 0;
			// CSS px
			virtual void viewport(html::position& view) = 0;
			// device px
			virtual POINT scroll_position() = 0;
			virtual void scroll_to(double css_x, double css_y) = 0;
			virtual void reload() = 0;
			virtual void navigate(const std::wstring& url) = 0;

			// the program's own Back (delta < 0) or Forward button
			virtual void history_go(int /*delta*/) {}

			virtual void rendering_tools(bool /*paint_flashing*/, bool /*layout_borders*/) {}

			virtual metrics perf() { return metrics(); }

			virtual bool fetch(const std::string& url, const std::string& referer, std::string& body, std::string& mime,
			                   std::string& error) = 0;
			// while on, call backend::on_timer() about every 400 ms
			virtual void timer(bool on) = 0;
			// size in device px
			virtual Microsoft::WRL::ComPtr<IDWriteTextFormat> overlay_font(float size);

			virtual void overlay_font_fallback(IDWriteTextLayout* /*layout*/) {}

			// automation: CSS px in the viewport; modifiers 1 Alt, 2 Ctrl, 4 Meta, 8 Shift
			struct mouse_event
			{
					enum kind_t
					{
						move,
						press,
						release,
						wheel,
					} kind = move;

					double x = 0;
					double y = 0;
					int button = 0;     // 0 left, 1 middle, 2 right
					int clicks = 1;     // 2 on the second press of a double click
					double delta_x = 0; // wheel, CSS px, positive scrolls down / right
					double delta_y = 0;
					int modifiers = 0;
			};

			virtual bool input_mouse(const mouse_event& /*e*/) { return false; }

			// the CSS cursor the view shows after the last mouse event, empty if unknown; returned with Input.dispatchMouseEvent
			virtual std::string cursor() { return std::string(); }

			virtual bool input_key(bool /*down*/, UINT /*vk*/, const std::string& /*key*/, int /*modifiers*/) { return false; }

			// after_key: text of the key just pressed, which preventDefault on its keydown cancels
			virtual bool input_text(const std::wstring& /*text*/, bool /*after_key*/) { return false; }

			// premultiplied, device px
			virtual bool capture(std::vector<uint8_t>& /*bgra*/, int& /*width*/, int& /*height*/) { return false; }

			virtual double device_scale() { return 1; }
	};

	// page threads hold weak references
	class session : public std::enable_shared_from_this<session>
	{
		public:
			struct ends
			{
					std::function<void(std::function<void()>)> post_target;
					std::function<void(std::function<void()>)> post_frontend;
					// target thread; detach removes the backend only if it belongs to this session
					std::function<void(std::shared_ptr<session>)> attach;
					std::function<void(session*)> detach;
					std::function<std::shared_ptr<backend>()> backend_of;
					// frontend thread
					std::function<void(std::weak_ptr<session>)> set_frontend;
					std::function<void(const std::string&)> deliver;
					// optional: the target is in another process; to_target hands it the JSON (any thread) instead of
					// posting it to backend_of()
					std::function<void(const std::string&)> send_target;
					// optional; keep both sides alive while the session exists
					std::function<void()> keep;
					std::function<void()> drop;
			};

			explicit session(ends e);
			~session();
			void start();
			void close();

			bool closed() const { return m_closed.load(); }

			// any thread
			void to_target(const std::string& json);
			void to_frontend(const std::string& json);

		private:
			ends m_ends;
			std::atomic<bool> m_closed{false};
	};

	// called on the network thread
	class net_log : public net::monitor
	{
		public:
			explicit net_log(std::weak_ptr<backend> owner) : m_owner(std::move(owner)) {}

			void on_start(uint64_t id, const net::request& req) override;
			void on_send(uint64_t id, const std::string& url, const net::header_list& headers) override;
			void on_head(uint64_t id, const net::response_head& head) override;
			void on_data(uint64_t id, const char* data, size_t len) override;
			void on_finish(uint64_t id, const std::string& error, const net::timing& t) override;
			void ws_start(uint64_t id, const std::string& url, const std::vector<std::string>& protocols) override;
			void ws_open(uint64_t id, const std::string& protocol, const std::string& extensions) override;
			void ws_frame(uint64_t id, bool sent, const std::string& data, bool binary) override;
			void ws_close(uint64_t id, int code, const std::string& reason, const std::string& error) override;
			bool body(uint64_t id, std::string& body, std::string& mime);
			bool body_of_url(const std::string& url, std::string& body, std::string& mime);
			std::vector<std::pair<std::string, std::string>> resources();
			void clear();

		private:
			struct entry
			{
					std::string url;
					std::string kind;
					std::string mime;
					std::string body;
					size_t size = 0;  // full body size, even when the body isn't kept
					bool keep = true; // false once the body is too large
					bool done = false;
			};

			void emit(const std::string& json);
			std::weak_ptr<backend> m_owner;
			std::mutex m_lock;
			std::map<uint64_t, entry> m_entries;
			size_t m_kept = 0; // total bytes of kept bodies
	};

	// owned by the host; page thread except where noted
	class backend : public std::enable_shared_from_this<backend>
	{
		public:
			backend(host* h, std::weak_ptr<session> s);
			void start(); // call once a shared_ptr owns this
			void detach();
			bool owned_by(const session* s) const;

			void handle(const std::string& message);
			// any thread
			void emit(const std::string& json);
			void event(const char* method, const std::string& params_json);

			void on_navigation_start(const std::wstring& url);
			void on_page_ready();

			// the page's console should hand its objects over (see m_live_console)
			bool live_console() const { return m_live_console; }

			void on_dom_changed();
			void on_timer();
			// any thread
			void console(int level, const std::string& text, const std::string& json);
			void agent_event(const std::string& json);

			// any thread
			int node_id(const html::element::ptr& el);
			html::element::ptr node(int id);

			bool inspecting() const { return m_inspect; }

			void inspect_hover(html::pixel_t x, html::pixel_t y, html::pixel_t client_x, html::pixel_t client_y);
			void inspect_pick(html::pixel_t x, html::pixel_t y, html::pixel_t client_x, html::pixel_t client_y);

			bool has_overlay() const { return m_highlight != 0; }

			// scroll, width and height (of the target) in device px
			void draw_overlay(yurba::display::draw::context& dc, double scale, int scroll_x, int scroll_y, float width, float height);

			std::shared_ptr<net_log> net() const { return m_net; }

		private:
			void reply(int id, const std::string& result, const std::string& error = std::string());
			std::string call(page_info* page, const std::string& method, const json::value& params, const std::string& params_text,
			                 std::string& error);
			std::string agent(page_info* page, const char* method, const std::string& params, std::string& error);
			std::string dom_call(page_info* page, const std::string& method, const json::value& params, const std::string& params_text,
			                     std::string& error);
			std::string edit_node(page_info* page, const std::string& method, const json::value& params, const std::string& params_text,
			                      std::string& error);
			std::string css_call(page_info* page, const std::string& method, const json::value& params, std::string& error);
			std::string performance_metrics(page_info* page);

			std::string automation(page_info* page, const std::string& method, const json::value& params, std::string& error);
			std::string dispatch_mouse(const std::string& method, const json::value& params, std::string& error);
			std::string dispatch_key(const std::string& method, const json::value& params, std::string& error);
			std::string capture_screenshot(const std::string& method, const json::value& params, std::string& error);
			std::string layout_metrics(page_info* page);
			std::string query_selector(page_info* page, const std::string& method, const json::value& params, std::string& error);
			std::string box_model(page_info* page, const json::value& params, std::string& error);

			void frontend_ready(page_info* page);
			void redraw();

			struct child_node
			{
					html::element::ptr el;
					int type = 1; // 1 element, 3 text, 8 comment
					std::string text;
			};

			std::vector<child_node> child_nodes(const html::element::ptr& el);
			void write_node(json::writer& w, const child_node& node, int depth);
			void write_element(json::writer& w, const html::element::ptr& el, int depth);
			void write_rules(json::writer& w, const html::element::ptr& el, bool with_ua);
			void write_styles(json::writer& w, page_info* page, const html::element::ptr& el);
			void write_computed(json::writer& w, const html::element::ptr& el);
			void write_box(json::writer& w, const html::element::ptr& el);
			int rule_id(const html::css_selector::ptr& sel);
			bool set_rule_text(page_info* page, int id, const std::string& text, std::string& error);
			int add_rule(page_info* page, const std::string& selector, const std::string& text, std::string& error);
			bool set_rule_selector(page_info* page, int id, const std::string& selector, std::string& error);
			std::vector<std::pair<std::string, std::string>> resource_list(page_info* page);
			std::string resources(page_info* page);
			std::string resource_content(page_info* page, const std::string& url, std::string& error);
			std::string storage(page_info* page);

			host* m_host;
			page_info m_page; // filled by get_page()
			// valid until the next call
			page_info* get_page();
			std::weak_ptr<session> m_session;
			std::shared_ptr<net_log> m_net;

			// events are held until the frontend sends DevTools.attach
			std::mutex m_emit_lock;
			bool m_ready = false;
			// the page's console hands its objects over (a DevTools window, or a client's Runtime.enable/Console.enable): pages see it,
			// as Chrome's console with DevTools open reads what it logs; automation alone leaves it quiet
			bool m_live_console = false;
			std::vector<std::string> m_pending;
			uint64_t m_console_seq = 0; // console messages before this one are replayed

			// node ids; the first piece of a text run stands for the text node
			std::mutex m_nodes_lock;
			std::unordered_map<const html::element*, int> m_ids;
			std::unordered_map<int, std::weak_ptr<html::element>> m_nodes;
			int m_next_node = 1;
			std::vector<int> m_selected; // console $0, $1...

			struct rule_ref
			{
					std::weak_ptr<html::rule_source> source;
					std::weak_ptr<html::style> style;
			};

			std::map<const html::rule_source*, int> m_rule_ids;
			std::vector<rule_ref> m_rules;

			int m_highlight = 0;
			RECT m_overlay_drawn = {0, 0, 0, 0}; // device area of the last highlight
			POINT m_overlay_scroll = {0, 0};     // scroll position it was drawn at
			bool m_inspect = false;
			bool m_dom_dirty = false;
			bool m_timer = false;
	};

	uint64_t next_console_seq();
	// load with the base URL about:devtools?theme=light or dark to get window.DevToolsHost; &lang=ru or uk, else English
	const std::string& frontend_html();
	// ms since 1970
	double now_ms();
} // namespace yurba::html::devtools
