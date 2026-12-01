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
    Mask,
    Pattern,
    Filter,
    Marker,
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
    StrokeDasharray,
    StrokeDashoffset,
    VectorEffect,
    PaintOrder,
    MixBlendMode,
    Isolation,
    Mask,
    MaskType,
    Filter,
    FilterInterpolation,
    Marker,
    MarkerStart,
    MarkerMid,
    MarkerEnd,
    FloodColor,
    FloodOpacity,
    Count,
};

enum class PaintPhase { Fill, Stroke, Markers };
struct PaintOrder {
    PaintPhase phases[3]{PaintPhase::Fill, PaintPhase::Stroke, PaintPhase::Markers};
};

struct Style {
    Paint fill;
    FillRule fill_rule{FillRule::NonZero};
    Stroke stroke;
    Option<Color> color;
    bool visible{true};
    GradientInterpolation interpolation{GradientInterpolation::Srgb};
    GradientInterpolation filter_interpolation{GradientInterpolation::LinearRgb};
    FillRule clip_rule{FillRule::NonZero};
    PaintOrder order;
    Option<usize> markers[3];
};

struct StyleOverrides {
    Style values;
    u64 present{};

    void set(Property property) { present = u64(present.to_primitive() | (1ull << unsigned(property))); }
    auto has(Property property) const -> bool { return (present.to_primitive() & (1ull << unsigned(property))) != 0; }
    auto apply(Style inherited) const -> Style;
};

struct EffectRect {
    Option<GradientLength> x, y, width, height;
    Option<bool> object_units, object_content;
};

struct MarkerDefinition {
    enum class Orient { Fixed, Auto, AutoStartReverse } orient{Orient::Fixed};
    double angle{}, ref_x{}, ref_y{};
    bool stroke_units{true};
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
    Option<String> href, clip, mask, filter;
    Option<double> path_length;
    double opacity{1};
    BlendMode blend{BlendMode::Normal};
    bool isolate{};
    EffectRect effect;
    bool pattern_transform{}, pattern_alignment{};
    MaskMode mask_mode{MaskMode::Luminance};
    Option<usize> filter_definition;
    MarkerDefinition marker;
    Style inherited_style;
    Vec<usize> children;
    Vec<PathCommand> path;
    Rect bounds{};
};

using ElementIds = rstd::collections::HashMap<String, usize>;

struct Content {
    Vec<Shape> shapes;
    Vec<ClipNode> clips;
    Vec<DrawCommand> draws;
    Vec<Layer> layers;
    Vec<FilterGraph> filters;
    Vec<Pattern> patterns;
};

struct PaintTarget {
    bool pattern{};
    usize index{};
};
struct PendingReference {
    String id;
    SourcePosition position;
};

auto is_basic_shape(Element element) -> bool;
auto is_container(Element element) -> bool;
auto parse_blend(ref<str> value) -> Result<BlendMode, ErrorCode>;
auto normalize_content(slice<SourceNode> nodes, const ElementIds &ids, const Viewport &viewport,
                       slice<PaintTarget> paints, slice<PendingReference> markers, Vec<FilterGraph> filters)
    -> Result<Content, Error>;
} // namespace vecsvg::detail
