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
    if (has(Property::Color))
        inherited.color = values.color;
    if (has(Property::Visibility))
        inherited.visible = values.visible;
    if (has(Property::ColorInterpolation))
        inherited.interpolation = values.interpolation;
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
           element == Element::Symbol || element == Element::ClipPath;
}

namespace {
constexpr usize max_expanded_nodes{32 * 1024};
constexpr usize max_expanded_commands{256 * 1024};
constexpr usize max_clip_nodes{8192};
constexpr usize max_reference_depth{64};

struct References {
    Option<usize> use, clip;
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
        if (use) {
            const auto target = nodes[*use].element;
            if (!is_basic_shape(target) && target != Element::Group && target != Element::Use &&
                target != Element::Symbol)
                return Err(error(node, ErrorCode::Unsupported, "use reference element"_str));
        }
        if (clip && nodes[*clip].element != Element::ClipPath)
            return Err(error(node, ErrorCode::InvalidValue, "clip-path reference element"_str));
        refs.push({use, clip});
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

auto validate_references(slice<SourceNode> nodes, slice<References> refs) -> Result<empty, Error> {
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
        if (refs[index].use)
            (void)rstd_try(self(self, *refs[index].use, depth + usize(1)));
        if (refs[index].clip)
            (void)rstd_try(self(self, *refs[index].clip, depth + usize(1)));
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

struct State {
    Transform world;
    Style style;
    Option<Size> viewport;
    bool nested_viewport{};
};

struct CachedClip {
    usize index;
    Transform world;
    usize root;
};

struct Normalizer {
    slice<SourceNode> nodes;
    slice<References> refs;
    Content result;
    Vec<Instance> instances;
    Vec<CachedClip> cache;
    Option<usize> empty_clip;
    usize visits{}, commands{}, bounds_work{};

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
        for (auto i = first; i < result.shapes.len(); ++i) {
            auto &shape = result.shapes[i];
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

    auto instantiate(usize index, State parent, usize depth, const Viewport *use_size = nullptr)
        -> Result<empty, Error> {
        const auto &node = nodes[index];
        (void)rstd_try(count(node, depth));
        const auto kind = node.element;
        if ((kind == Element::Symbol && !use_size) || (kind != Element::Symbol && !node.display) ||
            kind == Element::Defs || kind == Element::ClipPath || kind == Element::LinearGradient ||
            kind == Element::RadialGradient || kind == Element::Metadata)
            return Ok(empty{});

        State state{parent.world * node.transform, node.style.apply(parent.style), parent.viewport,
                    parent.nested_viewport};
        if (!valid(state.world))
            return Err(error(node, ErrorCode::InvalidValue, "transform"_str));
        const auto first_instance = instances.len(), first_shape = result.shapes.len();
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
                resolve_current_color(fill, state.style.color);
                resolve_current_color(stroke.paint, state.style.color);
                result.shapes.push({Vec<PathCommand>::from(node.path.as_slice()), state.world, fill,
                                    state.style.fill_rule, stroke, node.bounds, None(),
                                    state.nested_viewport ? state.viewport : Option<Size>{}});
            }
        }

        if (result.shapes.len() != first_shape && refs[index].clip) {
            auto geometry = instances.as_slice().subslice(first_instance, instances.len() - first_instance);
            const auto clip = rstd_try(node_clip(index, geometry, state.world, depth + usize(1)));
            if (clip)
                (void)rstd_try(attach_clip(*clip, first_shape, node));
        }
        if (result.shapes.len() != first_shape && symbol_rect) {
            const auto clip = rstd_try(append_clip(
                {.kind = ClipKind::Path, .path = rect_path(*symbol_rect, 0, 0), .transform = symbol_frame}, node));
            (void)rstd_try(attach_clip(clip, first_shape, node));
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

auto normalize_content(slice<SourceNode> nodes, const ElementIds &ids, const Viewport &viewport)
    -> Result<Content, Error> {
    auto refs = rstd_try(resolve_references(nodes, ids));
    (void)rstd_try(validate_references(nodes, refs.as_slice()));
    Normalizer normalizer{nodes, refs.as_slice()};
    Option<Size> user_viewport;
    if (viewport.view_box || (viewport.width && viewport.height))
        user_viewport =
            Some(viewport.user_size({viewport.width ? *viewport.width : 0, viewport.height ? *viewport.height : 0}));
    (void)rstd_try(normalizer.instantiate(usize(), State{{}, {}, user_viewport}, usize()));
    return Ok(rstd::move(normalizer.result));
}
} // namespace vecsvg::detail
