export module vecsvg:reader;
import :types;
import :geometry;
import :gradient;
import :filter;
import :content;
import rstd;

using namespace rstd::prelude;

export namespace vecsvg {
auto read(slice<u8> bytes) -> Result<Document, Error>;
}
