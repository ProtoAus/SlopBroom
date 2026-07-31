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

#include "gl/MiniGl.h"
#include "gl/TextureBuffer.h"

#include "vm/vec.h"

#include <catch2/catch_test_macros.hpp>

namespace tb::gl
{

TEST_CASE("TextureBuffer")
{
  SECTION("sizeAtMipLevel")
  {
    CHECK(sizeAtMipLevel(128, 128, 0) == vm::vec2s{128, 128});
    CHECK(sizeAtMipLevel(128, 128, 3) == vm::vec2s{16, 16});
    CHECK(sizeAtMipLevel(128, 32, 3) == vm::vec2s{16, 4});
    // never collapses to zero, however deep the level
    CHECK(sizeAtMipLevel(128, 128, 7) == vm::vec2s{1, 1});
    CHECK(sizeAtMipLevel(128, 128, 20) == vm::vec2s{1, 1});
  }

  SECTION("isCompressedFormat")
  {
    CHECK(isCompressedFormat(GL_COMPRESSED_RGBA_S3TC_DXT1_EXT));
    CHECK(isCompressedFormat(GL_COMPRESSED_RGBA_S3TC_DXT3_EXT));
    CHECK(isCompressedFormat(GL_COMPRESSED_RGBA_S3TC_DXT5_EXT));
    // BPTC sits far outside the S3TC enum range; a range check used to exclude it, which is
    // what forced BC7 down the CPU-decode path at 4x the memory.
    CHECK(isCompressedFormat(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB));

    CHECK_FALSE(isCompressedFormat(GL_RGB));
    CHECK_FALSE(isCompressedFormat(GL_BGR));
    CHECK_FALSE(isCompressedFormat(GL_RGBA));
    CHECK_FALSE(isCompressedFormat(GL_BGRA));
    // we never ask the GPU to linearise on sample, so the sRGB variant is not a format we
    // upload -- see the colour-space note in LoadDdsTexture
    CHECK_FALSE(isCompressedFormat(GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM_ARB));
  }

  SECTION("blockSizeForFormat")
  {
    CHECK(blockSizeForFormat(GL_COMPRESSED_RGBA_S3TC_DXT1_EXT) == 8U);
    CHECK(blockSizeForFormat(GL_COMPRESSED_RGBA_S3TC_DXT3_EXT) == 16U);
    CHECK(blockSizeForFormat(GL_COMPRESSED_RGBA_S3TC_DXT5_EXT) == 16U);
    CHECK(blockSizeForFormat(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB) == 16U);
  }

  SECTION("bytesPerPixelForFormat")
  {
    CHECK(bytesPerPixelForFormat(GL_RGB) == 3U);
    CHECK(bytesPerPixelForFormat(GL_BGR) == 3U);
    CHECK(bytesPerPixelForFormat(GL_RGBA) == 4U);
    CHECK(bytesPerPixelForFormat(GL_BGRA) == 4U);
  }

  SECTION("mipDataSize")
  {
    SECTION("uncompressed")
    {
      CHECK(mipDataSize(GL_RGBA, 128, 128, 0) == 128 * 128 * 4);
      CHECK(mipDataSize(GL_RGBA, 128, 128, 1) == 64 * 64 * 4);
      CHECK(mipDataSize(GL_RGB, 64, 32, 2) == 16 * 8 * 3);
      CHECK(mipDataSize(GL_RGBA, 128, 128, 7) == 1 * 1 * 4);
    }

    SECTION("compressed, power of two")
    {
      // 128x128 DXT1 = 32x32 blocks x 8 bytes
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, 128, 128, 0) == 32 * 32 * 8);
      // BC7 is 16 bytes per block, so the same texture is exactly twice DXT1 -- and exactly
      // a quarter of the 128*128*4 it would cost decoded to RGBA
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB, 128, 128, 0) == 32 * 32 * 16);
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB, 128, 128, 0) < 128 * 128 * 4);
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB, 128, 128, 2) == 8 * 8 * 16);
    }

    SECTION("compressed, tail levels below one block")
    {
      // 2x2 and 1x1 levels still occupy one whole 4x4 block
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, 128, 128, 6) == 1 * 8);
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, 128, 128, 7) == 1 * 8);
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB, 128, 128, 7) == 1 * 16);
    }

    SECTION("compressed, non power of two rounds the block count UP")
    {
      // The regression this guards: block counts used to be computed as size/4, which floors.
      // A 6-texel edge needs TWO 4x4 block columns, not one -- flooring under-allocates the
      // buffer and the subsequent read overruns it.
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, 6, 6, 0) == 2 * 2 * 8);
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_S3TC_DXT5_EXT, 6, 6, 0) == 2 * 2 * 16);
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB, 6, 6, 0) == 2 * 2 * 16);
      // 12x5 -> 3 block columns, 2 block rows
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB, 12, 5, 0) == 3 * 2 * 16);
      // 130x130 -> 33x33 blocks, the classic "one texel over a power of two" case
      CHECK(mipDataSize(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB, 130, 130, 0) == 33 * 33 * 16);
    }
  }

  SECTION("setMipBufferSize")
  {
    SECTION("uncompressed allocates every level")
    {
      auto buffers = TextureBufferList{};
      setMipBufferSize(buffers, 4, 64, 64, GL_RGBA);

      REQUIRE(buffers.size() == 4u);
      CHECK(buffers[0].size() == 64 * 64 * 4);
      CHECK(buffers[1].size() == 32 * 32 * 4);
      CHECK(buffers[2].size() == 16 * 16 * 4);
      CHECK(buffers[3].size() == 8 * 8 * 4);
    }

    SECTION("compressed matches mipDataSize at every level")
    {
      auto buffers = TextureBufferList{};
      setMipBufferSize(buffers, 8, 128, 128, GL_COMPRESSED_RGBA_BPTC_UNORM_ARB);

      REQUIRE(buffers.size() == 8u);
      for (size_t level = 0; level < buffers.size(); ++level)
      {
        CHECK(
          buffers[level].size()
          == mipDataSize(GL_COMPRESSED_RGBA_BPTC_UNORM_ARB, 128, 128, level));
      }
      // a full BC7 chain is 4/3 of level 0, i.e. one byte per texel plus the tail
      CHECK(buffers[0].size() == 128 * 128);
    }

    SECTION("compressed non power of two allocates enough for whole blocks")
    {
      auto buffers = TextureBufferList{};
      setMipBufferSize(buffers, 2, 6, 6, GL_COMPRESSED_RGBA_S3TC_DXT1_EXT);

      REQUIRE(buffers.size() == 2u);
      CHECK(buffers[0].size() == 2 * 2 * 8);
      CHECK(buffers[1].size() == 1 * 1 * 8);
    }
  }
}

} // namespace tb::gl
