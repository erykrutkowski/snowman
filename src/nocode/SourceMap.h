/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>
#include <nc/core/likec/Tree.h>

#include <set>
#include <tuple>
#include <vector>

namespace nocode {

/** Collect half-open UTF-16 offsets while rendering the actual output once. */
class SourceMap: private nc::PrintCallback<const nc::core::likec::TreeNode *> {
    QString text_;
    std::vector<int> starts_;
    std::set<std::tuple<quint64, int, int>> ranges_;

public:
    explicit SourceMap(const nc::core::likec::Tree &tree);
    const QString &text() const { return text_; }
    void printRanges(QTextStream &out) const;

private:
    void onStartPrinting(const nc::core::likec::TreeNode *node) override;
    void onEndPrinting(const nc::core::likec::TreeNode *node) override;
};

} // namespace nocode
