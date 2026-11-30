module vecsvg:gradient;
import :types;
import rstd;

namespace vecsvg::detail {
using namespace rstd::prelude;

struct SourcePosition {
    usize line, column;
};

struct StopDefinition {
    GradientStop stop;
    Option<Color> color;
    bool inherit_color{true};
};

struct GradientDefinition {
    GradientKind kind;
    GradientInterpolation interpolation;
    Option<GradientUnits> units;
    Option<GradientSpread> spread;
    Option<Transform> transform;
    Option<GradientLength> coordinates[6];
    Option<Color> color;
    Option<usize> target;
    Vec<StopDefinition> stops;
};

class GradientTable {
    struct Entry {
        String id;
        SourcePosition position;
        Option<GradientDefinition> definition;
    };

    Vec<Entry> entries_;

  public:
    static constexpr usize max_stops{256};

    auto reference(ref<str> id, SourcePosition position) -> Result<usize, ErrorCode>;
    auto set(usize index, GradientDefinition definition) -> Result<empty, ErrorCode>;
    auto add_stop(usize index, StopDefinition stop) -> Result<empty, ErrorCode>;
    auto finish() const -> Result<Vec<Gradient>, Error>;
};
} // namespace vecsvg::detail
