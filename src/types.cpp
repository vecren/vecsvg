module vecsvg;
import :types;
import rstd;

using namespace rstd::prelude;

namespace vecsvg {
auto Transform::operator*(Transform rhs) const -> Transform {
    return {a * rhs.a + c * rhs.b, b * rhs.a + d * rhs.b,     a * rhs.c + c * rhs.d,
            b * rhs.c + d * rhs.d, a * rhs.e + c * rhs.f + e, b * rhs.e + d * rhs.f + f};
}

auto Viewport::intrinsic_size() const -> Option<Size> {
    if (width && height)
        return Some(Size{*width, *height});
    if (!view_box || view_box->width == 0 || view_box->height == 0)
        return None();
    if (width)
        return Some(Size{*width, *width * view_box->height / view_box->width});
    if (height)
        return Some(Size{*height * view_box->width / view_box->height, *height});
    return Some(Size{view_box->width, view_box->height});
}

auto Viewport::user_size(Size target) const -> Size {
    return view_box ? Size{view_box->width, view_box->height} : target;
}

auto Viewport::placement(Rect target) const -> ViewportPlacement {
    const auto size = user_size({target.width, target.height});
    const bool drawable = target.width > 0 && target.height > 0 && size.width > 0 && size.height > 0 &&
                          (!width || *width > 0) && (!height || *height > 0);
    return {mapping(target), size, drawable};
}

auto GradientLength::resolve_diagonal(Size viewport) const -> double {
    constexpr double normalized = .7071067811865475244;
    return percentage ? value * f64(viewport.width * normalized).hypot(f64(viewport.height * normalized)).to_primitive()
                      : value;
}

auto Gradient::resolve(Rect object_bounds, Size view) const -> Option<GradientGeometry> {
    auto to_local = transform;
    if (units == GradientUnits::ObjectBoundingBox) {
        if (object_bounds.width <= 0 || object_bounds.height <= 0)
            return None();
        to_local =
            Transform{object_bounds.width, 0, 0, object_bounds.height, object_bounds.x, object_bounds.y} * transform;
        view = {1, 1};
    }
    const auto length = [](GradientLength value, double scale) {
        return value.percentage ? value.value * scale : value.value;
    };
    const Point start{length(x1, view.width), length(y1, view.height)};
    const Point end{length(x2, view.width), length(y2, view.height)};
    constexpr double normalized = .7071067811865475244;
    const auto diagonal = f64(view.width * normalized).hypot(f64(view.height * normalized)).to_primitive();
    const auto start_radius = length(r1, diagonal), end_radius = length(r2, diagonal);
    const double values[]{start.x,    start.y,    end.x,      end.y,      start_radius, end_radius,
                          to_local.a, to_local.b, to_local.c, to_local.d, to_local.e,   to_local.f};
    for (const auto value : values)
        if (!__builtin_isfinite(value))
            return None();
    const auto determinant = to_local.a * to_local.d - to_local.b * to_local.c;
    if (determinant == 0 || !__builtin_isfinite(determinant) || !__builtin_isfinite(to_local.a / determinant) ||
        !__builtin_isfinite(to_local.b / determinant) || !__builtin_isfinite(to_local.c / determinant) ||
        !__builtin_isfinite(to_local.d / determinant) ||
        !__builtin_isfinite((to_local.c * to_local.f - to_local.d * to_local.e) / determinant) ||
        !__builtin_isfinite((to_local.b * to_local.e - to_local.a * to_local.f) / determinant))
        return None();
    if (kind == GradientKind::Radial && end_radius > 0 && start_radius == end_radius && start.x == end.x &&
        start.y == end.y)
        return None();
    return Some(GradientGeometry{kind, start, end, start_radius, end_radius, to_local});
}

auto Viewport::mapping(Rect target) const -> Transform {
    const auto outer = Transform{1, 0, 0, 1, target.x, target.y} * transform;
    if (!view_box)
        return outer;
    if (view_box->width == 0 || view_box->height == 0)
        return {0, 0, 0, 0, target.x, target.y};
    const auto sx = target.width / view_box->width;
    const auto sy = target.height / view_box->height;
    if (aspect == Aspect::None)
        return outer * Transform{sx, 0, 0, sy, -view_box->x * sx, -view_box->y * sy};
    const auto scale = aspect == Aspect::Meet ? rstd::cmp::min(sx, sy) : rstd::cmp::max(sx, sy);
    const auto offset = [](Align align, double remainder) {
        if (align == Align::Mid)
            return remainder * .5;
        return align == Align::Max ? remainder : 0.;
    };
    return outer * Transform{scale,
                             0,
                             0,
                             scale,
                             offset(x, target.width - view_box->width * scale) - view_box->x * scale,
                             offset(y, target.height - view_box->height * scale) - view_box->y * scale};
}

}
