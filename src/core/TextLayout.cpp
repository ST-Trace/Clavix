#include "clavix/core/TextLayout.hpp"

#include "clavix/text/Utf8.hpp"

namespace Clavix::Core {

using namespace Clavix::Text;

auto ExpandLine(std::string_view line, std::size_t tabWidth) -> ExpandedLine {
    if (tabWidth == 0) {
        tabWidth = 1;
    }

    ExpandedLine result;
    result.offsets.reserve(CodepointCount(line) + 1);
    result.offsets.push_back(0);

    std::size_t offset = 0;
    std::size_t column = 0;
    while (offset < line.size()) {
        const auto length = CodepointLength(line, offset);
        if (CodepointAt(line, offset) == U'\t') {
            const auto spaces = tabWidth - (column % tabWidth);
            result.text.append(spaces, ' ');
            column += spaces;
        } else {
            result.text.append(line.substr(offset, length));
            ++column;
        }
        offset += length;
        result.offsets.push_back(result.text.size());
    }

    return result;
}

} // namespace Clavix::Core
