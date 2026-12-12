// Copyright (c) 2018 Ultimaker B.V.
// CuraEngine is released under the terms of the AGPLv3 or higher.

#include "Mold.h"

#include <numbers>
#include <algorithm>
#include <cmath>
#include <limits>

#include "Application.h" //To get settings.
#include "ExtruderTrain.h"
#include "Scene.h"
#include "Slice.h"
#include "geometry/OpenPolyline.h"
#include "geometry/Point2LL.h"
#include "settings/types/Ratio.h"
#include "sliceDataStorage.h"
#include "slicer.h"

namespace cura
{

namespace mold_studio
{
/* All dimensions are integer micrometers (Cura coord_t). The optional settings
 * are deliberately opt-in: ordinary Cura Mold must remain byte-for-byte
 * geometrically equivalent when mold_studio_enabled is absent/false.
 *
 * Experimental layer-geometry extension. It does NOT create independent scene
 * objects/STL files; the slots separate printed regions in G-code.
 */
struct Options
{
    bool enabled = false;
    int parts = 2;
    coord_t split_gap = 500;
    coord_t silicone_gap = 0;
    coord_t tab_extension = 8000;
    coord_t tab_width = 12000;
    int tab_levels = 2;
    coord_t inlet_diameter = 12000;
    coord_t vent_diameter = 2000;
    bool vents = true;
};

template<typename T>
T settingOr(const Settings& settings, const char* key, T fallback)
{
    return settings.has(key, true) ? settings.get<T>(key) : fallback;
}

Options optionsFor(const Mesh& mesh)
{
    Options o;
    const auto& settings = mesh.settings_;
    o.enabled = settingOr<bool>(settings, "mold_studio_enabled", false);
    if (! o.enabled) return o;
    o.parts = std::clamp(settingOr<int>(settings, "mold_studio_parts", 2), 1, 4);
    o.split_gap = std::clamp(settingOr<coord_t>(settings, "mold_studio_split_gap", 500), coord_t(100), coord_t(3000));
    o.silicone_gap = std::clamp(settingOr<coord_t>(settings, "mold_studio_silicone_gap", 0), coord_t(0), coord_t(50000));
    o.tab_extension = std::clamp(settingOr<coord_t>(settings, "mold_studio_tab_extension", 8000), coord_t(2000), coord_t(30000));
    o.tab_width = std::clamp(settingOr<coord_t>(settings, "mold_studio_tab_width", 12000), coord_t(4000), coord_t(40000));
    o.tab_levels = std::clamp(settingOr<int>(settings, "mold_studio_tab_levels", 2), 0, 4);
    o.inlet_diameter = std::clamp(settingOr<coord_t>(settings, "mold_studio_inlet_diameter", 12000), coord_t(2000), coord_t(30000));
    o.vent_diameter = std::clamp(settingOr<coord_t>(settings, "mold_studio_vent_diameter", 2000), coord_t(500), coord_t(6000));
    o.vents = settingOr<bool>(settings, "mold_studio_vents", true);
    return o;
}

struct Bounds
{
    coord_t left = std::numeric_limits<coord_t>::max();
    coord_t right = std::numeric_limits<coord_t>::lowest();
    coord_t bottom = std::numeric_limits<coord_t>::max();
    coord_t top = std::numeric_limits<coord_t>::lowest();

    bool valid() const { return left < right && bottom < top; }
    coord_t midX() const { return left / 2 + right / 2; }
    coord_t midY() const { return bottom / 2 + top / 2; }
};

Bounds boundsOf(const Shape& shape)
{
    Bounds b;
    for (const Polygon& poly : shape)
    {
        for (const Point2LL& p : poly)
        {
            b.left = std::min(b.left, static_cast<coord_t>(p.X));
            b.right = std::max(b.right, static_cast<coord_t>(p.X));
            b.bottom = std::min(b.bottom, static_cast<coord_t>(p.Y));
            b.top = std::max(b.top, static_cast<coord_t>(p.Y));
        }
    }
    return b;
}

Shape rectangle(coord_t x0, coord_t y0, coord_t x1, coord_t y1)
{
    Shape out;
    if (x0 >= x1 || y0 >= y1) return out;
    out.emplace_back(Polygon({ Point2LL(x0, y0), Point2LL(x1, y0),
                               Point2LL(x1, y1), Point2LL(x0, y1) }, false));
    return out;
}

// A tab is an external rectangular ear attached to an outer face of the mold.
// Cutting the slot AFTER adding the ears keeps facing ear surfaces separate.
Shape addTabs(Shape shell, const Bounds& b, const Options& o, int layer_nr, int layer_count)
{
    if (o.parts < 2 || o.tab_levels == 0 || ! b.valid()) return shell;
    const coord_t mid_x = b.midX();
    const coord_t mid_y = b.midY();
    const coord_t tab_half = o.tab_width / 2;
    const coord_t split_half = o.split_gap / 2;

    // Avoid first/last layers: ears are deliberately short in Z, in several
    // bands. Each ear spans at least two slice layers on usual layer heights.
    const int band = std::max(2, layer_count / (o.tab_levels * 5 + 2));
    bool at_tab_level = false;
    for (int i = 1; i <= o.tab_levels; ++i)
    {
        const int anchor = (layer_count * i) / (o.tab_levels + 1);
        if (std::abs(layer_nr - anchor) <= band / 2) at_tab_level = true;
    }
    if (! at_tab_level) return shell;

    // Two exterior ears on opposite sides of the X split, at the front/back.
    shell = shell.unionPolygons(rectangle(mid_x - tab_half, b.bottom - o.tab_extension, mid_x + tab_half, b.bottom + o.tab_width / 3));
    shell = shell.unionPolygons(rectangle(mid_x - tab_half, b.top - o.tab_width / 3, mid_x + tab_half, b.top + o.tab_extension));
    if (o.parts >= 3)
    {
        // For 3 parts only the right half is divided horizontally.
        if (o.parts == 4)
        {
            shell = shell.unionPolygons(rectangle(b.left - o.tab_extension, mid_y - tab_half, b.left + o.tab_width / 3, mid_y + tab_half));
        }
        shell = shell.unionPolygons(rectangle(b.right - o.tab_width / 3, mid_y - tab_half, b.right + o.tab_extension, mid_y + tab_half));
    }
    (void)split_half;
    return shell;
}

Shape splitParts(Shape shell, const Bounds& b, const Options& o)
{
    if (o.parts < 2 || ! b.valid()) return shell;
    const coord_t pad = o.tab_extension + o.tab_width + o.split_gap;
    const coord_t x = b.midX();
    const coord_t y = b.midY();
    Shape cuts = rectangle(x - o.split_gap / 2, b.bottom - pad, x + (o.split_gap + 1) / 2, b.top + pad);
    if (o.parts >= 3)
    {
        cuts = cuts.unionPolygons(rectangle(
            o.parts == 3 ? x : b.left - pad,
            y - o.split_gap / 2, b.right + pad, y + (o.split_gap + 1) / 2));
    }
    return shell.difference(cuts);
}

// Cut a pour inlet from the highest solid mold layers. Its circular projection
// is centred over the master; where the model cavity is already open, the inlet
// naturally merges with it (no redundant plastic is added).
Shape circle(coord_t cx, coord_t cy, coord_t diameter)
{
    Polygon p(false);
    constexpr int sides = 32;
    const double radius = static_cast<double>(diameter) / 2.0;
    for (int i = 0; i < sides; ++i)
    {
        const double a = (2.0 * std::numbers::pi * i) / sides;
        p.push_back(Point2LL(cx + std::llround(radius * std::cos(a)),
                             cy + std::llround(radius * std::sin(a))));
    }
    return Shape(p);
}

// A vent is a short lateral cut through the shell to the outside. This is a
// manually verified STARTING geometry, NOT an automatic trapped-air detector.
// Return the leftmost/rightmost actual contour intersections at the Y level,
// not merely the overall bounding box (which misses concave silhouettes).
bool xExtentsAtY(const Shape& silhouette, coord_t y, coord_t& x_left, coord_t& x_right)
{
    bool found = false;
    for (const Polygon& poly : silhouette)
    {
        const size_t n = poly.size();
        for (size_t i = 0; i < n; ++i)
        {
            const Point2LL& a = poly[i];
            const Point2LL& b = poly[(i + 1) % n];
            if ((a.Y <= y && y < b.Y) || (b.Y <= y && y < a.Y))
            {
                const double t = double(y - a.Y) / double(b.Y - a.Y);
                const coord_t x = static_cast<coord_t>(std::llround(a.X + t * double(b.X - a.X)));
                if (! found)
                {
                    x_left = x_right = x;
                    found = true;
                }
                else
                {
                    x_left = std::min(x_left, x);
                    x_right = std::max(x_right, x);
                }
            }
        }
    }
    return found;
}

Shape cutChannels(Shape shell, const Shape& silhouette, const Bounds& outer,
                  const Options& o, int layer_nr, int layer_count)
{
    const Bounds original = boundsOf(silhouette);
    if (! original.valid() || ! outer.valid()) return shell;
    const int top_bands = std::max(2, layer_count / 30);
    if (layer_nr < layer_count - top_bands) return shell;

    // Upper pour port: projection along the Z axis, open at the top where the
    // casting cavity permits it. Retain classic mold geometry below.
    shell = shell.difference(circle(original.midX(), original.midY(), o.inlet_diameter));

    if (o.vents)
    {
        const coord_t y1 = original.bottom + (original.top - original.bottom) / 3;
        const coord_t y2 = original.bottom + 2 * (original.top - original.bottom) / 3;
        const coord_t r = o.vent_diameter / 2;
        // Intersect the real silhouette, including concave shapes. Extend the
        // passage into the cavity so that the vent is actually connected.
        coord_t left = 0;
        coord_t right = 0;
        if (xExtentsAtY(silhouette, y1, left, right))
        {
            shell = shell.difference(rectangle(outer.left - r, y1 - r, left + 2 * r, y1 + r));
        }
        if (xExtentsAtY(silhouette, y2, left, right))
        {
            shell = shell.difference(rectangle(right - 2 * r, y2 - r, outer.right + r, y2 + r));
        }
    }
    return shell;
}
} // namespace mold_studio


void Mold::process(std::vector<Slicer*>& slicer_list)
{
    Scene& scene = Application::getInstance().current_slice_->scene;
    { // check whether we even need to process molds
        bool has_any_mold = false;
        for (unsigned int mesh_idx = 0; mesh_idx < slicer_list.size(); mesh_idx++)
        {
            Mesh& mesh = scene.current_mesh_group->meshes[mesh_idx];
            if (mesh.settings_.get<bool>("mold_enabled"))
            {
                has_any_mold = true;
                const mold_studio::Options options = mold_studio::optionsFor(mesh);
                mesh.expandXY(mesh.settings_.get<coord_t>("mold_width") + options.silicone_gap);
            }
        }
        if (! has_any_mold)
        {
            return;
        }
    }

    LayerIndex layer_count = 0;
    { // compute layer_count
        for (unsigned int mesh_idx = 0; mesh_idx < slicer_list.size(); mesh_idx++)
        {
            Slicer& slicer = *slicer_list[mesh_idx];
            LayerIndex layer_count_here = slicer.layers.size();
            layer_count = std::max(layer_count, layer_count_here);
        }
    }

    const coord_t layer_height = scene.current_mesh_group->settings.get<coord_t>("layer_height");
    std::vector<Shape> mold_outline_above_per_mesh; // the outer outlines of the layer above without the original model(s) being cut out
    mold_outline_above_per_mesh.resize(slicer_list.size());
    for (int layer_nr = layer_count - 1; layer_nr >= 0; layer_nr--)
    {
        Shape all_original_mold_outlines; // outlines of all models for which to generate a mold (insides of all molds)

        // first generate outlines
        for (unsigned int mesh_idx = 0; mesh_idx < slicer_list.size(); mesh_idx++)
        {
            const Mesh& mesh = scene.current_mesh_group->meshes[mesh_idx];
            Slicer& slicer = *slicer_list[mesh_idx];
            if (! mesh.settings_.get<bool>("mold_enabled") || layer_nr >= static_cast<int>(slicer.layers.size()))
            {
                continue;
            }
            coord_t width = mesh.settings_.get<coord_t>("mold_width") + mold_studio::optionsFor(mesh).silicone_gap;
            coord_t open_polyline_width = mesh.settings_.get<coord_t>("wall_line_width_0");
            if (layer_nr == 0)
            {
                const ExtruderTrain& train_wall_0 = mesh.settings_.get<ExtruderTrain&>("wall_0_extruder_nr");
                open_polyline_width *= train_wall_0.settings_.get<Ratio>("initial_layer_line_width_factor");
            }
            const AngleDegrees angle = mesh.settings_.get<AngleDegrees>("mold_angle");
            const coord_t roof_height = mesh.settings_.get<coord_t>("mold_roof_height");

            const coord_t inset = tan(angle / 180 * std::numbers::pi) * layer_height;
            const size_t roof_layer_count = roof_height / layer_height;


            SlicerLayer& layer = slicer.layers[layer_nr];
            Shape model_outlines = layer.polygons_.unionPolygons(layer.open_polylines_.offset(open_polyline_width / 2));
            layer.open_polylines_.clear();
            all_original_mold_outlines.push_back(model_outlines);

            if (angle >= 90)
            {
                layer.polygons_ = model_outlines.offset(width, ClipperLib::jtRound);
            }
            else
            {
                Shape& mold_outline_above = mold_outline_above_per_mesh[mesh_idx]; // the outside of the mold on the layer above
                layer.polygons_ = mold_outline_above.offset(-inset).unionPolygons(model_outlines.offset(width, ClipperLib::jtRound));
            }

            // add roofs
            if (roof_layer_count > 0 && layer_nr > 0)
            {
                LayerIndex layer_nr_below = std::max(0, static_cast<int>(layer_nr - roof_layer_count));
                Shape roofs = slicer.layers[layer_nr_below].polygons_.offset(width, ClipperLib::jtRound); // TODO: don't compute offset twice!
                layer.polygons_ = layer.polygons_.unionPolygons(roofs);
            }

            mold_outline_above_per_mesh[mesh_idx] = layer.polygons_;
        }
        all_original_mold_outlines = all_original_mold_outlines.unionPolygons();
        const mold_studio::Bounds original_bounds = mold_studio::boundsOf(all_original_mold_outlines);

        // cut out molds from all objects after generating mold outlines for all objects so that molds won't overlap into the casting cutout of another mold

        // carve molds out of all other models
        for (unsigned int mesh_idx = 0; mesh_idx < slicer_list.size(); mesh_idx++)
        {
            const Mesh& mesh = scene.current_mesh_group->meshes[mesh_idx];
            if (! mesh.settings_.get<bool>("mold_enabled"))
            {
                continue; // only cut original models out of all molds
            }
            Slicer& slicer = *slicer_list[mesh_idx];
            SlicerLayer& layer = slicer.layers[layer_nr];
            layer.polygons_ = layer.polygons_.difference(all_original_mold_outlines);

            const mold_studio::Options mold_studio_options = mold_studio::optionsFor(mesh);
            if (mold_studio_options.enabled)
            {
                const mold_studio::Bounds exterior = mold_studio::boundsOf(layer.polygons_);
                if (exterior.valid())
                {
                    // For silicone tooling create extra clearance around the
                    // master, before applying the split/tooling details.
                    if (mold_studio_options.silicone_gap > 0)
                    {
                        layer.polygons_ = layer.polygons_.difference(
                            all_original_mold_outlines.offset(mold_studio_options.silicone_gap, ClipperLib::jtRound));
                    }
                    layer.polygons_ = mold_studio::addTabs(
                        std::move(layer.polygons_), exterior, mold_studio_options, layer_nr, layer_count);
                    layer.polygons_ = mold_studio::cutChannels(
                        std::move(layer.polygons_), all_original_mold_outlines, exterior, mold_studio_options, layer_nr, layer_count);
                    layer.polygons_ = mold_studio::splitParts(
                        std::move(layer.polygons_), exterior, mold_studio_options);
                }
            }
        }
    }
}


} // namespace cura
