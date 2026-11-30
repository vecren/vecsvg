module;
#define XML_STATIC
#define XML_ENABLE_VISIBILITY 0
#include <expat.h>
#undef XML_ENABLE_VISIBILITY
#undef XML_STATIC
#include <rstd/macro.hpp>

module vecsvg;
import :reader;
import :geometry;
import licolor;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecsvg {
namespace {
constexpr auto namespace_separator = '\x1f';
constexpr auto xml_namespace = "http://www.w3.org/XML/1998/namespace\x1f"_str;
constexpr auto svg_namespace = "http://www.w3.org/2000/svg\x1f"_str;
constexpr usize max_input_bytes{2 * 1024 * 1024};
constexpr usize max_depth{64};
constexpr usize max_elements{8192};
constexpr usize max_attributes{128};
constexpr usize max_commands{65536};

enum class Element { Svg, Group, Path, Rect, Circle, Ellipse, Line, Polyline, Polygon, Metadata };

enum class Property {
    Fill,
    FillOpacity,
    FillRule,
    Stroke,
    StrokeOpacity,
    StrokeWidth,
    LineCap,
    LineJoin,
    MiterLimit,
    Color,
    Transform,
    Display,
    Visibility,
    Opacity,
    Count,
};

constexpr ref<str> property_names[]{
    "fill"_str,           "fill-opacity"_str,    "fill-rule"_str,
    "stroke"_str,         "stroke-opacity"_str,  "stroke-width"_str,
    "stroke-linecap"_str, "stroke-linejoin"_str, "stroke-miterlimit"_str,
    "color"_str,          "transform"_str,       "display"_str,
    "visibility"_str,     "opacity"_str,
};
static_assert(sizeof(property_names) / sizeof(property_names[0]) == unsigned(Property::Count));

struct Problem {
    ErrorCode code;
    ref<str> detail;
};

struct Style {
    Paint fill;
    FillRule fill_rule{FillRule::NonZero};
    Stroke stroke;
    Option<Color> color;
    bool visible{true};
};

struct Scope {
    Style style;
    Transform transform;
    bool skipped{};
    bool container{};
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
    if (name == "title"_str || name == "desc"_str || name == "metadata"_str)
        return Some(Element::Metadata);
    return None();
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
    switch (element) {
    case Element::Svg:
        return name == "width"_str || name == "height"_str || name == "viewBox"_str ||
               name == "preserveAspectRatio"_str || name == "x"_str || name == "y"_str;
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

auto paint(ref<str> value) -> Result<Paint, ErrorCode> {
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

auto apply_property(Style &style, Transform &transform, bool &display, Property property, ref<str> value)
    -> Result<empty, ErrorCode> {
    const auto initial = ascii_equal(value, "initial"_str);
    const auto unset = ascii_equal(value, "unset"_str);
    const auto inherit = ascii_equal(value, "inherit"_str);
    const bool inherited =
        property != Property::Transform && property != Property::Display && property != Property::Opacity;
    if (inherited && (inherit || unset))
        return Ok(empty{});
    switch (property) {
    case Property::Fill:
    case Property::Stroke: {
        auto &target = property == Property::Fill ? style.fill : style.stroke.paint;
        auto color = initial ? (property == Property::Fill ? Paint{} : Paint{PaintKind::None}) : rstd_try(paint(value));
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
        if (initial || ascii_equal(value, "nonzero"_str))
            style.fill_rule = FillRule::NonZero;
        else if (ascii_equal(value, "evenodd"_str))
            style.fill_rule = FillRule::EvenOdd;
        else
            return Err(ErrorCode::InvalidValue);
        break;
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
            auto color = rstd_try(paint(value));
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
    case Property::Count:
        break;
    }
    return Ok(empty{});
}

void resolve_current_color(Paint &paint, Option<Color> color) {
    if (paint.kind == PaintKind::CurrentColor && color) {
        paint.kind = PaintKind::Color;
        paint.color = *color;
    }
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
    Vec<Shape> shapes;
    Viewport viewport;
    Option<Error> failure;
    usize elements{}, commands{};

    ~Reader() { XML_ParserFree(parser); }

    auto error(Problem problem) const -> Error {
        return {problem.code, usize(XML_GetCurrentLineNumber(parser)), usize(XML_GetCurrentColumnNumber(parser) + 1),
                String::make(problem.detail)};
    }

    void stop(Problem problem) {
        failure = Some(error(problem));
        XML_StopParser(parser, XML_FALSE);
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
            scopes.push(Scope{.skipped = true});
            return Ok(empty{});
        }
        if (!root && !parent.container)
            return Err(Problem{ErrorCode::InvalidValue, "shape child"_str});

        auto declarations = rstd_try(attributes.declarations(*element));
        auto style = parent.style;
        Transform transform;
        bool display = true;
        for (unsigned i = 0; i < unsigned(Property::Count); ++i) {
            auto property = Property(i);
            if (auto value = declarations[property])
                rstd_try(apply_property(style, transform, display, property, *value),
                         Err(Problem{_e, property_names[i]}));
        }
        transform = parent.transform * transform;
        if (!valid(transform))
            return Err(Problem{ErrorCode::InvalidValue, "transform"_str});
        if (root) {
            viewport = rstd_try(root_viewport(attributes));
            viewport.transform = transform;
            transform = {};
        }
        const bool container = root || *element == Element::Group;
        if (display && !container && style.visible) {
            auto path = rstd_try(shape_path(*element, attributes));
            if (path.len() > max_commands - commands)
                return Err(Problem{ErrorCode::Limit, "document path commands"_str});
            commands += path.len();
            if (!path.is_empty()) {
                auto fill = style.fill;
                if (*element == Element::Line)
                    fill.kind = PaintKind::None;
                auto stroke = style.stroke;
                resolve_current_color(fill, style.color);
                resolve_current_color(stroke.paint, style.color);
                shapes.push(Shape{rstd::move(path), transform, fill, style.fill_rule, stroke});
            }
        }
        scopes.push(Scope{style, transform, !display, container});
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
    Reader reader{parser, {}, {}, {}, {}, {}, {}};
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
    return Ok(Document::make(rstd::move(reader.viewport), rstd::move(reader.shapes)));
}
} // namespace vecsvg
