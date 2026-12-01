module vecsvg:geometry;
import rstd;
import :types;

namespace vecsvg::detail {
using namespace rstd::prelude;

auto parse_number(ref<str> text) -> Result<double, ErrorCode>;
auto parse_view_box(ref<str> text) -> Result<Rect, ErrorCode>;
auto parse_transform(ref<str> text) -> Result<Transform, ErrorCode>;
auto parse_path(ref<str> text) -> Result<Vec<PathCommand>, ErrorCode>;
auto parse_points(ref<str> text, bool close) -> Result<Vec<PathCommand>, ErrorCode>;
auto rect_path(Rect rect, double rx, double ry) -> Vec<PathCommand>;
auto ellipse_path(Point center, double rx, double ry) -> Vec<PathCommand>;
auto path_bounds(slice<PathCommand> path, Transform transform = {}) -> Result<Rect, ErrorCode>;
} // namespace vecsvg::detail
