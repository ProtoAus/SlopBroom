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

#include "render/EntityModelRenderer.h"

#include "Logger.h"
#include "PreferenceManager.h"
#include "Preferences.h"
#include "gl/ActiveShader.h"
#include "gl/Camera.h"
#include "gl/GlInterface.h"
#include "gl/MaterialIndexRangeRenderer.h"
#include "gl/MaterialManager.h"
#include "gl/MaterialRenderFunc.h"
#include "gl/Shaders.h"
#include "mdl/AssetUtils.h"
#include "mdl/EditorContext.h"
#include "mdl/Entity.h"
#include "mdl/EntityModel.h"
#include "mdl/EntityModelManager.h"
#include "mdl/EntityNode.h"
#include "mdl/ModelSpecification.h"
#include "render/RenderBatch.h"
#include "render/RenderContext.h"
#include "render/Transformation.h"

#include "kd/path_utils.h"
#include "kd/result.h"

#include "vm/mat.h"
#include "vm/mat_ext.h"
#include "vm/scalar.h"
#include "vm/vec_io.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

namespace tb::render
{
namespace
{

int intProperty(const mdl::Entity& entity, const std::string& key, const int defaultValue)
{
  if (const auto* value = entity.property(key); value && !value->empty())
  {
    try
    {
      return std::stoi(*value);
    }
    catch (const std::exception&)
    {
      return defaultValue;
    }
  }
  return defaultValue;
}

float floatProperty(
  const mdl::Entity& entity, const std::string& key, const float defaultValue)
{
  if (const auto* value = entity.property(key); value && !value->empty())
  {
    try
    {
      return std::stof(*value);
    }
    catch (const std::exception&)
    {
      return defaultValue;
    }
  }
  return defaultValue;
}

} // namespace

EntityModelRenderer::EntityModelRenderer(
  Logger& logger,
  mdl::EntityModelManager& entityModelManager,
  gl::MaterialManager& materialManager,
  const mdl::EditorContext& editorContext)
  : m_logger{logger}
  , m_entityModelManager{entityModelManager}
  , m_materialManager{materialManager}
  , m_editorContext{editorContext}
{
}

EntityModelRenderer::~EntityModelRenderer()
{
  clear();
}

void EntityModelRenderer::addEntity(const mdl::EntityNode& entityNode)
{
  const auto modelSpec =
    mdl::safeGetModelSpecification(m_logger, entityNode.entity().classname(), [&]() {
      return entityNode.entity().modelSpecification();
    });

  auto* renderer = m_entityModelManager.renderer(modelSpec);
  if (renderer != nullptr)
  {
    m_entities.emplace(&entityNode, renderer);
  }

  updateWheelRenderers(entityNode);
}

void EntityModelRenderer::removeEntity(const mdl::EntityNode& entityNode)
{
  m_entities.erase(&entityNode);
  m_wheels.erase(&entityNode);
  m_pendingWheels.erase(&entityNode);
}

void EntityModelRenderer::retryPendingWheelRenderers()
{
  // called after a resource batch is processed: wheel model data that was still
  // loading may be ready now
  if (m_pendingWheels.empty())
  {
    return;
  }
  const auto pending =
    std::vector<const mdl::EntityNode*>{m_pendingWheels.begin(), m_pendingWheels.end()};
  for (const auto* entityNode : pending)
  {
    updateWheelRenderers(*entityNode);
  }
}

void EntityModelRenderer::updateEntity(const mdl::EntityNode& entityNode)
{
  const auto modelSpec =
    mdl::safeGetModelSpecification(m_logger, entityNode.entity().classname(), [&]() {
      return entityNode.entity().modelSpecification();
    });

  auto* renderer = m_entityModelManager.renderer(modelSpec);
  auto it = m_entities.find(&entityNode);

  // BEFORE the early return: a prop_car whose chassis renderer is null (not in
  // m_entities) can still hold an m_wheels entry, and skipping the refresh here would
  // leave it dangling across a model-manager reload
  updateWheelRenderers(entityNode);

  if (renderer == nullptr && it == std::end(m_entities))
  {
    return;
  }

  if (it == std::end(m_entities))
  {
    m_entities.emplace(&entityNode, renderer);
  }
  else
  {
    if (renderer == nullptr)
    {
      m_entities.erase(it);
    }
    else if (it->second != renderer)
    {
      it->second = renderer;
    }
  }
}

void EntityModelRenderer::clear()
{
  m_entities.clear();
  m_wheels.clear();
  m_pendingWheels.clear();
}

void EntityModelRenderer::updateWheelRenderers(const mdl::EntityNode& entityNode)
{
  // prop_car wheel preview: the game (Car_DrawWheels, cl_physprop.qc) draws the
  // `wheelmodel` at four deterministic mounts, using a mirrored "_l" sibling model on
  // the left side so the rim faces outward.  Resolve both renderers here (not during
  // render) so the model manager VBO-prepares them before they are first drawn.
  m_wheels.erase(&entityNode);
  m_pendingWheels.erase(&entityNode);

  const auto& entity = entityNode.entity();
  if (entity.classname() != "prop_car")
  {
    return;
  }

  const auto* wheelProp = entity.property("wheelmodel");
  if (!wheelProp || wheelProp->empty())
  {
    return;
  }

  auto rightPath = std::filesystem::path{};
  try
  {
    rightPath = kdl::parse_utf8_path(*wheelProp);
  }
  catch (const std::system_error&)
  {
    return;
  }

  // livery skin carries over to the wheels (wheel_<N>.skin / wheel_l_<N>.skin)
  const auto skin = size_t(std::max(0, intProperty(entity, "skin", 0)));
  const auto leftPath =
    rightPath.parent_path()
    / (rightPath.stem().string() + "_l" + rightPath.extension().string());

  auto wheels = WheelRenderers{};
  wheels.right = m_entityModelManager.renderer(mdl::ModelSpecification{rightPath, skin, 0});
  auto* left = m_entityModelManager.renderer(mdl::ModelSpecification{leftPath, skin, 0});
  wheels.left = left ? left : /* no mirrored sibling (yet) -- reuse the right side */
                  wheels.right;
  if (wheels.right || wheels.left)
  {
    m_wheels.emplace(&entityNode, wheels);
  }
  if (!wheels.right || !left)
  {
    // model data may simply still be LOADING (async resource): renderer() returns null
    // until it's ready, and the chassis-model match in the resource-processed path
    // cannot see the wheel model -- remember the car and retry per resource batch
    m_pendingWheels.insert(&entityNode);
  }
}

bool EntityModelRenderer::applyTinting() const
{
  return m_applyTinting;
}

void EntityModelRenderer::setApplyTinting(const bool applyTinting)
{
  m_applyTinting = applyTinting;
}

const Color& EntityModelRenderer::tintColor() const
{
  return m_tintColor;
}

void EntityModelRenderer::setTintColor(const Color& tintColor)
{
  m_tintColor = tintColor;
}

bool EntityModelRenderer::showHiddenEntities() const
{
  return m_showHiddenEntities;
}

void EntityModelRenderer::setShowHiddenEntities(const bool showHiddenEntities)
{
  m_showHiddenEntities = showHiddenEntities;
}

void EntityModelRenderer::render(RenderBatch& renderBatch)
{
  renderBatch.add(this);
}

void EntityModelRenderer::prepare(gl::Gl& gl, gl::VboManager& vboManager)
{
  m_entityModelManager.prepare(gl, vboManager);
}

void EntityModelRenderer::render(RenderContext& renderContext)
{
  if (!m_entities.empty())
  {
    auto& gl = renderContext.gl();

    gl.enable(GL_TEXTURE_2D);
    gl.activeTexture(GL_TEXTURE0);

    auto& prefs = PreferenceManager::instance();
    auto shader =
      gl::ActiveShader{gl, renderContext.shaderManager(), gl::Shaders::EntityModelShader};
    shader.set("Brightness", prefs.get(Preferences::Brightness));
    shader.set("ApplyTinting", m_applyTinting);
    shader.set("TintColor", m_tintColor);
    shader.set("GrayScale", false);
    shader.set("Material", 0);
    // Safe defaults; overridden per material/entity below. Important: RenderAmt must never be
    // left at the GLSL default (0.0) or a blended material would vanish.
    shader.set("EnableMasked", true);
    shader.set("RenderAmt", 1.0f);
    // The browsers light their thumbnails; the 3D views show models at map brightness. Set it
    // explicitly rather than relying on the default -- uniforms persist per program, so
    // whichever view drew last would otherwise decide.
    shader.set("ShadeModel", false);
    shader.set("ShowSoftMapBounds", !renderContext.softMapBounds().is_empty());
    shader.set("SoftMapBoundsMin", renderContext.softMapBounds().min);
    shader.set("SoftMapBoundsMax", renderContext.softMapBounds().max);
    shader.set(
      "SoftMapBoundsColor",
      RgbaF{prefs.get(Preferences::SoftMapBoundsColor).to<RgbF>(), 0.1f});

    shader.set("CameraPosition", renderContext.camera().position());
    shader.set("CameraDirection", renderContext.camera().direction());
    shader.set("CameraRight", renderContext.camera().right());
    shader.set("CameraUp", renderContext.camera().up());
    shader.set("ViewMatrix", renderContext.camera().viewMatrix());

    const auto& propertyConfig = m_entities.begin()->first->entityPropertyConfig();
    const auto& defaultModelScaleExpression = propertyConfig.defaultModelScaleExpression;

    for (const auto& [entityNode, renderer] : m_entities)
    {
      if (!m_showHiddenEntities && !m_editorContext.visible(*entityNode))
      {
        continue;
      }

      const auto* model = entityNode->entity().model();
      const auto* modelData = model ? model->data() : nullptr;
      if (!modelData)
      {
        continue;
      }

      // misc_external_mesh: qbsp bakes the .obj into the world at compile time, so while
      // the lit preview shows the compiled .bsp the baked faces are ALREADY on screen --
      // drawing the obj preview too would only z-fight them.
      const auto isExternalMesh =
        entityNode->entity().classname() == "misc_external_mesh";
      if (isExternalMesh && renderContext.showCompiledLighting())
      {
        continue;
      }

      // misc_external_mesh live texture preview: _external_mesh_texture is the bare
      // miptex name qbsp will stamp on every baked face; resolve it against the map's
      // materials (wads + loose textures, same lookup the lit preview uses) and
      // substitute it for whatever the .obj/.mtl referenced.
      const auto* overrideMaterial = static_cast<const gl::Material*>(nullptr);
      if (isExternalMesh)
      {
        if (const auto* texName =
              entityNode->entity().property("_external_mesh_texture");
            texName && !texName->empty())
        {
          overrideMaterial = m_materialManager.material(*texName);
        }
      }

      shader.set("Orientation", static_cast<int>(modelData->orientation()));

      const auto transformation = vm::mat4x4f{
        entityNode->entity().modelTransformation(defaultModelScaleExpression)};
      const auto multMatrix =
        MultiplyModelMatrix{renderContext.transformation(), transformation};

      shader.set("ModelMatrix", transformation);

      // HL/Source render FX: `rendermode` picks the blend, `renderamt` scales alpha,
      // `rendercolor` tints (mode 1 Color). No properties => Normal => the material's own
      // blend (the Phase-1 default: opaque models mask, image sprites blend).
      const auto& entity = entityNode->entity();
      const auto renderMode = intProperty(entity, "rendermode", 0);
      auto blend = gl::ModelMaterialRenderFunc::Blend::FromMaterial;
      auto renderAmt = 1.0f;
      auto applyTinting = m_applyTinting;
      auto tintColor = m_tintColor;
      if (renderMode != 0)
      {
        const auto amt =
          float(std::clamp(intProperty(entity, "renderamt", 255), 0, 255)) / 255.0f;
        switch (renderMode)
        {
        case 1: // Color: render flat-tinted by rendercolor
          blend = gl::ModelMaterialRenderFunc::Blend::Alpha;
          renderAmt = amt;
          // Don't fight a selection/lock tint; skip the FGD-default black ("0 0 0").
          if (!m_applyTinting)
          {
            if (const auto* rc = entity.property("rendercolor");
                rc != nullptr && !rc->empty() && *rc != "0 0 0")
            {
              // Tint by the render color on success; leave it untinted (and alpha-blended) if
              // the value is malformed.
              static_cast<void>(Color::parse(*rc) | kdl::transform([&](const auto& c) {
                applyTinting = true;
                tintColor = c;
              }));
            }
          }
          break;
        case 2: // Texture: alpha blend
          blend = gl::ModelMaterialRenderFunc::Blend::Alpha;
          renderAmt = amt;
          break;
        case 3: // Glow
        case 5: // Additive
          blend = gl::ModelMaterialRenderFunc::Blend::Additive;
          renderAmt = amt;
          break;
        case 4: // Solid (alphatest)
          blend = gl::ModelMaterialRenderFunc::Blend::Masked;
          break;
        default:
          break;
        }
      }

      shader.set("ApplyTinting", applyTinting);
      shader.set("TintColor", tintColor);
      shader.set("RenderAmt", renderAmt);

      auto renderFunc = gl::ModelMaterialRenderFunc{
        renderContext.minFilterMode(),
        renderContext.magFilterMode(),
        shader.program(),
        blend,
        overrideMaterial};
      renderer->render(gl, shader.program(), renderFunc);

      // prop_car: draw the four wheels at their game mounts
      if (const auto wheelIt = m_wheels.find(entityNode); wheelIt != std::end(m_wheels))
      {
        renderWheels(
          renderContext, shader, *entityNode, transformation, wheelIt->second, renderFunc);
      }
    }
  }
}

void EntityModelRenderer::renderWheels(
  RenderContext& renderContext,
  gl::ActiveShader& shader,
  const mdl::EntityNode& entityNode,
  const vm::mat4x4f& chassisTransform,
  const WheelRenderers& wheels,
  gl::ModelMaterialRenderFunc& renderFunc)
{
  // Mirror of the game's Car_WheelLocal (sh_vehicle_phys.qc): four wheel mounts computed
  // from the wheel_* keys and the chassis MODEL's bounding box.  This previews the static
  // neutral pose -- suspension droop, steering and spin are runtime state the editor
  // cannot know.  Explicit wheel_fl/fr/rl/rr offsets override the computed corners.
  const auto& entity = entityNode.entity();
  const auto* chassisFrame = entity.modelFrame();
  if (!chassisFrame)
  {
    return;
  }

  const auto b = chassisFrame->bounds();
  const auto yaw = vm::to_radians(floatProperty(entity, "model_yaw", 0.0f));
  const auto cy = std::abs(std::cos(yaw));
  const auto sy = std::abs(std::sin(yaw));
  const auto bx = b.max.x() - b.min.x();
  const auto by = b.max.y() - b.min.y();

  // 0 = auto-size from the bbox extent along driving-forward/right (the |cos|/|sin|
  // mix swaps the axes when model_yaw turns the model sideways), exactly like the QC
  auto base = floatProperty(entity, "wheel_base", 0.0f);
  auto track = floatProperty(entity, "wheel_track", 0.0f);
  if (base <= 0.0f)
  {
    base = (bx * cy + by * sy) * 0.9f;
  }
  if (track <= 0.0f)
  {
    track = (bx * sy + by * cy) * 0.9f;
  }
  const auto drop = floatProperty(entity, "wheel_drop", 0.0f);
  const auto fwdShift = floatProperty(entity, "wheel_fwd", 0.0f);
  const auto mountZ = b.min.z() - drop;

  const auto hx = base * 0.5f;
  const auto hy = track * 0.5f;

  // QC order 0=FL 1=FR 2=RL 3=RR; a local offset is [fwd, rgt, up] and Quake model
  // space has +y = LEFT, so y = -rgt
  static constexpr auto overrideKeys =
    std::array<const char*, 4>{"wheel_fl", "wheel_fr", "wheel_rl", "wheel_rr"};
  const auto mounts = std::array<vm::vec3f, 4>{
    vm::vec3f{hx, -hy, mountZ},  // front-left
    vm::vec3f{hx, hy, mountZ},   // front-right
    vm::vec3f{-hx, -hy, mountZ}, // rear-left
    vm::vec3f{-hx, hy, mountZ},  // rear-right
  };

  // SIGNED rotation places the mounts in MODEL space when the model's nose isn't +x
  // (the game instead yaws the model; a sign flip here would merely swap which side
  // gets the mirrored left-wheel model)
  const auto scy = std::cos(yaw);
  const auto ssy = std::sin(yaw);

  auto& gl = renderContext.gl();
  for (size_t i = 0; i < 4; ++i)
  {
    auto local = mounts[i];
    if (const auto* ov = entity.property(overrideKeys[i]); ov && !ov->empty())
    {
      if (const auto parsed = vm::parse<float, 3>(*ov))
      {
        local = *parsed;
      }
    }

    const auto fwd = local.x() + fwdShift;
    const auto left = -local.y();
    const auto modelPos =
      vm::vec3f{fwd * scy - left * ssy, fwd * ssy + left * scy, local.z()};

    auto* wheelRenderer = (i == 0 || i == 2) ? wheels.left : wheels.right;
    if (!wheelRenderer)
    {
      continue;
    }

    const auto wheelTransform = chassisTransform * vm::translation_matrix(modelPos);
    const auto multMatrix =
      MultiplyModelMatrix{renderContext.transformation(), vm::translation_matrix(modelPos)};
    shader.set("ModelMatrix", wheelTransform);
    wheelRenderer->render(gl, shader.program(), renderFunc);
  }
}

} // namespace tb::render
