module;
#include <rstd/macro.hpp>

module vecsvg;
import :gradient;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecsvg::detail {
namespace {
constexpr usize max_definitions{256};
constexpr usize max_total_stops{16 * 1024};

enum class Resolution { New, Open, Done };

struct Resolved {
    Resolution resolution{};
    Option<GradientUnits> units;
    Option<GradientSpread> spread;
    Option<Transform> transform;
    Option<GradientLength> coordinates[6];
    usize stop_owner{};
};

auto assemble(const GradientDefinition &def, Resolved fields) -> Gradient {
    auto &c = fields.coordinates;
    Gradient gradient;
    gradient.kind = def.kind;
    gradient.interpolation = def.interpolation;
    gradient.units = fields.units.unwrap_or(GradientUnits::ObjectBoundingBox);
    gradient.spread = fields.spread.unwrap_or(GradientSpread::Pad);
    gradient.transform = fields.transform.unwrap_or(Transform{});
    if (def.kind == GradientKind::Linear) {
        gradient.x1 = c[0].unwrap_or(GradientLength{0, true});
        gradient.y1 = c[1].unwrap_or(GradientLength{0, true});
        gradient.x2 = c[2].unwrap_or(GradientLength{1, true});
        gradient.y2 = c[3].unwrap_or(GradientLength{0, true});
    } else {
        gradient.x2 = c[2].unwrap_or(GradientLength{.5, true});
        gradient.y2 = c[3].unwrap_or(GradientLength{.5, true});
        gradient.x1 = c[0].unwrap_or(gradient.x2);
        gradient.y1 = c[1].unwrap_or(gradient.y2);
        gradient.r1 = c[4].unwrap_or(GradientLength{0, true});
        gradient.r2 = c[5].unwrap_or(GradientLength{.5, true});
    }
    return gradient;
}
} // namespace

auto GradientTable::reference(ref<str> id, SourcePosition position) -> Result<usize, ErrorCode> {
    if (!id.is_empty())
        for (usize i{}; i < entries_.len(); ++i)
            if (entries_[i].id.as_str() == id)
                return Ok(usize(i));
    const auto index = entries_.len();
    if (index == max_definitions)
        return Err(ErrorCode::Limit);
    entries_.push({String::make(id), position, None()});
    return Ok(usize(index));
}

auto GradientTable::set(usize index, GradientDefinition definition) -> Result<empty, ErrorCode> {
    auto &entry = entries_[index];
    if (entry.definition)
        return Err(ErrorCode::InvalidValue);
    entry.definition = Some(rstd::move(definition));
    return Ok(empty{});
}

auto GradientTable::add_stop(usize index, StopDefinition stop) -> Result<empty, ErrorCode> {
    auto &stops = entries_[index].definition->stops;
    if (stops.len() == max_stops)
        return Err(ErrorCode::Limit);
    if (!stops.is_empty())
        stop.stop.offset = rstd::cmp::max(stop.stop.offset, stops[stops.len() - usize(1)].stop.offset);
    stops.push(rstd::move(stop));
    return Ok(empty{});
}

auto GradientTable::finish() const -> Result<Vec<Gradient>, Error> {
    Vec<Resolved> resolved;
    resolved.reserve(entries_.len());
    for (usize i{}; i < entries_.len(); ++i)
        resolved.push({});
    const auto diagnostic = [&](usize index, ErrorCode code, ref<str> text) {
        const auto pos = entries_[index].position;
        return Error{code, pos.line, pos.column, String::make(text)};
    };
    const auto resolve = [&](auto &&self, usize index) -> Result<empty, Error> {
        auto &entry = resolved[index];
        if (entry.resolution == Resolution::Done)
            return Ok(empty{});
        if (entry.resolution == Resolution::Open)
            return Err(diagnostic(index, ErrorCode::InvalidValue, "gradient reference cycle"_str));
        if (!entries_[index].definition)
            return Err(diagnostic(index, ErrorCode::InvalidValue, "gradient reference target"_str));

        const auto &raw = *entries_[index].definition;
        entry.resolution = Resolution::Open;
        entry.stop_owner = index;
        if (raw.target) {
            (void)rstd_try(self(self, *raw.target));
            const auto &base = resolved[*raw.target];
            entry.units = base.units;
            entry.spread = base.spread;
            entry.transform = base.transform;
            if (entries_[*raw.target].definition->kind == raw.kind)
                for (unsigned i = 0; i < 6; ++i)
                    entry.coordinates[i] = base.coordinates[i];
            if (raw.stops.is_empty())
                entry.stop_owner = base.stop_owner;
        }
        if (raw.units)
            entry.units = raw.units;
        if (raw.spread)
            entry.spread = raw.spread;
        if (raw.transform)
            entry.transform = raw.transform;
        for (unsigned i = 0; i < 6; ++i)
            if (raw.coordinates[i])
                entry.coordinates[i] = raw.coordinates[i];
        entry.resolution = Resolution::Done;
        return Ok(empty{});
    };

    Vec<Gradient> gradients;
    gradients.reserve(entries_.len());
    usize stop_count{};
    for (usize i{}; i < entries_.len(); ++i) {
        (void)rstd_try(resolve(resolve, i));
        const auto &raw = *entries_[i].definition;
        auto gradient = assemble(raw, resolved[i]);
        const auto &stops = entries_[resolved[i].stop_owner].definition->stops;
        if (stops.len() > max_total_stops - stop_count)
            return Err(diagnostic(i, ErrorCode::Limit, "gradient stops"_str));
        stop_count += stops.len();
        gradient.stops.reserve(stops.len());
        for (const auto &stop : stops) {
            auto result = stop.stop;
            const auto color = stop.inherit_color ? raw.color : stop.color;
            if (result.paint.kind == PaintKind::CurrentColor && color) {
                result.paint.kind = PaintKind::Color;
                result.paint.color = *color;
            }
            gradient.stops.push(rstd::move(result));
        }
        gradients.push(rstd::move(gradient));
    }
    return Ok(rstd::move(gradients));
}
} // namespace vecsvg::detail
