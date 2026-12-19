module vecsvg:filter;
import :types;
import rstd;

namespace vecsvg::detail {
using namespace rstd::prelude;

struct FilterAttribute {
    ref<str> name, value;
};

struct FilterProblem {
    ErrorCode code;
    ref<str> detail;
};

class FilterBuilder {
    struct NamedResult {
        String name;
        usize input;
    };
    struct Merge {
        usize input;
        Option<usize> combined;
        String result;
        GradientInterpolation interpolation;
    };

    FilterGraph graph_;
    Vec<NamedResult> names_;
    Option<Merge> merge_;

    auto input(ref<str> text) const -> Result<usize, FilterProblem>;
    auto append(FilterPrimitive primitive) -> Result<usize, FilterProblem>;
    void name(ref<str> text, usize value);

  public:
    auto start(ref<str> tag, slice<FilterAttribute> attributes, GradientInterpolation interpolation, Color flood_color,
               ReadOptions options) -> Result<empty, FilterProblem>;
    auto end(ref<str> tag) -> Result<empty, FilterProblem>;
    auto finish() && -> FilterGraph { return rstd::move(graph_); }
};
} // namespace vecsvg::detail
