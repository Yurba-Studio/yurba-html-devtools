#include <yurba/html/devtools/devtools.h>
#include <yurba/html/attr_key.h>
#include <yurba/html/json.h>
#include <yurba/html/render_item.h>
#include <yurba/html/el_text.h>
#include "devtools_internal.h"
#include <algorithm>
#include <functional>

using namespace yurba::html;

namespace yurba::html::devtools
{
	std::string short_name(const element::ptr& el)
	{
		std::string ret = lowcase(el->get_tagName() ? el->get_tagName() : "");

		if(const char* id = el->get_attr("id"))
		{
			if(*id) ret += std::string("#") + id;
		}

		if(const char* cls = el->get_attr("class"))
		{
			std::string c = cls;
			size_t pos = 0;
			while(pos < c.size())
			{
				size_t start = c.find_first_not_of(" \t\r\n\f", pos);
				if(start == std::string::npos) break;

				size_t end = c.find_first_of(" \t\r\n\f", start);
				ret += "." + c.substr(start, end == std::string::npos ? std::string::npos : end - start);
				pos = end == std::string::npos ? c.size() : end;
			}
		}

		return ret;
	}

	namespace
	{
		bool all_space(const std::string& s)
		{
			return s.find_first_not_of(" \t\r\n\f") == std::string::npos;
		}
	} // namespace

	int backend::node_id(const element::ptr& el)
	{
		if(!el) return 0;

		std::lock_guard<std::mutex> guard(m_nodes_lock);
		auto it = m_ids.find(el.get());
		if(it != m_ids.end())
		{
			auto known = m_nodes.find(it->second);
			if(known != m_nodes.end() && known->second.lock() == el) return it->second;
		}

		int id = m_next_node++;
		m_ids[el.get()] = id;
		m_nodes[id] = el;
		return id;
	}

	element::ptr backend::node(int id)
	{
		std::lock_guard<std::mutex> guard(m_nodes_lock);
		auto it = m_nodes.find(id);
		return it == m_nodes.end() ? nullptr : it->second.lock();
	}

	// children as scripts see them: one node per text run, anonymous boxes flattened
	std::vector<backend::child_node> backend::child_nodes(const element::ptr& el)
	{
		std::vector<child_node> ret;
		std::function<void(const element::ptr&)> add = [&](const element::ptr& parent)
		{
			bool in_run = false;
			for(const auto& child : parent->children())
			{
				string_id tag = child->tag();

				if(tag == __tag_placeholder_ || tag == __tag_field_text_)
				{
					in_run = false;
					continue;
				}

				if(child->is_anonymous())
				{
					in_run = false;
					add(child);
					continue;
				}

				if(child->is_comment())
				{
					child_node n;
					n.el = child;
					n.type = 8;
					child->get_text(n.text);
					ret.push_back(n);

					in_run = false;
					continue;
				}

				if(child->is_text())
				{
					const std::string& text = static_cast<el_text*>(child.get())->text();
					if(in_run && !child->script_data())
					{
						ret.back().text += text;
						continue;
					}

					child_node n;
					n.el = child;
					n.type = 3;
					n.text = text;
					ret.push_back(n);
					in_run = true;
					continue;
				}

				in_run = false;
				child_node n;
				n.el = child;
				ret.push_back(n);
			}
		};

		add(el);
		std::erase_if(ret, [](const child_node& n) { return n.type == 3 && all_space(n.text); });
		return ret;
	}

	void backend::write_node(json::writer& w, const child_node& n, int depth)
	{
		if(n.type == 1)
		{
			write_element(w, n.el, depth);
			return;
		}

		w.begin_object().prop("id", node_id(n.el)).prop("type", n.type);
		w.prop("text", n.text.size() > 10000 ? n.text.substr(0, 10000) + "\xE2\x80\xA6" : n.text);
		w.end_object();
	}

	void backend::write_element(json::writer& w, const element::ptr& el, int depth)
	{
		w.begin_object().prop("id", node_id(el)).prop("type", 1);

		string_id tag = el->tag();
		if(tag == __tag_before_ || tag == __tag_after_)
		{
			w.prop("name", tag == __tag_before_ ? "::before" : "::after").prop("pseudo", true).prop("count", 0);
			w.end_object();
			return;
		}

		w.prop("name", lowcase(el->get_tagName() ? el->get_tagName() : ""));
		w.key("attrs").begin_array();

		const auto& attrs = el->attributes();
		for(const char* first : {"id", "class"})
		{
			auto it = attrs.find(first);
			if(it != attrs.end()) w.value(it->first).value(it->second);
		}
		for(const auto& a : attrs)
		{
			if(a.first == "id" || a.first == "class") continue;

			std::string buf;
			w.value(attr_key::markup_name(a.first, buf)).value(a.second);
		}
		w.end_array();

		auto kids = child_nodes(el);
		if(kids.empty() && (tag == _script_ || tag == _style_))
		{
			std::string text;
			el->get_text(text);
			if(!all_space(text))
			{
				w.prop("count", 1).key("children").begin_array();
				w.begin_object()
					.prop("id", 0)
					.prop("type", 3)
					.prop("text", text.size() > 200000 ? text.substr(0, 200000) + "\xE2\x80\xA6" : text)
					.end_object();
				w.end_array().end_object();
				return;
			}
		}

		w.prop("count", (int) kids.size());
		bool short_text = kids.size() == 1 && kids[0].type == 3 && kids[0].text.size() < 300;
		if(depth > 0 || short_text)
		{
			w.key("children").begin_array();
			for(const auto& k : kids)
				write_node(w, k, depth - 1);
			w.end_array();
		}

		w.end_object();
	}

	// without scripts only attributes can be edited
	std::string backend::edit_node(page_info* page, const std::string& method, const json::value& p, const std::string& params,
	                               std::string& error)
	{
		if(page->m_js) return agent(page, method.c_str() + 4, params, error);

		element::ptr el = node(p["nodeId"].integer());
		if(!el)
		{
			error = "Node not found";
			return std::string();
		}

		if(method == "DOM.setAttribute" || method == "DOM.removeAttribute")
		{
			std::string name = p["name"].str();
			const char* old = el->get_attr(name.c_str());
			std::string old_value = old ? old : "";
			std::string value = p["value"].str();

			if(method == "DOM.setAttribute")
				el->set_attr(name.c_str(), value.c_str());
			else
				el->remove_attr(name.c_str());

			if(name == "style")
				page->m_doc->refresh_style(el, true);
			else
				page->m_doc->attribute_changed(el, name, old_value, value);

			m_host->relayout();
			return "{}";
		}

		error = "JavaScript is off on this page";
		return std::string();
	}

	std::string backend::dom_call(page_info* page, const std::string& method, const json::value& p, const std::string& params,
	                              std::string& error)
	{
		if(method == "DOM.getDocument")
		{
			auto root = page->m_doc->root();
			if(!root)
			{
				error = "No document";
				return std::string();
			}

			json::writer w;
			w.begin_object().prop("url", page->m_url).key("root");
			write_element(w, root, p["depth"].integer(2));
			w.end_object();
			return w.take();
		}

		if(method == "DOM.getChildren")
		{
			element::ptr el = node(p["nodeId"].integer());
			if(!el)
			{
				error = "Node not found";
				return std::string();
			}

			int depth = p["depth"].integer(0);

			json::writer w;
			w.begin_object().key("children").begin_array();
			for(const auto& c : child_nodes(el))
				write_node(w, c, depth);
			w.end_array().end_object();
			return w.take();
		}

		if(method == "DOM.getChildrenMany")
		{
			// {"children":{"id":[...]}}
			json::writer w;
			w.begin_object().key("children").begin_object();
			for(const auto& v : p["nodeIds"].items)
			{
				int id = v.integer();
				element::ptr el = node(id);
				if(!el) continue;

				w.key(std::to_string(id).c_str()).begin_array();
				for(const auto& c : child_nodes(el))
					write_node(w, c, 0);
				w.end_array();
			}
			w.end_object().end_object();
			return w.take();
		}

		if(method == "DOM.getPath")
		{
			element::ptr el = node(p["nodeId"].integer());

			std::vector<int> path;
			for(auto e = el; e; e = e->parent())
			{
				if(e->is_anonymous()) continue;
				path.push_back(node_id(e));
			}
			std::reverse(path.begin(), path.end());

			json::writer w;
			w.begin_object().key("path").begin_array();
			for(int i : path)
				w.value(i);
			w.end_array().end_object();
			return w.take();
		}

		if(method == "DOM.highlight")
		{
			int id = p["nodeId"].integer();
			if(id != m_highlight)
			{
				m_highlight = id;
				redraw();
			}
			return "{}";
		}

		if(method == "DOM.hideHighlight")
		{
			if(m_highlight && !m_inspect)
			{
				m_highlight = 0;
				redraw();
			}
			return "{}";
		}

		if(method == "DOM.setInspectMode")
		{
			m_inspect = p["enabled"].flag();
			m_highlight = 0;
			redraw();
			return "{}";
		}

		if(method == "DOM.select")
		{
			int id = p["nodeId"].integer();
			std::erase(m_selected, id);
			m_selected.insert(m_selected.begin(), id);
			if(m_selected.size() > 5) m_selected.resize(5);
			return "{}";
		}

		if(method == "DOM.scrollIntoView")
		{
			element::ptr el = node(p["nodeId"].integer());
			while(el && (el->is_text() || el->is_anonymous()) && !el->get_render_item())
				el = el->parent();

			if(el)
			{
				page->m_doc->ensure_layout();
				position pos = el->get_placement();
				html::position view;
				m_host->viewport(view);

				if(pos.y < view.y || pos.bottom() > view.bottom())
				{
					m_host->scroll_to((double) (float) view.x, std::max(0.0, (double) (float) pos.y - (double) (float) view.height / 3));
				}
			}
			return "{}";
		}

		if(method == "DOM.setAttribute" || method == "DOM.removeAttribute" || method == "DOM.setAttributesText" ||
		   method == "DOM.setText" || method == "DOM.getOuterHTML" || method == "DOM.setOuterHTML" || method == "DOM.remove")
		{
			return edit_node(page, method, p, params, error);
		}

		error = "Unknown method " + method;
		return std::string();
	}
} // namespace yurba::html::devtools
