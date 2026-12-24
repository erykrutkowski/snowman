/* The file is part of Snowman decompiler. */
/* See doc/licenses.asciidoc for the licensing information. */

#pragma once

#include <nc/config.h>

#include <nc/common/ByteOrder.h>

namespace nc {

namespace core {
namespace image {

class Image;

} // namespace image
} // namespace core

namespace input {
namespace elf {

/**
 * Reads the unwinding tables of an image, i.e. .eh_frame and the
 * language-specific data that it refers to. Adds the ranges of functions
 * and the exception handlers to the image. Ignores malformed tables.
 *
 * \param image         Valid pointer to an image with all of its sections.
 * \param byteOrder     Byte order of the tables.
 * \param pointerSize   Size of an absolute pointer in bytes.
 */
void readExceptionTables(core::image::Image *image, ByteOrder byteOrder, int pointerSize);

} // namespace elf
} // namespace input
} // namespace nc

/* vim:set et sts=4 sw=4: */
