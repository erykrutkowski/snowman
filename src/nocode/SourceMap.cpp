/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "SourceMap.h"

#include <nc/core/arch/Instruction.h>
#include <nc/core/likec/Utils.h>

namespace nocode {

SourceMap::SourceMap(const nc::core::likec::Tree &tree) {
    QTextStream stream(&text_);
    tree.print(stream, this);
    assert(starts_.empty());
}

void SourceMap::onStartPrinting(const nc::core::likec::TreeNode *) {
    starts_.push_back(text_.size());
}

void SourceMap::onEndPrinting(const nc::core::likec::TreeNode *node) {
    const int start = starts_.back();
    starts_.pop_back();
    const auto instruction = nc::core::likec::getOrigin(node).instruction;
    if (instruction && start < text_.size()) {
        ranges_.emplace(instruction->addr(), start, text_.size());
    }
}

void SourceMap::printRanges(QTextStream &out) const {
    for (const auto &range : ranges_) {
        out << QString("0x%1").arg(std::get<0>(range), 16, 16, QChar('0')) << ' '
            << std::get<1>(range) << ' ' << std::get<2>(range) << '\n';
    }
}

} // namespace nocode
