module;
#include <rstd/macro.hpp>

module vecsvg;
import :content;
import :geometry;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecsvg::detail {
auto StyleOverrides::apply(Style inherited) const -> Style {
    const auto merge_paint = [&](Paint current, Paint specified, Property value, Property opacity) {
        if (has(value)) {
            specified.opacity = current.opacity;
            current = specified;
        }
        if (has(opacity))
            current.opacity = (value == Property::Fill ? values.fill : values.stroke.paint).opacity;
        return current;
    };
    inherited.fill = merge_paint(inherited.fill, values.fill, Property::Fill, Property::FillOpacity);
    inherited.stroke.paint =
        merge_paint(inherited.stroke.paint, values.stroke.paint, Property::Stroke, Property::StrokeOpacity);
    if (has(Property::FillRule))
        inherited.fill_rule = values.fill_rule;
    if (has(Property::StrokeWidth))
        inherited.stroke.width = values.stroke.width;
    if (has(Property::LineCap))
        inherited.stroke.cap = values.stroke.cap;
    if (has(Property::LineJoin))
        inherited.stroke.join = values.stroke.join;
    if (has(Property::MiterLimit))
        inherited.stroke.miter_limit = values.stroke.miter_limit;
    if (has(Property::StrokeDasharray))
        inherited.stroke.dash = values.stroke.dash;
    if (has(Property::StrokeDashoffset))
        inherited.stroke.dash_offset = values.stroke.dash_offset;
    inherited.stroke.non_scaling = has(Property::VectorEffect) && values.stroke.non_scaling;
    if (has(Property::PaintOrder))
        inherited.order = values.order;
    for (unsigned i = 0; i < 3; ++i)
        if (has(Property(unsigned(Property::MarkerStart) + i)))
            inherited.markers[i] = values.markers[i];
    if (has(Property::Color))
        inherited.color = values.color;
    if (has(Property::Visibility))
        inherited.visible = values.visible;
    if (has(Property::ColorInterpolation))
        inherited.interpolation = values.interpolation;
    if (has(Property::FilterInterpolation))
        inherited.filter_interpolation = values.filter_interpolation;
    if (has(Property::ClipRule))
        inherited.clip_rule = values.clip_rule;
    return inherited;
}

auto is_basic_shape(Element element) -> bool {
    switch (element) {
    case Element::Path:
    case Element::Rect:
    case Element::Circle:
    case Element::Ellipse:
    case Element::Line:
    case Element::Polyline:
    case Element::Polygon:
        return true;
    default:
        return false;
    }
}

auto is_container(Element element) -> bool {
    return element == Element::Svg || element == Element::Group || element == Element::Defs ||
           element == Element::Symbol || element == Element::ClipPath || element == Element::Pattern ||
           element == Element::Mask || element == Element::Marker;
}

auto parse_blend(ref<str> value) -> Result<BlendMode, ErrorCode> {
    constexpr ref<str> names[]{
        "normal"_str,      "multiply"_str,   "screen"_str,     "overlay"_str,    "darken"_str,      "lighten"_str,
        "color-dodge"_str, "color-burn"_str, "hard-light"_str, "soft-light"_str, "difference"_str,  "exclusion"_str,
        "hue"_str,         "saturation"_str, "color"_str,      "luminosity"_str, "plus-lighter"_str};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (value == names[i])
            return Ok(BlendMode(i));
    return Err(ErrorCode::Unsupported);
}

namespace {
constexpr usize max_expanded_nodes{32 * 1024};
constexpr usize max_expanded_commands{256 * 1024};
constexpr usize max_clip_nodes{8192};
constexpr usize max_reference_depth{64};

struct References {
    Option<usize> use, clip, mask, filter;
};

auto error(const SourceNode &node, ErrorCode code, ref<str> detail) -> Error {
    return {code, node.position.line, node.position.column, String::make(detail)};
}

auto reference(const ElementIds &ids, const Option<String> &id, const SourceNode &node, ref<str> label)
    -> Result<Option<usize>, Error> {
    if (!id)
        return Ok(Option<usize>{});
    auto target = ids.get(id->as_str());
    if (!target)
        return Err(error(node, ErrorCode::InvalidValue, label));
    return Ok(Some(usize(**target)));
}

auto resolve_references(slice<SourceNode> nodes, const ElementIds &ids) -> Result<Vec<References>, Error> {
    Vec<References> refs;
    refs.reserve(nodes.len());
    for (const auto &node : nodes) {
        const auto use = rstd_try(reference(ids, node.href, node, "use reference target"_str));
        const auto clip = rstd_try(reference(ids, node.clip, node, "clip-path reference target"_str));
        const auto mask = rstd_try(reference(ids, node.mask, node, "mask reference target"_str));
        const auto filter = rstd_try(reference(ids, node.filter, node, "filter reference target"_str));
        if (use) {
            const auto target = nodes[*use].element;
            if (node.element == Element::Pattern ? target != Element::Pattern
                                                 : !is_basic_shape(target) && target != Element::Group &&
                                                       target != Element::Use && target != Element::Symbol)
                return Err(error(node, ErrorCode::Unsupported, "use reference element"_str));
        }
        if (clip && nodes[*clip].element != Element::ClipPath)
            return Err(error(node, ErrorCode::InvalidValue, "clip-path reference element"_str));
        if (mask && nodes[*mask].element != Element::Mask)
            return Err(error(node, ErrorCode::InvalidValue, "mask reference element"_str));
        if (filter && nodes[*filter].element != Element::Filter)
            return Err(error(node, ErrorCode::InvalidValue, "filter reference element"_str));
        refs.push({use, clip, mask, filter});
    }
    for (const auto &node : nodes) {
        if (node.element != Element::ClipPath)
            continue;
        for (const auto child : node.children) {
            const auto target = refs[child].use;
            if (target && !is_basic_shape(nodes[*target].element))
                return Err(error(nodes[child], ErrorCode::Unsupported, "clipPath use reference"_str));
        }
    }
    return Ok(rstd::move(refs));
}

auto validate_references(slice<SourceNode> nodes, slice<References> refs, slice<PaintTarget> paints,
                         slice<usize> markers) -> Result<empty, Error> {
    enum class Mark { New, Open, Done };
    Vec<Mark> marks;
    marks.resize(nodes.len(), Mark::New);
    const auto visit = [&](auto &&self, usize index, usize depth) -> Result<empty, Error> {
        const auto &node = nodes[index];
        if (depth > max_reference_depth)
            return Err(error(node, ErrorCode::Limit, "reference depth"_str));
        if (marks[index] == Mark::Open)
            return Err(error(node, ErrorCode::InvalidValue, "SVG reference cycle"_str));
        if (marks[index] == Mark::Done)
            return Ok(empty{});
        marks[index] = Mark::Open;
        for (const auto child : node.children)
            (void)rstd_try(self(self, child, depth + usize(1)));
        const auto &links = refs[index];
        for (const auto &target : {links.use, links.clip, links.mask, links.filter})
            if (target)
                (void)rstd_try(self(self, *target, depth + usize(1)));
        for (const auto &marker : node.style.values.markers)
            if (marker)
                (void)rstd_try(self(self, markers[*marker], depth + usize(1)));
        for (auto paint : {node.style.values.fill, node.style.values.stroke.paint})
            if (paint.kind == PaintKind::Gradient && paints[paint.gradient].pattern)
                (void)rstd_try(self(self, paints[paint.gradient].index, depth + usize(1)));
        marks[index] = Mark::Done;
        return Ok(empty{});
    };
    for (usize index{}; index < nodes.len(); ++index)
        (void)rstd_try(visit(visit, index, usize()));
    return Ok(empty{});
}

auto valid(Transform value) -> bool {
    return f64(value.a).is_finite() && f64(value.b).is_finite() && f64(value.c).is_finite() &&
           f64(value.d).is_finite() && f64(value.e).is_finite() && f64(value.f).is_finite();
}

auto inverse(Transform value) -> Option<Transform> {
    const auto det = value.a * value.d - value.b * value.c;
    if (det == 0 || !f64(det).is_finite())
        return None();
    Transform result{value.d / det,
                     -value.b / det,
                     -value.c / det,
                     value.a / det,
                     (value.c * value.f - value.d * value.e) / det,
                     (value.b * value.e - value.a * value.f) / det};
    return valid(result) ? Some(result) : Option<Transform>{};
}

auto unite(Rect first, Rect second) -> Rect {
    const auto x = rstd::cmp::min(first.x, second.x);
    const auto y = rstd::cmp::min(first.y, second.y);
    const auto right = rstd::cmp::max(first.x + first.width, second.x + second.width);
    const auto bottom = rstd::cmp::max(first.y + first.height, second.y + second.height);
    return {x, y, right - x, bottom - y};
}

void resolve_current_color(Paint &paint, Option<Color> color) {
    if (paint.kind == PaintKind::CurrentColor && color) {
        paint.kind = PaintKind::Color;
        paint.color = *color;
    }
}

struct Instance {
    usize source;
    Transform world;
};

struct ContextPaint {
    Paint fill, stroke;
};

struct State {
    Transform world;
    Style style;
    Option<Size> viewport;
    bool nested_viewport{};
    Option<ContextPaint> context;
};

struct CachedClip {
    usize index;
    Transform world;
    usize root;
};

struct PatternFields {
    bool transform{}, alignment{}, content{};
};

struct MarkerVertex {
    Point point, incoming, outgoing;
};

auto difference(Point to, Point from) -> Point { return {to.x - from.x, to.y - from.y}; }
auto has_direction(Point point) -> bool { return point.x != 0 || point.y != 0; }

auto tangent(Point origin, Point first, Point second, Point third) -> Point {
    for (auto point : {first, second, third}) {
        const auto direction = difference(point, origin);
        if (has_direction(direction))
            return direction;
    }
    return {};
}

auto marker_vertices(slice<PathCommand> path) -> Vec<MarkerVertex> {
    Vec<MarkerVertex> vertices;
    Point pen{}, from{};
    usize subpath;
    auto complete = [&] {
        auto next = Point{};
        for (auto i = vertices.len(); i > subpath;) {
            auto &vertex = vertices[--i];
            if (has_direction(vertex.outgoing))
                next = vertex.outgoing;
            else
                vertex.outgoing = next;
        }
        auto previous = Point{};
        for (auto i = subpath; i < vertices.len(); ++i) {
            auto &vertex = vertices[i];
            if (has_direction(vertex.incoming))
                previous = vertex.incoming;
            else
                vertex.incoming = previous;
        }
    };
    bool start{true};
    for (const auto &command : path) {
        if (command.verb == PathVerb::Move) {
            complete();
            subpath = vertices.len();
            pen = from = command.end;
            start = true;
            if (command.marker_vertex)
                vertices.push({pen, {}, {}});
            continue;
        }
        const auto end = command.verb == PathVerb::Close ? from : command.end;
        const auto first =
            command.verb == PathVerb::Cubic || command.verb == PathVerb::Quadratic ? command.control1 : end;
        const auto second = command.verb == PathVerb::Cubic ? command.control2 : first;
        if (!vertices.is_empty() && start)
            vertices[vertices.len() - usize(1)].outgoing = tangent(pen, first, second, end);
        if (command.marker_vertex) {
            const auto back = tangent(end, second, first, pen);
            vertices.push({end, {-back.x, -back.y}, {}});
        }
        start = command.marker_vertex;
        pen = end;
    }
    complete();
    return vertices;
}

auto marker_angle(Point incoming, Point outgoing) -> double {
    if (!has_direction(incoming) || !has_direction(outgoing)) {
        const auto tangent = has_direction(incoming) ? incoming : outgoing;
        return f64(tangent.y).atan2(f64(tangent.x)).to_primitive();
    }
    constexpr auto turn = 2 * f64::consts::PI.to_primitive();
    const auto a = f64(incoming.y).atan2(f64(incoming.x)).to_primitive();
    const auto b = f64(outgoing.y).atan2(f64(outgoing.x)).to_primitive();
    auto delta = b - a;
    if (delta > turn / 2)
        delta -= turn;
    if (delta < -turn / 2)
        delta += turn;
    return a + delta / 2;
}

struct Normalizer {
    slice<SourceNode> nodes;
    slice<References> refs;
    Content result;
    slice<PaintTarget> paints;
    slice<usize> markers;
    Vec<Instance> instances;
    Vec<usize> visible;
    Vec<CachedClip> cache;
    Option<usize> empty_clip;
    usize visits{}, commands{}, bounds_work{};

    auto allocate_layer(Layer layer) -> usize {
        const auto index = result.layers.len();
        result.layers.push(rstd::move(layer));
        result.draws.push({DrawKind::BeginLayer, index});
        return index;
    }

    auto measure_box(EffectRect effect, Rect box, Option<Size> viewport, bool defaults, const SourceNode &source)
        -> Result<Rect, Error> {
        const auto units = effect.object_units ? *effect.object_units : true;
        const GradientLength origin{defaults ? -.1 : 0, defaults};
        const GradientLength span{defaults ? 1.2 : 0, defaults};
        const auto x = effect.x.unwrap_or(origin), y = effect.y.unwrap_or(origin);
        const auto w = effect.width.unwrap_or(span), h = effect.height.unwrap_or(span);
        if (units)
            return Ok(Rect{box.x + x.value * box.width, box.y + y.value * box.height, w.value * box.width,
                           h.value * box.height});
        if (!viewport && (x.percentage || y.percentage || w.percentage || h.percentage))
            return Err(error(source, ErrorCode::Unsupported, "effect viewport size"_str));
        const auto size = viewport.unwrap_or(Size{});
        return Ok(Rect{x.value * (x.percentage ? size.width : 1), y.value * (y.percentage ? size.height : 1),
                       w.value * (w.percentage ? size.width : 1), h.value * (h.percentage ? size.height : 1)});
    }

    auto box_clip(Rect box, Transform world, const SourceNode &source) -> Result<usize, Error> {
        if (box.width == 0 || box.height == 0)
            return empty_mask(source);
        return append_clip({.kind = ClipKind::Path, .path = rect_path(box, 0, 0), .transform = world}, source);
    }

    auto count(const SourceNode &node, usize depth) -> Result<empty, Error> {
        if (++visits > max_expanded_nodes || depth > max_reference_depth)
            return Err(error(node, ErrorCode::Limit, "SVG expansion"_str));
        return Ok(empty{});
    }

    auto append_clip(ClipNode clip, const SourceNode &source) -> Result<usize, Error> {
        const auto index = result.clips.len();
        if (index == max_clip_nodes || clip.path.len() > max_expanded_commands - commands)
            return Err(error(source, ErrorCode::Limit, "clip geometry"_str));
        commands += clip.path.len();
        result.clips.push(rstd::move(clip));
        return Ok(usize(index));
    }

    auto empty_mask(const SourceNode &source) -> Result<usize, Error> {
        if (!empty_clip)
            empty_clip = Some(rstd_try(append_clip({}, source)));
        return Ok(usize(*empty_clip));
    }

    auto combine(ClipKind kind, usize left, usize right, const SourceNode &source) -> Result<usize, Error> {
        if (left == right)
            return Ok(usize(left));
        if (empty_clip && left == *empty_clip)
            return Ok(kind == ClipKind::Intersect ? usize(left) : usize(right));
        if (empty_clip && right == *empty_clip)
            return Ok(kind == ClipKind::Intersect ? usize(right) : usize(left));
        return append_clip({.kind = kind, .left = left, .right = right}, source);
    }

    auto bounds(slice<Instance> geometry, Transform world, const SourceNode &source) -> Result<Rect, Error> {
        const auto to_local = inverse(world);
        if (!to_local)
            return Ok(Rect{});
        Option<Rect> box;
        for (const auto &instance : geometry) {
            const auto &node = nodes[instance.source];
            if (node.path.len() > max_expanded_commands - bounds_work)
                return Err(error(source, ErrorCode::Limit, "object bounding box geometry"_str));
            bounds_work += node.path.len();
            const auto measured = rstd_try(path_bounds(node.path.as_slice(), *to_local * instance.world),
                                           Err(error(source, _e, "object bounding box"_str)));
            box = Some(Rect(box ? unite(*box, measured) : measured));
        }
        const auto measured = box.unwrap_or(Rect{});
        if (!f64(measured.width).is_finite() || !f64(measured.height).is_finite())
            return Err(error(source, ErrorCode::InvalidValue, "object bounding box"_str));
        return Ok(Rect(measured));
    }

    auto balanced_union(slice<usize> pieces, const SourceNode &source) -> Result<usize, Error> {
        if (pieces.is_empty())
            return empty_mask(source);
        if (pieces.len() == usize(1))
            return Ok(usize(pieces[usize()]));
        const auto middle = pieces.len() / usize(2);
        const auto left = pieces.subslice(usize(), middle);
        const auto right = pieces.subslice(middle, pieces.len() - middle);
        const auto first = rstd_try(balanced_union(left, source));
        const auto last = rstd_try(balanced_union(right, source));
        return combine(ClipKind::Union, first, last, source);
    }

    auto define_clip(usize index, Transform target_world, Rect box, usize depth) -> Result<usize, Error>;

    auto node_clip(usize index, slice<Instance> geometry, Transform world, usize depth)
        -> Result<Option<usize>, Error> {
        const auto &node = nodes[index];
        const auto clip = *refs[index].clip;
        if (!nodes[clip].object_box)
            return Ok(Some(rstd_try(define_clip(clip, world, {}, depth))));
        const auto box = rstd_try(bounds(geometry, world, node));
        if (box.width == 0 || box.height == 0)
            return Ok(Option<usize>{});
        return Ok(Some(rstd_try(define_clip(clip, world, box, depth))));
    }

    auto clip_piece(usize index, Transform world, Style inherited, Vec<Instance> &geometry, usize depth)
        -> Result<usize, Error> {
        const auto &node = nodes[index];
        (void)rstd_try(count(node, depth));
        if (!node.display)
            return empty_mask(node);
        world = world * node.transform;
        if (!valid(world))
            return Err(error(node, ErrorCode::InvalidValue, "clip transform"_str));
        const auto style = node.style.apply(inherited);
        const auto first = geometry.len();
        auto coverage = rstd_try(empty_mask(node));
        if (node.element == Element::Use) {
            if (refs[index].use)
                coverage = rstd_try(clip_piece(*refs[index].use, world, style, geometry, depth + usize(1)));
        } else if (style.visible && !node.path.is_empty()) {
            geometry.push({index, world});
            if (node.bounds.width > 0 && node.bounds.height > 0)
                coverage = rstd_try(append_clip({.kind = ClipKind::Path,
                                                 .path = Vec<PathCommand>::from(node.path.as_slice()),
                                                 .transform = world,
                                                 .rule = style.clip_rule},
                                                node));
        }
        if (refs[index].clip && coverage != *empty_clip) {
            const auto local = geometry.as_slice().subslice(first, geometry.len() - first);
            const auto clip = rstd_try(node_clip(index, local, world, depth + usize(1)));
            if (clip)
                coverage = rstd_try(combine(ClipKind::Intersect, coverage, *clip, node));
        }
        return Ok(usize(coverage));
    }

    auto attach_clip(usize clip, usize first, const SourceNode &source) -> Result<empty, Error> {
        auto replacements = rstd::collections::HashMap<usize, usize>::make();
        for (auto i = first; i < visible.len(); ++i) {
            auto &shape = result.shapes[visible[i]];
            if (!shape.clip) {
                shape.clip = Some(usize(clip));
                continue;
            }
            const auto child = *shape.clip;
            if (auto found = replacements.get(child)) {
                shape.clip = Some(usize(**found));
                continue;
            }
            const auto root = rstd_try(combine(ClipKind::Intersect, clip, child, source));
            replacements.insert(child, root);
            shape.clip = Some(usize(root));
        }
        return Ok(empty{});
    }

    auto attach_filter(usize filter, Rect box, const State &state, Layer &layer) -> Result<empty, Error> {
        const auto &node = nodes[filter];
        const auto &definition = result.filters[*node.filter_definition];
        if (definition.steps.is_empty())
            return Ok(empty{});
        layer.region = Some(rstd_try(measure_box(node.effect, box, state.viewport, true, node)));
        if (node.effect.object_content && *node.effect.object_content) {
            FilterGraph scaled{Vec<FilterPrimitive>::from(definition.steps.as_slice())};
            for (auto &step : scaled.steps)
                if (step.kind == FilterKind::Blur || step.kind == FilterKind::Offset) {
                    step.x *= box.width;
                    step.y *= box.height;
                }
            layer.filter = Some(usize(result.filters.len()));
            result.filters.push(rstd::move(scaled));
        } else {
            layer.filter = node.filter_definition;
        }
        return Ok(empty{});
    }

    auto draw_mask(usize index, Rect box, const State &state, usize depth) -> Result<empty, Error> {
        const auto &node = nodes[index];
        (void)rstd_try(count(node, depth));
        const auto region = rstd_try(measure_box(node.effect, box, state.viewport, true, node));
        if (region.width == 0 || region.height == 0)
            return Ok(empty{});
        auto mask = state;
        mask.style = node.style.apply(node.inherited_style);
        if (node.effect.object_content && *node.effect.object_content) {
            if (box.width == 0 || box.height == 0)
                return Ok(empty{});
            mask.world = mask.world * Transform{box.width, 0, 0, box.height, box.x, box.y};
            mask.viewport = Some(Size{1, 1});
            mask.nested_viewport = true;
        }
        mask.world = mask.world * node.transform;
        const auto clip = rstd_try(box_clip(region, state.world, node));
        const auto first_instance = instances.len(), first_visible = visible.len();
        const auto layer = allocate_layer({.clip = Some(usize(clip))});
        for (const auto child : node.children)
            (void)rstd_try(instantiate(child, mask, depth + usize(1)));
        result.draws.push({DrawKind::EndLayer, layer});
        instances.truncate(first_instance);
        visible.truncate(first_visible);
        return Ok(empty{});
    }

    auto pattern(usize index, Rect box, Option<Size> svg_viewport, usize depth) -> Result<Pattern, Error> {
        const auto &node = nodes[index];
        EffectRect effect;
        Viewport view;
        PatternFields flags;
        auto owner = index;
        for (auto current = Some(usize(index)); current; current = refs[*current].use) {
            const auto &candidate = nodes[*current];
            (void)rstd_try(count(candidate, depth));
            if (!effect.x)
                effect.x = candidate.effect.x;
            if (!effect.y)
                effect.y = candidate.effect.y;
            if (!effect.width)
                effect.width = candidate.effect.width;
            if (!effect.height)
                effect.height = candidate.effect.height;
            if (!effect.object_units)
                effect.object_units = candidate.effect.object_units;
            if (!effect.object_content)
                effect.object_content = candidate.effect.object_content;
            if (!flags.transform && candidate.pattern_transform) {
                view.transform = candidate.transform;
                flags.transform = true;
            }
            if (!view.view_box)
                view.view_box = candidate.viewport.view_box;
            if (!flags.alignment && candidate.pattern_alignment) {
                view.x = candidate.viewport.x;
                view.y = candidate.viewport.y;
                view.aspect = candidate.viewport.aspect;
                flags.alignment = true;
            }
            if (!flags.content && !candidate.children.is_empty()) {
                owner = *current;
                flags.content = true;
            }
        }

        const auto object_units = !effect.object_units || *effect.object_units;
        const auto object_content = effect.object_content && *effect.object_content;
        if ((object_units || object_content) && (box.width == 0 || box.height == 0))
            return Ok(Pattern{});
        const auto region = rstd_try(measure_box(effect, {0, 0, 1, 1}, svg_viewport, false, node));
        if (region.width == 0 || region.height == 0 || !flags.content ||
            (view.view_box && (view.view_box->width == 0 || view.view_box->height == 0)))
            return Ok(Pattern{});
        const Transform units = object_units ? Transform{box.width, 0, 0, box.height, box.x, box.y} : Transform{};
        const auto to_shape = units * view.transform * Transform{1, 0, 0, 1, region.x, region.y};
        if (!inverse(to_shape))
            return Ok(Pattern{});

        const Size size{region.width, region.height};
        State tile{{}, node.style.apply(node.inherited_style), svg_viewport, true};
        view.transform = {};
        if (view.view_box) {
            tile.world = view.mapping({0, 0, size.width, size.height});
            tile.viewport = Some(view.user_size(size));
        } else if (object_content != object_units) {
            tile.world = object_content ? Transform{box.width, 0, 0, box.height}
                                        : Transform{1 / box.width, 0, 0, 1 / box.height};
        }
        if (!view.view_box && object_content)
            tile.viewport = Some(Size{1, 1});
        auto main = rstd::move(result.draws);
        result.draws = {};
        const auto first_instance = instances.len(), first_visible = visible.len();
        for (const auto child : nodes[owner].children)
            (void)rstd_try(instantiate(child, tile, depth + usize(1)));
        auto draws = rstd::move(result.draws);
        result.draws = rstd::move(main);
        instances.truncate(first_instance);
        visible.truncate(first_visible);
        return Ok(Pattern{size, to_shape, rstd::move(draws), tile.viewport});
    }

    auto bind_paint(Paint paint, const SourceNode &node, const State &state, usize depth) -> Result<Paint, Error> {
        if (paint.kind == PaintKind::ContextFill || paint.kind == PaintKind::ContextStroke) {
            auto resolved = state.context
                                ? (paint.kind == PaintKind::ContextFill ? state.context->fill : state.context->stroke)
                                : Paint{PaintKind::None};
            if (resolved.kind == PaintKind::Gradient || resolved.kind == PaintKind::Pattern)
                return Err(error(node, ErrorCode::Unsupported, "context paint server"_str));
            resolved.opacity = paint.opacity;
            return Ok(resolved);
        }
        resolve_current_color(paint, state.style.color);
        if (paint.kind != PaintKind::Gradient)
            return Ok(paint);
        const auto target = paints[paint.gradient];
        if (!target.pattern) {
            paint.gradient = target.index;
            return Ok(paint);
        }
        auto tile = rstd_try(pattern(target.index, node.bounds, state.viewport, depth));
        if (tile.draws.is_empty()) {
            paint.kind = PaintKind::None;
        } else {
            paint.kind = PaintKind::Pattern;
            paint.pattern = result.patterns.len();
            result.patterns.push(rstd::move(tile));
        }
        return Ok(paint);
    }

    auto draw_marker(usize index, const MarkerVertex &vertex, unsigned at, const State &state, ContextPaint context,
                     usize depth) -> Result<empty, Error> {
        const auto &node = nodes[index];
        (void)rstd_try(count(node, depth));
        const Size size{*node.viewport.width, *node.viewport.height};
        if (size.width == 0 || size.height == 0 ||
            (node.viewport.view_box && (node.viewport.view_box->width == 0 || node.viewport.view_box->height == 0)))
            return Ok(empty{});
        const auto scale = node.marker.stroke_units ? state.style.stroke.width : 1;
        if (scale == 0)
            return Ok(empty{});
        const bool fixed = node.marker.orient == MarkerDefinition::Orient::Fixed;
        const auto incoming = at == 0 ? Point{} : vertex.incoming;
        const auto outgoing = at == 2 ? Point{} : vertex.outgoing;
        const auto reverse = node.marker.orient == MarkerDefinition::Orient::AutoStartReverse && at == 0;
        const auto angle =
            f64(fixed ? node.marker.angle
                      : marker_angle(incoming, outgoing) + (reverse ? f64::consts::PI.to_primitive() : 0));
        const auto s = angle.sin().to_primitive() * scale, c = angle.cos().to_primitive() * scale;
        const Rect rectangle{0, 0, size.width, size.height};
        const auto map = node.viewport.mapping(rectangle);
        const auto ref_x = map.a * node.marker.ref_x + map.c * node.marker.ref_y + map.e;
        const auto ref_y = map.b * node.marker.ref_x + map.d * node.marker.ref_y + map.f;
        const auto frame = state.world * Transform{c, s, -s, c, vertex.point.x, vertex.point.y} *
                           Transform{1, 0, 0, 1, -ref_x, -ref_y};
        const auto clip = rstd_try(box_clip(rectangle, frame, node));
        auto marker_style = node.style.apply(node.inherited_style);
        const State local{frame * map, marker_style, Some(node.viewport.user_size(size)), true, Some(context)};
        const auto layer = allocate_layer({.clip = Some(usize(clip))});
        const auto first_instance = instances.len();
        for (const auto child : node.children)
            (void)rstd_try(instantiate(child, local, depth + usize(1)));
        result.draws.push({DrawKind::EndLayer, layer});
        instances.truncate(first_instance);
        return Ok(empty{});
    }

    auto draw_markers(const SourceNode &node, const State &state, ContextPaint context, usize depth)
        -> Result<empty, Error> {
        const auto vertices = marker_vertices(node.path.as_slice());
        for (usize i{}; i < vertices.len(); ++i) {
            const auto end = i + usize(1) == vertices.len();
            if (i == usize() && state.style.markers[0])
                (void)rstd_try(draw_marker(markers[*state.style.markers[0]], vertices[i], 0, state, context, depth));
            if (i != usize() && !end && state.style.markers[1])
                (void)rstd_try(draw_marker(markers[*state.style.markers[1]], vertices[i], 1, state, context, depth));
            if (end && state.style.markers[2])
                (void)rstd_try(draw_marker(markers[*state.style.markers[2]], vertices[i], 2, state, context, depth));
        }
        return Ok(empty{});
    }

    auto instantiate(usize index, State parent, usize depth, const Viewport *use_size = nullptr)
        -> Result<empty, Error> {
        const auto &node = nodes[index];
        (void)rstd_try(count(node, depth));
        const auto kind = node.element;
        if ((kind == Element::Symbol && !use_size) || (kind != Element::Symbol && !node.display) ||
            kind == Element::Defs || kind == Element::ClipPath || kind == Element::LinearGradient ||
            kind == Element::RadialGradient || kind == Element::Metadata || kind == Element::Mask ||
            kind == Element::Pattern || kind == Element::Marker || kind == Element::Filter)
            return Ok(empty{});

        State state{parent.world * node.transform, node.style.apply(parent.style), parent.viewport,
                    parent.nested_viewport, parent.context};
        if (!valid(state.world))
            return Err(error(node, ErrorCode::InvalidValue, "transform"_str));
        const auto first_instance = instances.len(), first_visible = visible.len();
        Option<Rect> symbol_rect;
        const auto symbol_frame = state.world;
        if (kind == Element::Symbol) {
            auto width = use_size->width ? use_size->width : node.viewport.width;
            auto height = use_size->height ? use_size->height : node.viewport.height;
            if ((!width || !height) && !parent.viewport)
                return Err(error(node, ErrorCode::Unsupported, "symbol viewport size"_str));
            const auto enclosing = parent.viewport.unwrap_or(Size{});
            const Size viewport{width.unwrap_or(enclosing.width), height.unwrap_or(enclosing.height)};
            if (viewport.width == 0 || viewport.height == 0)
                return Ok(empty{});
            const Rect destination{0, 0, viewport.width, viewport.height};
            symbol_rect = Some(Rect(destination));
            state.world = state.world * node.viewport.mapping(destination);
            if (!valid(state.world))
                return Err(error(node, ErrorCode::InvalidValue, "symbol transform"_str));
            state.viewport = Some(node.viewport.user_size(viewport));
            state.nested_viewport = true;
        }

        const auto &links = refs[index];
        Option<usize> layer;
        if (node.opacity != 1 || node.blend != BlendMode::Normal || node.isolate || links.clip || links.mask ||
            links.filter || symbol_rect)
            layer = Some(allocate_layer({.opacity = node.opacity,
                                         .blend = node.blend,
                                         .transform = state.world,
                                         .blend_space = state.style.interpolation}));

        if (kind == Element::Use) {
            if (refs[index].use)
                (void)rstd_try(instantiate(*refs[index].use, state, depth + usize(1), &node.viewport));
        } else if (is_container(kind)) {
            for (const auto child : node.children)
                (void)rstd_try(instantiate(child, state, depth + usize(1)));
        } else if (!node.path.is_empty()) {
            instances.push({index, state.world});
            if (state.style.visible) {
                if (node.path.len() > max_expanded_commands - commands)
                    return Err(error(node, ErrorCode::Limit, "document path commands"_str));
                commands += node.path.len();
                auto fill = state.style.fill;
                auto stroke = state.style.stroke;
                if (kind == Element::Line)
                    fill.kind = PaintKind::None;
                fill = rstd_try(bind_paint(fill, node, state, depth + usize(1)));
                stroke.paint = rstd_try(bind_paint(stroke.paint, node, state, depth + usize(1)));
                const auto shape = result.shapes.len();
                result.shapes.push({Vec<PathCommand>::from(node.path.as_slice()), state.world, fill,
                                    state.style.fill_rule, stroke, node.bounds, None(),
                                    state.nested_viewport ? state.viewport : Option<Size>{}, node.path_length});
                visible.push(usize(shape));
                const bool marked = state.style.markers[0] || state.style.markers[1] || state.style.markers[2];
                const auto &order = state.style.order.phases;
                const auto first = order[0] == PaintPhase::Markers ? order[1] : order[0];
                if (!marked && first == PaintPhase::Fill) {
                    result.draws.push({DrawKind::Shape, shape});
                } else {
                    for (const auto phase : order) {
                        if (phase == PaintPhase::Markers && marked)
                            (void)rstd_try(draw_markers(node, state, {fill, stroke.paint}, depth + usize(1)));
                        else if (phase != PaintPhase::Markers)
                            result.draws.push({phase == PaintPhase::Fill ? DrawKind::Fill : DrawKind::Stroke, shape});
                    }
                }
            }
        }

        Option<usize> combined;
        if (visible.len() != first_visible && links.clip) {
            auto geometry = instances.as_slice().subslice(first_instance, instances.len() - first_instance);
            combined = rstd_try(node_clip(index, geometry, state.world, depth + usize(1)));
        }
        if (visible.len() != first_visible && symbol_rect) {
            const auto clip = rstd_try(box_clip(*symbol_rect, symbol_frame, node));
            combined = Some(combined ? rstd_try(combine(ClipKind::Intersect, *combined, clip, node)) : usize(clip));
        }
        if (combined)
            (void)rstd_try(attach_clip(*combined, first_visible, node));
        if (layer) {
            auto options = result.layers[*layer];
            options.clip = combined;
            if (links.filter || links.mask) {
                const auto geometry = instances.as_slice().subslice(first_instance, instances.len() - first_instance);
                const auto box = rstd_try(bounds(geometry, state.world, node));
                if (links.filter)
                    (void)rstd_try(attach_filter(*links.filter, box, state, options));
                if (links.mask) {
                    const auto &mask = nodes[*links.mask];
                    options.mask = mask.mask_mode;
                    options.mask_space = mask.style.apply(mask.inherited_style).interpolation;
                    result.draws.push({DrawKind::BeginMask, *layer});
                    (void)rstd_try(draw_mask(*links.mask, box, state, depth + usize(1)));
                }
            }
            result.layers[*layer] = options;
            result.draws.push({DrawKind::EndLayer, *layer});
        }
        return Ok(empty{});
    }
};

auto Normalizer::define_clip(usize index, Transform target_world, Rect box, usize depth) -> Result<usize, Error> {
    const auto &node = nodes[index];
    (void)rstd_try(count(node, depth));
    const auto shape_space = node.object_box ? Transform{box.width, 0, 0, box.height, box.x, box.y} : Transform{};
    const auto world = target_world * shape_space * node.transform;
    if (!valid(world))
        return Err(error(node, ErrorCode::InvalidValue, "clip transform"_str));

    const auto same = [](Transform a, Transform b) {
        return a.a == b.a && a.b == b.b && a.c == b.c && a.d == b.d && a.e == b.e && a.f == b.f;
    };
    for (const auto &entry : cache)
        if (entry.index == index && same(entry.world, world))
            return Ok(usize(entry.root));

    Style inherited;
    inherited.clip_rule = node.inherited_clip_rule;
    inherited.visible = node.inherited_visibility;
    const auto style = node.style.apply(inherited);
    Vec<Instance> geometry;
    Vec<usize> pieces;
    pieces.reserve(node.children.len());
    for (const auto child : node.children)
        pieces.push(rstd_try(clip_piece(child, world, style, geometry, depth + usize(1))));
    auto root = rstd_try(balanced_union(pieces.as_slice(), node));
    if (refs[index].clip && root != *empty_clip) {
        const auto nested = rstd_try(node_clip(index, geometry.as_slice(), world, depth + usize(1)));
        if (nested)
            root = rstd_try(combine(ClipKind::Intersect, root, *nested, node));
    }
    cache.push({index, world, root});
    return Ok(usize(root));
}
} // namespace

auto normalize_content(slice<SourceNode> nodes, const ElementIds &ids, const Viewport &viewport,
                       slice<PaintTarget> paints, slice<PendingReference> marker_refs, Vec<FilterGraph> filters)
    -> Result<Content, Error> {
    auto refs = rstd_try(resolve_references(nodes, ids));
    Vec<usize> markers;
    markers.reserve(marker_refs.len());
    for (const auto &marker : marker_refs) {
        const auto target = ids.get(marker.id.as_str());
        if (!target || nodes[**target].element != Element::Marker)
            return Err(Error{ErrorCode::InvalidValue, marker.position.line, marker.position.column,
                             String::make("marker reference target"_str)});
        markers.push(usize(**target));
    }
    (void)rstd_try(validate_references(nodes, refs.as_slice(), paints, markers.as_slice()));
    Normalizer normalizer{nodes, refs.as_slice(), {.filters = rstd::move(filters)}, paints, markers.as_slice()};
    Option<Size> user_viewport;
    if (viewport.view_box || (viewport.width && viewport.height))
        user_viewport =
            Some(viewport.user_size({viewport.width ? *viewport.width : 0, viewport.height ? *viewport.height : 0}));
    (void)rstd_try(normalizer.instantiate(usize(), State{{}, {}, user_viewport}, usize()));
    return Ok(rstd::move(normalizer.result));
}
} // namespace vecsvg::detail
