/*
 Copyright (C) 2010 Kristian Duske

 This file is part of TrenchBroom.

 TrenchBroom is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 TrenchBroom is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with TrenchBroom. If not, see <http://www.gnu.org/licenses/>.
 */

#include "gl/TextureBuffer.h"

#include "kd/contracts.h"

#include <FreeImage.h>
#include <algorithm>
#include <iostream>

namespace tb::gl
{

TextureBuffer::TextureBuffer() = default;

/**
 * Note, buffer is created defult-initialized (i.e., uninitialized) on purpose.
 */
TextureBuffer::TextureBuffer(const size_t size)
  : m_buffer{new unsigned char[size]}
  , m_size{size}
{
}

const unsigned char* TextureBuffer::data() const
{
  return m_buffer.get();
}

unsigned char* TextureBuffer::data()
{
  return m_buffer.get();
}

size_t TextureBuffer::size() const
{
  return m_size;
}

std::ostream& operator<<(std::ostream& lhs, const TextureBuffer& rhs)
{
  lhs << "TextureBuffer{" << rhs.size() << " bytes}";
  return lhs;
}

vm::vec2s sizeAtMipLevel(const size_t width, const size_t height, const size_t level)
{
  contract_pre(width > 0);
  contract_pre(height > 0);

  // from Issues 6 in:
  // https://www.khronos.org/registry/OpenGL/extensions/ARB/ARB_texture_non_power_of_two.txt
  return vm::vec2s{
    std::max(size_t(1), width >> level), std::max(size_t(1), height >> level)};
}

bool isCompressedFormat(const GLenum format)
{
  // An explicit list rather than a numeric range: BPTC (0x8E8C) is nowhere near the S3TC
  // block (0x83F1-0x83F3), and a range check silently excluded it -- which is why BC7 could
  // never reach compressedTexImage2D and had to be CPU-decoded to RGBA at 4x the memory.
  switch (format)
  {
  case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
  case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
  case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
  case GL_COMPRESSED_RGBA_BPTC_UNORM_ARB:
    return true;
  }

  return false;
}

size_t blockSizeForFormat(const GLenum format)
{
  contract_pre(isCompressedFormat(format));

  switch (format)
  {
  case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
    return 8U;
  case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
  case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
  case GL_COMPRESSED_RGBA_BPTC_UNORM_ARB:
    return 16U;
  }

  // cannot happen
  return 0U;
}

size_t mipDataSize(
  const GLenum format, const size_t width, const size_t height, const size_t level)
{
  const auto mipSize = sizeAtMipLevel(width, height, level);
  if (!isCompressedFormat(format))
  {
    return bytesPerPixelForFormat(format) * mipSize.x() * mipSize.y();
  }

  // Block counts must round UP: a 6-texel-wide level occupies two 4x4 block columns, not one.
  // This used to divide by 4 and floor, which under-allocates for any non-power-of-two
  // compressed level. Every power-of-two size happens to be safe (4/4=1, 2/4->1, 1/4->1), so
  // the bug was latent -- but it would corrupt the heap on the first NPOT compressed texture.
  const auto blocksX = (mipSize.x() + 3) / 4;
  const auto blocksY = (mipSize.y() + 3) / 4;
  return blockSizeForFormat(format) * blocksX * blocksY;
}

size_t bytesPerPixelForFormat(const GLenum format)
{
  switch (format)
  {
  case GL_RGB:
  case GL_BGR:
    return 3U;
  case GL_RGBA:
  case GL_BGRA:
    return 4U;
  }

  contract_assert(false);
  return 0U;
}

void setMipBufferSize(
  TextureBufferList& buffers,
  const size_t mipLevels,
  const size_t width,
  const size_t height,
  const GLenum format)
{
  buffers.resize(mipLevels);
  for (size_t level = 0u; level < buffers.size(); ++level)
  {
    buffers[level] = TextureBuffer{mipDataSize(format, width, height, level)};
  }
}

void resizeMips(
  TextureBufferList& buffers, const vm::vec2s& oldSize, const vm::vec2s& newSize)
{
  if (oldSize != newSize)
  {
    for (size_t i = 0; i < buffers.size(); ++i)
    {
      const auto div = size_t(1) << i;
      const auto oldWidth = int(oldSize.x() / div);
      const auto oldHeight = int(oldSize.y() / div);
      const auto oldPitch = oldWidth * 3;
      auto* oldPtr = buffers[i].data();

      auto* oldBitmap = FreeImage_ConvertFromRawBits(
        oldPtr, oldWidth, oldHeight, oldPitch, 24, 0xFF0000, 0x00FF00, 0x0000FF, true);
      contract_assert(oldBitmap != nullptr);

      const auto newWidth = int(newSize.x() / div);
      const auto newHeight = int(newSize.y() / div);
      const auto newPitch = newWidth * 3;

      auto* newBitmap = FreeImage_Rescale(oldBitmap, newWidth, newHeight, FILTER_BICUBIC);
      contract_assert(newBitmap != nullptr);

      buffers[i] = TextureBuffer{3 * newSize.x() * newSize.y()};
      auto* newPtr = buffers[i].data();

      FreeImage_ConvertToRawBits(
        newPtr, newBitmap, newPitch, 24, 0xFF0000, 0x00FF00, 0x0000FF, true);
      FreeImage_Unload(oldBitmap);
      FreeImage_Unload(newBitmap);
    }
  }
}

} // namespace tb::gl
