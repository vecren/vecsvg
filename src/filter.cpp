module;
#include <rstd/macro.hpp>

module vecsvg;
import :filter;
import :content;
import :geometry;
import licolor;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecsvg::detail {
namespace {
struct Attributes {
    slice<FilterAttribute> values;

    auto get(ref<str> key, ref<str> fallback = {}) const -> ref<str> {
        for (const auto &entry : values)
            if (entry.name == key)
                return entry.value;
        return fallback;
    }

    auto number(ref<str> key, double fallback = 0) const -> Result<double, FilterProblem> {
        auto value = get(key);
        if (value.is_empty())
            return Ok(double(fallback));
        auto parsed = parse_number(value.strip_suffix("px"_str).unwrap_or(value));
        if (parsed.is_err())
            return Err(FilterProblem{parsed.unwrap_err(), key});
        return Ok(parsed.unwrap());
    }

    auto allowed(initializer_list<ref<str>> keys) const -> Result<empty, FilterProblem> {
        for (const auto &attr : values) {
            if (attr.name == "id"_str || attr.name == "class"_str)
                continue;
            bool found{};
            for (const auto key : keys)
                found |= attr.name == key;
            if (!found)
                return Err(FilterProblem{ErrorCode::Unsupported, attr.name});
        }
        return Ok(empty{});
    }
};

auto numbers(ref<str> text, ref<str> label) -> Result<Vec<double>, FilterProblem> {
    Vec<double> values;
    text = text.trim_ascii();
    while (!text.is_empty()) {
        usize end{};
        while (end < text.len()) {
            const auto ch = text[end].to_primitive();
            if (ch == ',' || ch == ' ' || ch == '\r' || ch == '\n' || ch == '\t')
                break;
            ++end;
        }
        auto [number, rest] = text.split_at(end);
        auto parsed = parse_number(number);
        if (parsed.is_err() || values.len() == usize(20))
            return Err(FilterProblem{ErrorCode::InvalidValue, label});
        values.push(parsed.unwrap());
        text = rest.trim_ascii();
        if (auto suffix = text.strip_prefix(","_str)) {
            text = suffix->trim_ascii();
            if (text.is_empty())
                return Err(FilterProblem{ErrorCode::InvalidValue, label});
        }
    }
    return Ok(rstd::move(values));
}

auto blur_axes(const Attributes &attrs, double fallback) -> Result<Size, FilterProblem> {
    constexpr auto key = "stdDeviation"_str;
    const auto data = attrs.get(key);
    if (data.is_empty())
        return Ok(Size{fallback, fallback});
    auto values = rstd_try(numbers(data, key));
    if (values.is_empty() || values.len() > usize(2))
        return Err(FilterProblem{ErrorCode::InvalidValue, key});
    const auto x = values[usize(0)], y = values[values.len() - usize(1)];
    if (x < 0 || y < 0)
        return Err(FilterProblem{ErrorCode::InvalidValue, key});
    return Ok(Size{x, y});
}

auto flood(const Attributes &attrs) -> Result<Color, FilterProblem> {
    auto text = attrs.get("flood-color"_str, "black"_str);
    auto opacity = attrs.get("flood-opacity"_str, "1"_str);
    auto css = attrs.get("style"_str).trim_ascii();
    while (!css.is_empty()) {
        auto declaration = css;
        if (auto split = css.split_once(";"_str)) {
            auto [first, rest] = *split;
            declaration = first;
            css = rest.trim_ascii();
        } else {
            css = {};
        }
        if (declaration.trim_ascii().is_empty())
            continue;
        auto pair = declaration.split_once(":"_str);
        if (!pair)
            return Err(FilterProblem{ErrorCode::InvalidValue, "style"_str});
        auto [name, value] = *pair;
        name = name.trim_ascii();
        if (name == "flood-color"_str)
            text = value.trim_ascii();
        else if (name == "flood-opacity"_str)
            opacity = value.trim_ascii();
        else
            return Err(FilterProblem{ErrorCode::Unsupported, name});
    }
    auto parsed = licolor::css::parse_color(text);
    if (parsed.is_err())
        return Err(FilterProblem{ErrorCode::InvalidValue, "flood-color"_str});
    auto color = licolor::css::resolve(parsed.unwrap());
    if (color.is_err())
        return Err(FilterProblem{ErrorCode::Unsupported, "flood-color"_str});
    auto mapped = licolor::css::map_to_gamut(color.unwrap(), licolor::css::Space::Srgb);
    auto alpha = licolor::css::parse_opacity(opacity);
    if (!mapped || alpha.is_err())
        return Err(FilterProblem{ErrorCode::InvalidValue, "flood-opacity"_str});
    const auto &value = *mapped;
    return Ok(Color{value.channels[0].to_primitive(), value.channels[1].to_primitive(),
                    value.channels[2].to_primitive(),
                    (value.alpha * licolor::css::compute_opacity(alpha.unwrap())).to_primitive()});
}

auto color_matrix(Attributes attrs, FilterPrimitive &op) -> Result<empty, FilterProblem> {
    const auto type = attrs.get("type"_str, "matrix"_str);
    const auto text = attrs.get("values"_str);
    auto values = rstd_try(numbers(text, "values"_str));
    if (type == "luminanceToAlpha"_str) {
        if (!values.is_empty())
            return Err(FilterProblem{ErrorCode::InvalidValue, "values"_str});
        op.matrix[15] = .2125;
        op.matrix[16] = .7154;
        op.matrix[17] = .0721;
        return Ok(empty{});
    }
    if (type == "matrix"_str) {
        if (values.is_empty()) {
            for (unsigned i = 0; i < 4; ++i)
                op.matrix[i * 6] = 1;
        } else {
            if (values.len() != usize(20))
                return Err(FilterProblem{ErrorCode::InvalidValue, "values"_str});
            for (unsigned i = 0; i < 20; ++i)
                op.matrix[i] = values[usize(i)];
        }
        return Ok(empty{});
    }
    if (type != "saturate"_str && type != "hueRotate"_str)
        return Err(FilterProblem{ErrorCode::Unsupported, "type"_str});
    if (values.len() > usize(1))
        return Err(FilterProblem{ErrorCode::InvalidValue, "values"_str});
    const auto amount = values.is_empty() ? (type == "saturate"_str ? 1. : 0.) : values[usize(0)];
    op.matrix[18] = 1;
    constexpr double luma[]{.213, .715, .072};
    if (type == "saturate"_str) {
        for (unsigned y = 0; y < 3; ++y)
            for (unsigned x = 0; x < 3; ++x)
                op.matrix[y * 5 + x] = (1 - amount) * luma[x] + (y == x ? amount : 0);
    } else {
        constexpr double sin_terms[]{-.213, -.715, .928, .143, .140, -.283, -.787, .715, .072};
        const f64 radians(amount * .017453292519943295);
        const auto cosine = radians.cos().to_primitive(), sine = radians.sin().to_primitive();
        for (unsigned y = 0; y < 3; ++y)
            for (unsigned x = 0; x < 3; ++x)
                op.matrix[y * 5 + x] = luma[x] + ((y == x ? 1. : 0.) - luma[x]) * cosine + sin_terms[y * 3 + x] * sine;
    }
    return Ok(empty{});
}

auto compose(Attributes attrs, FilterPrimitive &op) -> Result<empty, FilterProblem> {
    constexpr ref<str> names[]{"over"_str, "in"_str, "out"_str, "atop"_str, "xor"_str, "arithmetic"_str};
    const auto mode = attrs.get("operator"_str, "over"_str);
    for (unsigned i = 0; i < 6; ++i) {
        if (names[i] != mode)
            continue;
        op.composite = CompositeMode(i);
        if (op.composite == CompositeMode::Arithmetic) {
            constexpr ref<str> coefficients[]{"k1"_str, "k2"_str, "k3"_str, "k4"_str};
            for (unsigned k = 0; k < 4; ++k)
                op.coefficients[k] = rstd_try(attrs.number(coefficients[k]));
        }
        return Ok(empty{});
    }
    return Err(FilterProblem{ErrorCode::InvalidValue, "operator"_str});
}
} // namespace

auto FilterBuilder::input(ref<str> text) const -> Result<usize, FilterProblem> {
    if (text.is_empty())
        return Ok(graph_.steps.is_empty() ? usize(0) : graph_.steps.len() + usize(1));
    if (text == "SourceGraphic"_str)
        return Ok(usize(0));
    if (text == "SourceAlpha"_str)
        return Ok(usize(1));
    for (auto i = names_.len(); i > usize(); --i)
        if (names_[i - usize(1)].name.as_str() == text)
            return Ok(usize(names_[i - usize(1)].input));
    return Err(FilterProblem{ErrorCode::Unsupported, text});
}

auto FilterBuilder::append(FilterPrimitive primitive) -> Result<usize, FilterProblem> {
    if (graph_.steps.len() >= usize(32))
        return Err(FilterProblem{ErrorCode::Limit, "filter primitives"_str});
    graph_.steps.push(rstd::move(primitive));
    return Ok(graph_.steps.len() + usize(1));
}

void FilterBuilder::name(ref<str> text, usize value) {
    if (!text.is_empty())
        names_.push({String::make(text), value});
}

auto FilterBuilder::start(ref<str> tag, slice<FilterAttribute> attributes) -> Result<empty, FilterProblem> {
    Attributes attrs{attributes};
    if (merge_) {
        if (tag != "feMergeNode"_str)
            return Err(FilterProblem{ErrorCode::Unsupported, tag});
        (void)rstd_try(attrs.allowed({"in"_str}));
        const auto text = attrs.get("in"_str);
        const auto layer = text.is_empty() ? merge_->input : rstd_try(input(text));
        auto output = layer;
        if (merge_->combined)
            output = rstd_try(append({.kind = FilterKind::Composite, .input = layer, .input2 = *merge_->combined}));
        merge_->combined = Some(usize(output));
        return Ok(empty{});
    }
    if (tag == "feMerge"_str) {
        (void)rstd_try(attrs.allowed({"result"_str}));
        merge_ = Some(Merge{rstd_try(input({})), None(), String::make(attrs.get("result"_str))});
        return Ok(empty{});
    }

    FilterPrimitive op;
    const auto result_name = attrs.get("result"_str);
    op.input = rstd_try(input(attrs.get("in"_str)));
    if (tag == "feGaussianBlur"_str) {
        (void)rstd_try(attrs.allowed({"in"_str, "result"_str, "stdDeviation"_str, "edgeMode"_str}));
        if (attrs.get("edgeMode"_str, "none"_str) != "none"_str)
            return Err(FilterProblem{ErrorCode::Unsupported, "edgeMode"_str});
        const auto size = rstd_try(blur_axes(attrs, 0));
        op.kind = FilterKind::Blur;
        op.x = size.width;
        op.y = size.height;
    } else if (tag == "feOffset"_str) {
        (void)rstd_try(attrs.allowed({"in"_str, "result"_str, "dx"_str, "dy"_str}));
        op.kind = FilterKind::Offset;
        op.x = rstd_try(attrs.number("dx"_str));
        op.y = rstd_try(attrs.number("dy"_str));
    } else if (tag == "feColorMatrix"_str) {
        (void)rstd_try(attrs.allowed({"in"_str, "result"_str, "type"_str, "values"_str}));
        op.kind = FilterKind::ColorMatrix;
        (void)rstd_try(color_matrix(attrs, op));
    } else if (tag == "feFlood"_str) {
        (void)rstd_try(attrs.allowed({"result"_str, "flood-color"_str, "flood-opacity"_str, "style"_str}));
        op.kind = FilterKind::Flood;
        op.color = rstd_try(flood(attrs));
    } else if (tag == "feComposite"_str) {
        (void)rstd_try(
            attrs.allowed({"in"_str, "in2"_str, "result"_str, "operator"_str, "k1"_str, "k2"_str, "k3"_str, "k4"_str}));
        op.kind = FilterKind::Composite;
        op.input2 = rstd_try(input(attrs.get("in2"_str)));
        (void)rstd_try(compose(attrs, op));
    } else if (tag == "feBlend"_str) {
        (void)rstd_try(attrs.allowed({"in"_str, "in2"_str, "result"_str, "mode"_str}));
        op.kind = FilterKind::Blend;
        op.input2 = rstd_try(input(attrs.get("in2"_str)));
        op.blend = rstd_try(parse_blend(attrs.get("mode"_str, "normal"_str)), Err(FilterProblem{_e, "mode"_str}));
    } else if (tag == "feDropShadow"_str) {
        (void)rstd_try(attrs.allowed({"in"_str, "result"_str, "dx"_str, "dy"_str, "stdDeviation"_str, "flood-color"_str,
                                      "flood-opacity"_str, "style"_str}));
        const auto original = op.input;
        const auto size = rstd_try(blur_axes(attrs, 2));
        const auto dx = rstd_try(attrs.number("dx"_str, 2)), dy = rstd_try(attrs.number("dy"_str, 2));
        const auto color = rstd_try(flood(attrs));
        FilterPrimitive alpha{.kind = FilterKind::ColorMatrix, .input = original};
        alpha.matrix[18] = 1;
        const auto mask = rstd_try(append(alpha));
        const auto blurred =
            rstd_try(append({.kind = FilterKind::Blur, .input = mask, .x = size.width, .y = size.height}));
        const auto shifted = rstd_try(append({.kind = FilterKind::Offset, .input = blurred, .x = dx, .y = dy}));
        const auto ink = rstd_try(append({.kind = FilterKind::Flood, .color = color}));
        const auto shadow = rstd_try(
            append({.kind = FilterKind::Composite, .input = ink, .input2 = shifted, .composite = CompositeMode::In}));
        op = {.kind = FilterKind::Composite, .input = original, .input2 = shadow};
    } else {
        return Err(FilterProblem{ErrorCode::Unsupported, tag});
    }
    name(result_name, rstd_try(append(op)));
    return Ok(empty{});
}

auto FilterBuilder::end(ref<str> tag) -> Result<empty, FilterProblem> {
    if (tag == "feMerge"_str && merge_) {
        auto merge = rstd::move(merge_).unwrap();
        merge_ = None();
        auto result = merge.combined ? rstd_try(append({.kind = FilterKind::Offset, .input = *merge.combined}))
                                     : rstd_try(append({.kind = FilterKind::Flood, .color = {0, 0, 0, 0}}));
        name(merge.result.as_str(), result);
    }
    return Ok(empty{});
}
} // namespace vecsvg::detail
