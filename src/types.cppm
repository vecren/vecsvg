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
};

enum class FillRule { NonZero, EvenOdd };
enum class LineCap { Butt, Round, Square };
enum class LineJoin { Miter, Round, Bevel };
enum class PaintKind { None, Color, CurrentColor };

struct Color {
    double r{}, g{}, b{}, a{1};
};

struct Paint {
    PaintKind kind{PaintKind::Color};
    Color color{};
    double opacity{1};
};

struct Stroke {
    Paint paint{PaintKind::None};
    double width{1}, miter_limit{4};
    LineCap cap{LineCap::Butt};
    LineJoin join{LineJoin::Miter};
};

struct Shape {
    Vec<PathCommand> path;
    Transform transform{};
    Paint fill{};
    FillRule fill_rule{FillRule::NonZero};
    Stroke stroke{};
};

enum class Align { Min, Mid, Max };
enum class Aspect { None, Meet, Slice };

struct Viewport {
    Option<double> width, height;
    Option<Rect> view_box;
    Align x{Align::Mid}, y{Align::Mid};
    Aspect aspect{Aspect::Meet};
    Transform transform{};

    auto intrinsic_size() const -> Option<Size>;
    auto mapping(Rect target) const -> Transform;
};

enum class ErrorCode { Xml, InvalidValue, Unsupported, Limit };

struct Error {
    ErrorCode code{};
    usize line{}, column{};
    String detail;
};

class Document {
    struct Data {
        Viewport viewport;
        Vec<Shape> shapes;
    };

    rstd::sync::Arc<Data> data_;
    explicit Document(rstd::sync::Arc<Data> data) : data_(rstd::move(data)) {}
    friend auto read(slice<u8>) -> Result<Document, Error>;

    static auto make(Viewport viewport, Vec<Shape> shapes) -> Document;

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
};
}
