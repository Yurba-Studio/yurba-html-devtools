#include <yurba/html/devtools/devtools.h>
#include <dwrite_3.h>
#include <yurba/display/draw.h>
#include <yurba/html/codec.h>
#include <yurba/html/render_item.h>
#include "devtools_internal.h"
#include <algorithm>
#include <cmath>
#include <functional>

using namespace yurba::html;
namespace draw = yurba::display::draw;

namespace yurba::html::devtools
{
	Microsoft::WRL::ComPtr<IDWriteTextFormat> host::overlay_font(float size)
	{
		Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
		if(IDWriteFactory5* dw = yurba::display::draw::dwrite_factory())
		{
			dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
			                     size, L"", &format);
		}

		return format;
	}

	void backend::redraw()
	{
		if(m_overlay_drawn.right > m_overlay_drawn.left)
		{
			// the old drawing scrolled with the content
			POINT scroll = m_host->scroll_position();
			OffsetRect(&m_overlay_drawn, m_overlay_scroll.x - scroll.x, m_overlay_scroll.y - scroll.y);
			m_host->redraw(&m_overlay_drawn);
		}

		SetRectEmpty(&m_overlay_drawn);

		element::ptr el = node(m_highlight);
		if(!el) return;

		bool first = true;
		position box;
		auto add = [&](const position& p)
		{
			if(first)
			{
				box = p;
				first = false;
				return;
			}
			pixel_t r = std::max(box.right(), p.right());
			pixel_t b = std::max(box.bottom(), p.bottom());
			box.x = std::min(box.x, p.x);
			box.y = std::min(box.y, p.y);
			box.width = r - box.x;
			box.height = b - box.y;
		};

		std::function<void(const element::ptr&)> visit = [&](const element::ptr& e)
		{
			e->run_on_renderers(
				[&](const std::shared_ptr<render_item>& r)
				{
					position p = r->get_placement();
					const margins& m = r->get_margins();
					const margins& pd = r->get_paddings();
					const margins& b = r->get_borders();
					add(position(p.x - pd.left - b.left - std::max(0_px, m.left), p.y - pd.top - b.top - std::max(0_px, m.top),
				                 p.width + pd.width() + b.width() + std::max(0_px, m.left) + std::max(0_px, m.right),
				                 p.height + pd.height() + b.height() + std::max(0_px, m.top) + std::max(0_px, m.bottom)));
					return true;
				});

			for(const auto& child : e->children())
				visit(child);
		};

		visit(el->is_text() && el->parent() ? el->parent() : el);
		if(first)
		{
			m_host->redraw(nullptr);
			return;
		}

		// room for the label
		box.x -= 4_px;
		box.y -= 40_px;
		box.width = std::max(box.width + 8_px, 720_px);
		box.height += 80_px;

		m_host->redraw_box(box);
	}

	namespace
	{
		element::ptr element_at(page_info* page, pixel_t x, pixel_t y, pixel_t cx, pixel_t cy)
		{
			if(!page || !page->m_doc) return nullptr;
			auto root = page->m_doc->root_render();
			if(!root) return nullptr;

			auto el = root->get_element_by_point(x, y, cx, cy, nullptr);
			while(el && (el->is_text() || el->is_anonymous() || el->tag() == __tag_before_ || el->tag() == __tag_after_ ||
			             el->tag() == __tag_field_text_ || el->tag() == __tag_placeholder_ || el->tag() == __tag_slider_track_ ||
			             el->tag() == __tag_slider_gap_ || el->tag() == __tag_slider_thumb_ || el->tag() == __tag_meter_inner_ ||
			             el->tag() == __tag_meter_bar_ || el->tag() == __tag_meter_value_ || el->tag() == __tag_meter_native_bar_ ||
			             el->tag() == __tag_meter_native_value_))
			{
				el = el->parent();
			}

			return el;
		}

		// CSS px through the element's and ancestors' transforms, then scale and scroll
		draw::matrix css_to_device_of(const element::ptr& el, double scale, int scroll_x, int scroll_y)
		{
			draw::matrix tm;
			for(element::ptr e = el; e; e = e->parent())
			{
				const auto& t = e->css().get_transform();
				if(t.empty() || e->is_text() || e->css().get_display() == display_inline) continue;

				auto er = e->get_render_item();
				if(!er) continue;

				position box = er->get_placement();
				box += er->get_paddings();
				box += er->get_borders();

				double ox = (double) (box.x + e->css().get_transform_origin_x().calc_percent(box.width));
				double oy = (double) (box.y + e->css().get_transform_origin_y().calc_percent(box.height));

				transform_matrix m = transform_matrix::translate(ox, oy) * transform_to_matrix(t, box.width, box.height) *
				                     transform_matrix::translate(-ox, -oy);
				const draw::matrix dm = {(float) m.a, (float) m.b, (float) m.c, (float) m.d, (float) m.e, (float) m.f};

				// inner transform first, then the ancestors'
				tm = tm * dm;
			}

			return tm *
			       (draw::matrix::scale((float) scale, (float) scale) * draw::matrix::translation((float) -scroll_x, (float) -scroll_y));
		}

		draw::rect dev_rect(float x, float y, float w, float h)
		{
			return draw::rect{x, y, x + w, y + h};
		}

		draw::rect device_bounds(const draw::matrix& css_to_device, const draw::rect& r)
		{
			const draw::point pts[4] = {{r.left, r.top}, {r.right, r.top}, {r.right, r.bottom}, {r.left, r.bottom}};

			draw::rect out = {};
			for(int i = 0; i < 4; i++)
			{
				const draw::point q = {pts[i].x * css_to_device.m11 + pts[i].y * css_to_device.m21 + css_to_device.dx,
				                       pts[i].x * css_to_device.m12 + pts[i].y * css_to_device.m22 + css_to_device.dy};
				if(i == 0) out = {q.x, q.y, q.x, q.y};

				out.left = std::min(out.left, q.x);
				out.top = std::min(out.top, q.y);
				out.right = std::max(out.right, q.x);
				out.bottom = std::max(out.bottom, q.y);
			}

			return out;
		}

		struct highlight_box
		{
				draw::rect label_box = {};
				draw::rect overlay_area = {}; // union of everything filled
				float box_w = 0;
				float box_h = 0;
				bool have_box = false;
		};

		draw::paint content_paint()
		{
			return draw::paint::of({111 / 255.f, 168 / 255.f, 220 / 255.f, 0.66f});
		}

		void ring(draw::context& dc, const draw::rect& outer, const draw::rect& inner, const draw::paint& brush)
		{
			if(outer.right <= outer.left || outer.bottom <= outer.top) return;

			draw::rect in = inner;
			in.left = std::clamp(in.left, outer.left, outer.right);
			in.right = std::clamp(in.right, in.left, outer.right);
			in.top = std::clamp(in.top, outer.top, outer.bottom);
			in.bottom = std::clamp(in.bottom, in.top, outer.bottom);

			if(in.top > outer.top) dc.fill_rect({outer.left, outer.top, outer.right, in.top}, brush);
			if(outer.bottom > in.bottom) dc.fill_rect({outer.left, in.bottom, outer.right, outer.bottom}, brush);
			if(in.left > outer.left) dc.fill_rect({outer.left, in.top, in.left, in.bottom}, brush);
			if(outer.right > in.right) dc.fill_rect({in.right, in.top, outer.right, in.bottom}, brush);
		}

		highlight_box fill_box_model(draw::context& dc, const element::ptr& el)
		{
			const draw::paint padding = draw::paint::of({147 / 255.f, 196 / 255.f, 125 / 255.f, 0.55f});
			const draw::paint border = draw::paint::of({255 / 255.f, 229 / 255.f, 153 / 255.f, 0.66f});
			const draw::paint margin = draw::paint::of({246 / 255.f, 178 / 255.f, 107 / 255.f, 0.66f});

			auto ri = el->get_render_item();
			position pos = ri->get_placement();
			const margins& m = ri->get_margins();
			const margins& p = ri->get_paddings();
			const margins& b = ri->get_borders();

			float cx = (float) pos.x;
			float cy = (float) pos.y;
			float cw = (float) pos.width;
			float ch = (float) pos.height;
			draw::rect c = dev_rect(cx, cy, cw, ch);
			draw::rect pr = dev_rect(cx - (float) p.left, cy - (float) p.top, cw + (float) p.width(), ch + (float) p.height());

			float bx = cx - (float) p.left - (float) b.left;
			float by = cy - (float) p.top - (float) b.top;
			float box_w = cw + (float) p.width() + (float) b.width();
			float box_h = ch + (float) p.height() + (float) b.height();
			draw::rect br = dev_rect(bx, by, box_w, box_h);
			draw::rect mr = dev_rect(bx - std::max(0.f, (float) m.left), by - std::max(0.f, (float) m.top),
			                         box_w + std::max(0.f, (float) m.left) + std::max(0.f, (float) m.right),
			                         box_h + std::max(0.f, (float) m.top) + std::max(0.f, (float) m.bottom));

			dc.fill_rect(c, content_paint());
			ring(dc, pr, c, padding);
			ring(dc, br, pr, border);
			ring(dc, mr, br, margin);

			return {br, mr, box_w, box_h, true};
		}

		// a text run is several elements: el and the text pieces after it
		std::vector<element::ptr> run_parts(const element::ptr& el)
		{
			std::vector<element::ptr> parts{el};

			if(el->is_text())
			{
				if(auto parent = el->parent())
				{
					bool found = false;
					for(const auto& c : parent->children())
					{
						if(c == el)
						{
							found = true;
							continue;
						}
						if(!found) continue;
						if(!c->is_text() || c->script_data()) break;

						parts.push_back(c);
					}
				}
			}

			return parts;
		}

		highlight_box fill_fragments(draw::context& dc, const element::ptr& el)
		{
			const draw::paint content = content_paint();
			highlight_box box;

			std::function<void(const element::ptr&)> visit = [&](const element::ptr& e)
			{
				e->run_on_renderers(
					[&](const std::shared_ptr<render_item>& r)
					{
						position p = r->get_placement();
						float x = (float) (p.x - r->get_paddings().left - r->get_borders().left);
						float y = (float) (p.y - r->get_paddings().top - r->get_borders().top);
						float w = (float) (p.width + r->get_paddings().width() + r->get_borders().width());
						float h = (float) (p.height + r->get_paddings().height() + r->get_borders().height());
						draw::rect rc = dev_rect(x, y, w, h);
						dc.fill_rect(rc, content);

						if(!box.have_box)
						{
							box.label_box = rc;
							box.have_box = true;
						}
						else
						{
							box.label_box.left = std::min(box.label_box.left, rc.left);
							box.label_box.top = std::min(box.label_box.top, rc.top);
							box.label_box.right = std::max(box.label_box.right, rc.right);
							box.label_box.bottom = std::max(box.label_box.bottom, rc.bottom);
						}

						return true;
					});

				if(!e->is_text())
				{
					for(const auto& child : e->children())
						visit(child);
				}
			};

			for(const auto& part : run_parts(el))
				visit(part);

			box.box_w = box.label_box.right - box.label_box.left;
			box.box_h = box.label_box.bottom - box.label_box.top;
			return box;
		}

		// name and size next to the box, in device px; false if there is no font to draw them with
		bool draw_label(draw::context& dc, host& h, const element::ptr& el, const highlight_box& box, double scale, float width,
		                float height, draw::rect& label)
		{
			std::string name = el->is_text() ? std::string("#text") : short_name(el);
			if(name.size() > 80) name = name.substr(0, 80) + "\xE2\x80\xA6";

			char size_buf[64];
			snprintf(size_buf, sizeof(size_buf), "%g \xC3\x97 %g", std::round(box.box_w * 100) / 100, std::round(box.box_h * 100) / 100);

			std::wstring wname = html::codec::utf8_to_wide(name);
			std::wstring wsize = html::codec::utf8_to_wide(size_buf);

			IDWriteFactory5* dw = yurba::display::draw::dwrite_factory();
			Microsoft::WRL::ComPtr<IDWriteTextFormat> format = h.overlay_font((float) (12 * scale));
			if(!dw || !format) return false;

			Microsoft::WRL::ComPtr<IDWriteTextLayout> name_layout;
			Microsoft::WRL::ComPtr<IDWriteTextLayout> size_layout;
			dw->CreateTextLayout(wname.c_str(), (UINT32) wname.size(), format.Get(), 4000, 200, &name_layout);
			dw->CreateTextLayout(wsize.c_str(), (UINT32) wsize.size(), format.Get(), 4000, 200, &size_layout);
			if(!name_layout || !size_layout) return false;

			h.overlay_font_fallback(name_layout.Get());
			h.overlay_font_fallback(size_layout.Get());

			DWRITE_TEXT_METRICS nm = {};
			DWRITE_TEXT_METRICS sm = {};
			name_layout->GetMetrics(&nm);
			size_layout->GetMetrics(&sm);

			float pad = (float) (6 * scale);
			float gap = (float) (8 * scale);
			float lw = nm.widthIncludingTrailingWhitespace + gap + sm.widthIncludingTrailingWhitespace + pad * 2;
			float lh = std::max(nm.height, sm.height) + pad;

			float lx = std::clamp(box.label_box.left, 0.f, std::max(0.f, width - lw));
			float ly = box.label_box.top - lh - (float) (4 * scale);
			if(ly < 0) ly = box.label_box.bottom + (float) (4 * scale);
			if(ly + lh > height) ly = std::max(0.f, box.label_box.top + (float) (4 * scale));

			label = {lx, ly, lx + lw, ly + lh};
			const float radius = (float) (3 * scale);
			dc.fill_rounded_rect(label, radius, radius, draw::paint::of({1, 1, 1, 1}));
			dc.stroke_rounded_rect(label, radius, radius, draw::paint::of({0, 0, 0, 0.25f}), 1.0f);

			dc.draw_text_layout({lx + pad, ly + pad / 2}, name_layout.Get(),
			                    draw::paint::of({0x88 / 255.f, 0x12 / 255.f, 0x80 / 255.f, 1}));
			dc.draw_text_layout({lx + pad + nm.widthIncludingTrailingWhitespace + gap, ly + pad / 2}, size_layout.Get(),
			                    draw::paint::of({0x55 / 255.f, 0x55 / 255.f, 0x55 / 255.f, 1}));
			return true;
		}
	} // namespace

	void backend::inspect_hover(pixel_t x, pixel_t y, pixel_t cx, pixel_t cy)
	{
		page_info* page = get_page();
		int id = node_id(element_at(page, x, y, cx, cy));
		if(id == m_highlight) return;

		m_highlight = id;
		redraw();
		event("DOM.hovered", "{\"nodeId\":" + std::to_string(id) + "}");
	}

	void backend::inspect_pick(pixel_t x, pixel_t y, pixel_t cx, pixel_t cy)
	{
		page_info* page = get_page();
		int id = node_id(element_at(page, x, y, cx, cy));

		m_inspect = false;
		m_highlight = 0;
		redraw();

		if(id) event("DOM.inspect", "{\"nodeId\":" + std::to_string(id) + "}");
		event("DOM.inspectModeCanceled", "{}");
	}

	void backend::draw_overlay(draw::context& dc, double scale, int scroll_x, int scroll_y, float width, float height)
	{
		element::ptr el = node(m_highlight);
		if(!el) return;

		const draw::matrix css_to_device = css_to_device_of(el, scale, scroll_x, scroll_y);
		dc.set_transform(css_to_device);

		auto ri = el->get_render_item();
		bool inline_box =
			!ri || el->is_text() || el->css().get_display() == display_inline || el->css().get_display() == display_inline_text;
		highlight_box box = inline_box ? fill_fragments(dc, el) : fill_box_model(dc, el);

		// device px from here on
		dc.set_transform({});
		if(!box.have_box) return;

		box.label_box = device_bounds(css_to_device, box.label_box);
		box.overlay_area = inline_box ? box.label_box : device_bounds(css_to_device, box.overlay_area);

		draw::rect label = {};
		if(!draw_label(dc, *m_host, el, box, scale, width, height, label)) return;

		RECT drawn = {(LONG) std::floor(std::min(label.left, box.overlay_area.left)) - 2,
		              (LONG) std::floor(std::min(label.top, box.overlay_area.top)) - 2,
		              (LONG) std::ceil(std::max(label.right, box.overlay_area.right)) + 2,
		              (LONG) std::ceil(std::max(label.bottom, box.overlay_area.bottom)) + 2};
		UnionRect(&m_overlay_drawn, &m_overlay_drawn, &drawn);
		m_overlay_scroll = {scroll_x, scroll_y};
	}
} // namespace yurba::html::devtools
