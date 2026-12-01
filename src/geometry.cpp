module;
#include <rstd/macro.hpp>

module vecsvg;
import rstd;
import :geometry;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecsvg::detail {
namespace {
using Commands = Vec<PathCommand>;
constexpr auto invalid = ErrorCode::InvalidValue;
constexpr auto limit = ErrorCode::Limit;
constexpr usize max_commands{4096};
constexpr auto pi = f64::consts::PI.to_primitive();

auto ascii_space(unsigned char ch) -> bool { return ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t'; }
auto digit(unsigned char ch) -> bool { return ch >= '0' && ch <= '9'; }
auto letter(unsigned char ch) -> bool { return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'); }

enum class PointSeparator { Optional, Required, UnlessNegative };

class Reader {
    ref<str> text_;
    usize position_{};

  public:
    explicit Reader(ref<str> text) : text_(text) {}

    auto end() const -> bool { return position_ == text_.len(); }
    auto peek() const -> unsigned char { return end() ? 0 : text_[position_].to_primitive(); }
    auto take() -> unsigned char {
        const auto ch = peek();
        if (!end())
            ++position_;
        return ch;
    }
    auto consume(unsigned char ch) -> bool {
        if (peek() != ch || end())
            return false;
        ++position_;
        return true;
    }
    auto space() -> bool {
        const auto start = position_;
        while (ascii_space(peek()))
            ++position_;
        return position_ != start;
    }
    auto separator() -> bool {
        const auto spaced = space();
        if (!consume(','))
            return spaced;
        space();
        return true;
    }
    auto name() -> ref<str> {
        const auto start = position_;
        while (letter(peek()))
            ++position_;
        return text_.get(start, position_).unwrap();
    }
    auto number() -> Result<double, ErrorCode> {
        space();
        const auto start = position_;
        if (peek() == '+' || peek() == '-')
            ++position_;
        const auto integer = position_;
        while (digit(peek()))
            ++position_;
        const auto has_integer = position_ != integer;
        if (consume('.')) {
            const auto fraction = position_;
            while (digit(peek()))
                ++position_;
            if (!has_integer && position_ == fraction)
                return Err(invalid);
        } else if (!has_integer) {
            return Err(invalid);
        }
        if (peek() == 'e' || peek() == 'E') {
            ++position_;
            if (peek() == '+' || peek() == '-')
                ++position_;
            if (!digit(peek()))
                return Err(invalid);
            while (digit(peek()))
                ++position_;
        }
        auto value = rstd::from_str<f64>(text_.get(start, position_).unwrap());
        if (value.is_err() || !value->is_finite())
            return Err(invalid);
        return Ok(value->to_primitive());
    }
    auto flag() -> Result<bool, ErrorCode> {
        space();
        if (consume('0'))
            return Ok(false);
        if (consume('1'))
            return Ok(true);
        return Err(invalid);
    }
    auto point(PointSeparator mode = PointSeparator::Optional) -> Result<Point, ErrorCode> {
        const auto x = rstd_try(number());
        if (!separator() && mode != PointSeparator::Optional &&
            (mode != PointSeparator::UnlessNegative || peek() != '-'))
            return Err(invalid);
        const auto y = rstd_try(number());
        return Ok(Point{x, y});
    }
};

auto add(Point a, Point b) -> Point { return {a.x + b.x, a.y + b.y}; }
auto subtract(Point a, Point b) -> Point { return {a.x - b.x, a.y - b.y}; }
auto scale(Point point, double factor) -> Point { return {point.x * factor, point.y * factor}; }
auto finite(Point point) -> bool { return f64(point.x).is_finite() && f64(point.y).is_finite(); }

auto push(Commands &path, PathCommand command) -> Result<empty, ErrorCode> {
    if (path.len() == max_commands)
        return Err(limit);
    if (!finite(command.end) || !finite(command.control1) || !finite(command.control2))
        return Err(invalid);
    path.push(rstd::move(command));
    return Ok(empty{});
}

auto radians(double degrees) -> f64 { return (f64(degrees) % f64(360)) * f64(pi / 180); }

auto finite(Transform matrix) -> bool {
    return f64(matrix.a).is_finite() && f64(matrix.b).is_finite() && f64(matrix.c).is_finite() &&
           f64(matrix.d).is_finite() && f64(matrix.e).is_finite() && f64(matrix.f).is_finite();
}

auto transform_function(ref<str> name, const double (&values)[6], unsigned count) -> Result<Transform, ErrorCode> {
    const auto x = values[0];
    const auto y = values[1];
    if (name == "matrix"_str && count == 6)
        return Ok(Transform{x, y, values[2], values[3], values[4], values[5]});
    if (name == "translate"_str && (count == 1 || count == 2))
        return Ok(Transform{1, 0, 0, 1, x, y});
    if (name == "scale"_str && (count == 1 || count == 2))
        return Ok(Transform{x, 0, 0, count == 2 ? y : x, 0, 0});
    const auto angle = radians(x);
    if (name == "rotate"_str && (count == 1 || count == 3)) {
        const auto c = angle.cos().to_primitive();
        const auto s = angle.sin().to_primitive();
        const auto cx = y;
        const auto cy = values[2];
        return Ok(Transform{c, s, -s, c, cx * (1 - c) + cy * s, cy * (1 - c) - cx * s});
    }
    if (name == "skewX"_str && count == 1)
        return Ok(Transform{1, 0, angle.tan().to_primitive(), 1, 0, 0});
    if (name == "skewY"_str && count == 1)
        return Ok(Transform{1, angle.tan().to_primitive(), 0, 1, 0, 0});
    return Err(invalid);
}

struct Arc {
    Point radii;
    double rotation;
    bool large, sweep;
};

auto append_arc(Commands &path, Point from, Point to, Arc arc) -> Result<empty, ErrorCode> {
    if (!finite(to))
        return Err(invalid);
    if (from.x == to.x && from.y == to.y)
        return Ok(empty{});
    auto rx = f64(arc.radii.x).abs().to_primitive();
    auto ry = f64(arc.radii.y).abs().to_primitive();
    if (rx == 0 || ry == 0)
        return push(path, {PathVerb::Line, to});

    const auto turn = radians(arc.rotation);
    const auto c = turn.cos().to_primitive(), s = turn.sin().to_primitive();
    const auto half = subtract(scale(from, .5), scale(to, .5));
    auto u = (c * half.x + s * half.y) / rx;
    auto v = (-s * half.x + c * half.y) / ry;
    const auto norm = f64(u).hypot(f64(v));
    if (!norm.is_finite())
        return Err(invalid);
    if (norm == f64(0))
        return push(path, {PathVerb::Line, to});

    const auto n = norm.to_primitive();
    if (n > 1) {
        rx *= n;
        ry *= n;
        u /= n;
        v /= n;
    }
    const auto height = n >= 1 ? 0. : (f64(1) - norm * norm).sqrt().to_primitive();
    const auto side = arc.large == arc.sweep ? -height : height;
    const auto radius_scale = n > 1 ? 1. : n;
    const auto cu = (v / radius_scale) * side;
    const auto cv = (-u / radius_scale) * side;
    const auto linear = [=](Point unit) -> Point {
        return {c * rx * unit.x - s * ry * unit.y, s * rx * unit.x + c * ry * unit.y};
    };
    const auto center = add(add(scale(from, .5), scale(to, .5)), linear({cu, cv}));
    auto start = f64(v - cv).atan2(f64(u - cu)).to_primitive();
    auto sweep = f64(2 * (v * cu - u * cv)).atan2(f64(cu * cu + cv * cv - u * u - v * v)).to_primitive();
    if (arc.sweep && sweep < 0)
        sweep += 2 * pi;
    if (!arc.sweep && sweep > 0)
        sweep -= 2 * pi;
    if (!f64(sweep).is_finite())
        return Err(invalid);
    if (sweep == 0)
        return push(path, {PathVerb::Line, to});

    const auto step_count = static_cast<unsigned>((f64(sweep).abs() / f64(pi / 2)).ceil().to_primitive());
    const auto step = sweep / step_count;
    const auto handle = (f64(step / 4).tan() * f64(4. / 3.)).to_primitive();
    for (unsigned index = 0; index < step_count; ++index) {
        const auto finish = start + step;
        const Point start_unit{f64(start).cos().to_primitive(), f64(start).sin().to_primitive()};
        const Point end_unit{f64(finish).cos().to_primitive(), f64(finish).sin().to_primitive()};
        const auto point = index + 1 == step_count ? to : add(center, linear(end_unit));
        const auto first = add(from, linear({-start_unit.y * handle, start_unit.x * handle}));
        const auto second = subtract(point, linear({-end_unit.y * handle, end_unit.x * handle}));
        (void)rstd_try(push(path, {PathVerb::Cubic, point, first, second, index + 1 == step_count}));
        from = point;
        start = finish;
    }
    return Ok(empty{});
}

class PathReader {
    Reader input_;
    Commands path_;
    Point pen_{}, start_{}, control_{};
    unsigned char previous_{};

    auto point(bool relative) -> Result<Point, ErrorCode> {
        const auto value = rstd_try(input_.point());
        return Ok(relative ? add(pen_, value) : value);
    }

    auto draw(unsigned char letter) -> Result<empty, ErrorCode> {
        const auto relative = letter >= 'a' && letter <= 'z';
        const auto command = static_cast<unsigned char>(relative ? letter - ('a' - 'A') : letter);
        if (previous_ == 'Z' && command != 'M' && command != 'Z')
            (void)rstd_try(push(path_, {PathVerb::Move, pen_}));
        PathCommand segment{};
        switch (command) {
        case 'M':
            segment = {PathVerb::Move, rstd_try(point(relative))};
            start_ = segment.end;
            break;
        case 'L':
            segment = {PathVerb::Line, rstd_try(point(relative))};
            break;
        case 'H': {
            const auto x = rstd_try(input_.number());
            segment = {PathVerb::Line, {relative ? pen_.x + x : x, pen_.y}};
            break;
        }
        case 'V': {
            const auto y = rstd_try(input_.number());
            segment = {PathVerb::Line, {pen_.x, relative ? pen_.y + y : y}};
            break;
        }
        case 'C':
        case 'S': {
            Point first;
            if (command == 'C') {
                first = rstd_try(point(relative));
                input_.separator();
            } else {
                first = previous_ == 'C' || previous_ == 'S' ? add(pen_, subtract(pen_, control_)) : pen_;
            }
            const auto second = rstd_try(point(relative));
            input_.separator();
            segment = {PathVerb::Cubic, rstd_try(point(relative)), first, second};
            control_ = second;
            break;
        }
        case 'Q':
        case 'T': {
            Point control;
            if (command == 'Q') {
                control = rstd_try(point(relative));
                input_.separator();
            } else {
                control = previous_ == 'Q' || previous_ == 'T' ? add(pen_, subtract(pen_, control_)) : pen_;
            }
            segment = {PathVerb::Quadratic, rstd_try(point(relative)), control};
            control_ = control;
            break;
        }
        case 'A': {
            const auto radius = rstd_try(input_.point());
            input_.separator();
            const auto rotation = rstd_try(input_.number());
            if (!input_.separator())
                return Err(invalid);
            const auto large = rstd_try(input_.flag());
            input_.separator();
            const auto sweep = rstd_try(input_.flag());
            input_.separator();
            const auto target = rstd_try(point(relative));
            (void)rstd_try(append_arc(path_, pen_, target, {radius, rotation, large, sweep}));
            pen_ = target;
            previous_ = command;
            return Ok(empty{});
        }
        case 'Z':
            segment = {PathVerb::Close, start_};
            break;
        default:
            return Err(invalid);
        }
        (void)rstd_try(push(path_, segment));
        pen_ = segment.end;
        previous_ = command;
        return Ok(empty{});
    }

  public:
    explicit PathReader(ref<str> text) : input_(text) {}

    auto read() -> Result<Commands, ErrorCode> {
        input_.space();
        if (!input_.end() && input_.peek() != 'm' && input_.peek() != 'M')
            return Err(invalid);
        unsigned char repeat{};
        while (!input_.end()) {
            auto command = repeat;
            if (letter(input_.peek())) {
                command = input_.take();
            } else if (repeat) {
                input_.separator();
            } else {
                return Err(invalid);
            }
            (void)rstd_try(draw(command));
            switch (command) {
            case 'Z':
            case 'z':
                repeat = 0;
                break;
            case 'M':
                repeat = 'L';
                break;
            case 'm':
                repeat = 'l';
                break;
            default:
                repeat = command;
                break;
            }
            input_.space();
        }
        return Ok(rstd::move(path_));
    }
};

constexpr auto quarter = 0.5522847498307936;
} // namespace

auto parse_number(ref<str> text) -> Result<double, ErrorCode> {
    Reader input(text);
    const auto value = rstd_try(input.number());
    input.space();
    if (!input.end())
        return Err(invalid);
    return Ok(value);
}

auto parse_view_box(ref<str> text) -> Result<Rect, ErrorCode> {
    Reader input(text);
    const auto origin = rstd_try(input.point(PointSeparator::Required));
    if (!input.separator())
        return Err(invalid);
    const auto size = rstd_try(input.point(PointSeparator::Required));
    input.space();
    if (!input.end() || size.x < 0 || size.y < 0)
        return Err(invalid);
    return Ok(Rect{origin.x, origin.y, size.x, size.y});
}

auto parse_transform(ref<str> text) -> Result<Transform, ErrorCode> {
    Reader input(text);
    Transform output;
    input.space();
    while (!input.end()) {
        const auto name = input.name();
        input.space();
        if (!input.consume('('))
            return Err(invalid);
        double arguments[6]{};
        unsigned count{};
        for (;;) {
            if (count == 6)
                return Err(invalid);
            arguments[count++] = rstd_try(input.number());
            const auto spaced = input.space();
            if (input.consume(')'))
                break;
            if (!input.consume(',') && !spaced)
                return Err(invalid);
        }
        output = output * rstd_try(transform_function(name, arguments, count));
        if (!finite(output))
            return Err(invalid);
        const auto spaced = input.space();
        if (input.end())
            break;
        if (!input.consume(',') && !spaced)
            return Err(invalid);
        input.space();
        if (input.end())
            return Err(invalid);
    }
    return Ok(output);
}

auto parse_path(ref<str> text) -> Result<Vec<PathCommand>, ErrorCode> { return PathReader(text).read(); }

auto parse_points(ref<str> text, bool close) -> Result<Vec<PathCommand>, ErrorCode> {
    Reader input(text);
    Commands result;
    input.space();
    while (!input.end()) {
        const auto point = rstd_try(input.point(PointSeparator::UnlessNegative));
        const auto verb = result.is_empty() ? PathVerb::Move : PathVerb::Line;
        (void)rstd_try(push(result, {verb, point}));
        const auto spaced = input.space();
        if (input.end())
            break;
        if (!input.consume(',') && !spaced)
            return Err(invalid);
        input.space();
        if (input.end())
            return Err(invalid);
    }
    if (close && !result.is_empty())
        (void)rstd_try(push(result, {PathVerb::Close, result[usize()].end}));
    return Ok(rstd::move(result));
}

auto rect_path(Rect rect, double rx, double ry) -> Vec<PathCommand> {
    if (rect.width <= 0 || rect.height <= 0)
        return {};
    const auto l = rect.x, t = rect.y, r = l + rect.width, b = t + rect.height;
    if (rx <= 0 || ry <= 0) {
        const PathCommand edges[]{
            {PathVerb::Move, {l, t}}, {PathVerb::Line, {r, t}},  {PathVerb::Line, {r, b}},
            {PathVerb::Line, {l, b}}, {PathVerb::Close, {l, t}},
        };
        return Commands::from(slice<PathCommand>::from_array(edges));
    }
    rx = rstd::min(rx, rect.width / 2);
    ry = rstd::min(ry, rect.height / 2);
    const auto dx = rx * quarter, dy = ry * quarter;
    const PathCommand outline[]{
        {PathVerb::Move, {l + rx, t}},
        {PathVerb::Line, {r - rx, t}},
        {PathVerb::Cubic, {r, t + ry}, {r - rx + dx, t}, {r, t + ry - dy}},
        {PathVerb::Line, {r, b - ry}},
        {PathVerb::Cubic, {r - rx, b}, {r, b - ry + dy}, {r - rx + dx, b}},
        {PathVerb::Line, {l + rx, b}},
        {PathVerb::Cubic, {l, b - ry}, {l + rx - dx, b}, {l, b - ry + dy}},
        {PathVerb::Line, {l, t + ry}},
        {PathVerb::Cubic, {l + rx, t}, {l, t + ry - dy}, {l + rx - dx, t}},
        {PathVerb::Close, {l + rx, t}},
    };
    return Commands::from(slice<PathCommand>::from_array(outline));
}

auto ellipse_path(Point center, double rx, double ry) -> Vec<PathCommand> {
    if (rx <= 0 || ry <= 0)
        return {};
    const auto x = center.x, y = center.y, dx = rx * quarter, dy = ry * quarter;
    const PathCommand outline[]{
        {PathVerb::Move, {x + rx, y}},
        {PathVerb::Cubic, {x, y + ry}, {x + rx, y + dy}, {x + dx, y + ry}},
        {PathVerb::Cubic, {x - rx, y}, {x - dx, y + ry}, {x - rx, y + dy}},
        {PathVerb::Cubic, {x, y - ry}, {x - rx, y - dy}, {x - dx, y - ry}},
        {PathVerb::Cubic, {x + rx, y}, {x + dx, y - ry}, {x + rx, y - dy}},
        {PathVerb::Close, {x + rx, y}},
    };
    return Commands::from(slice<PathCommand>::from_array(outline));
}
namespace {
struct BoundsAxis {
    double minimum{}, maximum{};
    bool nonempty{};

    void add(double value) {
        if (!nonempty) {
            minimum = maximum = value;
            nonempty = true;
        } else {
            minimum = rstd::cmp::min(minimum, value);
            maximum = rstd::cmp::max(maximum, value);
        }
    }

    static auto interpolate(double left, double right, double t) -> double { return (1 - t) * left + t * right; }

    void segment(double start, double end, double first, double second, PathVerb verb) {
        add(start);
        add(end);
        if (verb != PathVerb::Quadratic && verb != PathVerb::Cubic)
            return;
        const auto magnitude =
            rstd::cmp::max(rstd::cmp::max(f64(start).abs().to_primitive(), f64(end).abs().to_primitive()),
                           rstd::cmp::max(f64(first).abs().to_primitive(), f64(second).abs().to_primitive()));
        if (magnitude == 0)
            return;
        const auto middle = (first / magnitude - start / magnitude);
        if (verb == PathVerb::Quadratic) {
            const auto slope = end / magnitude - first / magnitude - middle;
            if (slope != 0) {
                const auto t = -middle / slope;
                if (t > 0 && t < 1)
                    add(interpolate(interpolate(start, first, t), interpolate(first, end, t), t));
            }
            return;
        }
        const auto delta = second / magnitude - first / magnitude, last = end / magnitude - second / magnitude;
        const auto a = middle - 2 * delta + last, b = 2 * (delta - middle);
        const auto extremum = [&](double t) {
            if (t > 0 && t < 1) {
                const auto x = interpolate(start, first, t), y = interpolate(first, second, t);
                add(interpolate(interpolate(x, y, t), interpolate(y, interpolate(second, end, t), t), t));
            }
        };
        if (a == 0) {
            if (b != 0)
                extremum(-middle / b);
            return;
        }
        const auto discriminant = b * b - 4 * a * middle;
        if (discriminant < 0)
            return;
        const auto root = f64(discriminant).sqrt().to_primitive();
        const auto stable_root = -.5 * (b + (b < 0 ? -root : root));
        extremum(stable_root / a);
        if (stable_root != 0)
            extremum(middle / stable_root);
    }
};
} // namespace

auto path_bounds(slice<PathCommand> path, Transform transform) -> Result<Rect, ErrorCode> {
    BoundsAxis x, y;
    Point pen{}, origin{};
    const auto map = [transform](Point p) -> Point {
        return {transform.a * p.x + transform.c * p.y + transform.e,
                transform.b * p.x + transform.d * p.y + transform.f};
    };
    for (const auto &command : path) {
        if (command.verb == PathVerb::Move) {
            pen = origin = map(command.end);
            continue;
        }
        const auto end = command.verb == PathVerb::Close ? origin : map(command.end);
        const auto a = map(command.control1), b = map(command.control2);
        if (!f64(pen.x).is_finite() || !f64(pen.y).is_finite() || !f64(end.x).is_finite() || !f64(end.y).is_finite() ||
            (command.verb == PathVerb::Quadratic && (!f64(a.x).is_finite() || !f64(a.y).is_finite())) ||
            (command.verb == PathVerb::Cubic &&
             (!f64(a.x).is_finite() || !f64(a.y).is_finite() || !f64(b.x).is_finite() || !f64(b.y).is_finite())))
            return Err(ErrorCode::InvalidValue);
        x.segment(pen.x, end.x, a.x, b.x, command.verb);
        y.segment(pen.y, end.y, a.y, b.y, command.verb);
        pen = end;
    }
    const auto width = x.maximum - x.minimum, height = y.maximum - y.minimum;
    if (!f64(width).is_finite() || !f64(height).is_finite())
        return Err(ErrorCode::InvalidValue);
    return Ok(Rect{x.minimum, y.minimum, width, height});
}
} // namespace vecsvg::detail
