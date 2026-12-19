module;
#if defined(__wasm32__) && __is_target_os(unknown)
#define VECSVG_WEB_XML 1
#else
#include <expat.h>
#endif
#include <rstd/macro.hpp>

module vecsvg;
import :reader;
import :content;
import :geometry;
import :gradient;
import :filter;
#if VECSVG_WEB_XML
import wasmto;
#endif
import licolor;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecsvg {
#if VECSVG_WEB_XML
[[wasmto::bindgen(import, js_namespace("vecsvg"), js_name("parse"))]]
auto parse_xml(ref<str> source) -> Result<wasmto::JsValue, wasmto::JsError>;
#endif
namespace {
using namespace detail;

constexpr auto namespace_separator = '\x1f';
constexpr auto xml_namespace = "http://www.w3.org/XML/1998/namespace\x1f"_str;
constexpr auto svg_namespace = "http://www.w3.org/2000/svg\x1f"_str;
constexpr auto xlink_namespace = "http://www.w3.org/1999/xlink\x1f"_str;
constexpr auto xlink_href = "http://www.w3.org/1999/xlink\x1f"
                            "href"_str;
constexpr usize max_input_bytes{2 * 1024 * 1024};
constexpr usize max_depth{64};
constexpr usize max_elements{8192};
constexpr usize max_attributes{128};
constexpr usize max_commands{65536};

constexpr ref<str> property_names[]{
    "fill"_str,
    "fill-opacity"_str,
    "fill-rule"_str,
    "stroke"_str,
    "stroke-opacity"_str,
    "stroke-width"_str,
    "stroke-linecap"_str,
    "stroke-linejoin"_str,
    "stroke-miterlimit"_str,
    "color"_str,
    "transform"_str,
    "display"_str,
    "visibility"_str,
    "opacity"_str,
    "color-interpolation"_str,
    "stop-color"_str,
    "stop-opacity"_str,
    "clip-rule"_str,
    "clip-path"_str,
    "stroke-dasharray"_str,
    "stroke-dashoffset"_str,
    "vector-effect"_str,
    "paint-order"_str,
    "mix-blend-mode"_str,
    "isolation"_str,
    "mask"_str,
    "mask-type"_str,
    "filter"_str,
    "color-interpolation-filters"_str,
    "marker"_str,
    "marker-start"_str,
    "marker-mid"_str,
    "marker-end"_str,
    "flood-color"_str,
    "flood-opacity"_str,
};
static_assert(sizeof(property_names) / sizeof(property_names[0]) == unsigned(Property::Count));

struct Problem {
    ErrorCode code;
    ref<str> detail;
};

struct Scope {
    Style style;
    Option<usize> node, gradient;
    bool skipped{};
    bool filter_primitive{};
    bool root_coordinates{};
};

struct Declarations {
    Option<ref<str>> values[unsigned(Property::Count)];
    Option<ref<str>> overflow;
    auto operator[](Property property) -> Option<ref<str>> & { return values[unsigned(property)]; }

    void set(Property property, ref<str> value) {
        if (property == Property::Marker) {
            (*this)[Property::MarkerStart] = Some(value);
            (*this)[Property::MarkerMid] = Some(value);
            (*this)[Property::MarkerEnd] = Some(value);
        } else {
            (*this)[property] = Some(value);
        }
    }
};

auto xml_text(const char *text) -> ref<str> { return rstd::ffi::CStr::from_ptr(text).to_str().unwrap(); }

auto svg_local_name(ref<str> name) -> Option<ref<str>> {
    if (!name.contains("\x1f"_str))
        return Some(name);
    return name.strip_prefix(svg_namespace);
}

auto element_kind(ref<str> name) -> Option<Element> {
    if (name == "svg"_str)
        return Some(Element::Svg);
    if (name == "g"_str)
        return Some(Element::Group);
    if (name == "path"_str)
        return Some(Element::Path);
    if (name == "rect"_str)
        return Some(Element::Rect);
    if (name == "circle"_str)
        return Some(Element::Circle);
    if (name == "ellipse"_str)
        return Some(Element::Ellipse);
    if (name == "line"_str)
        return Some(Element::Line);
    if (name == "polyline"_str)
        return Some(Element::Polyline);
    if (name == "polygon"_str)
        return Some(Element::Polygon);
    if (name == "defs"_str)
        return Some(Element::Defs);
    if (name == "use"_str)
        return Some(Element::Use);
    if (name == "symbol"_str)
        return Some(Element::Symbol);
    if (name == "clipPath"_str)
        return Some(Element::ClipPath);
    if (name == "mask"_str)
        return Some(Element::Mask);
    if (name == "pattern"_str)
        return Some(Element::Pattern);
    if (name == "marker"_str)
        return Some(Element::Marker);
    if (name == "filter"_str)
        return Some(Element::Filter);
    if (name == "linearGradient"_str)
        return Some(Element::LinearGradient);
    if (name == "radialGradient"_str)
        return Some(Element::RadialGradient);
    if (name == "stop"_str)
        return Some(Element::Stop);
    if (name == "title"_str || name == "desc"_str || name == "metadata"_str)
        return Some(Element::Metadata);
    return None();
}

auto is_gradient(Element element) -> bool {
    return element == Element::LinearGradient || element == Element::RadialGradient;
}

auto ascii_equal(ref<str> left, ref<str> right) -> bool {
    if (left.len() != right.len())
        return false;
    for (usize i{}; i < left.len(); ++i) {
        auto fold = [](u8 c) {
            auto value = c.to_primitive();
            return value >= 'A' && value <= 'Z' ? value + ('a' - 'A') : value;
        };
        if (fold(left[i]) != fold(right[i]))
            return false;
    }
    return true;
}

auto property_kind(ref<str> name, bool css) -> Option<Property> {
    for (unsigned i = 0; i < unsigned(Property::Count); ++i)
        if (css ? ascii_equal(name, property_names[i]) : name == property_names[i])
            return Some(Property(i));
    return None();
}

auto ignored_rendering_hint(ref<str> name, ref<str> value, bool css) -> bool {
    if (!(css ? ascii_equal(name, "shape-rendering"_str) : name == "shape-rendering"_str))
        return false;
    // This hint does not change vector geometry; rasterization keeps its default policy.
    value = value.trim_ascii();
    return value == "auto"_str || value == "optimizeSpeed"_str || value == "crispEdges"_str ||
           value == "geometricPrecision"_str;
}

auto ignored_attribute(ref<str> name) -> bool {
    if (auto local = name.strip_prefix(xml_namespace))
        return *local == "lang"_str || *local == "space"_str;
    if (name.contains("\x1f"_str))
        return !name.starts_with(svg_namespace) && !name.starts_with(xlink_namespace);
    return name == "id"_str || name == "class"_str || name == "version"_str || name == "role"_str ||
           name == "focusable"_str || name == "tabindex"_str || name == "lang"_str || name.starts_with("aria-"_str) ||
           name.starts_with("data-"_str);
}

auto geometry_attribute(Element element, ref<str> name) -> bool {
    if (is_basic_shape(element) && name == "pathLength"_str)
        return true;
    if (is_gradient(element) && (name == "gradientUnits"_str || name == "gradientTransform"_str ||
                                 name == "spreadMethod"_str || name == "href"_str || name == xlink_href))
        return true;
    switch (element) {
    case Element::Svg:
        return name == "width"_str || name == "height"_str || name == "viewBox"_str ||
               name == "preserveAspectRatio"_str || name == "x"_str || name == "y"_str;
    case Element::Symbol:
        return name == "width"_str || name == "height"_str || name == "viewBox"_str ||
               name == "preserveAspectRatio"_str;
    case Element::Use:
        return name == "href"_str || name == xlink_href || name == "x"_str || name == "y"_str || name == "width"_str ||
               name == "height"_str;
    case Element::ClipPath:
        return name == "clipPathUnits"_str;
    case Element::Mask:
    case Element::Pattern:
    case Element::Filter:
        if (name == "x"_str || name == "y"_str || name == "width"_str || name == "height"_str)
            return true;
        if (element == Element::Mask)
            return name == "maskUnits"_str || name == "maskContentUnits"_str;
        if (element == Element::Filter)
            return name == "filterUnits"_str || name == "primitiveUnits"_str;
        return name == "patternUnits"_str || name == "patternContentUnits"_str || name == "patternTransform"_str ||
               name == "viewBox"_str || name == "preserveAspectRatio"_str || name == "href"_str || name == xlink_href;
    case Element::Marker:
        return name == "markerUnits"_str || name == "markerWidth"_str || name == "markerHeight"_str ||
               name == "refX"_str || name == "refY"_str || name == "orient"_str || name == "viewBox"_str ||
               name == "preserveAspectRatio"_str;
    case Element::Path:
        return name == "d"_str;
    case Element::Rect:
        return name == "x"_str || name == "y"_str || name == "width"_str || name == "height"_str || name == "rx"_str ||
               name == "ry"_str;
    case Element::Circle:
        return name == "cx"_str || name == "cy"_str || name == "r"_str;
    case Element::Ellipse:
        return name == "cx"_str || name == "cy"_str || name == "rx"_str || name == "ry"_str;
    case Element::Line:
        return name == "x1"_str || name == "y1"_str || name == "x2"_str || name == "y2"_str;
    case Element::Polyline:
    case Element::Polygon:
        return name == "points"_str;
    case Element::LinearGradient:
        return name == "x1"_str || name == "y1"_str || name == "x2"_str || name == "y2"_str;
    case Element::RadialGradient:
        return name == "fx"_str || name == "fy"_str || name == "cx"_str || name == "cy"_str || name == "fr"_str ||
               name == "r"_str;
    case Element::Stop:
        return name == "offset"_str;
    default:
        return false;
    }
}

enum class InlineLayout { Svg, IconAbsolute, IconViewBox };

auto set_declaration(Declarations &declarations, Element element, ref<str> key, ref<str> value, bool css,
                     InlineLayout layout = InlineLayout::Svg) -> bool {
    if (ignored_rendering_hint(key, value, css))
        return true;
    if (auto property = property_kind(key, css)) {
        declarations.set(*property, value.trim_ascii());
        return true;
    }
    const auto matches = [&](ref<str> name) { return css ? ascii_equal(key, name) : key == name; };
    if ((element == Element::Svg || element == Element::Path) && matches("overflow"_str)) {
        if (element == Element::Svg)
            declarations.overflow = Some(value.trim_ascii());
        return true;
    }
    return css && element == Element::Svg && layout != InlineLayout::Svg &&
           (matches("vertical-align"_str) ||
            (layout == InlineLayout::IconViewBox && (matches("width"_str) || matches("height"_str))));
}

auto style_declarations(ref<str> css, Declarations &declarations, Element element,
                        InlineLayout layout = InlineLayout::Svg) -> Result<empty, Problem> {
    while (!(css = css.trim_ascii()).is_empty()) {
        auto declaration = css;
        if (auto pair = css.split_once(";"_str)) {
            auto [next, rest] = *pair;
            declaration = next;
            css = rest;
        } else {
            css = {};
        }
        if (declaration.trim_ascii().is_empty())
            continue;
        auto pair = declaration.split_once(":"_str);
        if (pair.is_none())
            return Err(Problem{ErrorCode::InvalidValue, "style"_str});
        auto [key, value] = *pair;
        key = key.trim_ascii();
        if (!set_declaration(declarations, element, key, value, true, layout))
            return Err(Problem{ErrorCode::Unsupported, key});
    }
    return Ok(empty{});
}

struct Attributes {
    const char *const *pairs;

    auto find(ref<str> key) const -> Option<ref<str>> {
        for (auto attr = pairs; attr[0]; attr += 2)
            if (xml_text(attr[0]) == key)
                return Some(xml_text(attr[1]).trim_ascii());
        return None();
    }

    auto declarations(Element element, InlineLayout layout) const -> Result<Declarations, Problem> {
        Declarations result{};
        Option<ref<str>> style;
        for (auto attr = pairs; attr[0]; attr += 2) {
            auto name = xml_text(attr[0]);
            if (set_declaration(result, element, name, xml_text(attr[1]), false))
                continue;
            if (name == "style"_str)
                style = Some(xml_text(attr[1]));
            else if (!ignored_attribute(name) && !geometry_attribute(element, name))
                return Err(Problem{ErrorCode::Unsupported, name});
        }
        if (style)
            rstd_try(style_declarations(*style, result, element, layout));
        return Ok(result);
    }

    auto length(ref<str> key, bool allow_auto = false) const -> Result<Option<double>, Problem>;
};

auto absolute_length(ref<str> value) -> Result<double, ErrorCode> {
    if (auto px = value.strip_suffix("px"_str)) {
        if (px->trim_ascii() != *px)
            return Err(ErrorCode::InvalidValue);
        return detail::parse_number(*px);
    }
    if (value.ends_with("%"_str))
        return Err(ErrorCode::Unsupported);
    return detail::parse_number(value);
}

auto Attributes::length(ref<str> key, bool allow_auto) const -> Result<Option<double>, Problem> {
    auto value = find(key);
    if (!value || (allow_auto && *value == "auto"_str))
        return Ok(Option<double>{});
    auto length = rstd_try(absolute_length(*value), Err(Problem{_e, key}));
    return Ok(Some(length));
}

auto opacity(ref<str> value) -> Result<double, ErrorCode> {
    auto parsed = licolor::css::parse_opacity(value);
    if (parsed.is_err())
        return Err(ErrorCode::InvalidValue);
    return Ok(licolor::css::compute_opacity(parsed.unwrap()).to_primitive());
}

auto color_paint(ref<str> value) -> Result<Paint, ErrorCode> {
    if (ascii_equal(value, "none"_str))
        return Ok(Paint{PaintKind::None});
    if (ascii_equal(value, "currentColor"_str))
        return Ok(Paint{PaintKind::CurrentColor});
    if (value.starts_with("url("_str) || value.starts_with("var("_str) || ascii_equal(value, "context-fill"_str) ||
        ascii_equal(value, "context-stroke"_str))
        return Err(ErrorCode::Unsupported);
    auto parsed = licolor::css::parse_color(value);
    if (parsed.is_err())
        return Err(ErrorCode::InvalidValue);
    auto resolved = licolor::css::resolve(parsed.unwrap());
    if (resolved.is_err())
        return Err(ErrorCode::Unsupported);
    auto mapped = licolor::css::map_to_gamut(resolved.unwrap(), licolor::css::Space::Srgb);
    if (mapped.is_none())
        return Err(ErrorCode::InvalidValue);
    const auto &color = *mapped;
    return Ok(Paint{PaintKind::Color,
                    {color.channels[0].to_primitive(), color.channels[1].to_primitive(),
                     color.channels[2].to_primitive(), color.alpha.to_primitive()}});
}

auto interpolation_value(ref<str> value, GradientInterpolation initial) -> Result<GradientInterpolation, ErrorCode> {
    if (ascii_equal(value, "initial"_str) || ascii_equal(value, "auto"_str))
        return Ok(GradientInterpolation(initial));
    if (ascii_equal(value, "sRGB"_str))
        return Ok(GradientInterpolation::Srgb);
    if (ascii_equal(value, "linearRGB"_str))
        return Ok(GradientInterpolation::LinearRgb);
    return Err(ErrorCode::InvalidValue);
}

auto apply_color(Style &style, ref<str> value) -> Result<empty, ErrorCode> {
    if (ascii_equal(value, "initial"_str)) {
        style.color = None();
    } else if (!ascii_equal(value, "currentColor"_str)) {
        auto color = rstd_try(color_paint(value));
        if (color.kind != PaintKind::Color)
            return Err(ErrorCode::InvalidValue);
        style.color = Some(color.color);
    }
    return Ok(empty{});
}

auto fragment(ref<str> url) -> Result<ref<str>, ErrorCode> {
    const auto id = url.strip_prefix("#"_str);
    if (!id)
        return Err(ErrorCode::Unsupported);
    if (id->is_empty() || id->contains("#"_str) || id->contains(" "_str) || id->contains("\t"_str) ||
        id->contains("\n"_str) || id->contains("\r"_str) || id->contains("\\"_str))
        return Err(ErrorCode::InvalidValue);
    return Ok(ref<str>(*id));
}

auto url_prefix(ref<str> value) -> bool {
    const auto open = value.get(usize(), usize(4));
    return open && ascii_equal(*open, "url("_str);
}

auto url_reference(ref<str> value) -> Result<ref<str>, ErrorCode> {
    if (!url_prefix(value))
        return Err(ErrorCode::Unsupported);
    const auto open = value.get(usize(), usize(4));
    auto url_end = value.strip_prefix(*open)->split_once(")"_str);
    if (!url_end)
        return Err(ErrorCode::InvalidValue);
    auto [url, rest] = *url_end;
    if (!rest.trim_ascii().is_empty())
        return Err(ErrorCode::Unsupported);
    url = url.trim_ascii();
    for (const auto quote : {"\""_str, "'"_str})
        if (auto quoted = url.strip_prefix(quote)) {
            auto unquoted = quoted->strip_suffix(quote);
            if (!unquoted)
                return Err(ErrorCode::InvalidValue);
            url = *unquoted;
            break;
        }
    return fragment(url);
}

auto pending_reference(Vec<PendingReference> &refs, ref<str> id, SourcePosition position) -> Result<usize, ErrorCode> {
    const auto index = refs.len();
    if (index == max_elements * usize(4))
        return Err(ErrorCode::Limit);
    refs.push({String::make(id), position});
    return Ok(usize(index));
}

auto paint(ref<str> value, Vec<PendingReference> &paints, SourcePosition position) -> Result<Paint, ErrorCode> {
    if (ascii_equal(value, "context-fill"_str))
        return Ok(Paint{PaintKind::ContextFill});
    if (ascii_equal(value, "context-stroke"_str))
        return Ok(Paint{PaintKind::ContextStroke});
    if (!url_prefix(value))
        return color_paint(value);
    return Ok(Paint{.kind = PaintKind::Gradient,
                    .gradient = rstd_try(pending_reference(paints, rstd_try(url_reference(value)), position))});
}

auto inherited_property(Property property) -> bool {
    switch (property) {
    case Property::Transform:
    case Property::Display:
    case Property::Opacity:
    case Property::StopColor:
    case Property::StopOpacity:
    case Property::ClipPath:
    case Property::VectorEffect:
    case Property::MixBlendMode:
    case Property::Isolation:
    case Property::Mask:
    case Property::MaskType:
    case Property::Filter:
    case Property::FloodColor:
    case Property::FloodOpacity:
        return false;
    default:
        return true;
    }
}

auto apply_property(Style &style, Transform &transform, bool &display, Property property, ref<str> value,
                    Vec<PendingReference> &paints, SourcePosition position) -> Result<empty, ErrorCode> {
    const auto initial = ascii_equal(value, "initial"_str);
    const auto unset = ascii_equal(value, "unset"_str);
    const auto inherit = ascii_equal(value, "inherit"_str);
    switch (property) {
    case Property::Fill:
    case Property::Stroke: {
        auto &target = property == Property::Fill ? style.fill : style.stroke.paint;
        auto color = initial ? (property == Property::Fill ? Paint{} : Paint{PaintKind::None})
                             : rstd_try(paint(value, paints, position));
        color.opacity = target.opacity;
        target = color;
        break;
    }
    case Property::FillOpacity:
    case Property::StrokeOpacity:
        (property == Property::FillOpacity ? style.fill : style.stroke.paint).opacity =
            initial ? 1 : rstd_try(opacity(value));
        break;
    case Property::FillRule:
    case Property::ClipRule: {
        auto &rule = property == Property::FillRule ? style.fill_rule : style.clip_rule;
        if (initial || ascii_equal(value, "nonzero"_str))
            rule = FillRule::NonZero;
        else if (ascii_equal(value, "evenodd"_str))
            rule = FillRule::EvenOdd;
        else
            return Err(ErrorCode::InvalidValue);
        break;
    }
    case Property::StrokeWidth:
        style.stroke.width = initial ? 1 : rstd_try(absolute_length(value));
        if (style.stroke.width < 0)
            return Err(ErrorCode::InvalidValue);
        break;
    case Property::LineCap:
        if (initial || ascii_equal(value, "butt"_str))
            style.stroke.cap = LineCap::Butt;
        else if (ascii_equal(value, "round"_str))
            style.stroke.cap = LineCap::Round;
        else if (ascii_equal(value, "square"_str))
            style.stroke.cap = LineCap::Square;
        else
            return Err(ErrorCode::InvalidValue);
        break;
    case Property::LineJoin:
        if (initial || ascii_equal(value, "miter"_str))
            style.stroke.join = LineJoin::Miter;
        else if (ascii_equal(value, "round"_str))
            style.stroke.join = LineJoin::Round;
        else if (ascii_equal(value, "bevel"_str))
            style.stroke.join = LineJoin::Bevel;
        else
            return Err(ErrorCode::Unsupported);
        break;
    case Property::MiterLimit:
        style.stroke.miter_limit = initial ? 4 : rstd_try(detail::parse_number(value));
        if (style.stroke.miter_limit < 1)
            return Err(ErrorCode::InvalidValue);
        break;
    case Property::Color:
        return apply_color(style, value);
    case Property::Transform:
        if (inherit)
            return Err(ErrorCode::Unsupported);
        if (!initial && !unset && !ascii_equal(value, "none"_str))
            transform = rstd_try(detail::parse_transform(value));
        break;
    case Property::Display:
        if (inherit)
            return Err(ErrorCode::Unsupported);
        if (ascii_equal(value, "none"_str))
            display = false;
        else if (!initial && !unset && !ascii_equal(value, "inline"_str) && !ascii_equal(value, "block"_str))
            return Err(ErrorCode::Unsupported);
        break;
    case Property::Visibility:
        if (initial || ascii_equal(value, "visible"_str))
            style.visible = true;
        else if (ascii_equal(value, "hidden"_str) || ascii_equal(value, "collapse"_str))
            style.visible = false;
        else
            return Err(ErrorCode::InvalidValue);
        break;
    case Property::ColorInterpolation:
        style.interpolation = rstd_try(interpolation_value(value, GradientInterpolation::Srgb));
        break;
    case Property::StopColor:
    case Property::StopOpacity:
    case Property::ClipPath:
    case Property::Opacity:
    case Property::StrokeDasharray:
    case Property::StrokeDashoffset:
    case Property::VectorEffect:
    case Property::PaintOrder:
    case Property::MixBlendMode:
    case Property::Isolation:
    case Property::Mask:
    case Property::MaskType:
    case Property::Filter:
    case Property::FilterInterpolation:
    case Property::Marker:
    case Property::MarkerStart:
    case Property::MarkerMid:
    case Property::MarkerEnd:
    case Property::FloodColor:
    case Property::FloodOpacity:
        return Err(ErrorCode::Unsupported);
    case Property::Count:
        break;
    }
    return Ok(empty{});
}

auto gradient_length(ref<str> value) -> Result<GradientLength, ErrorCode> {
    if (auto percent = value.strip_suffix("%"_str)) {
        if (percent->trim_ascii() != *percent)
            return Err(ErrorCode::InvalidValue);
        return Ok(GradientLength{rstd_try(detail::parse_number(*percent)) / 100, true});
    }
    return Ok(GradientLength{rstd_try(absolute_length(value))});
}

auto dash_array(ref<str> input) -> Result<Dash, ErrorCode> {
    Dash dash;
    while (!(input = input.trim_ascii()).is_empty()) {
        usize count;
        for (; count < input.len(); ++count) {
            const auto ch = input[count].to_primitive();
            if (ch == ',' || ch == ' ' || ch == '\r' || ch == '\n' || ch == '\t')
                break;
        }
        if (count == usize())
            return Err(ErrorCode::InvalidValue);
        auto [number, rest] = input.split_at(count);
        auto length = rstd_try(gradient_length(number));
        if (length.value < 0)
            return Err(ErrorCode::InvalidValue);
        if (dash.intervals.len() == usize(128))
            return Err(ErrorCode::Limit);
        dash.intervals.push(rstd::move(length));
        input = rest.trim_ascii();
        if (auto comma = input.strip_prefix(","_str)) {
            input = comma->trim_ascii();
            if (input.is_empty())
                return Err(ErrorCode::InvalidValue);
        }
    }
    if (dash.intervals.is_empty())
        return Err(ErrorCode::InvalidValue);
    return Ok(rstd::move(dash));
}

auto paint_order(ref<str> value) -> Result<PaintOrder, ErrorCode> {
    PaintOrder ordered;
    if (ascii_equal(value, "normal"_str))
        return Ok(ordered);
    bool seen[3]{};
    unsigned index{};
    while (!(value = value.trim_ascii()).is_empty()) {
        usize count;
        for (; count < value.len(); ++count) {
            const auto ch = value[count].to_primitive();
            if (ch == ' ' || ch == '\r' || ch == '\n' || ch == '\t')
                break;
        }
        auto [word, rest] = value.split_at(count);
        const auto phase = ascii_equal(word, "fill"_str)      ? PaintPhase::Fill
                           : ascii_equal(word, "stroke"_str)  ? PaintPhase::Stroke
                           : ascii_equal(word, "markers"_str) ? PaintPhase::Markers
                                                              : PaintPhase(3);
        if (unsigned(phase) >= 3 || seen[unsigned(phase)])
            return Err(ErrorCode::InvalidValue);
        ordered.phases[index++] = phase;
        seen[unsigned(phase)] = true;
        value = rest;
    }
    if (index == 0)
        return Err(ErrorCode::InvalidValue);
    for (unsigned i = 0; i < 3; ++i)
        if (!seen[i])
            ordered.phases[index++] = PaintPhase(i);
    return Ok(ordered);
}

auto effect_units(const Attributes &attributes, ref<str> name) -> Result<Option<bool>, Problem> {
    if (auto mode = attributes.find(name)) {
        if (*mode == "objectBoundingBox"_str)
            return Ok(Some(bool(true)));
        if (*mode == "userSpaceOnUse"_str)
            return Ok(Some(bool(false)));
        return Err(Problem{ErrorCode::InvalidValue, name});
    }
    return Ok(Option<bool>{});
}

auto effect_box(const Attributes &attributes, ref<str> units, ref<str> content_units) -> Result<EffectRect, Problem> {
    auto length = [&](ref<str> name) -> Result<Option<GradientLength>, Problem> {
        if (auto value = attributes.find(name))
            return Ok(Some(rstd_try(gradient_length(*value), Err(Problem{_e, name}))));
        return Ok(Option<GradientLength>{});
    };
    EffectRect box{rstd_try(length("x"_str)),
                   rstd_try(length("y"_str)),
                   rstd_try(length("width"_str)),
                   rstd_try(length("height"_str)),
                   rstd_try(effect_units(attributes, units)),
                   rstd_try(effect_units(attributes, content_units))};
    if ((box.width && box.width->value < 0) || (box.height && box.height->value < 0))
        return Err(Problem{ErrorCode::InvalidValue, "effect dimensions"_str});
    return Ok(box);
}

auto gradient_definition(Element element, const Attributes &attributes, const Style &style,
                         Option<Transform> presentation_transform, GradientTable &gradients, SourcePosition position)
    -> Result<GradientDefinition, Problem> {
    const bool linear = element == Element::LinearGradient;
    GradientDefinition def{.kind = linear ? GradientKind::Linear : GradientKind::Radial,
                           .interpolation = style.interpolation,
                           .color = style.color};
    if (auto units = attributes.find("gradientUnits"_str)) {
        if (*units == "objectBoundingBox"_str)
            def.units = Some(GradientUnits::ObjectBoundingBox);
        else if (*units == "userSpaceOnUse"_str)
            def.units = Some(GradientUnits::UserSpaceOnUse);
        else
            return Err(Problem{ErrorCode::InvalidValue, "gradientUnits"_str});
    }
    if (auto spread = attributes.find("spreadMethod"_str)) {
        if (*spread == "pad"_str)
            def.spread = Some(GradientSpread::Pad);
        else if (*spread == "repeat"_str)
            def.spread = Some(GradientSpread::Repeat);
        else if (*spread == "reflect"_str)
            def.spread = Some(GradientSpread::Reflect);
        else
            return Err(Problem{ErrorCode::InvalidValue, "spreadMethod"_str});
    }
    def.transform = presentation_transform;
    if (!def.transform)
        if (auto transform = attributes.find("gradientTransform"_str))
            def.transform =
                Some(rstd_try(detail::parse_transform(*transform), Err(Problem{_e, "gradientTransform"_str})));

    constexpr ref<str> line[]{"x1"_str, "y1"_str, "x2"_str, "y2"_str};
    constexpr ref<str> circles[]{"fx"_str, "fy"_str, "cx"_str, "cy"_str, "fr"_str, "r"_str};
    for (unsigned i = 0; i < (linear ? 4 : 6); ++i) {
        const auto name = linear ? line[i] : circles[i];
        if (auto value = attributes.find(name)) {
            auto parsed = rstd_try(gradient_length(*value), Err(Problem{_e, name}));
            if (i >= 4 && parsed.value < 0)
                return Err(Problem{ErrorCode::InvalidValue, name});
            def.coordinates[i] = Some(GradientLength(parsed));
        }
    }
    auto href = attributes.find("href"_str);
    if (!href)
        href = attributes.find(xlink_href);
    if (href && !href->is_empty()) {
        auto id = rstd_try(fragment(*href), Err(Problem{_e, "gradient href"_str}));
        def.target = Some(rstd_try(gradients.reference(id, position), Err(Problem{_e, "gradient href"_str})));
    }
    return Ok(rstd::move(def));
}

auto stop_definition(const Attributes &attributes, Declarations &declarations) -> Result<StopDefinition, Problem> {
    const auto defaulted = [](ref<str> text) {
        return ascii_equal(text, "initial"_str) || ascii_equal(text, "inherit"_str) || ascii_equal(text, "unset"_str);
    };
    const auto text = attributes.find("offset"_str).unwrap_or("0"_str);
    auto percent = text.strip_suffix("%"_str);
    if (percent && *percent != percent->trim_ascii())
        return Err(Problem{ErrorCode::InvalidValue, "offset"_str});
    const auto offset = rstd_try(detail::parse_number(percent.unwrap_or(text)), Err(Problem{_e, "offset"_str}));
    StopDefinition def{
        .stop = {rstd::cmp::max(0., rstd::cmp::min(1., text.ends_with("%"_str) ? offset / 100 : offset)), Paint{}}};
    if (auto value = declarations[Property::StopColor]; value && !defaulted(*value)) {
        def.stop.paint = rstd_try(color_paint(*value), Err(Problem{_e, "stop-color"_str}));
        if (def.stop.paint.kind == PaintKind::None)
            return Err(Problem{ErrorCode::InvalidValue, "stop-color"_str});
    }
    if (auto value = declarations[Property::StopOpacity]; value && !defaulted(*value))
        def.stop.paint.opacity = rstd_try(opacity(*value), Err(Problem{_e, "stop-opacity"_str}));
    if (auto value = declarations[Property::Color]; value) {
        if (ascii_equal(*value, "initial"_str)) {
            def.inherit_color = false;
        } else if (!defaulted(*value) && !ascii_equal(*value, "currentColor"_str)) {
            auto color = rstd_try(color_paint(*value), Err(Problem{_e, "color"_str}));
            if (color.kind == PaintKind::None)
                return Err(Problem{ErrorCode::InvalidValue, "color"_str});
            def.inherit_color = false;
            def.color = Some(Color(color.color));
        }
    }
    return Ok(rstd::move(def));
}

auto next_word(ref<str> &value) -> ref<str> {
    value = value.trim_ascii();
    usize end{};
    for (; end < value.len(); ++end) {
        auto ch = value[end].to_primitive();
        if (ch == ' ' || ch == '\r' || ch == '\n' || ch == '\t')
            break;
    }
    auto [word, rest] = value.split_at(end);
    value = rest.trim_ascii();
    return word;
}

auto preserve_aspect_ratio(Viewport &viewport, ref<str> text) -> bool {
    const auto align = next_word(text);
    if (align == "none"_str) {
        viewport.aspect = Aspect::None;
    } else {
        if (align.len() != usize(8) || !align.is_ascii() || align[usize(0)].to_primitive() != 'x' ||
            align[usize(4)].to_primitive() != 'Y')
            return false;
        auto parse_align = [](ref<str> axis) -> Option<Align> {
            if (axis == "Min"_str)
                return Some(Align::Min);
            if (axis == "Mid"_str)
                return Some(Align::Mid);
            if (axis == "Max"_str)
                return Some(Align::Max);
            return None();
        };
        auto x = parse_align(align.get(usize(1), usize(4)).unwrap());
        auto y = parse_align(align.get(usize(5), usize(8)).unwrap());
        if (!x || !y)
            return false;
        viewport.x = *x;
        viewport.y = *y;
    }
    auto mode = next_word(text);
    if (!text.is_empty() || (!mode.is_empty() && mode != "meet"_str && mode != "slice"_str))
        return false;
    if (viewport.aspect != Aspect::None)
        viewport.aspect = mode == "slice"_str ? Aspect::Slice : Aspect::Meet;
    return true;
}

enum class ViewportSizing { Attributes, Icon, Deferred };

auto root_viewport(const Attributes &attributes, ViewportSizing sizing = ViewportSizing::Attributes)
    -> Result<Viewport, Problem> {
    const auto dimension = [&](ref<str> name) -> Result<Option<double>, Problem> {
        if (auto value = attributes.find(name)) {
            if (auto percent = value->strip_suffix("%"_str)) {
                if (percent->trim_ascii() != *percent)
                    return Err(Problem{ErrorCode::InvalidValue, name});
                auto factor = rstd_try(detail::parse_number(*percent), Err(Problem{_e, name}));
                if (factor == 100)
                    return Ok(Option<double>{});
                return Err(Problem{ErrorCode::Unsupported, name});
            }
        }
        return attributes.length(name, true);
    };
    Viewport result;
    const auto view_box = attributes.find("viewBox"_str);
    if (sizing == ViewportSizing::Attributes || (sizing == ViewportSizing::Icon && !view_box)) {
        result.width = rstd_try(dimension("width"_str));
        result.height = rstd_try(dimension("height"_str));
    }
    if (result.width.unwrap_or(0) < 0 || result.height.unwrap_or(0) < 0)
        return Err(Problem{ErrorCode::InvalidValue, "viewport size"_str});
    if (view_box) {
        auto parsed = rstd_try(detail::parse_view_box(*view_box), Err(Problem{_e, "viewBox"_str}));
        if (parsed.width < 0 || parsed.height < 0)
            return Err(Problem{ErrorCode::InvalidValue, "viewBox"_str});
        result.view_box = Some(parsed);
        if (sizing == ViewportSizing::Icon) {
            if (parsed.width == 0 || parsed.height == 0)
                return Err(Problem{ErrorCode::InvalidValue, "viewBox"_str});
            result.width = Some(parsed.width);
            result.height = Some(parsed.height);
        }
    }
    if (sizing == ViewportSizing::Icon && (!result.width || !result.height))
        return Err(Problem{ErrorCode::InvalidValue, "viewport size"_str});
    if (auto align = attributes.find("preserveAspectRatio"_str))
        if (!preserve_aspect_ratio(result, *align))
            return Err(Problem{ErrorCode::InvalidValue, "preserveAspectRatio"_str});
    return Ok(result);
}

struct ShapeGeometry {
    usize index;
    Element element;
    GradientLength x, y, width, height;
    Option<GradientLength> rx, ry;

    auto path(Size view) const -> Result<Vec<PathCommand>, Problem> {
        const auto resolve = [](GradientLength length, double extent) {
            return length.percentage ? length.value * extent : length.value;
        };
        const auto left = resolve(x, view.width), top = resolve(y, view.height);
        const auto w = resolve(width, view.width), h = resolve(height, view.height);
        const auto a = element == Element::Circle ? width.resolve_diagonal(view)
                                                  : resolve(rx ? *rx : GradientLength{}, view.width);
        const auto b = element == Element::Circle ? a : resolve(ry ? *ry : GradientLength{}, view.height);
        const auto horizontal = rx ? a : b, vertical = ry ? b : a;
        if (!__builtin_isfinite(__builtin_fabs(left) + __builtin_fabs(w) + horizontal) ||
            !__builtin_isfinite(__builtin_fabs(top) + __builtin_fabs(h) + vertical))
            return Err(Problem{ErrorCode::InvalidValue, "shape bounds"_str});
        if (element == Element::Line) {
            Vec<PathCommand> commands;
            commands.push(PathCommand{PathVerb::Move, {left, top}});
            commands.push(PathCommand{PathVerb::Line, {w, h}});
            return Ok(rstd::move(commands));
        }
        if (element == Element::Rect)
            return Ok(detail::rect_path({left, top, w, h}, horizontal, vertical));
        return Ok(detail::ellipse_path({left, top}, horizontal, vertical));
    }
};

auto shape_path(Element element, const Attributes &attributes, usize index, bool root_coordinates,
                const Viewport &viewport, Vec<ShapeGeometry> &pending) -> Result<Vec<PathCommand>, Problem> {
    if (element == Element::Path) {
        auto data = attributes.find("d"_str).unwrap_or(""_str);
        if (data.is_empty() || data == "none"_str)
            return Ok(Vec<PathCommand>{});
        return Ok(rstd_try(detail::parse_path(data), Err(Problem{_e, "d"_str})));
    }
    if (element == Element::Polygon || element == Element::Polyline) {
        auto points = attributes.find("points"_str).unwrap_or(""_str);
        return Ok(rstd_try(detail::parse_points(points, element == Element::Polygon), Err(Problem{_e, "points"_str})));
    }
    bool relative{};
    auto length = [&](ref<str> key, bool dimension = false) -> Result<Option<GradientLength>, Problem> {
        auto value = attributes.find(key);
        if (!value || (dimension && *value == "auto"_str))
            return Ok(Option<GradientLength>{});
        auto parsed = rstd_try(gradient_length(*value), Err(Problem{_e, key}));
        if (dimension && parsed.value < 0)
            return Err(Problem{ErrorCode::InvalidValue, key});
        relative |= parsed.percentage;
        return Ok(Some(parsed));
    };
    ShapeGeometry geometry{index, element};
    if (element == Element::Line) {
        geometry.x = rstd_try(length("x1"_str)).unwrap_or(GradientLength{});
        geometry.y = rstd_try(length("y1"_str)).unwrap_or(GradientLength{});
        geometry.width = rstd_try(length("x2"_str)).unwrap_or(GradientLength{});
        geometry.height = rstd_try(length("y2"_str)).unwrap_or(GradientLength{});
    } else {
        const bool rect = element == Element::Rect;
        geometry.x = rstd_try(length(rect ? "x"_str : "cx"_str)).unwrap_or(GradientLength{});
        geometry.y = rstd_try(length(rect ? "y"_str : "cy"_str)).unwrap_or(GradientLength{});
        if (element == Element::Circle) {
            geometry.width = rstd_try(length("r"_str, true)).unwrap_or(GradientLength{});
        } else {
            geometry.rx = rstd_try(length("rx"_str, true));
            geometry.ry = rstd_try(length("ry"_str, true));
            if (rect) {
                geometry.width = rstd_try(length("width"_str, true)).unwrap_or(GradientLength{});
                geometry.height = rstd_try(length("height"_str, true)).unwrap_or(GradientLength{});
            }
        }
    }
    if (relative && !root_coordinates)
        return Err(Problem{ErrorCode::Unsupported, "relative shape viewport"_str});
    if (relative && !viewport.view_box) {
        pending.push(rstd::move(geometry));
        return Ok(Vec<PathCommand>{});
    }
    return geometry.path(viewport.user_size({}));
}

auto valid(Transform value) -> bool {
    return __builtin_isfinite(value.a) && __builtin_isfinite(value.b) && __builtin_isfinite(value.c) &&
           __builtin_isfinite(value.d) && __builtin_isfinite(value.e) && __builtin_isfinite(value.f);
}

struct Reader {
#if !VECSVG_WEB_XML
    XML_Parser parser;
#endif
    bool icon;
    ReadOptions options;
    Vec<Scope> scopes;
    Vec<SourceNode> nodes;
    Vec<ShapeGeometry> pending;
    ElementIds ids{ElementIds::make()};
    GradientTable gradients;
    Vec<PendingReference> paint_refs, marker_refs;
    Vec<Dash> dashes;
    Vec<FilterGraph> filters;
    Option<FilterBuilder> filter_builder;
    Viewport viewport;
    Option<Error> failure;
    usize elements{}, commands{};

#if VECSVG_WEB_XML
    auto position() const -> SourcePosition { return {}; }
#else
    ~Reader() { XML_ParserFree(parser); }

    auto position() const -> SourcePosition {
        return {usize(XML_GetCurrentLineNumber(parser)), usize(XML_GetCurrentColumnNumber(parser) + 1)};
    }

#endif
    auto error(Problem problem) const -> Error {
        const auto source = position();
        return {problem.code, source.line, source.column, String::make(problem.detail)};
    }

    void stop(Problem problem) {
        failure = Some(error(problem));
#if !VECSVG_WEB_XML
        XML_StopParser(parser, XML_FALSE);
#endif
    }

    auto add(SourceNode node, const Attributes &attributes, Option<usize> parent) -> Result<usize, Problem> {
        const auto index = nodes.len();
        if (auto id = attributes.find("id"_str); id && !id->is_empty()) {
            if (!ids.get(*id))
                ids.insert(String::make(*id), index);
            else if (!options.first_id_wins)
                return Err(Problem{ErrorCode::InvalidValue, "duplicate SVG id"_str});
        }
        if (parent)
            nodes[*parent].children.push(usize(index));
        nodes.push(rstd::move(node));
        return Ok(usize(index));
    }

    auto start_primitive(ref<str> name, const Attributes &attributes) -> Result<empty, Problem> {
        Vec<FilterAttribute> values;
        Declarations declarations{};
        for (auto attr = attributes.pairs; attr[0]; attr += 2) {
            auto key = xml_text(attr[0]);
            const auto value = xml_text(attr[1]).trim_ascii();
            if (key != "style"_str && !ignored_attribute(key) &&
                !set_declaration(declarations, Element::Filter, key, value, false))
                values.push({key, value});
        }
        if (auto style = attributes.find("style"_str))
            (void)rstd_try(style_declarations(*style, declarations, Element::Filter));
        const bool has_flood = name == "feFlood"_str || name == "feDropShadow"_str;
        for (unsigned i{}; i < unsigned(Property::Count); ++i) {
            const auto property = Property(i);
            if (declarations[property] && property != Property::Color && property != Property::FilterInterpolation &&
                (!has_flood || (property != Property::FloodColor && property != Property::FloodOpacity)))
                return Err(Problem{ErrorCode::Unsupported, property_names[i]});
        }
        auto style = scopes[scopes.len() - usize(1)].style;
        const auto inherited = [](ref<str> value) {
            return ascii_equal(value, "inherit"_str) || ascii_equal(value, "unset"_str);
        };
        const auto initial = [](ref<str> value) {
            return ascii_equal(value, "initial"_str) || ascii_equal(value, "unset"_str);
        };
        if (auto value = declarations[Property::Color]; value && !inherited(*value))
            (void)rstd_try(apply_color(style, *value), Err(Problem{_e, "color"_str}));
        if (auto value = declarations[Property::FilterInterpolation]; value && !inherited(*value))
            style.filter_interpolation = rstd_try(interpolation_value(*value, GradientInterpolation::LinearRgb),
                                                  Err(Problem{_e, "color-interpolation-filters"_str}));
        Color flood;
        if (auto value = declarations[Property::FloodColor]; value && !initial(*value)) {
            auto paint = rstd_try(color_paint(*value), Err(Problem{_e, "flood-color"_str}));
            if (paint.kind == PaintKind::CurrentColor)
                flood = style.color.unwrap_or(Color{});
            else if (paint.kind == PaintKind::Color)
                flood = paint.color;
            else
                return Err(Problem{ErrorCode::InvalidValue, "flood-color"_str});
        }
        if (auto value = declarations[Property::FloodOpacity]; value && !initial(*value))
            flood.a *= rstd_try(opacity(*value), Err(Problem{_e, "flood-opacity"_str}));
        (void)rstd_try(filter_builder->start(name, values.as_slice(), style.filter_interpolation, flood, options),
                       Err(Problem{_e.code, _e.detail}));
        scopes.push(Scope{.style = style, .filter_primitive = true});
        return Ok(empty{});
    }

    auto effect_property(SourceNode &node, Property property, ref<str> value) -> Result<empty, ErrorCode> {
        const auto reset = ascii_equal(value, "initial"_str) || ascii_equal(value, "unset"_str);
        const auto none = ascii_equal(value, "none"_str);
        if (ascii_equal(value, "inherit"_str))
            return Err(ErrorCode::Unsupported);
        switch (property) {
        case Property::Opacity:
            node.opacity = reset ? 1 : rstd_try(opacity(value));
            return Ok(empty{});
        case Property::MixBlendMode:
            node.blend = reset ? BlendMode::Normal : rstd_try(parse_blend(value));
            return Ok(empty{});
        case Property::Isolation:
            if (!reset && value != "auto"_str && value != "isolate"_str)
                return Err(ErrorCode::InvalidValue);
            node.isolate = value == "isolate"_str;
            return Ok(empty{});
        case Property::MaskType:
            if (node.element != Element::Mask)
                return Err(ErrorCode::Unsupported);
            if (!reset && value != "alpha"_str && value != "luminance"_str)
                return Err(ErrorCode::InvalidValue);
            node.mask_mode = value == "alpha"_str ? MaskMode::Alpha : MaskMode::Luminance;
            return Ok(empty{});
        case Property::FilterInterpolation:
            node.style.values.filter_interpolation =
                rstd_try(interpolation_value(value, GradientInterpolation::LinearRgb));
            return Ok(empty{});
        case Property::ClipPath:
        case Property::Mask:
        case Property::Filter: {
            if (reset || none)
                return Ok(empty{});
            auto id = String::make(rstd_try(url_reference(value)));
            auto &target = property == Property::ClipPath ? node.clip
                           : property == Property::Mask   ? node.mask
                                                          : node.filter;
            target = Some(rstd::move(id));
            return Ok(empty{});
        }
        case Property::StrokeDasharray:
            if (!reset && !none) {
                auto dash = rstd_try(dash_array(value));
                node.style.values.stroke.dash = Some(usize(dashes.len()));
                dashes.push(rstd::move(dash));
            }
            return Ok(empty{});
        case Property::StrokeDashoffset:
            node.style.values.stroke.dash_offset = reset ? GradientLength{} : rstd_try(gradient_length(value));
            return Ok(empty{});
        case Property::VectorEffect:
            if (!reset && !none && value != "non-scaling-stroke"_str)
                return Err(ErrorCode::Unsupported);
            node.style.values.stroke.non_scaling = value == "non-scaling-stroke"_str;
            return Ok(empty{});
        case Property::PaintOrder:
            node.style.values.order = reset ? PaintOrder{} : rstd_try(paint_order(value));
            return Ok(empty{});
        case Property::MarkerStart:
        case Property::MarkerMid:
        case Property::MarkerEnd: {
            const auto index = unsigned(property) - unsigned(Property::MarkerStart);
            if (!reset && !none) {
                const auto id = rstd_try(url_reference(value));
                node.style.values.markers[index] = Some(rstd_try(pending_reference(marker_refs, id, position())));
            }
            return Ok(empty{});
        }
        default:
            return Err(ErrorCode::Unsupported);
        }
    }

    auto read_marker(SourceNode &node, const Attributes &attributes) -> Result<empty, Problem> {
        node.viewport = rstd_try(root_viewport(attributes));
        const auto width = rstd_try(attributes.length("markerWidth"_str));
        const auto height = rstd_try(attributes.length("markerHeight"_str));
        node.viewport.width = Some(width ? *width : 3.);
        node.viewport.height = Some(height ? *height : 3.);
        if (*node.viewport.width < 0 || *node.viewport.height < 0)
            return Err(Problem{ErrorCode::InvalidValue, "marker size"_str});
        node.marker.ref_x = rstd_try(attributes.length("refX"_str)).unwrap_or(0);
        node.marker.ref_y = rstd_try(attributes.length("refY"_str)).unwrap_or(0);
        if (auto units = attributes.find("markerUnits"_str)) {
            if (*units != "strokeWidth"_str && *units != "userSpaceOnUse"_str)
                return Err(Problem{ErrorCode::InvalidValue, "markerUnits"_str});
            node.marker.stroke_units = *units == "strokeWidth"_str;
        }
        if (auto orient = attributes.find("orient"_str)) {
            if (*orient == "auto"_str) {
                node.marker.orient = MarkerDefinition::Orient::Auto;
            } else if (*orient == "auto-start-reverse"_str) {
                node.marker.orient = MarkerDefinition::Orient::AutoStartReverse;
            } else {
                constexpr double pi = 3.14159265358979323846;
                auto angle = *orient;
                double scale = pi / 180;
                if (auto radians = angle.strip_suffix("rad"_str)) {
                    angle = *radians;
                    scale = 1;
                } else if (auto degrees = angle.strip_suffix("deg"_str)) {
                    angle = *degrees;
                } else if (auto turns = angle.strip_suffix("turn"_str)) {
                    angle = *turns;
                    scale = 2 * pi;
                }
                node.marker.angle = rstd_try(detail::parse_number(angle), Err(Problem{_e, "orient"_str})) * scale;
                if (!f64(node.marker.angle).is_finite())
                    return Err(Problem{ErrorCode::InvalidValue, "orient"_str});
            }
        }
        return Ok(empty{});
    }

    auto read_effect(SourceNode &node, const Attributes &attributes) -> Result<empty, Problem> {
        if (node.element == Element::Mask) {
            node.effect = rstd_try(effect_box(attributes, "maskUnits"_str, "maskContentUnits"_str));
        } else if (node.element == Element::Filter) {
            node.effect = rstd_try(effect_box(attributes, "filterUnits"_str, "primitiveUnits"_str));
            node.filter_definition = Some(usize(filters.len()));
        } else {
            node.effect = rstd_try(effect_box(attributes, "patternUnits"_str, "patternContentUnits"_str));
            node.viewport = rstd_try(root_viewport(attributes, ViewportSizing::Deferred));
            node.pattern_alignment = attributes.find("preserveAspectRatio"_str).is_some();
            if (auto value = attributes.find("patternTransform"_str)) {
                node.transform = rstd_try(detail::parse_transform(*value), Err(Problem{_e, "patternTransform"_str}));
                node.pattern_transform = true;
            }
            auto href = attributes.find("href"_str);
            if (!href)
                href = attributes.find(xlink_href);
            if (href && !href->is_empty())
                node.href = Some(String::make(rstd_try(fragment(*href), Err(Problem{_e, "pattern href"_str}))));
        }
        return Ok(empty{});
    }

    auto start(ref<str> raw_name, const Attributes &attributes) -> Result<empty, Problem> {
        if (scopes.len() >= max_depth)
            return Err(Problem{ErrorCode::Limit, "element depth"_str});
        if (++elements > max_elements)
            return Err(Problem{ErrorCode::Limit, "element count"_str});
        usize count{};
        for (auto attr = attributes.pairs; attr[0]; attr += 2)
            if (++count > max_attributes)
                return Err(Problem{ErrorCode::Limit, "attributes"_str});
        auto parent = scopes.is_empty() ? Scope{} : scopes[scopes.len() - usize(1)];
        const bool root = scopes.is_empty();
        auto name = svg_local_name(raw_name);
        if (parent.skipped || (!root && !name)) {
            scopes.push(Scope{.skipped = true});
            return Ok(empty{});
        }
        auto element = name ? element_kind(*name) : None();
        if (root && (!element || *element != Element::Svg))
            return Err(Problem{ErrorCode::InvalidValue, "root svg element"_str});
        if (element && *element == Element::Metadata) {
            // Metadata is unavailable as a graphics target, but its ID still belongs to this document.
            if (auto id = attributes.find("id"_str); id && !id->is_empty())
                (void)rstd_try(add({.element = *element, .position = position()}, attributes, parent.node));
            scopes.push(Scope{.skipped = true});
            return Ok(empty{});
        }
        if (filter_builder)
            return start_primitive(*name, attributes);
        if (!element || (!root && *element == Element::Svg))
            return Err(Problem{ErrorCode::Unsupported, name.unwrap_or(raw_name)});

        auto layout = InlineLayout::Svg;
        if (root && icon) {
            viewport = rstd_try(root_viewport(attributes, ViewportSizing::Icon));
            layout = viewport.view_box ? InlineLayout::IconViewBox : InlineLayout::IconAbsolute;
        }
        auto declarations = rstd_try(attributes.declarations(*element, layout));
        if (*element == Element::Stop) {
            if (!parent.gradient)
                return Err(Problem{ErrorCode::InvalidValue, "stop parent"_str});
            for (unsigned i = 0; i < unsigned(Property::Count); ++i) {
                const auto property = Property(i);
                if (declarations[property] && property != Property::Color && property != Property::StopColor &&
                    property != Property::StopOpacity)
                    return Err(Problem{ErrorCode::Unsupported, property_names[i]});
            }
            (void)rstd_try(gradients.add_stop(*parent.gradient, rstd_try(stop_definition(attributes, declarations))),
                           Err(Problem{_e, "gradient stops"_str}));
            auto index = rstd_try(add({.element = *element, .position = position()}, attributes, parent.node));
            scopes.push(Scope{.node = Some(index)});
            return Ok(empty{});
        }
        if (!root && (!parent.node || !is_container(nodes[*parent.node].element)))
            return Err(Problem{ErrorCode::InvalidValue, "shape child"_str});
        if (parent.node && nodes[*parent.node].element == Element::ClipPath && !is_basic_shape(*element) &&
            *element != Element::Use)
            return Err(Problem{ErrorCode::Unsupported, "clipPath child"_str});

        SourceNode node{.element = *element,
                        .position = position(),
                        .inherited_clip_rule = parent.style.clip_rule,
                        .inherited_visibility = parent.style.visible,
                        .inherited_style = parent.style};
        for (unsigned i = 0; i < unsigned(Property::Count); ++i) {
            const auto property = Property(i);
            auto value = declarations[property];
            if (!value)
                continue;
            const bool inherited = inherited_property(property);
            if (inherited && (ascii_equal(*value, "inherit"_str) || ascii_equal(*value, "unset"_str) ||
                              (property == Property::Color && ascii_equal(*value, "currentColor"_str))))
                continue;
            auto applied = property == Property::Opacity || property >= Property::ClipPath
                               ? effect_property(node, property, *value)
                               : apply_property(node.style.values, node.transform, node.display, property, *value,
                                                paint_refs, position());
            if (applied.is_err())
                return Err(Problem{applied.unwrap_err(), property_names[i]});
            if (inherited || property == Property::VectorEffect)
                node.style.set(property);
        }
        const auto style = node.style.apply(parent.style);
        if (is_gradient(*element)) {
            const auto id = attributes.find("id"_str).unwrap_or(""_str);
            const auto index = rstd_try(gradients.reference(id, position()), Err(Problem{_e, "gradient id"_str}));
            auto definition = rstd_try(gradient_definition(
                *element, attributes, style,
                declarations[Property::Transform] ? Some(node.transform) : Option<Transform>{}, gradients, position()));
            (void)rstd_try(gradients.set(index, rstd::move(definition)), Err(Problem{_e, "gradient id"_str}));
            auto owner = rstd_try(add(rstd::move(node), attributes, parent.node));
            scopes.push(Scope{style, Some(owner), Some(usize(index))});
            return Ok(empty{});
        }

        if (root) {
            if (!icon)
                viewport = rstd_try(root_viewport(attributes));
            if (auto overflow = declarations.overflow) {
                if (!ascii_equal(*overflow, "hidden"_str))
                    return Err(Problem{ErrorCode::Unsupported, "overflow"_str});
                viewport.overflow_hidden = true;
            }
            viewport.transform = node.transform;
            node.transform = {};
        } else if (*element == Element::Use || *element == Element::Symbol) {
            node.viewport = rstd_try(root_viewport(attributes));
            if (*element == Element::Use) {
                const auto x = rstd_try(attributes.length("x"_str)).unwrap_or(0);
                const auto y = rstd_try(attributes.length("y"_str)).unwrap_or(0);
                node.transform = node.transform * Transform{1, 0, 0, 1, x, y};
                auto href = attributes.find("href"_str);
                if (!href)
                    href = attributes.find(xlink_href);
                if (href && !href->is_empty())
                    node.href = Some(String::make(rstd_try(fragment(*href), Err(Problem{_e, "use href"_str}))));
            }
        } else if (*element == Element::ClipPath) {
            if (auto units = attributes.find("clipPathUnits"_str)) {
                if (*units == "objectBoundingBox"_str)
                    node.object_box = true;
                else if (*units != "userSpaceOnUse"_str)
                    return Err(Problem{ErrorCode::InvalidValue, "clipPathUnits"_str});
            }
        } else if (*element == Element::Marker) {
            (void)rstd_try(read_marker(node, attributes));
        } else if (*element == Element::Mask || *element == Element::Pattern || *element == Element::Filter) {
            (void)rstd_try(read_effect(node, attributes));
            if (*element == Element::Filter)
                filter_builder = Some(FilterBuilder{});
        } else if (is_basic_shape(*element)) {
            node.path_length = rstd_try(attributes.length("pathLength"_str));
            if (node.path_length && *node.path_length < 0)
                return Err(Problem{ErrorCode::InvalidValue, "pathLength"_str});
            node.path =
                rstd_try(shape_path(*element, attributes, nodes.len(), parent.root_coordinates, viewport, pending));
            if (node.path.len() > max_commands - commands)
                return Err(Problem{ErrorCode::Limit, "source path commands"_str});
            commands += node.path.len();
            node.bounds = rstd_try(detail::path_bounds(node.path.as_slice()), Err(Problem{_e, "shape bounds"_str}));
        }
        if (!valid(node.transform))
            return Err(Problem{ErrorCode::InvalidValue, "transform"_str});
        auto index = rstd_try(add(rstd::move(node), attributes, parent.node));
        Scope scope{style, Some(index)};
        scope.root_coordinates = root || (*element == Element::Group && parent.root_coordinates);
        scopes.push(rstd::move(scope));
        return Ok(empty{});
    }

    auto finish_paints() -> Result<Vec<PaintTarget>, Error> {
        Vec<PaintTarget> resolved;
        resolved.reserve(paint_refs.len());
        for (const auto &paint : paint_refs) {
            const auto id = paint.id.as_str();
            const auto target = ids.get(id);
            if (!target)
                return Err(Error{ErrorCode::InvalidValue, paint.position.line, paint.position.column,
                                 String::make("gradient reference target"_str)});
            const auto kind = nodes[**target].element;
            if (kind == Element::Pattern) {
                resolved.push({true, **target});
            } else if (is_gradient(kind)) {
                const auto handle = rstd_try(
                    gradients.reference(id, paint.position),
                    Err(Error{_e, paint.position.line, paint.position.column, String::make("gradient reference"_str)}));
                resolved.push({false, handle});
            } else {
                return Err(Error{ErrorCode::InvalidValue, paint.position.line, paint.position.column,
                                 String::make("paint reference element"_str)});
            }
        }
        return Ok(rstd::move(resolved));
    }

    void end(ref<str> name) {
        if (failure)
            return;
        const auto scope = scopes.pop().unwrap();
        if (scope.filter_primitive) {
            auto result = filter_builder->end(svg_local_name(name).unwrap_or(ref<str>{}));
            if (result.is_err()) {
                auto error = result.unwrap_err();
                stop({error.code, error.detail});
            }
        } else if (scope.node && nodes[*scope.node].element == Element::Filter) {
            auto filter = rstd::move(filter_builder).unwrap().finish();
            filter_builder = None();
            filters.push(rstd::move(filter));
        }
    }

#if !VECSVG_WEB_XML
    static void XMLCALL start_element(void *context, const XML_Char *name, const XML_Char **attributes) noexcept {
        auto &reader = *static_cast<Reader *>(context);
        auto result = reader.start(xml_text(name), Attributes{attributes});
        if (result.is_err())
            reader.stop(result.unwrap_err());
    }

    static void XMLCALL end_element(void *context, const XML_Char *name) noexcept {
        static_cast<Reader *>(context)->end(xml_text(name));
    }

    static void XMLCALL start_doctype(void *context, const XML_Char *name, const XML_Char *, const XML_Char *,
                                      int internal_subset) noexcept {
        auto &reader = *static_cast<Reader *>(context);
        if (!reader.options.ignore_svg_doctype || internal_subset || xml_text(name) != "svg"_str)
            reader.stop({ErrorCode::Unsupported, "DOCTYPE"_str});
    }

    static int XMLCALL external_entity(XML_Parser parser, const XML_Char *, const XML_Char *, const XML_Char *,
                                       const XML_Char *) noexcept {
        static_cast<Reader *>(XML_GetUserData(parser))->stop({ErrorCode::Unsupported, "external entity"_str});
        return XML_STATUS_ERROR;
    }

    static void XMLCALL processing_instruction(void *context, const XML_Char *target, const XML_Char *) noexcept {
        if (xml_text(target) == "xml-stylesheet"_str)
            static_cast<Reader *>(context)->stop({ErrorCode::Unsupported, "xml-stylesheet"_str});
    }
#endif
};
} // namespace

struct ImageSource::State {
    Viewport viewport;
    Vec<SourceNode> nodes;
    ElementIds ids;
    Vec<ShapeGeometry> pending;
    Vec<PaintTarget> paints;
    Vec<PendingReference> markers;
    Vec<FilterGraph> filters;
    rstd::sync::Arc<Document::Resources> resources;
    usize commands;
};

ImageSource::ImageSource(Box<State> state) : state_(rstd::move(state)) {}
ImageSource::ImageSource(ImageSource &&) = default;
auto ImageSource::operator=(ImageSource &&) -> ImageSource & = default;
ImageSource::~ImageSource() = default;

auto ImageSource::parse(slice<u8> bytes, bool icon, ReadOptions options) -> Result<ImageSource, Error> {
    if (bytes.len() > max_input_bytes)
        return Err(Error{ErrorCode::Limit, {}, {}, String::make("input size"_str)});
#if VECSVG_WEB_XML
    Reader reader{.icon = icon, .options = options};
    const auto invalid = [&] { return reader.error({ErrorCode::Xml, "invalid XML"_str}); };
    auto source = rstd_try(rstd::str_::from_utf8(bytes), Err(invalid()));
    auto events = rstd_try(parse_xml(source), Err(invalid()));
    if (auto rejected = events.as_string())
        return Err(reader.error({ErrorCode::Unsupported, rejected->as_str()}));
    auto count = events.array_length();
    if (!count || *count == usize())
        return Err(invalid());
    for (usize i{}; i < *count; ++i) {
        auto event = events.at(i);
        if (auto end_name = event.as_string()) {
            if (reader.scopes.is_empty())
                return Err(invalid());
            reader.end(end_name->as_str());
        } else {
            auto size = event.array_length();
            if (!size || *size % usize(2) == usize())
                return Err(invalid());
            if (*size / usize(2) > max_attributes)
                return Err(reader.error({ErrorCode::Limit, "attributes"_str}));
            auto name = event.at(usize()).as_string();
            if (!name)
                return Err(invalid());
            Vec<String> fields;
            for (usize n{1}; n < *size; ++n) {
                auto value = event.at(n).as_string();
                if (!value)
                    return Err(invalid());
                value->push_str("\0"_str);
                fields.push(value.take().unwrap());
            }
            Vec<const char *> pairs;
            for (const auto &value : fields)
                pairs.push(reinterpret_cast<const char *>(value.as_str().as_bytes().as_raw_ptr()));
            pairs.push(nullptr);
            rstd_try(reader.start(name->as_str(), Attributes{pairs.as_slice().as_raw_ptr()}), Err(reader.error(_e)));
        }
        if (reader.failure)
            return Err(reader.failure.take().unwrap());
    }
    if (!reader.scopes.is_empty())
        return Err(invalid());
#else
    auto parser = XML_ParserCreateNS("UTF-8", namespace_separator);
    if (!parser)
        return Err(Error{ErrorCode::Limit, {}, {}, String::make("XML parser allocation"_str)});
    Reader reader{.parser = parser, .icon = icon, .options = options};
    XML_SetUserData(parser, &reader);
    XML_SetElementHandler(parser, Reader::start_element, Reader::end_element);
    XML_SetStartDoctypeDeclHandler(parser, Reader::start_doctype);
    XML_SetExternalEntityRefHandler(parser, Reader::external_entity);
    XML_SetProcessingInstructionHandler(parser, Reader::processing_instruction);
    const auto data = bytes.is_empty() ? "" : reinterpret_cast<const char *>(bytes.as_raw_ptr());
    if (XML_Parse(parser, data, static_cast<int>(bytes.len().to_primitive()), XML_TRUE) != XML_STATUS_OK) {
        if (reader.failure)
            return Err(reader.failure.take().unwrap());
        const auto code = XML_GetErrorCode(parser);
        return Err(reader.error(
            {code == XML_ERROR_NO_MEMORY ? ErrorCode::Limit : ErrorCode::Xml, xml_text(XML_ErrorString(code))}));
    }
#endif
    auto paints = rstd_try(reader.finish_paints());
    auto gradients = rstd_try(reader.gradients.finish());
    auto resources = rstd::sync::Arc<Document::Resources>::make(
        Document::Resources{rstd::move(gradients), rstd::move(reader.dashes)});
    return Ok(ImageSource(
        Box<State>::make(State{reader.viewport, rstd::move(reader.nodes), rstd::move(reader.ids),
                               rstd::move(reader.pending), rstd::move(paints), rstd::move(reader.marker_refs),
                               rstd::move(reader.filters), rstd::move(resources), reader.commands})));
}

auto ImageSource::read(slice<u8> bytes, ReadOptions options) -> Result<ImageSource, Error> {
    return parse(bytes, false, options);
}

auto ImageSource::viewport() const -> const Viewport & { return state_->viewport; }
auto ImageSource::needs_viewport() const -> bool { return !state_->pending.is_empty(); }

auto ImageSource::resolve(Option<Size> target) -> Result<Document, Error> {
    auto &state = *state_;
    auto view = state.viewport;
    if (needs_viewport()) {
        if (!target)
            target = view.intrinsic_size();
        if (!target || !__builtin_isfinite(target->width) || !__builtin_isfinite(target->height) || target->width < 0 ||
            target->height < 0)
            return Err(Error{ErrorCode::Unsupported, {}, {}, String::make("shape viewport"_str)});
        view.width = Some(double(target->width));
        view.height = Some(double(target->height));
        usize commands = state.commands;
        for (const auto &pending : state.pending) {
            auto &node = state.nodes[pending.index];
            auto error = [&](ErrorCode code, ref<str> detail) {
                return Error{code, node.position.line, node.position.column, String::make(detail)};
            };
            node.path = rstd_try(pending.path(*target), Err(error(_e.code, _e.detail)));
            if (node.path.len() > max_commands - commands)
                return Err(error(ErrorCode::Limit, "source path commands"_str));
            commands += node.path.len();
            node.bounds = rstd_try(detail::path_bounds(node.path.as_slice()), Err(error(_e, "shape bounds"_str)));
        }
    }
    Vec<FilterGraph> filters;
    for (const auto &filter : state.filters)
        filters.push({Vec<FilterPrimitive>::from(filter.steps.as_slice())});
    auto content = rstd_try(normalize_content(state.nodes.as_slice(), state.ids, view, state.paints.as_slice(),
                                              state.markers.as_slice(), rstd::move(filters)));
    return Ok(Document(rstd::sync::Arc<Document::Data>::make(
        Document::Data{state.viewport, rstd::move(content.shapes), state.resources.clone(), rstd::move(content.clips),
                       rstd::move(content.draws), rstd::move(content.layers), rstd::move(content.filters),
                       rstd::move(content.patterns)})));
}

auto read(slice<u8> bytes, ReadOptions options) -> Result<Document, Error> {
    auto image = rstd_try(ImageSource::read(bytes, options));
    return image.resolve();
}

auto read_icon(slice<u8> bytes) -> Result<Document, Error> {
    auto image = rstd_try(ImageSource::parse(bytes, true, {}));
    return image.resolve();
}
} // namespace vecsvg
