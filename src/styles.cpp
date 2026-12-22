#include <yurba/html/devtools/devtools.h>
#include <yurba/html/json.h>
#include <yurba/html/render_item.h>
#include <yurba/html/css_parser.h>
#include "devtools_internal.h"
#include <algorithm>
#include <cmath>
#include <set>

using namespace yurba::html;

namespace yurba::html::devtools
{
	namespace
	{
		template<class A>
		std::string pick(const A& values, int index)
		{
			return index >= 0 && index < (int) values.size() ? std::string(values[index]) : std::string();
		}

		std::string px(float v)
		{
			char buf[32];
			snprintf(buf, sizeof(buf), "%gpx", std::round(v * 100) / 100);
			return buf;
		}

		std::string color_text(const web_color& c)
		{
			char buf[64];
			if(c.alpha == 255)
				snprintf(buf, sizeof(buf), "rgb(%d, %d, %d)", c.red, c.green, c.blue);
			else
				snprintf(buf, sizeof(buf), "rgba(%d, %d, %d, %g)", c.red, c.green, c.blue, std::round(c.alpha / 255.0 * 1000) / 1000);

			return buf;
		}

		void write_decls(json::writer& w, const declaration_source_list& decls)
		{
			w.begin_array();
			for(const auto& d : decls)
			{
				w.begin_object().prop("name", d.name).prop("value", d.value);
				if(d.important) w.prop("important", true);
				w.end_object();
			}
			w.end_array();
		}
	} // namespace

	int backend::rule_id(const css_selector::ptr& sel)
	{
		const rule_source* key = sel->source().get();
		auto it = m_rule_ids.find(key);
		if(it != m_rule_ids.end())
		{
			auto known = m_rules[it->second - 1].source.lock();
			if(known.get() == key) return it->second;
		}

		m_rules.push_back({sel->source(), sel->rule_style()});
		int id = (int) m_rules.size();
		m_rule_ids[key] = id;
		return id;
	}

	void backend::write_rules(json::writer& w, const element::ptr& el, bool with_ua)
	{
		struct item
		{
				const css_selector::ptr* sel;
				int rank;
				int index;
		};

		std::vector<item> items;
		std::set<const rule_source*> seen;
		int index = 0;
		for(const auto& us : el->used_styles())
		{
			index++;
			if(!us.m_used || !us.m_selector || !us.m_selector->source()) continue;

			const auto& src = us.m_selector->source();
			if(!with_ua && src->origin == cascade_origin_ua) continue;
			if(!seen.insert(src.get()).second) continue;

			items.push_back({&us.m_selector, us.m_selector->rule_style() ? us.m_selector->rule_style()->cascade_rank() : 0, index});
		}

		std::stable_sort(items.begin(), items.end(),
		                 [](const item& a, const item& b)
		                 {
							 if(a.rank != b.rank) return a.rank > b.rank;
							 return a.index > b.index;
						 });

		w.begin_array();
		for(const auto& it : items)
		{
			const auto& sel = *it.sel;
			const rule_source& src = *sel->source();

			w.begin_object().prop("ruleId", rule_id(sel)).prop("selector", src.selector()).prop("url", src.url());
			if(!src.media().empty()) w.prop("media", src.media());
			w.prop("origin", src.origin == cascade_origin_ua ? "ua" : src.origin == cascade_origin_user ? "user" : "author");
			w.key("decls");
			write_decls(w, src.declarations());
			w.end_object();
		}
		w.end_array();
	}

	void backend::write_computed(json::writer& w, const element::ptr& el)
	{
		const css_properties& css = el->css();
		w.begin_array();
		auto add = [&](const char* name, const std::string& value)
		{
			w.begin_array().value(name).value(value).end_array();
		};

		std::string display = pick(style_display_strings, css.get_display());
		add("display", display == "inline-text" ? "inline" : display);
		add("position", pick(element_position_strings, css.get_position()));
		add("float", pick(element_float_strings, css.get_float()));
		add("box-sizing", pick(box_sizing_strings, css.get_box_sizing()));
		add("visibility", pick(visibility_strings, css.get_visibility()));
		add("overflow", pick(overflow_strings, css.get_overflow()));
		add("color", color_text(css.get_color()));
		add("background-color", color_text(css.get_bg().m_color));
		add("font-family", css.get_font_family());
		add("font-size", px((float) css.get_font_size()));

		const css_length& weight = css.get_font_weight();
		add("font-weight", weight.is_predefined() ? (weight.predef() == font_weight_bold || weight.predef() == font_weight_bolder ? "700"
		                                             : weight.predef() == font_weight_lighter                                     ? "100"
		                                                                                                                          : "400")
		                                          : std::to_string((int) weight.val()));

		add("font-style", pick(font_style_strings, css.get_font_style()));
		add("line-height", px((float) css.line_height().computed_value));
		add("text-align", pick(text_align_strings, css.get_text_align_keyword()));
		add("white-space", pick(white_space_strings, css.get_white_space()));

		char buf[32];
		snprintf(buf, sizeof(buf), "%g", css.get_opacity());
		add("opacity", buf);

		add("z-index",
		    css.get_z_index() == 0 && css.get_position() == element_position_static ? "auto" : std::to_string(css.get_z_index()));
		add("cursor", css.get_cursor().empty() ? "auto" : css.get_cursor());

		if(auto ri = el->get_render_item())
		{
			position pos = ri->get_placement();
			add("width", px((float) pos.width));
			add("height", px((float) pos.height));

			const margins& m = ri->get_margins();
			const margins& p = ri->get_paddings();
			const margins& b = ri->get_borders();

			add("margin-top", px((float) m.top));
			add("margin-right", px((float) m.right));
			add("margin-bottom", px((float) m.bottom));
			add("margin-left", px((float) m.left));

			add("padding-top", px((float) p.top));
			add("padding-right", px((float) p.right));
			add("padding-bottom", px((float) p.bottom));
			add("padding-left", px((float) p.left));

			add("border-top-width", px((float) b.top));
			add("border-right-width", px((float) b.right));
			add("border-bottom-width", px((float) b.bottom));
			add("border-left-width", px((float) b.left));
		}

		w.end_array();
	}

	void backend::write_box(json::writer& w, const element::ptr& el)
	{
		auto ri = el->get_render_item();
		if(!ri)
		{
			w.null();
			return;
		}

		position pos = ri->get_placement();

		auto sides = [&](const char* name, const margins& m)
		{
			w.key(name).begin_array().value((float) m.top).value((float) m.right).value((float) m.bottom).value((float) m.left).end_array();
		};

		w.begin_object()
			.prop("x", (float) pos.x)
			.prop("y", (float) pos.y)
			.prop("width", (float) pos.width)
			.prop("height", (float) pos.height);
		sides("margin", ri->get_margins());
		sides("padding", ri->get_paddings());
		sides("border", ri->get_borders());
		w.prop("position", pick(element_position_strings, el->css().get_position()));
		w.end_object();
	}

	void backend::write_styles(json::writer& w, page_info* page, const element::ptr& node_el)
	{
		element::ptr el = node_el;
		while(el && (el->is_text() || el->is_anonymous()))
			el = el->parent();

		w.begin_object();
		if(!el)
		{
			w.end_object();
			return;
		}

		if(page->m_doc)
		{
			page->m_doc->ensure_layout();
			page->m_doc->ensure_hidden_style(el);
		}

		w.prop("nodeId", node_id(el)).prop("name", short_name(el));

		auto write_inline = [&](const element::ptr& e)
		{
			if(const char* st = e->get_attr("style"))
			{
				w.key("inline").begin_object().prop("text", st).key("decls");
				write_decls(w, parse_declarations_source(st));
				w.end_object();
			}
		};

		write_inline(el);
		w.key("rules");
		write_rules(w, el, true);

		w.key("inherited").begin_array();
		for(auto p = el->parent(); p; p = p->parent())
		{
			if(p->is_anonymous()) continue;

			w.begin_object().prop("nodeId", node_id(p)).prop("name", short_name(p));
			write_inline(p);
			w.key("rules");
			write_rules(w, p, true);
			w.end_object();
		}
		w.end_array();

		w.key("computed");
		write_computed(w, el);
		w.key("box");
		write_box(w, el);
		w.end_object();
	}

	bool backend::set_rule_text(page_info* page, int id, const std::string& text, std::string& error)
	{
		if(id <= 0 || id > (int) m_rules.size())
		{
			error = "Rule not found";
			return false;
		}

		auto src = m_rules[id - 1].source.lock();
		auto st = m_rules[id - 1].style.lock();
		if(!src || !st || !page->m_doc)
		{
			error = "The rule no longer exists";
			return false;
		}

		if(src->origin == cascade_origin_ua)
		{
			error = "Browser styles can't be changed";
			return false;
		}

		style fresh;
		fresh.set_cascade_rank(st->cascade_rank());
		declaration_source_list decls;
		fresh.add(normalize(text, f_componentize), src->url(), page->m_doc->container(), &decls);

		*st = fresh;
		src->set_declarations(decls);

		// not a full restyle: that takes seconds on big pages
		page->m_doc->rule_changed(src.get());
		m_host->relayout();
		return true;
	}

	int backend::add_rule(page_info* page, const std::string& selector, const std::string& text, std::string& error)
	{
		if(!page->m_doc || selector.find_first_of("{}") != std::string::npos)
		{
			error = "Invalid selector";
			return 0;
		}

		int sheet = page->m_doc->new_sheet_id();
		std::string css = selector + " {" + text + "}";
		page->m_doc->add_stylesheet(css.c_str(), page->m_base_path.c_str(), nullptr, 0, sheet);

		auto sels = page->m_doc->sheet_selectors(sheet);
		if(sels.empty() || !sels[0]->source())
		{
			page->m_doc->remove_stylesheet(sheet);
			error = "Invalid selector";
			return 0;
		}

		// url() values were already resolved against the page
		sels[0]->source()->set_url("inspector-stylesheet");
		m_host->relayout();
		return rule_id(sels[0]);
	}

	bool backend::set_rule_selector(page_info* page, int id, const std::string& selector, std::string& error)
	{
		if(id <= 0 || id > (int) m_rules.size() || !page->m_doc)
		{
			error = "Rule not found";
			return false;
		}

		auto src = m_rules[id - 1].source.lock();
		if(!src)
		{
			error = "The rule no longer exists";
			return false;
		}

		if(src->origin == cascade_origin_ua)
		{
			error = "Browser styles can't be changed";
			return false;
		}

		if(selector.find_first_of("{}") != std::string::npos || !page->m_doc->set_rule_selector(src.get(), selector))
		{
			error = "Invalid selector";
			return false;
		}

		m_host->relayout();
		return true;
	}

	std::string backend::css_call(page_info* page, const std::string& method, const json::value& p, std::string& error)
	{
		if(method == "CSS.getStyles")
		{
			element::ptr el = node(p["nodeId"].integer());
			if(!el)
			{
				error = "Node not found";
				return std::string();
			}

			json::writer w;
			write_styles(w, page, el);
			return w.take();
		}

		if(method == "CSS.setRuleText")
		{
			if(!set_rule_text(page, p["ruleId"].integer(), p["text"].str(), error)) return std::string();
			return "{}";
		}

		if(method == "CSS.addRule")
		{
			int id = add_rule(page, p["selector"].str(), p["text"].str(), error);
			if(!id) return std::string();
			return "{\"ruleId\":" + std::to_string(id) + "}";
		}

		if(method == "CSS.setRuleSelector")
		{
			if(!set_rule_selector(page, p["ruleId"].integer(), p["selector"].str(), error)) return std::string();
			return "{}";
		}

		if(method == "CSS.setInlineStyle")
		{
			json::writer w;
			w.begin_object().prop("nodeId", p["nodeId"].integer()).prop("name", "style").prop("value", p["text"].str()).end_object();

			if(page->m_js) return agent(page, "setAttribute", w.str(), error);
			element::ptr el = node(p["nodeId"].integer());
			if(!el) return "{}";

			el->set_attr("style", p["text"].str().c_str());
			page->m_doc->refresh_style(el, true);
			m_host->relayout();
			return "{}";
		}

		error = "Unknown method " + method;
		return std::string();
	}
} // namespace yurba::html::devtools
