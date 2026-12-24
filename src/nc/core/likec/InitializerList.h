/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <cassert>
#include <memory>
#include <vector>

#include "Expression.h"

namespace nc {
namespace core {
namespace likec {

class Type;

/**
 * Initial values of an array: {1, 2, 3}.
 */
class InitializerList: public Expression {
    const Type *type_; ///< Type of the initialized array.
    std::vector<std::unique_ptr<Expression>> elements_; ///< Values of the elements.

public:
    /**
     * Class constructor.
     *
     * \param[in] type Valid pointer to the type of the initialized array.
     */
    explicit InitializerList(const Type *type): Expression(INITIALIZER_LIST), type_(type) { assert(type != nullptr); }

    /**
     * \return Valid pointer to the type of the initialized array.
     */
    const Type *type() const { return type_; }

    /**
     * \return Values of the elements.
     */
    std::vector<std::unique_ptr<Expression>> &elements() { return elements_; }

    /**
     * \return Values of the elements.
     */
    const std::vector<const Expression *> &elements() const {
        return reinterpret_cast<const std::vector<const Expression *> &>(elements_);
    }

    /**
     * Adds the value of the next element.
     *
     * \param element Valid pointer to an expression.
     */
    void addElement(std::unique_ptr<Expression> element) {
        assert(element != nullptr);
        elements_.push_back(std::move(element));
    }

protected:
    void doCallOnChildren(const std::function<void(TreeNode *)> &fun) override {
        for (const auto &element : elements_) {
            fun(element.get());
        }
    }
};

} // namespace likec
} // namespace core
} // namespace nc

NC_SUBCLASS(nc::core::likec::Expression, nc::core::likec::InitializerList, nc::core::likec::Expression::INITIALIZER_LIST)
