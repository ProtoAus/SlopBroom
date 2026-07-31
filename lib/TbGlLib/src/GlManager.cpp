/*
 Copyright (C) 2026 Kristian Duske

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

#include "gl/GlManager.h"

#include "gl/FontManager.h"
#include "gl/GlInterface.h"
#include "gl/ResourceManager.h"
#include "gl/ShaderManager.h"
#include "gl/ShaderProgram.h"
#include "gl/Shaders.h"
#include "gl/VboManager.h"

#include "kd/result_fold.h"

#include <atomic>
#include <cstdlib>
#include <string>

namespace tb::gl
{
namespace
{

// Read by texture loaders on worker threads, written once from GL initialisation on the main
// thread, hence the atomic. Defaults to false so that if a load ever raced ahead of GL
// initialisation the result is the old, correct-but-larger CPU decode rather than a bad upload.
std::atomic<bool> g_supportsBptc{false};

std::string glStringOrEmpty(Gl& gl, const GLenum name)
{
  // TestGl::getString returns nullptr; constructing a std::string from that is UB.
  const auto* str = reinterpret_cast<const char*>(gl.getString(name));
  return str ? std::string{str} : std::string{};
}

GlInfo initializeGlInfo(Gl& gl)
{
  // Qt asks for a 2.1 compatibility context, but drivers hand back their highest compatible
  // version (4.6 on this hardware) with the full extension set, so BPTC is generally there
  // despite the requested version. Detect it rather than assuming either way.
  //
  // Setting TB_DISABLE_BPTC forces the CPU-decode fallback, for comparing memory use or for
  // working around a driver whose BPTC support is advertised but broken.
  const auto extensions = glStringOrEmpty(gl, GL_EXTENSIONS);
  const auto disabled = std::getenv("TB_DISABLE_BPTC") != nullptr;
  g_supportsBptc.store(
    !disabled && extensions.find("GL_ARB_texture_compression_bptc") != std::string::npos,
    std::memory_order_relaxed);

  return {
    glStringOrEmpty(gl, GL_VENDOR),
    glStringOrEmpty(gl, GL_RENDERER),
    glStringOrEmpty(gl, GL_VERSION),
  };
}

void initializeShaders(Gl& gl, ShaderManager& shaderManager)
{
  using namespace Shaders;

  const auto shaders = std::vector<ShaderConfig>{
    Grid2DShader,
    VaryingPCShader,
    VaryingPUniformCShader,
    MiniMapEdgeShader,
    EntityModelShader,
    FaceShader,
    PatchShader,
    EdgeShader,
    ColoredTextShader,
    TextBackgroundShader,
    MaterialBrowserShader,
    MaterialBrowserBorderShader,
    HandleShader,
    ColoredHandleShader,
    CompassShader,
    CompassOutlineShader,
    CompassBackgroundShader,
    LinkLineShader,
    LinkArrowShader,
    TriangleShader,
    UVViewShader,
    LitBspShader,
  };

  shaders | std::views::transform([&](const auto& shaderConfig) {
    return shaderManager.loadProgram(gl, shaderConfig);
  }) | kdl::fold
    | kdl::transform_error([&](const auto& e) { throw std::runtime_error{e.msg}; });
}

} // namespace

bool supportsBptc()
{
  return g_supportsBptc.load(std::memory_order_relaxed);
}

GlInfo GlManager::m_glInfo = GlInfo{
  .vendor = "unknown",
  .renderer = "unknown",
  .version = "unknown",
};

GlManager::GlManager(FindResourceFunc findResourceFunc)
  : m_resourceManager{std::make_unique<ResourceManager>()}
  , m_shaderManager{std::make_unique<ShaderManager>(findResourceFunc)}
  , m_vboManager{std::make_unique<VboManager>()}
  , m_fontManager{std::make_unique<FontManager>(findResourceFunc)}
{
}

GlManager::~GlManager() = default;

bool GlManager::initialize(Gl& gl)
{
  if (m_initialized)
  {
    return false;
  }

  m_glInfo = initializeGlInfo(gl);
  initializeShaders(gl, *m_shaderManager);

  m_initialized = true;
  return true;
}

bool GlManager::initialized() const
{
  return m_initialized;
}

ResourceManager& GlManager::resourceManager()
{
  return *m_resourceManager;
}

VboManager& GlManager::vboManager()
{
  return *m_vboManager;
}

FontManager& GlManager::fontManager()
{
  return *m_fontManager;
}

ShaderManager& GlManager::shaderManager()
{
  return *m_shaderManager;
}

const GlInfo& GlManager::glInfo()
{
  return m_glInfo;
}

} // namespace tb::gl