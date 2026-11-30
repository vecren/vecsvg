export module vecsvg:reader;
import :types;
import :geometry;
import rstd;

using namespace rstd::prelude;

export namespace vecsvg {
auto read(slice<u8> bytes) -> Result<Document, Error>;
}
