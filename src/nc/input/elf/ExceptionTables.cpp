/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#include "ExceptionTables.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <boost/optional.hpp>

#include <nc/common/Foreach.h>

#include <nc/core/image/Image.h>
#include <nc/core/image/Reader.h>
#include <nc/core/image/Section.h>

namespace nc {
namespace input {
namespace elf {

namespace {

/** Encodings of pointers in the tables. */
enum {
    DW_EH_PE_absptr = 0x00,
    DW_EH_PE_uleb128 = 0x01,
    DW_EH_PE_udata2 = 0x02,
    DW_EH_PE_udata4 = 0x03,
    DW_EH_PE_udata8 = 0x04,
    DW_EH_PE_sleb128 = 0x09,
    DW_EH_PE_sdata2 = 0x0a,
    DW_EH_PE_sdata4 = 0x0b,
    DW_EH_PE_sdata8 = 0x0c,
    DW_EH_PE_format = 0x0f,
    DW_EH_PE_pcrel = 0x10,
    DW_EH_PE_application = 0x70,
    DW_EH_PE_indirect = 0x80,
    DW_EH_PE_omit = 0xff
};

/**
 * Sequential reader of a part of an image. After a failure, all further
 * values are zero.
 */
class Cursor {
    const core::image::Image *image_;
    ByteOrder byteOrder_;
    int pointerSize_;
    ByteAddr position_;
    ByteAddr end_;
    bool failed_;

public:
    Cursor(const core::image::Image *image, ByteOrder byteOrder, int pointerSize, ByteAddr position, ByteAddr end):
        image_(image), byteOrder_(byteOrder), pointerSize_(pointerSize), position_(position), end_(end),
        failed_(position > end)
    {}

    ByteAddr position() const { return position_; }
    ByteSize available() const { return failed_ ? 0 : end_ - position_; }
    bool failed() const { return failed_; }

    /** Moves the end closer. Fails if the part is not available. */
    void limit(std::uint64_t size) {
        if (failed_ || size > static_cast<std::uint64_t>(end_ - position_)) {
            failed_ = true;
        } else {
            end_ = position_ + static_cast<ByteSize>(size);
        }
    }

    void skip(std::uint64_t size) {
        if (failed_ || size > static_cast<std::uint64_t>(end_ - position_)) {
            failed_ = true;
        } else {
            position_ += static_cast<ByteSize>(size);
        }
    }

    std::uint64_t readInt(int size) {
        if (available() < size) {
            failed_ = true;
            return 0;
        }
        const auto result = core::image::Reader(image_).readInt<std::uint64_t>(position_, size, byteOrder_);
        if (!result) {
            failed_ = true;
            return 0;
        }
        position_ += size;
        return *result;
    }

    std::uint64_t readLeb128(bool isSigned) {
        std::uint64_t result = 0;
        for (int shift = 0; shift < 70; shift += 7) {
            const auto byte = readInt(1);
            if (failed_) return 0;
            if (shift < 64) result |= (byte & 0x7f) << shift;
            if (!(byte & 0x80)) {
                if (isSigned && (byte & 0x40) && shift + 7 < 64) result |= ~std::uint64_t(0) << (shift + 7);
                return result;
            }
        }
        failed_ = true;
        return 0;
    }

    /** \return Value of an encoded pointer. Zero means that there is no pointer. */
    std::uint64_t readPointer(std::uint64_t encoding) {
        if (encoding == DW_EH_PE_omit) return 0;

        const auto base = position_;
        std::uint64_t result = 0;
        switch (encoding & DW_EH_PE_format) {
            case DW_EH_PE_absptr: result = readInt(pointerSize_); break;
            case DW_EH_PE_uleb128: result = readLeb128(false); break;
            case DW_EH_PE_udata2: result = readInt(2); break;
            case DW_EH_PE_udata4: result = readInt(4); break;
            case DW_EH_PE_udata8: result = readInt(8); break;
            case DW_EH_PE_sleb128: result = readLeb128(true); break;
            case DW_EH_PE_sdata2: result = static_cast<std::uint64_t>(static_cast<std::int16_t>(readInt(2))); break;
            case DW_EH_PE_sdata4: result = static_cast<std::uint64_t>(static_cast<std::int32_t>(readInt(4))); break;
            case DW_EH_PE_sdata8: result = readInt(8); break;
            default: failed_ = true;
        }
        if (failed_ || !result) return 0;

        switch (encoding & DW_EH_PE_application) {
            case 0: break;
            case DW_EH_PE_pcrel: result += static_cast<std::uint64_t>(base); break;
            default: failed_ = true; return 0; // Relative to a section that the tables do not name.
        }
        // The callers do not need the target of an indirect pointer.
        return result;
    }
};

class ExceptionTablesReader {
    core::image::Image *image_;
    ByteOrder byteOrder_;
    int pointerSize_;
    std::size_t nCallSites_; ///< Number of processed entries, for all functions together.

    /** Common information entry of several functions. */
    struct Cie {
        bool valid;
        bool hasAugmentationData;
        std::uint64_t pointerEncoding;
        std::uint64_t dataEncoding;

        Cie(): valid(false), hasAugmentationData(false), pointerEncoding(DW_EH_PE_absptr), dataEncoding(DW_EH_PE_omit) {}
    };
    std::map<ByteAddr, Cie> cies_;

public:
    ExceptionTablesReader(core::image::Image *image, ByteOrder byteOrder, int pointerSize):
        image_(image), byteOrder_(byteOrder), pointerSize_(pointerSize), nCallSites_(0)
    {}

    void read(const core::image::Section *section) {
        Cursor cursor(image_, byteOrder_, pointerSize_, section->addr(), section->endAddr());

        while (cursor.available() >= 4) {
            const auto begin = cursor.position();
            auto length = cursor.readInt(4);
            const bool is64Bit = length == 0xffffffff;
            if (is64Bit) length = cursor.readInt(8);
            if (!length) continue; // Terminates the table of one object file.

            auto entry = cursor;
            entry.limit(length);
            cursor.skip(length);
            if (entry.failed() || cursor.failed()) return;

            const auto idPosition = entry.position();
            const auto id = entry.readInt(is64Bit ? 8 : 4);
            if (entry.failed()) return;
            if (!id) {
                cies_[begin] = readCie(entry);
            } else {
                auto cie = cies_.find(idPosition - static_cast<ByteSize>(id));
                if (cie != cies_.end() && cie->second.valid) readFde(entry, cie->second);
            }
        }
    }

private:
    Cie readCie(Cursor cursor) const {
        Cie result;

        const auto version = cursor.readInt(1);
        if (version != 1 && version != 3) return result;

        std::string augmentation;
        while (auto c = cursor.readInt(1)) {
            augmentation += static_cast<char>(c);
            if (augmentation.size() > 16) return result;
        }
        cursor.readLeb128(false); // Alignment of code.
        cursor.readLeb128(true);  // Alignment of data.
        if (version == 1) cursor.readInt(1); else cursor.readLeb128(false); // Register with the return address.

        if (!augmentation.empty()) {
            if (augmentation[0] != 'z') return result;
            result.hasAugmentationData = true;
            cursor.limit(cursor.readLeb128(false));

            for (std::size_t i = 1; i < augmentation.size(); ++i) {
                switch (augmentation[i]) {
                    case 'L': result.dataEncoding = cursor.readInt(1); break;
                    case 'R': result.pointerEncoding = cursor.readInt(1); break;
                    case 'P': cursor.readPointer(cursor.readInt(1)); break;
                    case 'S': case 'B': case 'G': break; // Signal frame, signed or tagged addresses.
                    default: return result;
                }
            }
        }
        result.valid = !cursor.failed();
        return result;
    }

    void readFde(Cursor cursor, const Cie &cie) {
        const auto begin = static_cast<ByteAddr>(cursor.readPointer(cie.pointerEncoding));
        const auto size = cursor.readPointer(cie.pointerEncoding & DW_EH_PE_format);
        if (cursor.failed() || !begin || !size) return;

        const auto *section = image_->getSectionContainingAddress(begin);
        if (!section || !section->isCode() || size > static_cast<std::uint64_t>(section->endAddr() - begin)) return;
        const auto end = begin + static_cast<ByteSize>(size);

        auto instructions = cursor;
        if (cie.hasAugmentationData) instructions.skip(instructions.readLeb128(false));
        image_->addFunctionRange(begin, end, startsWithFrame(instructions));

        if (cie.hasAugmentationData && cie.dataEncoding != DW_EH_PE_omit) {
            cursor.limit(cursor.readLeb128(false));
            const auto data = static_cast<ByteAddr>(cursor.readPointer(cie.dataEncoding));
            if (!cursor.failed() && data) readHandlers(data, begin, end);
        }
    }

    /**
     * \param cursor Position of the call frame instructions of a function.
     *
     * \return True if there is a stack frame before the first instruction of
     *         the function. Then it is a part of another function that a
     *         compiler moved away because it seldom runs.
     */
    static bool startsWithFrame(Cursor cursor) {
        // LLVM can place the note about a signed return address before PACIASP.
        enum {
            DW_CFA_nop = 0, DW_CFA_set_loc = 1, DW_CFA_advance_loc4 = 4, DW_CFA_AARCH64_negate_ra_state_with_pc = 0x2c,
            DW_CFA_AARCH64_negate_ra_state = 0x2d, DW_CFA_GNU_args_size = 0x2e, DW_CFA_advance_loc = 0x40
        };
        while (cursor.available()) {
            const auto opcode = cursor.readInt(1);
            if (opcode == DW_CFA_GNU_args_size) {
                cursor.readLeb128(false);
            } else if (opcode != DW_CFA_nop && opcode != DW_CFA_AARCH64_negate_ra_state &&
                       opcode != DW_CFA_AARCH64_negate_ra_state_with_pc) {
                return !((opcode >= DW_CFA_set_loc && opcode <= DW_CFA_advance_loc4) || (opcode & 0xc0) == DW_CFA_advance_loc);
            }
        }
        return false;
    }

    void readHandlers(ByteAddr data, ByteAddr functionBegin, ByteAddr functionEnd) {
        const auto *section = image_->getSectionContainingAddress(data);
        if (!section) return;

        Cursor cursor(image_, byteOrder_, pointerSize_, data, section->endAddr());
        const auto baseEncoding = cursor.readInt(1);
        auto base = functionBegin;
        if (baseEncoding != DW_EH_PE_omit) base = static_cast<ByteAddr>(cursor.readPointer(baseEncoding));

        if (cursor.readInt(1) != DW_EH_PE_omit) cursor.readLeb128(false); // Types of exceptions.

        const auto encoding = cursor.readInt(1);
        if (encoding & ~DW_EH_PE_format) return;
        const auto size = cursor.readLeb128(false);

        auto actions = cursor;
        actions.skip(size);
        cursor.limit(size);
        if (cursor.failed() || actions.failed()) return;

        while (cursor.available() > 0) {
            const auto offset = cursor.readPointer(encoding);
            const auto length = cursor.readPointer(encoding);
            const auto handlerOffset = cursor.readPointer(encoding);
            const auto action = cursor.readLeb128(false);
            // Malformed tables of several functions can overlap.
            if (cursor.failed() || ++nCallSites_ > maxCallSites) return;
            if (!handlerOffset || !length) continue;

            const auto functionSize = static_cast<std::uint64_t>(functionEnd - functionBegin);
            if (offset > functionSize || length > functionSize - offset) return;

            const auto handler = base + static_cast<ByteSize>(handlerOffset);
            const auto *handlerSection = image_->getSectionContainingAddress(handler);
            if (!handlerSection || !handlerSection->isCode()) return;

            const auto begin = functionBegin + static_cast<ByteSize>(offset);
            image_->addExceptionHandler(begin, begin + static_cast<ByteSize>(length), handler, isCatching(actions, action));
        }
    }

    /** \return True if one of the actions catches an exception or checks its type. */
    static bool isCatching(const Cursor &actions, std::uint64_t action) {
        if (!action) return false;

        auto position = action - 1;
        for (int i = 0; i < 100; ++i) {
            auto cursor = actions;
            cursor.skip(position);
            if (cursor.readLeb128(true)) return !cursor.failed();
            // Functions share records, so that the next one can come first.
            position = static_cast<std::uint64_t>(cursor.position() - actions.position());
            const auto offset = cursor.readLeb128(true);
            if (cursor.failed() || !offset) return false;
            position += offset;
        }
        return false;
    }

    static const std::size_t maxCallSites = 1 << 22;
};

const std::size_t ExceptionTablesReader::maxCallSites;

} // anonymous namespace

void readExceptionTables(core::image::Image *image, ByteOrder byteOrder, int pointerSize) {
    if (const auto *section = image->getSectionByName(QLatin1String(".eh_frame"))) {
        ExceptionTablesReader(image, byteOrder, pointerSize).read(section);
    }
}

} // namespace elf
} // namespace input
} // namespace nc

/* vim:set et sts=4 sw=4: */
