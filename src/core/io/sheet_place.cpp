// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "sheet_place.hpp"

#include <algorithm>
#include <map>

namespace musacad::core::io {

void place_on_sheet(Document& doc, std::uint8_t space, double mm, Vec2 origin) {
    const auto at = [&](Vec2& p) { p = p * mm + origin; };
    const auto all = [&](std::vector<Vec2>& v) { std::for_each(v.begin(), v.end(), at); };
    const auto each = [&](auto& objects, auto&& place) {
        for (auto& o : objects) {
            if (o.props.space() == space) {
                place(o);
            }
        }
    };
    const auto text = [&](DocText& t) {
        at(t.pos);
        at(t.align);
        t.height *= mm;
    };
    const auto block = [&](MTextBlock& b) {
        at(b.pos);
        b.height *= mm;
        b.width *= mm;
        b.column_gutter *= mm;
        b.column_height *= mm;
    };
    // A dimension on the sheet still says what it said, at the size it had: in a style that
    // measures in the layout's own units.
    std::map<std::uint16_t, std::uint16_t> styles;
    const auto own_style = [&](std::uint16_t style) -> std::uint16_t {
        if (mm == 1.0 || style >= doc.dimstyles.size()) {
            return style;
        }
        const auto [it, added] = styles.try_emplace(style, style);
        if (added && doc.dimstyles.size() < 0xFFFF) {
            DimStyle s = doc.dimstyles[style];
            const std::string base = s.name + " (sheet)";
            s.name = base;
            const auto taken = [&] {
                return std::any_of(doc.dimstyles.begin(), doc.dimstyles.end(), [&](const DimStyle& d) { return d.name == s.name; });
            };
            for (int n = 2; taken(); ++n) {
                s.name = base + " " + std::to_string(n);
            }
            s.linear_factor /= mm;
            for (double* size : {&s.text_height, &s.arrow_size, &s.ext_offset, &s.ext_extension}) {
                *size *= mm;
            }
            it->second = static_cast<std::uint16_t>(doc.dimstyles.size());
            doc.dimstyles.push_back(std::move(s));
        }
        return it->second;
    };

    const auto styled = [&](auto& o) {
        o.overrides.text_height *= mm;
        o.overrides.arrow_size *= mm;
        o.style = own_style(o.style);
    };

    each(doc.points, [&](DocPoint& o) { at(o.p); });
    each(doc.xlines, [&](DocXline& o) { at(o.base); });
    each(doc.ellipses, [&](DocEllipse& o) {
        at(o.center);
        o.major = o.major * mm;
    });
    each(doc.lines, [&](DocLine& o) {
        at(o.a);
        at(o.b);
        o.celtscale *= mm;
    });
    each(doc.circles, [&](DocCircle& o) {
        at(o.center);
        o.radius *= mm;
        o.celtscale *= mm;
    });
    each(doc.arcs, [&](DocArc& o) {
        at(o.center);
        o.radius *= mm;
        o.celtscale *= mm;
    });
    each(doc.polylines, [&](DocPolyline& o) {
        all(o.points);
        all(o.frame);
        for (double& w : o.widths) {
            w *= mm;
        }
        o.celtscale *= mm;
    });
    each(doc.splines, [&](DocSpline& o) {
        all(o.control_points);
        all(o.fit.points);
    });
    each(doc.texts, text);
    for (DocAttDef& o : doc.attdefs) {
        if (o.text.props.space() == space) {
            text(o.text);
        }
    }
    each(doc.dims, [&](DocDim& o) {
        at(o.a);
        at(o.b);
        at(o.line_pt);
        at(o.origin);
        all(o.breaks);
        o.text_offset = o.text_offset * mm;
        if (o.type == static_cast<std::uint8_t>(DimType::Angular) && o.aux > 0.0) {
            o.aux *= mm; // the arc's radius
        }
        styled(o);
    });
    each(doc.leaders, [&](DocLeader& o) {
        at(o.tip);
        at(o.knee);
        o.text_height *= mm;
        styled(o);
    });
    each(doc.mtexts, [&](DocMText& o) { block(o.block); });
    each(doc.mleaders, [&](DocMLeader& o) {
        all(o.vertices);
        all(o.extra_tips);
        block(o.block);
        styled(o);
    });
    each(doc.hatches, [&](DocHatch& o) {
        for (std::vector<Vec2>& loop : o.loops) {
            all(loop);
        }
        at(o.pattern_origin);
        o.pattern_scale *= mm;
    });
    each(doc.fcfs, [&](DocFcf& o) {
        at(o.pos);
        styled(o);
    });
    each(doc.datums, [&](DocDatum& o) {
        at(o.tip);
        at(o.pos);
        styled(o);
    });
    each(doc.images, [&](DocImage& o) {
        at(o.pos);
        o.width *= mm;
        o.height *= mm;
    });
    each(doc.viewports, [&](DocViewport& o) {
        at(o.center);
        o.width *= mm;
        o.height *= mm;
        o.scale *= mm; // paper millimetres per model unit
        for (Vec2& p : o.shape.points) {
            p = p * mm; // from its centre
        }
    });
    each(doc.tables, [&](DocTable& o) {
        at(o.pos);
        for (double& w : o.col_widths) {
            w *= mm;
        }
        for (double& h : o.row_heights) {
            h *= mm;
        }
    });
    each(doc.mlines, [&](DocMLine& o) {
        all(o.vertices);
        o.scale *= mm;
        for (auto& segment : o.breaks) {
            for (auto& element : segment) {
                for (double& gap : element) {
                    gap *= mm;
                }
            }
        }
    });
    each(doc.inserts, [&](DocInsert& o) {
        at(o.pos);
        o.scale_x *= mm;
        o.scale_y *= mm;
        if (o.clip) {
            all(o.clip->boundary);
        }
    });
}

} // namespace musacad::core::io
