module;
#define XML_STATIC
#define XML_ENABLE_VISIBILITY 0
#include <expat.h>
#undef XML_ENABLE_VISIBILITY
#undef XML_STATIC
#include <rstd/macro.hpp>

module vecsvg;
import :reader;
import :content;
import :geometry;
import :gradient;
import licolor;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecsvg {
namespace {
using namespace detail;

constexpr auto namespace_separator = '\x1f';
constexpr auto xml_namespace = "http://www.w3.org/XML/1998/namespace\x1f"_str;
constexpr auto svg_namespace = "http://www.w3.org/2000/svg\x1f"_str;
constexpr auto xlink_href = "http://www.w3.org/1999/xlink\x1f"
                            "href"_str;
constexpr usize max_input_bytes{2 * 1024 * 1024};
constexpr usize max_depth{64};
constexpr usize max_elements{8192};
constexpr usize max_attributes{128};
constexpr usize max_commands{65536};

constexpr ref<str> property_names[]{
    "fill"_str,           "fill-opacity"_str,    "fill-rule"_str,
    "stroke"_str,         "stroke-opacity"_str,  "stroke-width"_str,
    "stroke-linecap"_str, "stroke-linejoin"_str, "stroke-miterlimit"_str,
    "color"_str,          "transform"_str,       "display"_str,
    "visibility"_str,     "opacity"_str,         "color-interpolation"_str,
    "stop-color"_str,     "stop-opacity"_str,    "clip-rule"_str,
    "clip-path"_str,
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
};

struct Declarations {
    Option<ref<str>> values[unsigned(Property::Count)];
    auto operator[](Property property) -> Option<ref<str>> & { return values[unsigned(property)]; }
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

auto ignored_attribute(ref<str> name) -> bool {
    if (auto local = name.strip_prefix(xml_namespace))
        return *local == "lang"_str || *local == "space"_str;
    return name == "id"_str || name == "class"_str || name == "version"_str || name == "role"_str ||
           name == "focusable"_str || name == "tabindex"_str || name == "lang"_str || name.starts_with("aria-"_str) ||
           name.starts_with("data-"_str);
}

auto geometry_attribute(Element element, ref<str> name) -> bool {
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

auto style_declarations(ref<str> css, Declarations &declarations) -> Result<empty, Problem> {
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
        auto property = property_kind(key, true);
        if (property.is_none())
            return Err(Problem{ErrorCode::Unsupported, key});
        declarations[*property] = Some(value.trim_ascii());
    }
    return Ok(empty{});
}

struct Attributes {
    const XML_Char **pairs;

    auto find(ref<str> key) const -> Option<ref<str>> {
        for (auto attr = pairs; attr[0]; attr += 2)
            if (xml_text(attr[0]) == key)
                return Some(xml_text(attr[1]).trim_ascii());
        return None();
    }

    auto declarations(Element element) const -> Result<Declarations, Problem> {
        Declarations result{};
        Option<ref<str>> style;
        usize count{};
        for (auto attr = pairs; attr[0]; attr += 2) {
            if (++count > max_attributes)
                return Err(Problem{ErrorCode::Limit, "attributes"_str});
            auto name = xml_text(attr[0]);
            if (auto property = property_kind(name, false))
                result[*property] = Some(xml_text(attr[1]).trim_ascii());
            else if (name == "style"_str)
                style = Some(xml_text(attr[1]));
            else if (!geometry_attribute(element, name) && !ignored_attribute(name))
                return Err(Problem{ErrorCode::Unsupported, name});
        }
        if (style)
            rstd_try(style_declarations(*style, result));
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

auto paint(ref<str> value, GradientTable &gradients, SourcePosition position) -> Result<Paint, ErrorCode> {
    if (!url_prefix(value))
        return color_paint(value);
    return Ok(Paint{.kind = PaintKind::Gradient,
                    .gradient = rstd_try(gradients.reference(rstd_try(url_reference(value)), position))});
}

auto inherited_property(Property property) -> bool {
    switch (property) {
    case Property::Transform:
    case Property::Display:
    case Property::Opacity:
    case Property::StopColor:
    case Property::StopOpacity:
    case Property::ClipPath:
        return false;
    default:
        return true;
    }
}

auto apply_property(Style &style, Transform &transform, bool &display, Property property, ref<str> value,
                    GradientTable &gradients, SourcePosition position) -> Result<empty, ErrorCode> {
    const auto initial = ascii_equal(value, "initial"_str);
    const auto unset = ascii_equal(value, "unset"_str);
    const auto inherit = ascii_equal(value, "inherit"_str);
    switch (property) {
    case Property::Fill:
    case Property::Stroke: {
        auto &target = property == Property::Fill ? style.fill : style.stroke.paint;
        auto color = initial ? (property == Property::Fill ? Paint{} : Paint{PaintKind::None})
                             : rstd_try(paint(value, gradients, position));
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
        if (initial) {
            style.color = None();
        } else if (!ascii_equal(value, "currentColor"_str)) {
            auto color = rstd_try(color_paint(value));
            if (color.kind != PaintKind::Color)
                return Err(ErrorCode::InvalidValue);
            style.color = Some(color.color);
        }
        break;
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
    case Property::Opacity:
        if (inherit || (!initial && !unset && rstd_try(opacity(value)) != 1))
            return Err(ErrorCode::Unsupported);
        break;
    case Property::ColorInterpolation:
        if (initial || ascii_equal(value, "auto"_str) || ascii_equal(value, "sRGB"_str))
            style.interpolation = GradientInterpolation::Srgb;
        else if (ascii_equal(value, "linearRGB"_str))
            style.interpolation = GradientInterpolation::LinearRgb;
        else
            return Err(ErrorCode::InvalidValue);
        break;
    case Property::StopColor:
    case Property::StopOpacity:
    case Property::ClipPath:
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

auto root_viewport(const Attributes &attributes) -> Result<Viewport, Problem> {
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
    result.width = rstd_try(dimension("width"_str));
    result.height = rstd_try(dimension("height"_str));
    if (result.width.unwrap_or(0) < 0 || result.height.unwrap_or(0) < 0)
        return Err(Problem{ErrorCode::InvalidValue, "viewport size"_str});
    if (auto view_box = attributes.find("viewBox"_str)) {
        auto parsed = rstd_try(detail::parse_view_box(*view_box), Err(Problem{_e, "viewBox"_str}));
        if (parsed.width < 0 || parsed.height < 0)
            return Err(Problem{ErrorCode::InvalidValue, "viewBox"_str});
        result.view_box = Some(parsed);
    }
    if (auto align = attributes.find("preserveAspectRatio"_str))
        if (!preserve_aspect_ratio(result, *align))
            return Err(Problem{ErrorCode::InvalidValue, "preserveAspectRatio"_str});
    return Ok(result);
}

auto shape_path(Element element, const Attributes &attributes) -> Result<Vec<PathCommand>, Problem> {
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
    if (element == Element::Line) {
        auto x1 = rstd_try(attributes.length("x1"_str)).unwrap_or(0);
        auto y1 = rstd_try(attributes.length("y1"_str)).unwrap_or(0);
        auto x2 = rstd_try(attributes.length("x2"_str)).unwrap_or(0);
        auto y2 = rstd_try(attributes.length("y2"_str)).unwrap_or(0);
        Vec<PathCommand> commands;
        commands.push(PathCommand{PathVerb::Move, {x1, y1}});
        commands.push(PathCommand{PathVerb::Line, {x2, y2}});
        return Ok(rstd::move(commands));
    }
    auto rx = rstd_try(attributes.length("rx"_str, true));
    auto ry = rstd_try(attributes.length("ry"_str, true));
    if (rx.unwrap_or(0) < 0 || ry.unwrap_or(0) < 0)
        return Err(Problem{ErrorCode::InvalidValue, "rx or ry"_str});
    if (element == Element::Rect) {
        auto x = rstd_try(attributes.length("x"_str)).unwrap_or(0);
        auto y = rstd_try(attributes.length("y"_str)).unwrap_or(0);
        auto width = rstd_try(attributes.length("width"_str, true)).unwrap_or(0);
        auto height = rstd_try(attributes.length("height"_str, true)).unwrap_or(0);
        if (width < 0 || height < 0)
            return Err(Problem{ErrorCode::InvalidValue, "rect size"_str});
        if (!__builtin_isfinite(x + width) || !__builtin_isfinite(y + height))
            return Err(Problem{ErrorCode::InvalidValue, "rect bounds"_str});
        return Ok(
            detail::rect_path({x, y, width, height}, rx.unwrap_or(ry.unwrap_or(0)), ry.unwrap_or(rx.unwrap_or(0))));
    }
    auto x = rstd_try(attributes.length("cx"_str)).unwrap_or(0);
    auto y = rstd_try(attributes.length("cy"_str)).unwrap_or(0);
    if (element == Element::Circle) {
        auto r = rstd_try(attributes.length("r"_str)).unwrap_or(0);
        if (r < 0)
            return Err(Problem{ErrorCode::InvalidValue, "r"_str});
        rx = Some(r);
        ry = Some(r);
    }
    auto horizontal = rx.unwrap_or(ry.unwrap_or(0));
    auto vertical = ry.unwrap_or(rx.unwrap_or(0));
    if (!__builtin_isfinite(__builtin_fabs(x) + horizontal) || !__builtin_isfinite(__builtin_fabs(y) + vertical))
        return Err(Problem{ErrorCode::InvalidValue, "ellipse bounds"_str});
    return Ok(detail::ellipse_path({x, y}, horizontal, vertical));
}

auto valid(Transform value) -> bool {
    return __builtin_isfinite(value.a) && __builtin_isfinite(value.b) && __builtin_isfinite(value.c) &&
           __builtin_isfinite(value.d) && __builtin_isfinite(value.e) && __builtin_isfinite(value.f);
}

struct Reader {
    XML_Parser parser;
    Vec<Scope> scopes;
    Vec<SourceNode> nodes;
    ElementIds ids{ElementIds::make()};
    GradientTable gradients;
    Viewport viewport;
    Option<Error> failure;
    usize elements{}, commands{};

    ~Reader() { XML_ParserFree(parser); }

    auto position() const -> SourcePosition {
        return {usize(XML_GetCurrentLineNumber(parser)), usize(XML_GetCurrentColumnNumber(parser) + 1)};
    }

    auto error(Problem problem) const -> Error {
        const auto source = position();
        return {problem.code, source.line, source.column, String::make(problem.detail)};
    }

    void stop(Problem problem) {
        failure = Some(error(problem));
        XML_StopParser(parser, XML_FALSE);
    }

    auto add(SourceNode node, const Attributes &attributes, Option<usize> parent) -> Result<usize, Problem> {
        const auto index = nodes.len();
        if (auto id = attributes.find("id"_str); id && !id->is_empty())
            if (ids.insert(String::make(*id), index))
                return Err(Problem{ErrorCode::InvalidValue, "duplicate SVG id"_str});
        if (parent)
            nodes[*parent].children.push(usize(index));
        nodes.push(rstd::move(node));
        return Ok(usize(index));
    }

    auto start(ref<str> raw_name, const Attributes &attributes) -> Result<empty, Problem> {
        if (scopes.len() >= max_depth)
            return Err(Problem{ErrorCode::Limit, "element depth"_str});
        if (++elements > max_elements)
            return Err(Problem{ErrorCode::Limit, "element count"_str});
        auto parent = scopes.is_empty() ? Scope{} : scopes[scopes.len() - usize(1)];
        if (parent.skipped) {
            scopes.push(Scope{.skipped = true});
            return Ok(empty{});
        }
        auto name = svg_local_name(raw_name);
        auto element = name ? element_kind(*name) : None();
        const bool root = scopes.is_empty();
        if (root && (!element || *element != Element::Svg))
            return Err(Problem{ErrorCode::InvalidValue, "root svg element"_str});
        if (!element || (!root && *element == Element::Svg))
            return Err(Problem{ErrorCode::Unsupported, name.unwrap_or(raw_name)});
        if (*element == Element::Metadata) {
            // Metadata is unavailable as a graphics target, but its ID still belongs to this document.
            if (auto id = attributes.find("id"_str); id && !id->is_empty())
                (void)rstd_try(add({.element = *element, .position = position()}, attributes, parent.node));
            scopes.push(Scope{.skipped = true});
            return Ok(empty{});
        }

        auto declarations = rstd_try(attributes.declarations(*element));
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
                        .inherited_visibility = parent.style.visible};
        for (unsigned i = 0; i < unsigned(Property::Count); ++i) {
            const auto property = Property(i);
            auto value = declarations[property];
            if (!value)
                continue;
            if (property == Property::ClipPath) {
                if (!ascii_equal(*value, "none"_str) && !ascii_equal(*value, "initial"_str) &&
                    !ascii_equal(*value, "unset"_str))
                    node.clip = Some(String::make(rstd_try(url_reference(*value), Err(Problem{_e, "clip-path"_str}))));
                continue;
            }
            const bool inherited = inherited_property(property);
            if (inherited && (ascii_equal(*value, "inherit"_str) || ascii_equal(*value, "unset"_str) ||
                              (property == Property::Color && ascii_equal(*value, "currentColor"_str))))
                continue;
            rstd_try(apply_property(node.style.values, node.transform, node.display, property, *value, gradients,
                                    position()),
                     Err(Problem{_e, property_names[i]}));
            if (inherited)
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
            viewport = rstd_try(root_viewport(attributes));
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
        } else if (is_basic_shape(*element)) {
            node.path = rstd_try(shape_path(*element, attributes));
            if (node.path.len() > max_commands - commands)
                return Err(Problem{ErrorCode::Limit, "source path commands"_str});
            commands += node.path.len();
            node.bounds = rstd_try(detail::path_bounds(node.path.as_slice()), Err(Problem{_e, "shape bounds"_str}));
        }
        if (!valid(node.transform))
            return Err(Problem{ErrorCode::InvalidValue, "transform"_str});
        auto index = rstd_try(add(rstd::move(node), attributes, parent.node));
        scopes.push(Scope{style, Some(index)});
        return Ok(empty{});
    }

    static void XMLCALL start_element(void *context, const XML_Char *name, const XML_Char **attributes) noexcept {
        auto &reader = *static_cast<Reader *>(context);
        auto result = reader.start(xml_text(name), Attributes{attributes});
        if (result.is_err())
            reader.stop(result.unwrap_err());
    }

    static void XMLCALL end_element(void *context, const XML_Char *) noexcept {
        auto &reader = *static_cast<Reader *>(context);
        if (!reader.failure)
            reader.scopes.pop();
    }

    static void XMLCALL start_doctype(void *context, const XML_Char *, const XML_Char *, const XML_Char *,
                                      int) noexcept {
        static_cast<Reader *>(context)->stop({ErrorCode::Unsupported, "DOCTYPE"_str});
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
};
} // namespace

auto read(slice<u8> bytes) -> Result<Document, Error> {
    if (bytes.len() > max_input_bytes)
        return Err(Error{ErrorCode::Limit, {}, {}, String::make("input size"_str)});
    auto parser = XML_ParserCreateNS("UTF-8", namespace_separator);
    if (!parser)
        return Err(Error{ErrorCode::Limit, {}, {}, String::make("XML parser allocation"_str)});
    Reader reader{.parser = parser};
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
    auto gradients = rstd_try(reader.gradients.finish());
    auto content = rstd_try(normalize_content(reader.nodes.as_slice(), reader.ids, reader.viewport));
    return Ok(Document::make(rstd::move(reader.viewport), rstd::move(content.shapes), rstd::move(gradients),
                             rstd::move(content.clips)));
}
} // namespace vecsvg
