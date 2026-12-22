#include <yurba/html/devtools/devtools.h>
#include <yurba/html/devtools/remote.h>
#include <yurba/html/json.h>
#include <yurba/html/codec.h>
#include <yurba/html/render_item.h>
#include <algorithm>
#include <cmath>

using namespace yurba::html;

namespace yurba::html::devtools
{
	namespace
	{
		UINT virtual_key(const std::string& key, const std::string& code)
		{
			static const struct
			{
					const char* name;
					UINT vk;
			} names[] = {
				{"Enter", VK_RETURN},     {"Tab", VK_TAB},          {"Backspace", VK_BACK},   {"Escape", VK_ESCAPE},  {"Delete", VK_DELETE},
				{"Insert", VK_INSERT},    {"Home", VK_HOME},        {"End", VK_END},          {"PageUp", VK_PRIOR},   {"PageDown", VK_NEXT},
				{"ArrowLeft", VK_LEFT},   {"ArrowUp", VK_UP},       {"ArrowRight", VK_RIGHT}, {"ArrowDown", VK_DOWN}, {"Shift", VK_SHIFT},
				{"Control", VK_CONTROL},  {"Alt", VK_MENU},         {"Meta", VK_LWIN},        {" ", VK_SPACE},        {"Space", VK_SPACE},
				{"CapsLock", VK_CAPITAL}, {"ContextMenu", VK_APPS},
			};

			for(const auto& n : names)
			{
				if(key == n.name || code == n.name) return n.vk;
			}

			if(key.size() >= 2 && key[0] == 'F' && isdigit((unsigned char) key[1]))
			{
				int f = atoi(key.c_str() + 1);
				if(f >= 1 && f <= 24) return VK_F1 + f - 1;
			}

			if(key.size() == 1)
			{
				char c = key[0];
				if(c >= 'a' && c <= 'z') return 'A' + (c - 'a');
				if((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return (UINT) c;

				// the US layout's keys, whatever the user's layout is (on a Russian one '.' is the Slash key, '@' none)
				static const char* const us_plain = "`-=[]\\;',./";
				static const UINT us_plain_vk[] = {VK_OEM_3, VK_OEM_MINUS, VK_OEM_PLUS,  VK_OEM_4,      VK_OEM_6, VK_OEM_5,
				                                   VK_OEM_1, VK_OEM_7,     VK_OEM_COMMA, VK_OEM_PERIOD, VK_OEM_2};
				static const char* const us_shift = "~_+{}|:\"<>?";
				static const char* const us_digit_shift = ")!@#$%^&*(";

				if(const char* f = strchr(us_plain, c)) return us_plain_vk[f - us_plain];
				if(const char* f = strchr(us_shift, c)) return us_plain_vk[f - us_shift];
				if(const char* f = strchr(us_digit_shift, c)) return (UINT) ('0' + (f - us_digit_shift));

				SHORT v = VkKeyScanA(c);
				if(v != -1) return LOBYTE(v);
			}

			if(code.size() == 4 && code.starts_with("Key")) return (UINT) toupper((unsigned char) code[3]);
			if(code.size() == 6 && code.starts_with("Digit")) return (UINT) code[5];

			return 0;
		}

		// document CSS px; an inline element has one box per line
		bool border_box(const element::ptr& el, position& box)
		{
			bool first = true;
			el->run_on_renderers(
				[&](const std::shared_ptr<render_item>& r)
				{
					position p = r->get_placement();
					const margins& pd = r->get_paddings();
					const margins& b = r->get_borders();
					position bb(p.x - pd.left - b.left, p.y - pd.top - b.top, p.width + pd.width() + b.width(),
				                p.height + pd.height() + b.height());

					if(first)
					{
						box = bb;
						first = false;
					}
					else
					{
						pixel_t right = std::max(box.right(), bb.right());
						pixel_t bottom = std::max(box.bottom(), bb.bottom());
						box.x = std::min(box.x, bb.x);
						box.y = std::min(box.y, bb.y);
						box.width = right - box.x;
						box.height = bottom - box.y;
					}

					return true;
				});
			return !first;
		}

		void write_quad(json::writer& w, const char* name, double x, double y, double width, double height)
		{
			w.key(name).begin_array();
			w.value(x).value(y).value(x + width).value(y).value(x + width).value(y + height).value(x).value(y + height);
			w.end_array();
		}

		std::string unsupported(const std::string& method, std::string& error)
		{
			error = "Not supported here: " + method;
			return std::string();
		}
	} // namespace

	std::string backend::dispatch_mouse(const std::string& method, const json::value& p, std::string& error)
	{
		host::mouse_event e;
		std::string type = p["type"].str();
		if(type == "mousePressed")
			e.kind = host::mouse_event::press;
		else if(type == "mouseReleased")
			e.kind = host::mouse_event::release;
		else if(type == "mouseMoved")
			e.kind = host::mouse_event::move;
		else if(type == "mouseWheel")
			e.kind = host::mouse_event::wheel;
		else
		{
			error = "Unknown mouse event type: " + type;
			return std::string();
		}

		e.x = p["x"].num();
		e.y = p["y"].num();

		std::string button = p["button"].str("left");
		e.button = button == "middle" ? 1 : button == "right" ? 2 : 0;
		e.clicks = std::max(1, p["clickCount"].integer(1));

		e.delta_x = p["deltaX"].num();
		e.delta_y = p["deltaY"].num();
		e.modifiers = p["modifiers"].integer();

		if(!m_host->input_mouse(e)) return unsupported(method, error);

		// not in the protocol: a test has no other way to see the cursor
		std::string cursor = m_host->cursor();
		for(char c : cursor)
		{
			if(!isalnum((unsigned char) c) && c != '-') return std::string("{}");
		}

		return cursor.empty() ? std::string("{}") : "{\"cursor\":\"" + cursor + "\"}";
	}

	std::string backend::dispatch_key(const std::string& method, const json::value& p, std::string& error)
	{
		std::string type = p["type"].str();
		std::string key = p["key"].str();
		std::string text = p["text"].str();
		int modifiers = p["modifiers"].integer();
		UINT vk = (UINT) p["windowsVirtualKeyCode"].integer();
		if(!vk) vk = virtual_key(key, p["code"].str());

		bool ok;
		if(type == "keyDown" || type == "rawKeyDown")
		{
			ok = m_host->input_key(true, vk, key, modifiers);
			if(ok && type == "keyDown" && !text.empty()) ok = m_host->input_text(html::codec::utf8_to_wide(text), true);
		}
		else if(type == "keyUp")
		{
			ok = m_host->input_key(false, vk, key, modifiers);
		}
		else if(type == "char")
		{
			ok = m_host->input_text(html::codec::utf8_to_wide(text.empty() ? key : text), true);
		}
		else
		{
			error = "Unknown key event type: " + type;
			return std::string();
		}

		return ok ? std::string("{}") : unsupported(method, error);
	}

	std::string backend::capture_screenshot(const std::string& method, const json::value& p, std::string& error)
	{
		std::vector<uint8_t> px;
		int w = 0;
		int h = 0;
		if(!m_host->capture(px, w, h) || w <= 0 || h <= 0) return unsupported(method, error);

		int x0 = 0;
		int y0 = 0;
		int cw = w;
		int ch = h;
		const json::value& clip = p["clip"];
		if(clip.kind == json::value::object)
		{
			// the clip is in page CSS px, the picture shows only the viewport
			double s = m_host->device_scale();
			html::position view;
			m_host->viewport(view);

			x0 = std::clamp((int) std::floor((clip["x"].num() - (float) view.x) * s), 0, w);
			y0 = std::clamp((int) std::floor((clip["y"].num() - (float) view.y) * s), 0, h);
			cw = std::clamp((int) std::ceil(clip["width"].num() * s), 0, w - x0);
			ch = std::clamp((int) std::ceil(clip["height"].num() * s), 0, h - y0);

			if(!cw || !ch)
			{
				error = "The clip is outside the viewport";
				return std::string();
			}
		}

		std::string png;
		if(!encode_png(px.data() + ((size_t) y0 * w + x0) * 4, cw, ch, w * 4, png))
		{
			error = "PNG encoding failed";
			return std::string();
		}

		return "{\"data\":\"" + base64(png.data(), png.size()) + "\"}";
	}

	std::string backend::layout_metrics(page_info* page)
	{
		page->m_doc->ensure_layout();
		html::position view;
		m_host->viewport(view);

		json::writer w;
		w.begin_object().key("cssVisualViewport").begin_object();
		w.prop("pageX", (double) (float) view.x).prop("pageY", (double) (float) view.y);
		w.prop("clientWidth", (double) (float) view.width).prop("clientHeight", (double) (float) view.height).end_object();

		w.key("cssContentSize").begin_object().prop("x", 0).prop("y", 0);
		w.prop("width", (double) (float) page->m_doc->width()).prop("height", (double) (float) page->m_doc->height()).end_object();
		w.prop("deviceScale", m_host->device_scale()).end_object();
		return w.take();
	}

	std::string backend::query_selector(page_info* page, const std::string& method, const json::value& p, std::string& error)
	{
		int from = p["nodeId"].integer();
		element::ptr root = from ? node(from) : page->m_doc->root();
		if(!root)
		{
			error = "No node with id " + std::to_string(from);
			return std::string();
		}

		std::string selector = p["selector"].str();
		css_selector sel;
		if(!sel.parse(selector, page->m_doc->mode()))
		{
			error = "Invalid selector: " + selector;
			return std::string();
		}

		json::writer w;
		if(method == "DOM.querySelector")
		{
			element::ptr el = root->select_one(sel);
			w.begin_object().prop("nodeId", el ? node_id(el) : 0).end_object();
		}
		else
		{
			w.begin_object().key("nodeIds").begin_array();
			for(const auto& el : root->select_all(sel))
				w.value(node_id(el));
			w.end_array().end_object();
		}

		return w.take();
	}

	std::string backend::box_model(page_info* page, const json::value& p, std::string& error)
	{
		element::ptr el = node(p["nodeId"].integer());
		// a text's box is its parent's
		while(el && (el->is_text() || el->is_anonymous()) && !el->get_render_item())
			el = el->parent();
		if(!el)
		{
			error = "No node with id " + std::to_string(p["nodeId"].integer());
			return std::string();
		}

		page->m_doc->ensure_layout();
		position box;
		if(!border_box(el, box))
		{
			error = "Could not compute box model.";
			return std::string();
		}

		html::position view;
		m_host->viewport(view);
		double x = (float) box.x - (float) view.x;
		double y = (float) box.y - (float) view.y;

		json::writer w;
		w.begin_object().key("model").begin_object();
		write_quad(w, "border", x, y, (float) box.width, (float) box.height);

		auto r = el->get_render_item();
		double cl = 0;
		double ct = 0;
		double cr = 0;
		double cb = 0;
		if(r)
		{
			cl = (float) (r->get_paddings().left + r->get_borders().left);
			ct = (float) (r->get_paddings().top + r->get_borders().top);
			cr = (float) (r->get_paddings().right + r->get_borders().right);
			cb = (float) (r->get_paddings().bottom + r->get_borders().bottom);
		}

		write_quad(w, "content", x + cl, y + ct, std::max(0.0, (float) box.width - cl - cr), std::max(0.0, (float) box.height - ct - cb));

		w.prop("width", (double) (float) box.width).prop("height", (double) (float) box.height);
		w.end_object().end_object();
		return w.take();
	}

	std::string backend::automation(page_info* page, const std::string& method, const json::value& p, std::string& error)
	{
		if(method == "Input.dispatchMouseEvent") return dispatch_mouse(method, p, error);
		if(method == "Input.dispatchKeyEvent") return dispatch_key(method, p, error);
		if(method == "Input.insertText")
		{
			return m_host->input_text(html::codec::utf8_to_wide(p["text"].str()), false) ? std::string("{}") : unsupported(method, error);
		}
		if(method == "Page.captureScreenshot") return capture_screenshot(method, p, error);
		if(method == "Page.getLayoutMetrics") return layout_metrics(page);
		if(method == "DOM.querySelector" || method == "DOM.querySelectorAll") return query_selector(page, method, p, error);
		if(method == "DOM.getBoxModel") return box_model(page, p, error);

		error = "Unknown method " + method;
		return std::string();
	}
} // namespace yurba::html::devtools
