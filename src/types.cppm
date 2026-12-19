export module vecsvg:types;
import rstd;

using namespace rstd::prelude;

export namespace vecsvg {
struct Point {
    double x{}, y{};
};

struct Size {
    double width{}, height{};
};

struct Rect {
    double x{}, y{}, width{}, height{};
};

struct Transform {
    double a{1}, b{}, c{}, d{1}, e{}, f{};

    auto operator*(Transform rhs) const -> Transform;
};

enum class PathVerb { Move, Line, Quadratic, Cubic, Close };
struct PathCommand {
    PathVerb verb{};
    Point end{}, control1{}, control2{};
    bool marker_vertex{true};
};

enum class FillRule { NonZero, EvenOdd };
enum class LineCap { Butt, Round, Square };
enum class LineJoin { Miter, Round, Bevel };
enum class PaintKind { None, Color, CurrentColor, Gradient, Pattern, ContextFill, ContextStroke };

struct Color {
    double r{}, g{}, b{}, a{1};
};

struct Paint {
    PaintKind kind{PaintKind::Color};
    Color color{};
    double opacity{1};
    usize gradient{};
    usize pattern{};
};

struct GradientLength {
    double value{};
    bool percentage{};

    auto resolve_diagonal(Size viewport) const -> double;
};

struct Stroke {
    Paint paint{PaintKind::None};
    double width{1}, miter_limit{4};
    LineCap cap{LineCap::Butt};
    LineJoin join{LineJoin::Miter};
    Option<usize> dash;
    GradientLength dash_offset;
    bool non_scaling{};
};

struct Dash {
    Vec<GradientLength> intervals;
};

struct Shape {
    Vec<PathCommand> path;
    Transform transform{};
    Paint fill{};
    FillRule fill_rule{FillRule::NonZero};
    Stroke stroke{};
    Rect bounds{};
    Option<usize> clip;
    Option<Size> user_viewport;
    Option<double> path_length;
};

enum class ClipKind { Empty, Path, Union, Intersect };

struct ClipNode {
    ClipKind kind{ClipKind::Empty};
    Vec<PathCommand> path;
    Transform transform{};
    FillRule rule{FillRule::NonZero};
    usize left{}, right{};
};

enum class GradientKind { Linear, Radial };
enum class GradientUnits { ObjectBoundingBox, UserSpaceOnUse };
enum class GradientSpread { Pad, Repeat, Reflect };
enum class GradientInterpolation { Srgb, LinearRgb };

enum class BlendMode {
    Normal,
    Multiply,
    Screen,
    Overlay,
    Darken,
    Lighten,
    ColorDodge,
    ColorBurn,
    HardLight,
    SoftLight,
    Difference,
    Exclusion,
    Hue,
    Saturation,
    Color,
    Luminosity,
    PlusLighter,
};
enum class MaskMode { None, Alpha, Luminance };
enum class CompositeMode { Over, In, Out, Atop, Xor, Arithmetic };
enum class FilterKind { Blur, Offset, ColorMatrix, Flood, Composite, Blend };

struct FilterPrimitive {
    FilterKind kind{};
    usize input{}, input2{};
    double x{}, y{};
    Color color{};
    double matrix[20]{}, coefficients[4]{};
    BlendMode blend{BlendMode::Normal};
    CompositeMode composite{CompositeMode::Over};
    GradientInterpolation interpolation{GradientInterpolation::LinearRgb};
};

struct FilterGraph {
    Vec<FilterPrimitive> steps;
};

enum class DrawKind { Shape, Fill, Stroke, BeginLayer, BeginMask, EndLayer };
struct DrawCommand {
    DrawKind kind{};
    usize index{};
};

struct Layer {
    double opacity{1};
    BlendMode blend{BlendMode::Normal};
    MaskMode mask{MaskMode::None};
    Option<usize> filter;
    Option<Rect> region;
    Transform transform;
    Option<usize> clip;
    GradientInterpolation blend_space{GradientInterpolation::Srgb};
    GradientInterpolation mask_space{GradientInterpolation::Srgb};
};

struct Pattern {
    Size size;
    Transform transform;
    Vec<DrawCommand> draws;
    Option<Size> user_viewport;
};

struct GradientStop {
    double offset{};
    Paint paint;
};

struct GradientGeometry {
    GradientKind kind{GradientKind::Linear};
    Point start, end;
    double start_radius{}, end_radius{};
    Transform transform{};
};

struct Gradient {
    GradientKind kind{GradientKind::Linear};
    GradientUnits units{GradientUnits::ObjectBoundingBox};
    GradientSpread spread{GradientSpread::Pad};
    GradientInterpolation interpolation{GradientInterpolation::Srgb};
    GradientLength x1, y1, x2, y2, r1, r2;
    Transform transform{};
    Vec<GradientStop> stops;

    auto resolve(Rect object_bounds, Size svg_user_viewport) const -> Option<GradientGeometry>;
};

enum class Align { Min, Mid, Max };
enum class Aspect { None, Meet, Slice };

struct ViewportPlacement {
    Transform mapping;
    Size user_size;
    bool drawable{};
};

struct Viewport {
    Option<double> width, height;
    Option<Rect> view_box;
    Align x{Align::Mid}, y{Align::Mid};
    Aspect aspect{Aspect::Meet};
    Transform transform{};
    bool overflow_hidden{}; // Clip to the target rectangle before applying mapping().

    auto intrinsic_size() const -> Option<Size>;
    auto user_size(Size target) const -> Size;
    auto mapping(Rect target) const -> Transform;
    auto placement(Rect target) const -> ViewportPlacement;
};

enum class ErrorCode { Xml, InvalidValue, Unsupported, Limit };

struct Error {
    ErrorCode code{};
    usize line{}, column{};
    String detail;
};

struct ReadOptions {
    bool first_id_wins{};
    // Keep the rest of a filter chain when morphology is unavailable.
    bool bypass_morphology{};
    // Skip only the declaration. Internal subsets and external entities stay disabled.
    bool ignore_svg_doctype{};
};

class ImageSource;

class Document {
    friend class ImageSource;
    struct Resources {
        Vec<Gradient> gradients;
        Vec<Dash> dashes;
    };
    struct Data {
        Viewport viewport;
        Vec<Shape> shapes;
        rstd::sync::Arc<Resources> resources;
        Vec<ClipNode> clips;
        Vec<DrawCommand> draws;
        Vec<Layer> layers;
        Vec<FilterGraph> filters;
        Vec<Pattern> patterns;
    };

    rstd::sync::Arc<Data> data_;
    explicit Document(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}

  public:
    Document(const Document &other) : data_(other.data_.clone()) {}
    auto operator=(const Document &other) -> Document & {
        if (this != &other)
            data_ = other.data_.clone();
        return *this;
    }
    Document(Document &&) = default;
    auto operator=(Document &&) -> Document & = default;

    auto viewport() const -> const Viewport & { return data_->viewport; }
    auto shapes() const -> slice<Shape> { return data_->shapes.as_slice(); }
    auto gradients() const -> slice<Gradient> { return data_->resources->gradients.as_slice(); }
    auto clips() const -> slice<ClipNode> { return data_->clips.as_slice(); }
    auto draws() const -> slice<DrawCommand> { return data_->draws.as_slice(); }
    auto layers() const -> slice<Layer> { return data_->layers.as_slice(); }
    auto dashes() const -> slice<Dash> { return data_->resources->dashes.as_slice(); }
    auto filters() const -> slice<FilterGraph> { return data_->filters.as_slice(); }
    auto patterns() const -> slice<Pattern> { return data_->patterns.as_slice(); }
};

// Parsed SVG geometry can depend on a viewport chosen later by CSS.
class ImageSource {
    struct State;
    Box<State> state_;
    explicit ImageSource(Box<State> state);
    static auto parse(slice<u8> bytes, bool icon, ReadOptions options) -> Result<ImageSource, Error>;
    friend auto read(slice<u8>, ReadOptions) -> Result<Document, Error>;
    friend auto read_icon(slice<u8>) -> Result<Document, Error>;

  public:
    ImageSource(ImageSource &&);
    auto operator=(ImageSource &&) -> ImageSource &;
    ~ImageSource();
    static auto read(slice<u8> bytes, ReadOptions options = {}) -> Result<ImageSource, Error>;
    auto viewport() const -> const Viewport &;
    auto needs_viewport() const -> bool;
    auto resolve(Option<Size> target = {}) -> Result<Document, Error>;
};
}
