module vecsvg:content;
import :types;
import :gradient;
import rstd;

namespace vecsvg::detail {
using namespace rstd::prelude;

enum class Element {
    Svg,
    Group,
    Path,
    Rect,
    Circle,
    Ellipse,
    Line,
    Polyline,
    Polygon,
    Metadata,
    Defs,
    LinearGradient,
    RadialGradient,
    Stop,
    Use,
    Symbol,
    ClipPath,
};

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
    ColorInterpolation,
    StopColor,
    StopOpacity,
    ClipRule,
    ClipPath,
    Count,
};

struct Style {
    Paint fill;
    FillRule fill_rule{FillRule::NonZero};
    Stroke stroke;
    Option<Color> color;
    bool visible{true};
    GradientInterpolation interpolation{GradientInterpolation::Srgb};
    FillRule clip_rule{FillRule::NonZero};
};

struct StyleOverrides {
    Style values;
    unsigned present{};

    void set(Property property) { present |= 1u << unsigned(property); }
    auto has(Property property) const -> bool { return (present & (1u << unsigned(property))) != 0; }
    auto apply(Style inherited) const -> Style;
};

struct SourceNode {
    Element element{};
    SourcePosition position{};
    StyleOverrides style;
    Transform transform{};
    bool display{true};
    bool object_box{};
    FillRule inherited_clip_rule{FillRule::NonZero};
    bool inherited_visibility{true};
    Viewport viewport;
    Option<String> href, clip;
    Vec<usize> children;
    Vec<PathCommand> path;
    Rect bounds{};
};

using ElementIds = rstd::collections::HashMap<String, usize>;

struct Content {
    Vec<Shape> shapes;
    Vec<ClipNode> clips;
};

auto is_basic_shape(Element element) -> bool;
auto is_container(Element element) -> bool;
auto normalize_content(slice<SourceNode> nodes, const ElementIds &ids, const Viewport &viewport)
    -> Result<Content, Error>;
} // namespace vecsvg::detail
