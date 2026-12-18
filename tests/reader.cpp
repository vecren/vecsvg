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

TEST(SvgReader, ShapeRenderingHintKeepsVectorGeometry) {
    auto result = svg(R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32"
            shape-rendering="crispEdges">
        <rect width="32" height="32" fill="#ffffff"/>
        <path style="shape-rendering:geometricPrecision" fill="#000000" d="M4 4h8v8H4V4"/>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    EXPECT_EQ(result->shapes().len(), usize(2));
}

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
    const auto placement = result->viewport().placement({8, 6, 100, 80});
    EXPECT_TRUE(placement.drawable);
    EXPECT_EQ(placement.user_size.width, 40.);
    EXPECT_EQ(placement.user_size.height, 20.);
    const auto viewport = placement.mapping;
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

TEST(SvgReader, ViewportPlacementHandlesEmptyAndUnscaledTargets) {
    const Rect target{8, 6, 100, 80};
    Viewport viewport;
    const auto placement = viewport.placement(target);
    EXPECT_TRUE(placement.drawable);
    EXPECT_EQ(placement.mapping.e, 8.);
    EXPECT_EQ(placement.mapping.f, 6.);
    EXPECT_EQ(placement.user_size.width, 100.);
    EXPECT_EQ(placement.user_size.height, 80.);
    viewport.view_box = Some(Rect{0, 0, 40, 20});
    EXPECT_FALSE(viewport.placement({8, 6, 0, 80}).drawable);
    viewport.width = Some(0.);
    EXPECT_FALSE(viewport.placement(target).drawable);
    viewport.width = Some(100.);
    viewport.view_box = Some(Rect{0, 0, 40, 0});
    EXPECT_FALSE(viewport.placement(target).drawable);
}

TEST(SvgReader, NamespaceAndNonRenderedNodes) {
    auto result = svg(R"svg(<s:svg xmlns:s="http://www.w3.org/2000/svg" xmlns:m="urn:metadata" m:version="1">
        <s:title>Paths &amp; shapes</s:title>
        <s:metadata><m:data/></s:metadata>
        <m:data id="shape"><s:rect width="100" height="100"/><s:script/></m:data>
        <s:g display="none"><s:rect width="80" height="50"/></s:g>
        <s:polygon id="shape" m:points="not SVG points" points="10-10 20,0 10,10"/>
    </s:svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(1));
    const auto &polygon = result->shapes()[usize(0)].path;
    ASSERT_EQ(polygon.len(), usize(4));
    EXPECT_EQ(polygon[usize(0)].end.y, -10.);
    EXPECT_EQ(polygon[usize(3)].verb, PathVerb::Close);
    expect_error("<svg xmlns='urn:other'/>"_str, ErrorCode::InvalidValue);
}

TEST(SvgReader, IconUsesViewBoxInsteadOfRootLayout) {
    const auto input = R"svg(<svg width="20mm" height="10mm" viewBox="10 20 40 20"
            preserveAspectRatio="xMinYMax slice"
            style="WIDTH:1em; height:1em; vertical-align:middle; fill:currentColor; overflow:hidden">
        <path d="M0 0H45V50Z" style="overflow:hidden; fill-opacity:.5"/>
    </svg>)svg"_str;
    expect_error(input, ErrorCode::Unsupported, "WIDTH"_str);
    expect_error("<svg width='20mm' viewBox='0 0 40 20'/>"_str, ErrorCode::InvalidValue, "width"_str);
    expect_error("<svg style='vertical-align:middle'/>"_str, ErrorCode::Unsupported, "vertical-align"_str);
    auto result = read_icon(input.as_bytes());
    ASSERT_TRUE(result.is_ok());
    const auto &viewport = result->viewport();
    EXPECT_EQ(*viewport.width, 40.);
    EXPECT_EQ(*viewport.height, 20.);
    EXPECT_EQ(viewport.aspect, Aspect::Slice);
    EXPECT_EQ(viewport.x, Align::Min);
    EXPECT_EQ(viewport.y, Align::Max);
    EXPECT_EQ(viewport.mapping({0, 0, 40, 20}).e, -10.);
    EXPECT_EQ(viewport.mapping({0, 0, 40, 20}).f, -20.);
    EXPECT_TRUE(viewport.overflow_hidden);
    ASSERT_EQ(result->shapes().len(), usize(1));
    EXPECT_EQ(result->shapes()[usize()].fill.kind, PaintKind::CurrentColor);
    EXPECT_EQ(result->shapes()[usize()].fill.opacity, .5);

    for (auto invalid : {"<svg width='20' height='10' viewBox='0 0 0 10'/>"_str, "<svg viewBox='0 0 20'/>"_str,
                         "<svg viewBox='0 0 20 10'><path width='20'/></svg>"_str,
                         "<svg viewBox='0 0 20 10'><rect style='width:1em'/></svg>"_str})
        EXPECT_TRUE(read_icon(invalid.as_bytes()).is_err());
}

TEST(SvgReader, IconWithoutViewBoxUsesAbsoluteDimensions) {
    auto result = read_icon("<svg width='40px' height='20' style='vertical-align:middle'>"
                            "<path d='M0 0H40V20Z'/></svg>"_str.as_bytes());
    ASSERT_TRUE(result.is_ok());
    EXPECT_FALSE(result->viewport().view_box.is_some());
    const auto size = result->viewport().intrinsic_size();
    ASSERT_TRUE(size.is_some());
    EXPECT_EQ(size->width, 40.);
    EXPECT_EQ(size->height, 20.);
    EXPECT_EQ(result->shapes().len(), usize(1));
    for (auto invalid :
         {"<svg width='20'/>"_str, "<svg width='100%' height='20'/>"_str, "<svg style='width:1em;height:1em'/>"_str,
          "<svg width='40' height='20' style='width:1em'/>"_str})
        EXPECT_TRUE(read_icon(invalid.as_bytes()).is_err());
}

TEST(SvgReader, OverflowIsScopedToRootViewport) {
    auto root = svg("<svg width='80' height='60' overflow='visible' style='overflow: HIDDEN'/>"_str);
    ASSERT_TRUE(root.is_ok());
    EXPECT_TRUE(root->viewport().overflow_hidden);
    EXPECT_EQ(*root->viewport().width, 80.);
    EXPECT_EQ(*root->viewport().height, 60.);
    auto path = svg("<svg><path d='M0 0H20V10Z' overflow='hidden'/></svg>"_str);
    ASSERT_TRUE(path.is_ok());
    EXPECT_FALSE(path->viewport().overflow_hidden);
    expect_error("<svg overflow='scroll'/>"_str, ErrorCode::Unsupported, "overflow"_str);
    expect_error("<svg><symbol style='overflow:hidden'/></svg>"_str, ErrorCode::Unsupported, "overflow"_str);
}

TEST(SvgReader, RejectsUnsupportedAndMalformedInput) {
    expect_error("<svg>\n<g></svg>"_str, ErrorCode::Xml);
    expect_error("<!DOCTYPE svg [<!ENTITY x 'small'>]><svg/>"_str, ErrorCode::Unsupported, "DOCTYPE"_str);
    expect_error("<svg><path fill='url(#paint)' d='M0 0H2V2Z'/></svg>"_str, ErrorCode::InvalidValue,
                 "gradient reference target"_str);
    expect_error("<svg>\n<g opacity='invalid'/></svg>"_str, ErrorCode::InvalidValue, "opacity"_str);
    expect_error("<svg><foreignObject/></svg>"_str, ErrorCode::Unsupported, "foreignObject"_str);
    expect_error("<svg xml:base='https://example.com/'/>"_str, ErrorCode::Unsupported);
    expect_error("<svg xmlns:xlink='http://www.w3.org/1999/xlink'>"
                 "<use xlink:href='https://example.com/icon.svg#i'/></svg>"_str,
                 ErrorCode::Unsupported, "use href"_str);
    expect_error("<svg xmlns:m='urn:metadata'><m:data><?xml-stylesheet href='remote.css'?></m:data></svg>"_str,
                 ErrorCode::Unsupported, "xml-stylesheet"_str);
}

TEST(SvgReader, LinearGradientsResolveForwardReferencesAndTightBounds) {
    auto result = svg(R"svg(<svg viewBox="10 20 120 80">
        <g transform="translate(7 9)">
            <path d="M4 0 Q24 100 44 0 Z" fill="url('#forward')" fill-opacity=".5"/>
        </g>
        <defs color="red">
            <linearGradient id="forward" href="#base" color="blue" color-interpolation="linearRGB"
                            gradientTransform="translate(.1 .2)" x2="75%"/>
            <linearGradient id="base" color-interpolation="sRGB" x1="25%" y2="100%" spreadMethod="repeat">
                <stop offset="-2" stop-color="currentColor"/>
                <stop offset="25%" style="stop-color: #0f0; stop-opacity: 50%"/>
                <stop offset=".2" stop-color="#fff"/>
                <stop offset="2" stop-color="currentColor" color="#ffff00"/>
            </linearGradient>
        </defs>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(1));
    ASSERT_EQ(result->gradients().len(), usize(2));
    const auto &shape = result->shapes()[usize()];
    EXPECT_EQ(shape.fill.kind, PaintKind::Gradient);
    EXPECT_EQ(shape.fill.opacity, .5);
    EXPECT_EQ(shape.bounds.x, 4.);
    EXPECT_EQ(shape.bounds.width, 40.);
    EXPECT_EQ(shape.bounds.height, 50.);
    EXPECT_EQ(shape.transform.e, 7.);
    EXPECT_EQ(shape.transform.f, 9.);

    const auto &gradient = result->gradients()[shape.fill.gradient];
    EXPECT_EQ(gradient.kind, GradientKind::Linear);
    EXPECT_EQ(gradient.interpolation, GradientInterpolation::LinearRgb);
    EXPECT_EQ(gradient.spread, GradientSpread::Repeat);
    const auto coordinates = gradient.resolve(shape.bounds, result->viewport().user_size({500, 500}));
    ASSERT_TRUE(coordinates.is_some());
    EXPECT_EQ(coordinates->start.x, .25);
    EXPECT_EQ(coordinates->end.x, .75);
    EXPECT_EQ(coordinates->end.y, 1.);
    EXPECT_EQ(coordinates->transform.a, 40.);
    EXPECT_EQ(coordinates->transform.d, 50.);
    EXPECT_EQ(coordinates->transform.e, 8.);
    EXPECT_EQ(coordinates->transform.f, 10.);
    const auto &stops = gradient.stops;
    ASSERT_EQ(stops.len(), usize(4));
    EXPECT_EQ(stops[usize(0)].offset, 0.);
    EXPECT_EQ(stops[usize(0)].paint.color.b, 1.);
    EXPECT_EQ(stops[usize(1)].offset, .25);
    EXPECT_EQ(stops[usize(1)].paint.opacity, .5);
    EXPECT_EQ(stops[usize(2)].offset, .25);
    EXPECT_EQ(stops[usize(3)].offset, 1.);
    EXPECT_EQ(stops[usize(3)].paint.color.r, 1.);
    EXPECT_EQ(stops[usize(3)].paint.color.g, 1.);
}

TEST(SvgReader, RadialGradientsResolveUserSpaceAndCrossKindTemplates) {
    auto result = svg(R"svg(<svg xmlns:xlink="http://www.w3.org/1999/xlink" viewBox="0 0 40 40">
        <g display="none"><linearGradient id="palette" x1=".8">
            <stop offset="0%" stop-color="currentColor"/>
            <stop offset="100%" stop-color="red"/>
        </linearGradient></g>
        <radialGradient id="halo" xlink:href="#palette" gradientUnits="userSpaceOnUse"
                        cx="25%" fx="75%" r="50%" fr="4" spreadMethod="reflect"/>
        <rect x="4" y="4" width="12" height="32" stroke="url(#halo)" fill="none"/>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(1));
    const auto &shape = result->shapes()[usize()];
    EXPECT_EQ(shape.stroke.paint.kind, PaintKind::Gradient);
    const auto &gradient = result->gradients()[shape.stroke.paint.gradient];
    EXPECT_EQ(gradient.kind, GradientKind::Radial);
    EXPECT_EQ(gradient.spread, GradientSpread::Reflect);
    EXPECT_EQ(gradient.units, GradientUnits::UserSpaceOnUse);
    ASSERT_EQ(gradient.stops.len(), usize(2));
    EXPECT_EQ(gradient.stops[usize()].paint.kind, PaintKind::CurrentColor);
    const auto coordinate = gradient.resolve(shape.bounds, result->viewport().user_size({80, 100}));
    ASSERT_TRUE(coordinate.is_some());
    EXPECT_EQ(coordinate->start.x, 30.);
    EXPECT_EQ(coordinate->end.x, 10.);
    EXPECT_EQ(coordinate->start.y, 20.);
    EXPECT_EQ(coordinate->end.y, 20.);
    EXPECT_EQ(coordinate->start_radius, 4.);
    EXPECT_NEAR(coordinate->end_radius, 20., 1e-12);
}

TEST(SvgReader, GradientDiagnosticsAndEmptyCoordinates) {
    expect_error("<svg><linearGradient id='a' href='#b'/><linearGradient id='b' href='#a'/></svg>"_str,
                 ErrorCode::InvalidValue, "gradient reference cycle"_str);
    expect_error("<svg><linearGradient id='a'/><linearGradient id='a'/></svg>"_str, ErrorCode::InvalidValue,
                 "gradient id"_str);
    expect_error("<svg><radialGradient r='-5%'/></svg>"_str, ErrorCode::InvalidValue, "r"_str);
    expect_error("<svg><linearGradient href='external.svg#x'/></svg>"_str, ErrorCode::Unsupported, "gradient href"_str);
    auto result = svg(R"svg(<svg>
        <linearGradient id="flat" gradientTransform="scale(0 1)"><stop/></linearGradient>
        <radialGradient id="circle" fr=".5"><stop/><stop offset="1"/></radialGradient>
        <line x2="4" stroke="url(#flat)"/>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    const auto &flat = result->gradients()[result->shapes()[usize()].stroke.paint.gradient];
    EXPECT_TRUE(flat.resolve({0, 0, 80, 20}, {80, 20}).is_none());
    EXPECT_TRUE(result->gradients()[usize(1)].resolve({0, 0, 80, 20}, {80, 20}).is_none());
}

int main() { return rstd::test::run_registered().to_primitive(); }

TEST(SvgReader, UseExpandsForwardReferencesInOrderAndInheritsHostStyle) {
    auto result = svg(R"svg(
        <svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink">
          <use href="#bundle" x="3" y="4" transform="scale(2)" color="red" fill="currentColor" stroke-opacity=".3"/>
          <g fill="green">
            <use xlink:href="#original" x="7" style="fill:blue"/>
          </g>
          <defs fill="white">
            <path id="original" d="M0 0H3V4Z" transform="translate(1)" stroke="black"/>
            <g id="bundle">
              <use href="#original" x="1"/>
              <circle r="2" fill="yellow"/>
            </g>
          </defs>
        </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    auto shapes = result->shapes();
    ASSERT_EQ(shapes.len(), usize(3));
    EXPECT_EQ(shapes[usize(0)].transform.a, 2.);
    EXPECT_EQ(shapes[usize(0)].transform.e, 10.);
    EXPECT_EQ(shapes[usize(0)].transform.f, 8.);
    EXPECT_EQ(shapes[usize(0)].fill.kind, PaintKind::Color);
    EXPECT_EQ(shapes[usize(0)].fill.color.r, 1.);
    EXPECT_EQ(shapes[usize(0)].fill.color.g, 0.);
    EXPECT_EQ(shapes[usize(0)].stroke.paint.opacity, .3);
    EXPECT_EQ(shapes[usize(1)].fill.color.g, 1.);
    EXPECT_EQ(shapes[usize(2)].transform.e, 8.);
    EXPECT_EQ(shapes[usize(2)].fill.color.b, 1.);
}

TEST(SvgReader, UseSymbolSuppliesItsViewportAndInheritedOverflowClip) {
    auto result = svg(R"svg(
        <svg viewBox="0 0 200 100">
          <use href="#symbol" x="20" y="10" width="40" height="20"/>
          <use href="#symbol" display="none"/>
          <symbol id="symbol" viewBox="0 0 10 10" preserveAspectRatio="none" display="none">
            <rect x="-5" width="20" height="10"/>
          </symbol>
        </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(1));
    const auto &shape = result->shapes()[usize(0)];
    EXPECT_EQ(shape.transform.a, 4.);
    EXPECT_EQ(shape.transform.d, 2.);
    EXPECT_EQ(shape.transform.e, 20.);
    EXPECT_EQ(shape.transform.f, 10.);
    ASSERT_TRUE(shape.user_viewport.is_some());
    EXPECT_EQ(shape.user_viewport->width, 10.);
    EXPECT_EQ(shape.user_viewport->height, 10.);
    ASSERT_TRUE(shape.clip.is_some());
    const auto &clip = result->clips()[*shape.clip];
    EXPECT_EQ(clip.kind, ClipKind::Path);
    EXPECT_EQ(clip.transform.a, 1.);
    EXPECT_EQ(clip.transform.e, 20.);
    EXPECT_EQ(clip.transform.f, 10.);
    EXPECT_EQ(clip.path[usize(1)].end.x, 40.);
}

TEST(SvgReader, ClipRulesUnionBeforeIntersectionInReferencingCoordinates) {
    auto result = svg(R"svg(
        <svg viewBox="0 0 100 100">
          <g transform="translate(10 20)" clip-path="url(#common)">
            <rect width="20" height="10" clip-path="url(#box)" transform="rotate(90)"/>
            <rect width="20" height="10"/>
            <circle r="8"/>
          </g>
          <defs>
            <path id="ring" d="M0 0H20V10H0Z M2 2H8V8H2Z" fill="none"/>
            <clipPath id="common" transform="translate(2 3)" style="clip-path:url(#box); clip-rule:evenodd">
              <use href="#ring"/>
              <rect x="10" width="20" height="10" clip-rule="nonzero"/>
            </clipPath>
            <clipPath id="box" clipPathUnits="objectBoundingBox">
              <rect x=".1" y=".1" width=".8" height=".8"/>
            </clipPath>
          </defs>
        </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    auto shapes = result->shapes();
    auto clips = result->clips();
    ASSERT_EQ(shapes.len(), usize(3));
    ASSERT_TRUE(shapes[usize(0)].clip.is_some());
    ASSERT_TRUE(shapes[usize(1)].clip.is_some());
    ASSERT_TRUE(shapes[usize(2)].clip.is_some());
    EXPECT_EQ(*shapes[usize(1)].clip, *shapes[usize(2)].clip);
    const auto &outer = clips[*shapes[usize(0)].clip];
    EXPECT_EQ(outer.kind, ClipKind::Intersect);
    EXPECT_EQ(outer.left, *shapes[usize(1)].clip);
    const auto &rotated_box = clips[outer.right];
    EXPECT_EQ(rotated_box.kind, ClipKind::Path);
    EXPECT_EQ(rotated_box.transform.b, 20.);
    EXPECT_EQ(rotated_box.transform.c, -10.);
    EXPECT_EQ(rotated_box.transform.e, 10.);
    EXPECT_EQ(rotated_box.transform.f, 20.);

    const auto &nested = clips[outer.left];
    EXPECT_EQ(nested.kind, ClipKind::Intersect);
    const auto &contents = clips[nested.left];
    EXPECT_EQ(contents.kind, ClipKind::Union);
    EXPECT_EQ(clips[contents.left].rule, FillRule::EvenOdd);
    EXPECT_EQ(clips[contents.right].rule, FillRule::NonZero);
    EXPECT_EQ(clips[contents.left].transform.e, 12.);
    EXPECT_EQ(clips[contents.left].transform.f, 23.);
    EXPECT_EQ(clips[nested.right].transform.a, 30.);
    EXPECT_EQ(clips[nested.right].transform.d, 10.);
    EXPECT_EQ(clips[nested.right].transform.e, 12.);
    EXPECT_EQ(clips[nested.right].transform.f, 23.);
}

TEST(SvgReader, ClipBoxBoundsUseGroupGeometryAndEmptyClipsRemainEmpty) {
    auto result = svg(R"svg(
        <svg>
          <g clip-path="url(#box)">
            <path d="M0 0Q100 100 0 200Z" transform="rotate(90)"/>
            <rect x="40" y="30" width="20" height="10" visibility="hidden"/>
          </g>
          <g clip-path="url(#empty)"><rect width="4" height="4"/></g>
          <rect width="4" height="4" clip-path="url(#hidden)"/>
          <rect width="4" height="4" clip-path="url(#visible)"/>
          <line x2="8" stroke="black" clip-path="url(#box)"/>
          <defs>
            <clipPath id="box" clipPathUnits="objectBoundingBox"><rect width="1" height="1"/></clipPath>
            <clipPath id="empty"><circle r="10" display="none"/></clipPath>
            <g visibility="hidden">
              <clipPath id="hidden"><rect width="10" height="10"/></clipPath>
              <clipPath id="visible"><rect width="10" height="10" visibility="visible"/></clipPath>
            </g>
          </defs>
        </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(5));
    const auto &shape = result->shapes()[usize(0)];
    ASSERT_TRUE(shape.clip.is_some());
    const auto &box = result->clips()[*shape.clip];
    EXPECT_EQ(box.kind, ClipKind::Path);
    EXPECT_EQ(box.transform.a, 260.);
    EXPECT_EQ(box.transform.d, 50.);
    EXPECT_EQ(box.transform.e, -200.);
    EXPECT_EQ(box.transform.f, 0.);
    ASSERT_TRUE(result->shapes()[usize(1)].clip.is_some());
    EXPECT_EQ(result->clips()[*result->shapes()[usize(1)].clip].kind, ClipKind::Empty);
    ASSERT_TRUE(result->shapes()[usize(2)].clip.is_some());
    EXPECT_EQ(result->clips()[*result->shapes()[usize(2)].clip].kind, ClipKind::Empty);
    ASSERT_TRUE(result->shapes()[usize(3)].clip.is_some());
    EXPECT_EQ(result->clips()[*result->shapes()[usize(3)].clip].kind, ClipKind::Path);
    EXPECT_TRUE(result->shapes()[usize(4)].clip.is_none());
}

TEST(SvgReader, RejectsDuplicateMissingExternalAndCyclicGeometryReferences) {
    expect_error("<svg><defs><path id='x'/><clipPath id='x'/></defs></svg>"_str, ErrorCode::InvalidValue,
                 "duplicate SVG id"_str);
    expect_error("<svg><use href='#absent'/></svg>"_str, ErrorCode::InvalidValue, "use reference target"_str);
    expect_error("<svg><use href='external.svg#id'/></svg>"_str, ErrorCode::Unsupported, "use href"_str);
    expect_error("<svg><path clip-path='url(#absent)'/></svg>"_str, ErrorCode::InvalidValue,
                 "clip-path reference target"_str);
    expect_error("<svg><defs><g id='x'><use href='#x'/></g></defs></svg>"_str, ErrorCode::InvalidValue,
                 "SVG reference cycle"_str);
    expect_error("<svg><clipPath id='x' clip-path='url(#y)'/><clipPath id='y' clip-path='url(#x)'/></svg>"_str,
                 ErrorCode::InvalidValue, "SVG reference cycle"_str);
    expect_error("<svg><g id='group'/><clipPath><use href='#group'/></clipPath></svg>"_str, ErrorCode::Unsupported,
                 "clipPath use reference"_str);
}

TEST(SvgReader, IsolatesCompositingAndClipsAtTheReferencingScope) {
    auto result = svg(R"svg(<svg width="100" height="50">
        <defs><clipPath id="clip"><rect width="40" height="20"/></clipPath></defs>
        <g opacity=".5" clip-path="url(#clip)">
            <rect width="30" height="20"/>
            <rect x="10" width="30" height="20" style="mix-blend-mode:multiply;opacity:25%"/>
            <g isolation="isolate"><rect width="15" height="5"/></g>
        </g>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    const auto draws = result->draws();
    const auto layers = result->layers();
    ASSERT_EQ(draws.len(), usize(9));
    ASSERT_EQ(layers.len(), usize(3));
    EXPECT_EQ(draws[usize(0)].kind, DrawKind::BeginLayer);
    EXPECT_EQ(draws[usize(1)].kind, DrawKind::Shape);
    EXPECT_EQ(draws[usize(2)].kind, DrawKind::BeginLayer);
    EXPECT_EQ(draws[usize(4)].kind, DrawKind::EndLayer);
    EXPECT_EQ(draws[usize(5)].kind, DrawKind::BeginLayer);
    EXPECT_EQ(draws[usize(7)].kind, DrawKind::EndLayer);
    EXPECT_EQ(draws[usize(8)].kind, DrawKind::EndLayer);
    EXPECT_EQ(layers[usize(0)].opacity, .5);
    EXPECT_EQ(layers[usize(1)].opacity, .25);
    EXPECT_EQ(layers[usize(1)].blend, BlendMode::Multiply);
    ASSERT_TRUE(layers[usize()].clip);
    EXPECT_FALSE(layers[usize(1)].clip);
    EXPECT_EQ(result->clips()[*layers[usize()].clip].kind, ClipKind::Path);
}

TEST(SvgReader, StrokePropertiesAndPaintOrderUseSVGInheritance) {
    auto result = svg(R"svg(<svg viewBox="0 0 20 40">
        <g stroke="red" stroke-dasharray="2,10% 3px" stroke-dashoffset="-5%" vector-effect="non-scaling-stroke"
           paint-order="markers stroke">
            <path d="M0 0H10V10Z" pathLength="0" vector-effect="non-scaling-stroke"/>
            <rect width="10" height="10" style="stroke-dasharray:none;paint-order:normal"/>
        </g>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(2));
    ASSERT_EQ(result->draws().len(), usize(3));
    const auto &path = result->shapes()[usize()];
    const auto &rect = result->shapes()[usize(1)];
    ASSERT_TRUE(path.path_length);
    EXPECT_EQ(*path.path_length, 0.);
    ASSERT_TRUE(path.stroke.dash);
    const auto &dash = result->dashes()[*path.stroke.dash].intervals;
    ASSERT_EQ(dash.len(), usize(3));
    EXPECT_EQ(dash[usize()].value, 2.);
    EXPECT_TRUE(dash[usize(1)].percentage);
    EXPECT_NEAR(dash[usize(1)].resolve_diagonal({20, 40}), 3.16227766, 1e-6);
    EXPECT_EQ(dash[usize(2)].value, 3.);
    EXPECT_EQ(path.stroke.dash_offset.value, -.05);
    EXPECT_TRUE(path.stroke.dash_offset.percentage);
    EXPECT_TRUE(path.stroke.non_scaling);
    EXPECT_FALSE(rect.stroke.non_scaling);
    EXPECT_FALSE(rect.stroke.dash);
    EXPECT_EQ(result->draws()[usize()].kind, DrawKind::Stroke);
    EXPECT_EQ(result->draws()[usize(1)].kind, DrawKind::Fill);
    EXPECT_EQ(result->draws()[usize(2)].kind, DrawKind::Shape);
    expect_error("<svg><line stroke-dasharray='3 -2'/></svg>"_str, ErrorCode::InvalidValue, "stroke-dasharray"_str);
    expect_error("<svg><line pathLength='-1'/></svg>"_str, ErrorCode::InvalidValue, "pathLength"_str);
}

TEST(SvgReader, MarkersUseAuthoredVerticesAndPaintOrder) {
    auto result = svg(R"svg(<svg>
        <defs><marker id="arrow" markerWidth="3" markerHeight="3" refX="1" refY="2"
                      orient="auto-start-reverse">
            <path d="M0 0L3 1.5 0 3Z" fill="context-stroke" fill-opacity=".4"/>
        </marker></defs>
        <path d="M2 0A2 2 0 012 4L2 8" stroke="red" stroke-width="2" stroke-opacity=".5" paint-order="markers stroke"
              marker="url(#arrow)"/>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->shapes().len(), usize(4));
    ASSERT_EQ(result->draws().len(), usize(11));
    EXPECT_EQ(result->draws()[usize(0)].kind, DrawKind::BeginLayer);
    EXPECT_EQ(result->draws()[usize(9)].kind, DrawKind::Stroke);
    EXPECT_EQ(result->draws()[usize(10)].kind, DrawKind::Fill);
    EXPECT_EQ(result->shapes()[usize(1)].fill.kind, PaintKind::Color);
    EXPECT_NEAR(result->shapes()[usize(1)].fill.color.r, 1., 1e-9);
    EXPECT_EQ(result->shapes()[usize(1)].fill.opacity, .4);
    const auto start = result->shapes()[usize(1)].transform;
    const auto mid = result->shapes()[usize(2)].transform;
    const auto end = result->shapes()[usize(3)].transform;
    EXPECT_NEAR(start.a, -2., 1e-9);
    EXPECT_NEAR(start.e, 4., 1e-9);
    EXPECT_NEAR(start.f, 4., 1e-9);
    EXPECT_NEAR(mid.a, -1.41421356, 1e-8);
    EXPECT_NEAR(mid.a + 2 * mid.c + mid.e, 2., 1e-9);
    EXPECT_NEAR(mid.b + 2 * mid.d + mid.f, 4., 1e-9);
    EXPECT_NEAR(end.e, 6., 1e-9);
    EXPECT_NEAR(end.f, 6., 1e-9);
}

TEST(SvgReader, ResolvesMaskAndPatternContentInTheirOwnCoordinates) {
    auto result = svg(R"svg(<svg viewBox="0 0 100 100">
        <defs>
            <pattern id="tile" href="#base" x=".25" y=".125" patternTransform="translate(.05 .075)"/>
            <pattern id="base" width=".5" height=".25" viewBox="0 0 10 5">
                <rect width="5" height="5"/>
            </pattern>
            <mask id="clip" mask-type="alpha" maskContentUnits="objectBoundingBox">
                <rect width=".8" height="1" fill-opacity=".5"/>
            </mask>
        </defs>
        <rect x="10" y="20" width="40" height="20" fill="url(#tile)" mask="url(#clip)"/>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    ASSERT_EQ(result->patterns().len(), usize(1));
    const auto &tile = result->patterns()[usize()];
    EXPECT_EQ(tile.size.width, .5);
    EXPECT_EQ(tile.size.height, .25);
    EXPECT_NEAR(tile.transform.e, 22., 1e-9);
    EXPECT_NEAR(tile.transform.f, 24., 1e-9);
    ASSERT_TRUE(tile.user_viewport);
    EXPECT_EQ(tile.user_viewport->width, 10.);
    ASSERT_EQ(tile.draws.len(), usize(1));
    const auto &tile_shape = result->shapes()[tile.draws[usize()].index];
    EXPECT_NEAR(tile_shape.transform.a, .05, 1e-9);

    const auto draws = result->draws();
    ASSERT_EQ(draws.len(), usize(7));
    const auto &source = result->shapes()[draws[usize(1)].index];
    EXPECT_EQ(source.fill.kind, PaintKind::Pattern);
    EXPECT_EQ(source.fill.pattern, usize());
    EXPECT_EQ(draws[usize(2)].kind, DrawKind::BeginMask);
    EXPECT_EQ(result->layers()[draws[usize(2)].index].mask, MaskMode::Alpha);
    const auto &mask = result->shapes()[draws[usize(4)].index];
    EXPECT_EQ(mask.transform.a, 40.);
    EXPECT_EQ(mask.transform.e, 10.);
    EXPECT_EQ(mask.transform.f, 20.);
    EXPECT_EQ(mask.fill.opacity, .5);
    expect_error("<svg><pattern id='p' href='#p'/></svg>"_str, ErrorCode::InvalidValue, "SVG reference cycle"_str);
    expect_error("<svg><mask id='m'><rect mask='url(#m)'/></mask></svg>"_str, ErrorCode::InvalidValue,
                 "SVG reference cycle"_str);
}

TEST(SvgReader, ResolvesFilterInputsAndPrimitiveUnits) {
    auto result = svg(R"svg(<svg viewBox="0 0 100 100">
        <defs>
            <filter id="f" filterUnits="userSpaceOnUse" x="-4" y="-8" width="108" height="116"
                    primitiveUnits="objectBoundingBox" color-interpolation-filters="sRGB">
                <feOffset in="SourceAlpha" dx=".5" dy=".25" result="shadow"/>
                <feGaussianBlur stdDeviation=".1 .2" result="soft"/>
                <feFlood flood-color="red" flood-opacity=".5"/>
                <feComposite in2="soft" operator="in" result="colored"/>
                <feMerge><feMergeNode in="colored"/><feMergeNode in="SourceGraphic"/></feMerge>
            </filter>
        </defs>
        <rect width="40" height="20" filter="url(#f)"/>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    const auto &layer = result->layers()[usize()];
    ASSERT_TRUE(layer.region);
    EXPECT_EQ(layer.region->x, -4.);
    EXPECT_EQ(layer.region->height, 116.);
    ASSERT_TRUE(layer.filter);
    const auto &filter = result->filters()[*layer.filter];
    const auto &steps = filter.steps;
    ASSERT_EQ(steps.len(), usize(6));
    EXPECT_EQ(steps[usize(1)].interpolation, GradientInterpolation::Srgb);
    EXPECT_EQ(steps[usize()].input, usize(1));
    EXPECT_EQ(steps[usize()].x, 20.);
    EXPECT_EQ(steps[usize()].y, 5.);
    EXPECT_EQ(steps[usize(1)].input, usize(2));
    EXPECT_NEAR(steps[usize(1)].x, 4., 1e-9);
    EXPECT_NEAR(steps[usize(1)].y, 4., 1e-9);
    EXPECT_EQ(steps[usize(2)].color.a, .5);
    EXPECT_EQ(steps[usize(3)].composite, CompositeMode::In);
    EXPECT_EQ(steps[usize(3)].input2, usize(3));
    EXPECT_EQ(steps[usize(4)].input, usize(0));
    EXPECT_EQ(steps[usize(4)].input2, usize(5));
    EXPECT_EQ(steps[usize(5)].input, usize(6));
}

TEST(SvgReader, ResolvesColorSpacesAtTheirEffects) {
    auto result = svg(R"svg(<svg viewBox="0 0 100 100" color-interpolation="linearRGB"
                                  color-interpolation-filters="sRGB" color="rgb(0 255 0 / .5)">
        <defs>
            <mask id="m"><rect width="20" height="20" fill="#808080"/></mask>
            <filter id="f">
                <feFlood flood-color="red" style="flood-color: currentColor; flood-opacity: 50%"/>
                <feColorMatrix color-interpolation-filters="sRGB" style="color-interpolation-filters: linearRGB"/>
                <feComposite in2="SourceGraphic" color-interpolation-filters="unset"/>
            </filter>
        </defs>
        <rect width="20" height="20" mix-blend-mode="screen" style="color-interpolation: sRGB"
              mask="url(#m)" filter="url(#f)"/>
    </svg>)svg"_str);
    ASSERT_TRUE(result.is_ok());
    const auto &layer = result->layers()[usize()];
    EXPECT_EQ(layer.blend, BlendMode::Screen);
    EXPECT_EQ(layer.blend_space, GradientInterpolation::Srgb);
    EXPECT_EQ(layer.mask_space, GradientInterpolation::LinearRgb);
    ASSERT_TRUE(layer.filter);
    const auto &steps = result->filters()[*layer.filter].steps;
    ASSERT_EQ(steps.len(), usize(3));
    EXPECT_EQ(steps[usize()].color.g, 1.);
    EXPECT_EQ(steps[usize()].color.a, .25);
    EXPECT_EQ(steps[usize(1)].interpolation, GradientInterpolation::LinearRgb);
    EXPECT_EQ(steps[usize(2)].interpolation, GradientInterpolation::Srgb);
}
