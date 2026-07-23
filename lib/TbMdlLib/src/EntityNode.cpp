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

#include "mdl/EntityNode.h"

#include "mdl/BrushNode.h"
#include "mdl/EditorContext.h"
#include "mdl/EntityDefinition.h"
#include "mdl/EntityModel.h"
#include "mdl/EntityPropertiesVariableStore.h"
#include "mdl/ModelUtils.h"
#include "mdl/PatchNode.h"
#include "mdl/PickResult.h"
#include "mdl/TagVisitor.h"
#include "mdl/Validator.h"

#include "kd/overload.h"

#include "vm/bbox.h"
#include "vm/intersection.h"
#include "vm/mat.h"
#include "vm/util.h"
#include "vm/vec.h"

#include <optional>
#include <vector>

namespace tb::mdl
{

const HitType::Type EntityNode::EntityHitType = HitType::freeType();
const vm::bbox3d EntityNode::DefaultBounds = vm::bbox3d{8.0};

EntityNode::EntityNode(Entity entity)
  : EntityNodeBase{std::move(entity)}
{
}

const vm::bbox3d& EntityNode::modelBounds() const
{
  validateBounds();
  return m_cachedBounds->modelBounds;
}

void EntityNode::setModel(const EntityModel* model)
{
  m_entity.setModel(model);
  nodePhysicalBoundsDidChange();
}

const vm::bbox3d& EntityNode::doGetLogicalBounds() const
{
  validateBounds();
  return m_cachedBounds->logicalBounds;
}

const vm::bbox3d& EntityNode::doGetPhysicalBounds() const
{
  validateBounds();
  return m_cachedBounds->physicalBounds;
}

double EntityNode::doGetProjectedArea(const vm::axis::type axis) const
{
  const auto size = physicalBounds().size();
  switch (axis)
  {
  case vm::axis::x:
    return size.y() * size.z();
  case vm::axis::y:
    return size.x() * size.z();
  case vm::axis::z:
    return size.x() * size.y();
  default:
    return 0.0;
  }
}

Node* EntityNode::doClone(const vm::bbox3d& /* worldBounds */) const
{
  auto result = std::make_unique<EntityNode>(m_entity);
  cloneLinkId(*result);
  cloneAttributes(*result);
  return result.release();
}

bool EntityNode::doCanAddChild(const Node& child) const
{
  return child.accept(kdl::overload(
    [](const WorldNode&) { return false; },
    [](const LayerNode&) { return false; },
    [](const GroupNode&) { return false; },
    [](const EntityNode&) { return false; },
    [](const BrushNode&) { return true; },
    [](const PatchNode&) { return true; }));
}

bool EntityNode::doCanRemoveChild(const Node&) const
{
  return true;
}

bool EntityNode::doRemoveIfEmpty() const
{
  return true;
}

bool EntityNode::doShouldAddToSpacialIndex() const
{
  return true;
}

void EntityNode::doChildWasAdded(Node&)
{
  m_entity.setPointEntity(!hasChildren());
  nodePhysicalBoundsDidChange();
}

void EntityNode::doChildWasRemoved(Node&)
{
  m_entity.setPointEntity(!hasChildren());
  nodePhysicalBoundsDidChange();
}

void EntityNode::doNodePhysicalBoundsDidChange()
{
  invalidateBounds();
}

void EntityNode::doChildPhysicalBoundsDidChange()
{
  invalidateBounds();
  nodePhysicalBoundsDidChange();
}

bool EntityNode::doSelectable() const
{
  return !hasChildren();
}

void EntityNode::doPick(
  const EditorContext& editorContext, const vm::ray3d& ray, PickResult& pickResult)
{
  if (!hasChildren() && editorContext.visible(*this))
  {
    // Per-classname pick policy (nettest):
    // - env_sprite showing a BILLBOARD (image sprite / .spr) picks ONLY its small FGD
    //   box.  The displayed quad is the raw image's pixel size (often hundreds of
    //   units) and is a fixed plane that does not follow the render-time billboard, so
    //   picking it both blocks everything nearby and misses where the sprite visually
    //   appears.  An env_sprite showing a real mesh model keeps normal picking.
    // - prop_* / misc_external_mesh with a pickable model pick their actual mesh
    //   triangles FIRST and never add a bbox hit in the 3D view.  In a crowded prop
    //   scene the FGD boxes overlap and the closest box otherwise shadows the mesh the
    //   user is pointing at.  (Model missing/unloaded/triangle-less or a degenerate
    //   transform -> fall back to the box.)
    const auto& classname = m_entity.classname();
    const auto* modelFrame = m_entity.modelFrame();

    const auto defaultModelScaleExpression =
      entityPropertyConfig().defaultModelScaleExpression;
    const auto transform = m_entity.modelTransformation(defaultModelScaleExpression);
    const auto inverse = vm::invert(transform);

    const auto* model = m_entity.model();
    const auto* modelData = model ? model->data() : nullptr;
    const auto billboard =
      modelData && modelData->orientation() != mdl::Orientation::Oriented;

    const auto spriteBoxPick =
      classname == "env_sprite" && (!modelFrame || billboard);
    const auto meshCapable = modelFrame && modelFrame->hasTris() && inverse.has_value();
    const auto meshFirstPick =
      !spriteBoxPick && meshCapable
      && (classname.starts_with("prop_") || classname == "misc_external_mesh");

    // hit test the model triangles; returns true when a hit was added
    const auto pickMesh = [&]() {
      if (!meshCapable)
      {
        return false;
      }
      // we transform the ray into the model's space
      const auto transformedRay = vm::ray3f{ray.transform(*inverse)};
      if (const auto distance = modelFrame->intersect(transformedRay))
      {
        // transform back to world space
        const auto transformedHitPoint =
          vm::vec3d{point_at_distance(transformedRay, *distance)};
        const auto hitPoint = transform * transformedHitPoint;
        // store the WORLD-space parametric distance -- the model-space t is wrong for
        // scaled models and would mis-order this hit against other entities' hits
        const auto worldDistance = vm::dot(hitPoint - ray.origin, ray.direction);
        pickResult.addHit(Hit{EntityHitType, worldDistance, hitPoint, this});
        return true;
      }
      return false;
    };

    // hit test the FGD box; returns true when a hit was added
    const auto pickBounds = [&]() {
      const auto& myBounds = logicalBounds();
      if (!myBounds.contains(ray.origin))
      {
        if (const auto distance = vm::intersect_ray_bbox(ray, myBounds))
        {
          const auto hitPoint = vm::point_at_distance(ray, *distance);
          pickResult.addHit(Hit(EntityHitType, *distance, hitPoint, this));
          return true;
        }
      }
      return false;
    };

    if (meshFirstPick)
    {
      if (!pickMesh())
      {
        // The 2D views cast axis-aligned orthographic rays; a perfectly flat mesh
        // edge-on to such a ray can never intersect, so fall back to the FGD box THERE
        // to keep the prop clickable/draggable.  The 3D view (never axis-aligned in
        // practice) keeps strict mesh-only picking so overlapping FGD boxes cannot
        // shadow the mesh the user is pointing at.
        const auto ad = vm::abs(ray.direction);
        const auto epsilon = 1e-6;
        const auto nearZero = (ad.x() < epsilon) + (ad.y() < epsilon) + (ad.z() < epsilon);
        if (nearZero >= 2)
        {
          pickBounds();
        }
      }
      return;
    }

    if (pickBounds())
    {
      return;
    }

    if (spriteBoxPick)
    {
      // never fall through to the oversized, billboard-mismatched sprite quad
      return;
    }

    // legacy behavior: the model triangles only when the bbox test failed
    pickMesh();
  }
}

void EntityNode::doFindNodesContaining(const vm::vec3d& point, std::vector<Node*>& result)
{
  if (hasChildren())
  {
    for (Node* child : Node::children())
    {
      child->findNodesContaining(point, result);
    }
  }
  else
  {
    if (logicalBounds().contains(point))
    {
      result.push_back(this);
    }
  }
}

void EntityNode::doAccept(NodeVisitor& visitor)
{
  visitor.visit(*this);
}

void EntityNode::doAccept(ConstNodeVisitor& visitor) const
{
  visitor.visit(*this);
}

std::vector<Node*> EntityNode::nodesRequiredForViewSelection()
{
  if (hasChildren())
  {
    // Selecting a brush entity means selecting the children
    return children();
  }
  else
  {
    return std::vector<Node*>{this};
  }
}

void EntityNode::doPropertiesDidChange(const vm::bbox3d& /* oldBounds */)
{
  nodePhysicalBoundsDidChange();
}

vm::vec3d EntityNode::doGetLinkSourceAnchor() const
{
  return logicalBounds().center();
}

vm::vec3d EntityNode::doGetLinkTargetAnchor() const
{
  return logicalBounds().center();
}

Node* EntityNode::doGetContainer()
{
  return parent();
}

LayerNode* EntityNode::doGetContainingLayer()
{
  return findContainingLayer(this);
}

GroupNode* EntityNode::doGetContainingGroup()
{
  return findContainingGroup(this);
}

void EntityNode::invalidateBounds()
{
  m_cachedBounds = std::nullopt;
}

void EntityNode::validateBounds() const
{
  if (m_cachedBounds.has_value())
  {
    return;
  }

  m_cachedBounds = CachedBounds{};

  const auto hasModel = m_entity.modelFrame() != nullptr;
  const auto& defaultModelScaleExpression =
    entityPropertyConfig().defaultModelScaleExpression;
  if (hasModel)
  {
    m_cachedBounds->modelBounds =
      vm::bbox3d(m_entity.modelFrame()->bounds())
        .transform(m_entity.modelTransformation(defaultModelScaleExpression));
  }
  else
  {
    m_cachedBounds->modelBounds =
      DefaultBounds.transform(m_entity.modelTransformation(defaultModelScaleExpression));
  }

  if (hasChildren())
  {
    m_cachedBounds->logicalBounds = computeLogicalBounds(children(), vm::bbox3d(0.0));
    m_cachedBounds->physicalBounds = computePhysicalBounds(children(), vm::bbox3d(0.0));
  }
  else
  {
    const auto* pointEntityDefinition = getPointEntityDefinition(m_entity.definition());
    const auto definitionBounds =
      pointEntityDefinition ? pointEntityDefinition->bounds : DefaultBounds;

    m_cachedBounds->logicalBounds = definitionBounds.translate(m_entity.origin());
    if (hasModel)
    {
      m_cachedBounds->physicalBounds =
        vm::merge(m_cachedBounds->logicalBounds, m_cachedBounds->modelBounds);
    }
    else
    {
      m_cachedBounds->physicalBounds = m_cachedBounds->logicalBounds;
    }
  }
}

void EntityNode::doAcceptTagVisitor(TagVisitor& visitor)
{
  visitor.visit(*this);
}

void EntityNode::doAcceptTagVisitor(ConstTagVisitor& visitor) const
{
  visitor.visit(*this);
}

} // namespace tb::mdl
