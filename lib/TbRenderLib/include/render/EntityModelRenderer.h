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

#pragma once

#include "Color.h"
#include "render/Renderable.h"

#include "vm/mat.h"

#include <unordered_map>
#include <unordered_set>

namespace tb
{
class Logger;

namespace gl
{
class ActiveShader;
class MaterialManager;
class MaterialRenderer;
class ModelMaterialRenderFunc;
}

namespace mdl
{
class EditorContext;
class EntityModelManager;
class EntityNode;
} // namespace mdl

namespace render
{
class RenderBatch;
struct ShaderConfig;

class EntityModelRenderer : public DirectRenderable
{
private:
  Logger& m_logger;

  mdl::EntityModelManager& m_entityModelManager;
  // world/wad materials, for resolving a bare miptex name from _external_mesh_texture
  // to the texture the qbsp bake will apply (misc_external_mesh live preview)
  gl::MaterialManager& m_materialManager;
  const mdl::EditorContext& m_editorContext;

  std::unordered_map<const mdl::EntityNode*, gl::MaterialRenderer*> m_entities;

  // prop_car wheel preview: per-car renderers for the `wheelmodel` (right side) and its
  // mirrored "_l" sibling (left side, rim facing outward), resolved at add/update time so
  // the model manager VBO-prepares them before the next render pass.
  struct WheelRenderers
  {
    gl::MaterialRenderer* right = nullptr;
    gl::MaterialRenderer* left = nullptr;
  };
  std::unordered_map<const mdl::EntityNode*, WheelRenderers> m_wheels;
  // cars whose wheel model data was still loading (async resource) when last resolved;
  // retried from retryPendingWheelRenderers whenever a resource batch is processed,
  // because the chassis-model match in EntityRenderer::invalidateEntityModels cannot
  // see the wheel model
  std::unordered_set<const mdl::EntityNode*> m_pendingWheels;

  bool m_applyTinting = false;
  Color m_tintColor;

  bool m_showHiddenEntities = false;

public:
  EntityModelRenderer(
    Logger& logger,
    mdl::EntityModelManager& entityModelManager,
    gl::MaterialManager& materialManager,
    const mdl::EditorContext& editorContext);
  ~EntityModelRenderer() override;

  template <typename I>
  void setEntities(I cur, I end)
  {
    clear();
    addEntities(cur, end);
  }

  template <typename I>
  void addEntities(I cur, I end)
  {
    while (cur != end)
    {
      addEntity(*cur);
      ++cur;
    }
  }

  template <typename I>
  void updateEntities(I cur, I end)
  {
    while (cur != end)
    {
      updateEntity(**cur);
      ++cur;
    }
  }

  void addEntity(const mdl::EntityNode& entityNode);
  void removeEntity(const mdl::EntityNode& entityNode);
  void updateEntity(const mdl::EntityNode& entityNode);
  void retryPendingWheelRenderers();
  void clear();

  bool applyTinting() const;
  void setApplyTinting(bool applyTinting);
  const Color& tintColor() const;
  void setTintColor(const Color& tintColor);

  bool showHiddenEntities() const;
  void setShowHiddenEntities(bool showHiddenEntities);

  void render(RenderBatch& renderBatch);

private:
  void updateWheelRenderers(const mdl::EntityNode& entityNode);
  void renderWheels(
    RenderContext& renderContext,
    gl::ActiveShader& shader,
    const mdl::EntityNode& entityNode,
    const vm::mat4x4f& chassisTransform,
    const WheelRenderers& wheels,
    gl::ModelMaterialRenderFunc& renderFunc);

  void prepare(gl::Gl& gl, gl::VboManager& vboManager) override;
  void render(RenderContext& renderContext) override;
};

} // namespace render
} // namespace tb
