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

auto Document::make(Viewport viewport, Vec<Shape> shapes) -> Document {
    return Document(rstd::sync::Arc<Data>::make(Data{rstd::move(viewport), rstd::move(shapes)}));
}
}
