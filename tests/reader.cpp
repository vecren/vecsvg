#include <rstd/test/gtest.hpp>
import rstd.test;
import vecsvg;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecsvg;

namespace {
auto svg(ref<str> text) -> Result<Document, Error> { return read(text.as_bytes()); }

void expect_error(ref<str> text, ErrorCode code, ref<str> detail = {}) {
    auto result = svg(text);
    ASSERT_TRUE(result.is_err());
    const auto error = result.unwrap_err();
    EXPECT_EQ(error.code, code);
    EXPECT_GT(error.line, usize());
    EXPECT_GT(error.column, usize());
    if (!detail.is_empty())
        EXPECT_EQ(error.detail.as_str(), detail);
}
} // namespace

TEST(SvgReader, CompactPathsAndSmoothCurves) {
    auto result = svg(R"svg(<svg>
        <path d="m1.5.5 2-3z h2 v2"/>
        <path d="M0 0C2 0 4 2 6 2S8 3 10 4Q11 5 12 4t2 0"/>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(2));
    const auto &path = result->shapes()[usize(0)].path;
    ASSERT_EQ(path.len(), usize(6));
    EXPECT_EQ(path[usize(0)].end.x, 1.5);
    EXPECT_EQ(path[usize(0)].end.y, .5);
    EXPECT_EQ(path[usize(1)].verb, PathVerb::Line);
    EXPECT_EQ(path[usize(1)].end.x, 3.5);
    EXPECT_EQ(path[usize(1)].end.y, -2.5);
    EXPECT_EQ(path[usize(2)].verb, PathVerb::Close);
    EXPECT_EQ(path[usize(3)].verb, PathVerb::Move);
    EXPECT_EQ(path[usize(3)].end.x, 1.5);
    EXPECT_EQ(path[usize(5)].end.y, 2.5);

    const auto &curves = result->shapes()[usize(1)].path;
    ASSERT_EQ(curves.len(), usize(5));
    EXPECT_EQ(curves[usize(2)].control1.x, 8.);
    EXPECT_EQ(curves[usize(2)].control1.y, 2.);
    EXPECT_EQ(curves[usize(4)].control1.x, 13.);
    EXPECT_EQ(curves[usize(4)].control1.y, 3.);
    EXPECT_EQ(curves[usize(4)].end.x, 14.);
}

TEST(SvgReader, ArcFlagsRadiiCorrectionAndDegeneracy) {
    auto result = svg(R"svg(<svg>
        <path d="M2 0A2 2 0 012 4a0 2 10 0 0 4 0"/>
        <path d="M0 0a1 1 0 0 1 4 0"/>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(2));
    const auto &first = result->shapes()[usize(0)].path;
    ASSERT_EQ(first.len(), usize(4));
    EXPECT_EQ(first[usize(1)].verb, PathVerb::Cubic);
    EXPECT_NEAR(first[usize(1)].end.x, 4., 1e-9);
    EXPECT_NEAR(first[usize(1)].end.y, 2., 1e-9);
    EXPECT_EQ(first[usize(2)].end.x, 2.);
    EXPECT_EQ(first[usize(2)].end.y, 4.);
    EXPECT_EQ(first[usize(3)].verb, PathVerb::Line);
    EXPECT_EQ(first[usize(3)].end.x, 6.);

    const auto &second = result->shapes()[usize(1)].path;
    ASSERT_EQ(second.len(), usize(3));
    EXPECT_NEAR(second[usize(1)].end.x, 2., 1e-9);
    EXPECT_NEAR(second[usize(1)].end.y, -2., 1e-9);
    expect_error("<svg><path d='M0 0A2 2 0 2 0 2 3'/></svg>"_str, ErrorCode::InvalidValue, "d"_str);
    expect_error("<svg><path d='L2 3'/></svg>"_str, ErrorCode::InvalidValue, "d"_str);
}

TEST(SvgReader, InheritedPaintAndInlineStrokeProperties) {
    auto result = svg(R"svg(<svg xmlns="http://www.w3.org/2000/svg">
        <g fill="currentColor" fill-opacity=".5" stroke="currentColor" stroke-width="2"
           stroke-linecap="round" stroke-linejoin="bevel">
            <circle cx="9" cy="8" r="5"/>
            <rect width="10" height="6" ry="2" color="#ff0000" fill-rule="evenodd"
                  stroke-linecap="square" style="stroke-linecap: butt; stroke-linejoin: miter; stroke-miterlimit: 2"/>
            <line x1="0" x2="12"/>
        </g>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(3));
    const auto &circle = result->shapes()[usize(0)];
    ASSERT_EQ(circle.path.len(), usize(6));
    EXPECT_EQ(circle.fill.kind, PaintKind::CurrentColor);
    EXPECT_EQ(circle.fill.opacity, .5);
    EXPECT_EQ(circle.stroke.paint.kind, PaintKind::CurrentColor);
    EXPECT_EQ(circle.stroke.width, 2.);
    EXPECT_EQ(circle.stroke.cap, LineCap::Round);
    EXPECT_EQ(circle.stroke.join, LineJoin::Bevel);

    const auto &rect = result->shapes()[usize(1)];
    EXPECT_EQ(rect.fill.kind, PaintKind::Color);
    EXPECT_NEAR(rect.fill.color.r, 1., 1e-9);
    EXPECT_NEAR(rect.fill.color.g, 0., 1e-9);
    EXPECT_EQ(rect.fill.opacity, .5);
    EXPECT_EQ(rect.fill_rule, FillRule::EvenOdd);
    EXPECT_EQ(rect.stroke.cap, LineCap::Butt);
    EXPECT_EQ(rect.stroke.join, LineJoin::Miter);
    EXPECT_EQ(rect.stroke.miter_limit, 2.);
    EXPECT_EQ(result->shapes()[usize(2)].fill.kind, PaintKind::None);
}

TEST(SvgReader, ViewportMappingPreservesTransformOrder) {
    auto result = svg(R"svg(<svg width="80px" viewBox="10,20 40 20" preserveAspectRatio="xMaxYMin meet"
                  transform="translate(3 4) scale(2)">
        <g transform="translate(2 3)"><path d="M0 0H5V5Z" transform="scale(2)"/></g>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    const auto size = result->viewport().intrinsic_size();
    ASSERT_TRUE(size.is_some());
    EXPECT_EQ(size->width, 80.);
    EXPECT_EQ(size->height, 40.);
    const auto viewport = result->viewport().mapping({8, 6, 100, 80});
    EXPECT_EQ(viewport.a, 5.);
    EXPECT_EQ(viewport.d, 5.);
    EXPECT_EQ(viewport.e, -39.);
    EXPECT_EQ(viewport.f, -90.);

    ASSERT_EQ(result->shapes().len(), usize(1));
    const auto shape = result->shapes()[usize(0)].transform;
    EXPECT_EQ(shape.a, 2.);
    EXPECT_EQ(shape.d, 2.);
    EXPECT_EQ(shape.e, 2.);
    EXPECT_EQ(shape.f, 3.);
}

TEST(SvgReader, NamespaceAndNonRenderedNodes) {
    auto result = svg(R"svg(<s:svg xmlns:s="http://www.w3.org/2000/svg" xmlns:m="urn:metadata">
        <s:title>Paths &amp; shapes</s:title>
        <s:metadata><m:data/></s:metadata>
        <s:g display="none"><s:rect width="80" height="50"/></s:g>
        <s:polygon points="10-10 20,0 10,10"/>
    </s:svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(1));
    const auto &polygon = result->shapes()[usize(0)].path;
    ASSERT_EQ(polygon.len(), usize(4));
    EXPECT_EQ(polygon[usize(0)].end.y, -10.);
    EXPECT_EQ(polygon[usize(3)].verb, PathVerb::Close);
    expect_error("<svg xmlns='urn:other'/>"_str, ErrorCode::InvalidValue);
}

TEST(SvgReader, RejectsUnsupportedAndMalformedInput) {
    expect_error("<svg>\n<g></svg>"_str, ErrorCode::Xml);
    expect_error("<!DOCTYPE svg [<!ENTITY x 'small'>]><svg/>"_str, ErrorCode::Unsupported, "DOCTYPE"_str);
    expect_error("<svg><path fill='url(#paint)' d='M0 0H2V2Z'/></svg>"_str, ErrorCode::Unsupported, "fill"_str);
    expect_error("<svg>\n<g opacity='.5'/></svg>"_str, ErrorCode::Unsupported, "opacity"_str);
}

int main() { return rstd::test::run_registered().to_primitive(); }
