export module vecsvg:reader;
import :types;
import :geometry;
import :gradient;
import :filter;
import :content;
import rstd;

using namespace rstd::prelude;

export namespace vecsvg {
auto read(slice<u8> bytes, ReadOptions options = {}) -> Result<Document, Error>;
// Uses a positive root viewBox, or the root's absolute width and height when no viewBox is present.
auto read_icon(slice<u8> bytes) -> Result<Document, Error>;
}
