/*
 Copyright (C) 2023 Kristian Duske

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

#include "ui/DrawShapeToolExtensions.h"

#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>

#include "Logger.h"
#include "mdl/BrushBuilder.h"
#include "mdl/GameConfig.h"
#include "mdl/GameInfo.h"
#include "mdl/Map.h"
#include "mdl/WorldNode.h"
#include "ui/BitmapButton.h"
#include "ui/BrushBuilderUtils.h"
#include "ui/MapDocument.h"
#include "ui/ViewConstants.h"

#include "kd/result.h"
#include "kd/result_fold.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <ranges>

namespace tb::ui
{

namespace
{

using StairDirection = ShapeParameters::StairDirection;

vm::axis::type stairDirectionToAxis(const StairDirection direction)
{
  return direction == StairDirection::PosY || direction == StairDirection::NegY
           ? vm::axis::y
           : vm::axis::x;
}

bool isPositiveStairDirection(const StairDirection direction)
{
  return direction == StairDirection::PosX || direction == StairDirection::PosY;
}

size_t stairDirectionToIndex(const StairDirection direction)
{
  switch (direction)
  {
  case StairDirection::PosX:
    return 0u;
  case StairDirection::NegX:
    return 1u;
  case StairDirection::PosY:
    return 2u;
  case StairDirection::NegY:
    return 3u;
  }

  return 0u;
}

StairDirection indexToStairDirection(const size_t index)
{
  static constexpr auto directions = std::array{
    StairDirection::PosX,
    StairDirection::NegX,
    StairDirection::PosY,
    StairDirection::NegY};
  return directions[std::min(index, directions.size() - 1u)];
}

} // namespace

DrawShapeToolCuboidExtension::DrawShapeToolCuboidExtension(MapDocument& document)
  : DrawShapeToolExtension{document}
{
}

const std::string& DrawShapeToolCuboidExtension::name() const
{
  static const auto name = std::string{"Cuboid"};
  return name;
}

const std::filesystem::path& DrawShapeToolCuboidExtension::iconPath() const
{
  static const auto path = std::filesystem::path{"ShapeTool_Cuboid.svg"};
  return path;
}

DrawShapeToolExtensionPage* DrawShapeToolCuboidExtension::createToolPage(
  ShapeParameters&, QWidget* parent)
{
  return new DrawShapeToolExtensionPage{parent};
}

Result<std::vector<mdl::Brush>> DrawShapeToolCuboidExtension::createBrushes(
  const vm::bbox3d& bounds, const ShapeParameters&) const
{
  auto& map = m_document.map();

  const auto builder = mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    defaultBrushFaceAttributes(map)};

  return builder.createCuboid(bounds, map.currentMaterialName())
    .transform([](auto brush) { return std::vector{std::move(brush)}; });
}

DrawShapeToolAxisAlignedShapeExtensionPage::DrawShapeToolAxisAlignedShapeExtensionPage(
  ShapeParameters& parameters, QWidget* parent)
  : DrawShapeToolExtensionPage{parent}
  , m_parameters{parameters}
{
  auto* axisLabel = new QLabel{tr("Axis: ")};
  auto* axisComboBox = new QComboBox{};
  axisComboBox->addItems({tr("X"), tr("Y"), tr("Z")});

  connect(
    axisComboBox,
    QOverload<int>::of(&QComboBox::currentIndexChanged),
    this,
    [&](const auto index) { m_parameters.setAxis(vm::axis::type(index)); });

  addWidget(axisLabel);
  addWidget(axisComboBox);

  m_notifierConnection += m_parameters.parametersDidChangeNotifier.connect(
    [=, this]() { axisComboBox->setCurrentIndex(int(m_parameters.axis())); });
}

DrawShapeToolCircularShapeExtensionPage::DrawShapeToolCircularShapeExtensionPage(
  ShapeParameters& parameters, QWidget* parent)
  : DrawShapeToolAxisAlignedShapeExtensionPage{parameters, parent}
  , m_parameters{parameters}
{
  auto* numSidesLabel = new QLabel{tr("Number of Sides: ")};
  auto* numSidesBox = new QSpinBox{};
  numSidesBox->setRange(3, 96);

  auto* precisionBox = new QComboBox{};
  precisionBox->addItems({"12", "24", "48", "96"});

  auto* numSidesWidget = new QStackedWidget{};
  numSidesWidget->addWidget(numSidesBox);
  numSidesWidget->addWidget(precisionBox);

  auto* edgeAlignedCircleButton =
    createBitmapToggleButton("CircleEdgeAligned.svg", tr("Align edge to bounding box"));
  edgeAlignedCircleButton->setIconSize({24, 24});
  edgeAlignedCircleButton->setObjectName("toolButton_withBorder");

  auto* vertexAlignedCircleButton = createBitmapToggleButton(
    "CircleVertexAligned.svg", tr("Align vertices to bounding box"));
  vertexAlignedCircleButton->setIconSize({24, 24});
  vertexAlignedCircleButton->setObjectName("toolButton_withBorder");

  auto* scalableCircleButton =
    createBitmapToggleButton("CircleScalable.svg", tr("Scalable circle shape"));
  scalableCircleButton->setIconSize({24, 24});
  scalableCircleButton->setObjectName("toolButton_withBorder");

  auto* radiusModeButtonGroup = new QButtonGroup{};
  radiusModeButtonGroup->addButton(edgeAlignedCircleButton);
  radiusModeButtonGroup->addButton(vertexAlignedCircleButton);
  radiusModeButtonGroup->addButton(scalableCircleButton);

  connect(
    numSidesBox,
    QOverload<int>::of(&QSpinBox::valueChanged),
    this,
    [&](const auto numSides) {
      m_parameters.setCircleShape(std::visit(
        kdl::overload(
          [&](const mdl::EdgeAlignedCircle&) -> mdl::CircleShape {
            return mdl::EdgeAlignedCircle{size_t(numSides)};
          },
          [&](const mdl::VertexAlignedCircle&) -> mdl::CircleShape {
            return mdl::VertexAlignedCircle{size_t(numSides)};
          },
          [&](const mdl::ScalableCircle& circleShape) -> mdl::CircleShape {
            return circleShape;
          }),
        m_parameters.circleShape()));
    });
  connect(
    precisionBox,
    QOverload<int>::of(&QComboBox::currentIndexChanged),
    this,
    [&](const auto precision) {
      m_parameters.setCircleShape(std::visit(
        kdl::overload(
          [&](const mdl::ScalableCircle&) -> mdl::CircleShape {
            return mdl::ScalableCircle{size_t(precision)};
          },
          [](const auto& circleShape) -> mdl::CircleShape { return circleShape; }),
        m_parameters.circleShape()));
    });
  connect(edgeAlignedCircleButton, &QToolButton::clicked, this, [=, this]() {
    m_parameters.setCircleShape(
      mdl::convertCircleShape<mdl::EdgeAlignedCircle>(m_parameters.circleShape()));
  });
  connect(vertexAlignedCircleButton, &QToolButton::clicked, this, [=, this]() {
    m_parameters.setCircleShape(
      mdl::convertCircleShape<mdl::VertexAlignedCircle>(m_parameters.circleShape()));
  });
  connect(scalableCircleButton, &QToolButton::clicked, this, [=, this]() {
    m_parameters.setCircleShape(
      mdl::convertCircleShape<mdl::ScalableCircle>(m_parameters.circleShape()));
  });

  addWidget(numSidesLabel);
  addWidget(numSidesWidget);
  addWidget(edgeAlignedCircleButton);
  addWidget(vertexAlignedCircleButton);
  addWidget(scalableCircleButton);

  m_notifierConnection += m_parameters.parametersDidChangeNotifier.connect([=, this]() {
    std::visit(
      kdl::overload(
        [&](const mdl::EdgeAlignedCircle& circleShape) {
          numSidesBox->setValue(int(circleShape.numSides));
          numSidesWidget->setCurrentWidget(numSidesBox);
        },
        [&](const mdl::VertexAlignedCircle& circleShape) {
          numSidesBox->setValue(int(circleShape.numSides));
          numSidesWidget->setCurrentWidget(numSidesBox);
        },
        [&](const mdl::ScalableCircle& circleShape) {
          precisionBox->setCurrentIndex(int(circleShape.precision));
          numSidesWidget->setCurrentWidget(precisionBox);
        }),
      m_parameters.circleShape());

    edgeAlignedCircleButton->setChecked(
      std::holds_alternative<mdl::EdgeAlignedCircle>(m_parameters.circleShape()));
    vertexAlignedCircleButton->setChecked(
      std::holds_alternative<mdl::VertexAlignedCircle>(m_parameters.circleShape()));
    scalableCircleButton->setChecked(
      std::holds_alternative<mdl::ScalableCircle>(m_parameters.circleShape()));
  });
}

DrawShapeToolCylinderShapeExtensionPage::DrawShapeToolCylinderShapeExtensionPage(
  MapDocument& document, ShapeParameters& parameters, QWidget* parent)
  : DrawShapeToolCircularShapeExtensionPage{parameters, parent}
  , m_parameters{parameters}
{
  auto* hollowCheckBox = new QCheckBox{tr("Hollow")};

  auto* thicknessLabel = new QLabel{tr("Thickness: ")};
  auto* thicknessBox = new QDoubleSpinBox{};
  thicknessBox->setEnabled(parameters.hollow());
  thicknessBox->setRange(1, 128);

  connect(hollowCheckBox, &QCheckBox::toggled, this, [&](const auto hollow) {
    m_parameters.setHollow(hollow);
  });
  connect(
    thicknessBox,
    QOverload<double>::of(&QDoubleSpinBox::valueChanged),
    this,
    [&](const auto thickness) { m_parameters.setThickness(thickness); });

  addWidget(hollowCheckBox);
  addWidget(thicknessLabel);
  addWidget(thicknessBox);
  addApplyButton(document);

  m_notifierConnection += m_parameters.parametersDidChangeNotifier.connect([=, this]() {
    hollowCheckBox->setChecked(m_parameters.hollow());
    thicknessBox->setEnabled(m_parameters.hollow());
    thicknessBox->setValue(m_parameters.thickness());
  });
}

DrawShapeToolCylinderExtension::DrawShapeToolCylinderExtension(MapDocument& document)
  : DrawShapeToolExtension{document}
{
}

const std::string& DrawShapeToolCylinderExtension::name() const
{
  static const auto name = std::string{"Cylinder"};
  return name;
}

const std::filesystem::path& DrawShapeToolCylinderExtension::iconPath() const
{
  static const auto path = std::filesystem::path{"ShapeTool_Cylinder.svg"};
  return path;
}

DrawShapeToolExtensionPage* DrawShapeToolCylinderExtension::createToolPage(
  ShapeParameters& parameters, QWidget* parent)
{
  return new DrawShapeToolCylinderShapeExtensionPage{m_document, parameters, parent};
}

Result<std::vector<mdl::Brush>> DrawShapeToolCylinderExtension::createBrushes(
  const vm::bbox3d& bounds, const ShapeParameters& parameters) const
{
  auto& map = m_document.map();

  const auto builder = mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    defaultBrushFaceAttributes(map)};
  return parameters.hollow()
           ? builder.createHollowCylinder(
               bounds,
               parameters.thickness(),
               parameters.circleShape(),
               parameters.axis(),
               map.currentMaterialName())
           : builder
               .createCylinder(
                 bounds,
                 parameters.circleShape(),
                 parameters.axis(),
                 map.currentMaterialName())
               .transform([](auto brush) { return std::vector{std::move(brush)}; });
}

DrawShapeToolConeShapeExtensionPage::DrawShapeToolConeShapeExtensionPage(
  MapDocument& document, ShapeParameters& parameters, QWidget* parent)
  : DrawShapeToolCircularShapeExtensionPage{parameters, parent}
  , m_parameters{parameters}
{
  addApplyButton(document);
}

DrawShapeToolConeExtension::DrawShapeToolConeExtension(MapDocument& document)
  : DrawShapeToolExtension{document}
{
}

const std::string& DrawShapeToolConeExtension::name() const
{
  static const auto name = std::string{"Cone"};
  return name;
}

const std::filesystem::path& DrawShapeToolConeExtension::iconPath() const
{
  static const auto path = std::filesystem::path{"ShapeTool_Cone.svg"};
  return path;
}

DrawShapeToolExtensionPage* DrawShapeToolConeExtension::createToolPage(
  ShapeParameters& parameters, QWidget* parent)
{
  return new DrawShapeToolConeShapeExtensionPage{m_document, parameters, parent};
}

Result<std::vector<mdl::Brush>> DrawShapeToolConeExtension::createBrushes(
  const vm::bbox3d& bounds, const ShapeParameters& parameters) const
{
  auto& map = m_document.map();

  const auto builder = mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    defaultBrushFaceAttributes(map)};
  return builder
    .createCone(
      bounds, parameters.circleShape(), parameters.axis(), map.currentMaterialName())
    .transform([](auto brush) { return std::vector{std::move(brush)}; });
}

DrawShapeToolIcoSphereShapeExtensionPage::DrawShapeToolIcoSphereShapeExtensionPage(
  MapDocument& document, ShapeParameters& parameters, QWidget* parent)
  : DrawShapeToolExtensionPage{parent}
  , m_parameters{parameters}
{
  auto* accuracyLabel = new QLabel{tr("Accuracy: ")};
  auto* accuracyBox = new QSpinBox{};
  accuracyBox->setRange(0, 4);

  connect(
    accuracyBox,
    QOverload<int>::of(&QSpinBox::valueChanged),
    this,
    [&](const auto accuracy) { m_parameters.setAccuracy(size_t(accuracy)); });

  addWidget(accuracyLabel);
  addWidget(accuracyBox);
  addApplyButton(document);

  m_notifierConnection += m_parameters.parametersDidChangeNotifier.connect(
    [=, this]() { accuracyBox->setValue(int(m_parameters.accuracy())); });
}

DrawShapeToolIcoSphereExtension::DrawShapeToolIcoSphereExtension(MapDocument& document)
  : DrawShapeToolExtension{document}
{
}

const std::string& DrawShapeToolIcoSphereExtension::name() const
{
  static const auto name = std::string{"Spheroid (Icosahedron)"};
  return name;
}

const std::filesystem::path& DrawShapeToolIcoSphereExtension::iconPath() const
{
  static const auto path = std::filesystem::path{"ShapeTool_IcoSphere.svg"};
  return path;
}

DrawShapeToolExtensionPage* DrawShapeToolIcoSphereExtension::createToolPage(
  ShapeParameters& parameters, QWidget* parent)
{
  return new DrawShapeToolIcoSphereShapeExtensionPage{m_document, parameters, parent};
}

Result<std::vector<mdl::Brush>> DrawShapeToolIcoSphereExtension::createBrushes(
  const vm::bbox3d& bounds, const ShapeParameters& parameters) const
{
  auto& map = m_document.map();

  const auto builder = mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    defaultBrushFaceAttributes(map)};

  return builder.createIcoSphere(bounds, parameters.accuracy(), map.currentMaterialName())
    .transform([](auto brush) { return std::vector{std::move(brush)}; });
}

DrawShapeToolUVSphereShapeExtensionPage::DrawShapeToolUVSphereShapeExtensionPage(
  MapDocument& document, ShapeParameters& parameters, QWidget* parent)
  : DrawShapeToolCircularShapeExtensionPage{parameters, parent}
  , m_parameters{parameters}
{
  auto* numRingsLabel = new QLabel{tr("Number of Rings: ")};
  auto* numRingsBox = new QSpinBox{};
  numRingsBox->setRange(1, 256);

  auto* numRingsLayout = new QHBoxLayout{};
  numRingsLayout->setContentsMargins(QMargins{});
  numRingsLayout->setSpacing(LayoutConstants::MediumHMargin);
  numRingsLayout->addWidget(numRingsLabel);
  numRingsLayout->addWidget(numRingsBox);

  auto* numRingsWidget = new QWidget{};
  numRingsWidget->setLayout(numRingsLayout);

  connect(
    numRingsBox,
    QOverload<int>::of(&QSpinBox::valueChanged),
    this,
    [&](const auto numRings) { m_parameters.setNumRings(size_t(numRings)); });

  addWidget(numRingsWidget);
  addApplyButton(document);

  m_notifierConnection += m_parameters.parametersDidChangeNotifier.connect([=, this]() {
    numRingsWidget->setVisible(
      !std::holds_alternative<mdl::ScalableCircle>(m_parameters.circleShape()));
    numRingsBox->setValue(int(m_parameters.numRings()));
  });
}

DrawShapeToolUVSphereExtension::DrawShapeToolUVSphereExtension(MapDocument& document)
  : DrawShapeToolExtension{document}
{
}

const std::string& DrawShapeToolUVSphereExtension::name() const
{
  static const auto name = std::string{"Spheroid (UV)"};
  return name;
}

const std::filesystem::path& DrawShapeToolUVSphereExtension::iconPath() const
{
  static const auto path = std::filesystem::path{"ShapeTool_UVSphere.svg"};
  return path;
}

DrawShapeToolExtensionPage* DrawShapeToolUVSphereExtension::createToolPage(
  ShapeParameters& parameters, QWidget* parent)
{
  return new DrawShapeToolUVSphereShapeExtensionPage{m_document, parameters, parent};
}

Result<std::vector<mdl::Brush>> DrawShapeToolUVSphereExtension::createBrushes(
  const vm::bbox3d& bounds, const ShapeParameters& parameters) const
{
  auto& map = m_document.map();

  const auto builder = mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    defaultBrushFaceAttributes(map)};
  return builder
    .createUVSphere(
      bounds,
      parameters.circleShape(),
      parameters.numRings(),
      parameters.axis(),
      map.currentMaterialName())
    .transform([](auto brush) { return std::vector{std::move(brush)}; });
}

DrawShapeToolStairsExtensionPage::DrawShapeToolStairsExtensionPage(
  MapDocument& document, ShapeParameters& parameters, QWidget* parent)
  : DrawShapeToolExtensionPage{parent}
  , m_parameters{parameters}
{
  auto* stepHeightLabel = new QLabel{tr("Step Height: ")};
  auto* stepHeightBox = new QDoubleSpinBox{};
  stepHeightBox->setRange(1.0, 1024.0);
  stepHeightBox->setDecimals(0);

  auto* directionLabel = new QLabel{tr("Direction: ")};
  auto* directionComboBox = new QComboBox{};
  directionComboBox->addItems({tr("+X"), tr("-X"), tr("+Y"), tr("-Y")});

  connect(
    stepHeightBox,
    QOverload<double>::of(&QDoubleSpinBox::valueChanged),
    this,
    [&](const auto stepHeight) { m_parameters.setStepHeight(stepHeight); });

  connect(
    directionComboBox,
    QOverload<int>::of(&QComboBox::currentIndexChanged),
    this,
    [&](const auto index) {
      m_parameters.setStairDirection(indexToStairDirection(size_t(index)));
    });

  addWidget(stepHeightLabel);
  addWidget(stepHeightBox);
  addWidget(directionLabel);
  addWidget(directionComboBox);
  addApplyButton(document);

  m_notifierConnection += m_parameters.parametersDidChangeNotifier.connect([=, this]() {
    const auto direction = m_parameters.stairDirection();
    stepHeightBox->setValue(std::max(1.0, std::abs(m_parameters.stepHeight())));
    directionComboBox->setCurrentIndex(int(stairDirectionToIndex(direction)));
  });
}

DrawShapeToolStairsExtension::DrawShapeToolStairsExtension(MapDocument& document)
  : DrawShapeToolExtension{document}
{
}

const std::string& DrawShapeToolStairsExtension::name() const
{
  static const auto name = std::string{"Stairs"};
  return name;
}

const std::filesystem::path& DrawShapeToolStairsExtension::iconPath() const
{
  static const auto path = std::filesystem::path{"ShapeTool_Stairs.svg"};
  return path;
}

DrawShapeToolExtensionPage* DrawShapeToolStairsExtension::createToolPage(
  ShapeParameters& parameters, QWidget* parent)
{
  return new DrawShapeToolStairsExtensionPage{m_document, parameters, parent};
}

Result<std::vector<mdl::Brush>> DrawShapeToolStairsExtension::createBrushes(
  const vm::bbox3d& bounds, const ShapeParameters& parameters) const
{
  auto& map = m_document.map();

  const auto builder = mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    defaultBrushFaceAttributes(map)};

  const auto materialName = map.currentMaterialName();
  const auto stepHeight = std::max(1.0, std::abs(parameters.stepHeight()));
  const auto stairDirection = parameters.stairDirection();
  const auto axis = stairDirectionToAxis(stairDirection);
  const auto positiveDirection = isPositiveStairDirection(stairDirection);
  const auto size = bounds.size();

  const auto numSteps = std::max(size_t{1}, size_t(std::ceil(size.z() / stepHeight)));
  const auto treadDepth = size[axis] / double(numSteps);

  return std::views::iota(0u, numSteps) | std::views::transform([&](const auto i) {
           auto stepBounds = vm::bbox3d{
             bounds.min,
             {bounds.max.xy(),
              std::min(bounds.min.z() + stepHeight * double(i + 1), bounds.max.z())},
           };

           const auto treadMin = positiveDirection
                                   ? bounds.min[axis] + treadDepth * double(i)
                                   : bounds.max[axis] - treadDepth * double(i + 1);
           const auto treadMax = positiveDirection
                                   ? bounds.min[axis] + treadDepth * double(i + 1)
                                   : bounds.max[axis] - treadDepth * double(i);

           stepBounds.min[axis] = treadMin;
           stepBounds.max[axis] = treadMax;

           return builder.createCuboid(stepBounds, materialName);
         })
         | kdl::fold;
}

DrawShapeToolArchShapeExtensionPage::DrawShapeToolArchShapeExtensionPage(
  MapDocument& document, ShapeParameters& parameters, QWidget* parent)
  : DrawShapeToolCircularShapeExtensionPage{parameters, parent}
  , m_parameters{parameters}
{
  auto* thicknessLabel = new QLabel{tr("Thickness: ")};
  auto* thicknessBox = new QDoubleSpinBox{};
  thicknessBox->setRange(1, 1024);

  connect(
    thicknessBox,
    QOverload<double>::of(&QDoubleSpinBox::valueChanged),
    this,
    [&](const auto thickness) { m_parameters.setThickness(thickness); });

  addWidget(thicknessLabel);
  addWidget(thicknessBox);
  addApplyButton(document);

  m_notifierConnection += m_parameters.parametersDidChangeNotifier.connect(
    [=, this]() { thicknessBox->setValue(m_parameters.thickness()); });
}

DrawShapeToolArchExtension::DrawShapeToolArchExtension(MapDocument& document)
  : DrawShapeToolExtension{document}
{
}

const std::string& DrawShapeToolArchExtension::name() const
{
  static const auto name = std::string{"Arch"};
  return name;
}

const std::filesystem::path& DrawShapeToolArchExtension::iconPath() const
{
  static const auto path = std::filesystem::path{"ShapeTool_Arch.svg"};
  return path;
}

DrawShapeToolExtensionPage* DrawShapeToolArchExtension::createToolPage(
  ShapeParameters& parameters, QWidget* parent)
{
  return new DrawShapeToolArchShapeExtensionPage{m_document, parameters, parent};
}

Result<std::vector<mdl::Brush>> DrawShapeToolArchExtension::createBrushes(
  const vm::bbox3d& bounds, const ShapeParameters& parameters) const
{
  auto& map = m_document.map();

  const auto builder = mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    defaultBrushFaceAttributes(map)};

  return builder.createArch(
    bounds,
    parameters.thickness(),
    parameters.circleShape(),
    parameters.axis(),
    map.currentMaterialName());
}

namespace
{

/**
 * Deterministic PRNG (SplitMix64).
 *
 * std::mt19937 driving std::uniform_real_distribution is not reproducible across standard
 * library implementations, and the cliff must generate byte-identical geometry every
 * time: the drag preview has to match the brushes that actually get committed, and a
 * given seed has to rebuild the same rock on someone else's machine.
 */
class SplitMix64
{
private:
  std::uint64_t m_state;

public:
  explicit SplitMix64(const std::uint64_t seed)
    : m_state{seed}
  {
  }

  std::uint64_t next()
  {
    auto z = (m_state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }

  /** [0, 1) */
  double uniform() { return double(next() >> 11) * 0x1.0p-53; }

  /** (-1, 1) */
  double symmetric() { return uniform() * 2.0 - 1.0; }

  double gaussian()
  {
    constexpr auto twoPi = 6.283185307179586;
    const auto u1 = std::max(uniform(), 1e-12);
    const auto u2 = uniform();
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(twoPi * u2);
  }
};

/** The box's thinnest axis: the direction the cliff face looks along. */
size_t thinnestAxis(const vm::vec3d& size)
{
  auto axis = size_t(0);
  for (size_t i = 1u; i < 3u; ++i)
  {
    if (size[i] < size[axis])
    {
      axis = i;
    }
  }
  return axis;
}

/**
 * One rock chunk: a cloud of surface-biased points inside a squashed ellipsoid, which
 * BrushBuilder turns into its convex hull.
 *
 * Points are clamped into the drawn bounds so the cliff never spills outside the box the
 * user dragged -- and because the clamped points land coplanar on the box faces, the hull
 * gains flat backs and sides, which is what lets a cliff sit flush against a wall.
 *
 * Points are snapped to the integer grid: ericw-tools welds vertices within 0.05 units
 * when it smooths normals, and unsnapped hull points defeat that welding as well as
 * bloating the .map with long decimals.
 */
std::vector<vm::vec3d> cliffChunkPoints(
  SplitMix64& rng,
  const vm::vec3d& centre,
  const vm::vec3d& radii,
  const double roughness,
  const vm::bbox3d& bounds)
{
  const auto pointCount = size_t(12) + size_t(rng.uniform() * 7.0);

  auto points = std::vector<vm::vec3d>{};
  points.reserve(pointCount);

  for (size_t i = 0u; i < pointCount; ++i)
  {
    auto dir = vm::vec3d{rng.gaussian(), rng.gaussian(), rng.gaussian()};
    const auto len = vm::length(dir);
    dir = len > 1e-9 ? dir / len : vm::vec3d{0, 0, 1};

    // Surface bias: hold the points out in the shell so the hull stays chunky instead of
    // collapsing towards its centre.
    const auto r = 0.55 + 0.45 * rng.uniform();

    auto point = vm::vec3d{};
    for (size_t axis = 0u; axis < 3u; ++axis)
    {
      const auto jitter = 1.0 + 0.5 * roughness * rng.symmetric();
      point[axis] = std::clamp(
        centre[axis] + dir[axis] * r * radii[axis] * jitter,
        bounds.min[axis],
        bounds.max[axis]);
    }

    points.push_back(vm::round(point));
  }

  return points;
}

} // namespace

DrawShapeToolCliffExtensionPage::DrawShapeToolCliffExtensionPage(
  MapDocument& document, ShapeParameters& parameters, QWidget* parent)
  : DrawShapeToolExtensionPage{parent}
  , m_parameters{parameters}
{
  auto* seedLabel = new QLabel{tr("Seed: ")};
  auto* seedBox = new QSpinBox{};
  seedBox->setRange(1, 999999);
  seedBox->setToolTip(tr("Changing the seed rerolls the rock while keeping every other "
                         "setting. Same seed always gives the same cliff."));

  auto* chunkCountLabel = new QLabel{tr("Chunks: ")};
  auto* chunkCountBox = new QSpinBox{};
  chunkCountBox->setRange(1, 400);
  chunkCountBox->setToolTip(tr("How many rock chunks to scatter over the face. Each chunk "
                               "is one convex brush."));

  auto* chunkSizeLabel = new QLabel{tr("Chunk size: ")};
  auto* chunkSizeBox = new QDoubleSpinBox{};
  chunkSizeBox->setRange(0.2, 3.0);
  chunkSizeBox->setSingleStep(0.05);
  chunkSizeBox->setToolTip(tr("Scales each chunk relative to its cell. Values below ~0.8 "
                              "open gaps between chunks."));

  auto* roughnessLabel = new QLabel{tr("Roughness: ")};
  auto* roughnessBox = new QDoubleSpinBox{};
  roughnessBox->setRange(0.0, 1.0);
  roughnessBox->setSingleStep(0.05);
  roughnessBox->setToolTip(tr("Distorts each chunk away from a clean ellipsoid."));

  auto* jutLabel = new QLabel{tr("Jut: ")};
  auto* jutBox = new QDoubleSpinBox{};
  jutBox->setRange(0.0, 1.0);
  jutBox->setSingleStep(0.05);
  jutBox->setToolTip(tr("How much the chunks vary in how far they reach out of the face. "
                        "0 gives an even wall, 1 gives deep ledges and overhangs."));

  connect(seedBox, QOverload<int>::of(&QSpinBox::valueChanged), this, [&](const auto v) {
    m_parameters.setCliffSeed(std::uint64_t(v));
  });
  connect(
    chunkCountBox, QOverload<int>::of(&QSpinBox::valueChanged), this, [&](const auto v) {
      m_parameters.setCliffChunkCount(size_t(v));
    });
  connect(
    chunkSizeBox,
    QOverload<double>::of(&QDoubleSpinBox::valueChanged),
    this,
    [&](const auto v) { m_parameters.setCliffChunkSize(v); });
  connect(
    roughnessBox,
    QOverload<double>::of(&QDoubleSpinBox::valueChanged),
    this,
    [&](const auto v) { m_parameters.setCliffRoughness(v); });
  connect(
    jutBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [&](const auto v) {
      m_parameters.setCliffJut(v);
    });

  addWidget(seedLabel);
  addWidget(seedBox);
  addWidget(chunkCountLabel);
  addWidget(chunkCountBox);
  addWidget(chunkSizeLabel);
  addWidget(chunkSizeBox);
  addWidget(roughnessLabel);
  addWidget(roughnessBox);
  addWidget(jutLabel);
  addWidget(jutBox);
  addApplyButton(document);

  m_notifierConnection +=
    m_parameters.parametersDidChangeNotifier.connect([=, this]() {
      // Block the widgets while syncing them. setValue() otherwise emits valueChanged,
      // which calls straight back into the setter above, which fires
      // parametersDidChangeNotifier from inside its own notification -- and Notifier
      // asserts on that re-entry. The usual "only notify if the value actually changed"
      // guard does not save us here: a double is rounded to the widget's 2 decimals on
      // the way in but stored raw on the way out, so widget and parameter can disagree
      // by an ulp and ping-pong forever.
      const auto seedBlocker = QSignalBlocker{seedBox};
      const auto chunkCountBlocker = QSignalBlocker{chunkCountBox};
      const auto chunkSizeBlocker = QSignalBlocker{chunkSizeBox};
      const auto roughnessBlocker = QSignalBlocker{roughnessBox};
      const auto jutBlocker = QSignalBlocker{jutBox};

      seedBox->setValue(int(m_parameters.cliffSeed()));
      chunkCountBox->setValue(int(m_parameters.cliffChunkCount()));
      chunkSizeBox->setValue(m_parameters.cliffChunkSize());
      roughnessBox->setValue(m_parameters.cliffRoughness());
      jutBox->setValue(m_parameters.cliffJut());
    });
}

DrawShapeToolCliffExtension::DrawShapeToolCliffExtension(MapDocument& document)
  : DrawShapeToolExtension{document}
{
}

const std::string& DrawShapeToolCliffExtension::name() const
{
  static const auto name = std::string{"Cliff / Rock"};
  return name;
}

const std::filesystem::path& DrawShapeToolCliffExtension::iconPath() const
{
  static const auto path = std::filesystem::path{"ShapeTool_Cliff.svg"};
  return path;
}

DrawShapeToolExtensionPage* DrawShapeToolCliffExtension::createToolPage(
  ShapeParameters& parameters, QWidget* parent)
{
  return new DrawShapeToolCliffExtensionPage{m_document, parameters, parent};
}

Result<std::vector<mdl::Brush>> DrawShapeToolCliffExtension::createBrushes(
  const vm::bbox3d& bounds, const ShapeParameters& parameters) const
{
  auto& map = m_document.map();

  const auto builder = mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    defaultBrushFaceAttributes(map)};
  const auto materialName = map.currentMaterialName();

  const auto size = bounds.size();
  const auto depthAxis = thinnestAxis(size);
  const auto uAxis = (depthAxis + 1u) % 3u;
  const auto vAxis = (depthAxis + 2u) % 3u;

  const auto chunkCount = std::max<size_t>(1u, parameters.cliffChunkCount());

  // Scatter the chunks over a jittered grid so coverage is even without reading as a
  // grid. Proportioning the cells to the face keeps chunks roughly square on a wide
  // cliff instead of stretching into slabs.
  const auto uExtent = std::max(size[uAxis], 1.0);
  const auto vExtent = std::max(size[vAxis], 1.0);
  const auto cols = std::max<size_t>(
    1u, size_t(std::llround(std::sqrt(double(chunkCount) * uExtent / vExtent))));
  const auto rows = std::max<size_t>(1u, (chunkCount + cols - 1u) / cols);

  const auto cellU = uExtent / double(cols);
  const auto cellV = vExtent / double(rows);

  // Fold the seed through the mixer so adjacent seeds (1, 2, 3...) give unrelated rock
  // rather than near-identical variations.
  auto rng = SplitMix64{parameters.cliffSeed() * 0x9E3779B97F4A7C15ull + 0x2545F4914F6CDD1Dull};

  auto brushes = std::vector<mdl::Brush>{};
  brushes.reserve(cols * rows);

  auto skipped = size_t(0);

  for (size_t row = 0u; row < rows; ++row)
  {
    for (size_t col = 0u; col < cols; ++col)
    {
      auto centre = vm::vec3d{};
      centre[uAxis] =
        bounds.min[uAxis] + (double(col) + 0.5 + 0.4 * rng.symmetric()) * cellU;
      centre[vAxis] =
        bounds.min[vAxis] + (double(row) + 0.5 + 0.4 * rng.symmetric()) * cellV;

      // Anchor every chunk to the back of the box and let it reach forward by a varying
      // amount. The back stays flush so the cliff can sit against a wall, while the front
      // breaks into ledges and overhangs -- that variation is what "jut" buys.
      const auto reach =
        size[depthAxis] * (1.0 - 0.55 * parameters.cliffJut() * rng.uniform());
      const auto depthRadius = std::max(0.5 * reach, 1.0);
      centre[depthAxis] = bounds.min[depthAxis] + depthRadius * 0.75;

      // Overlap neighbouring cells generously: chunks that merely abut leave slots you
      // can see (and walk) through.
      const auto faceRadius = 0.5 * std::max(cellU, cellV) * 1.45
                              * std::max(parameters.cliffChunkSize(), 0.1);

      auto radii = vm::vec3d{};
      radii[uAxis] = faceRadius;
      radii[vAxis] = faceRadius;
      radii[depthAxis] = depthRadius;

      const auto points =
        cliffChunkPoints(rng, centre, radii, parameters.cliffRoughness(), bounds);

      builder.createBrush(points, materialName)
        | kdl::transform([&](auto brush) { brushes.push_back(std::move(brush)); })
        | kdl::transform_error([&](auto) {
            // A chunk whose points collapsed coplanar after snapping is not worth
            // failing the whole cliff over -- drop it and carry on.
            ++skipped;
          });
    }
  }

  if (brushes.empty())
  {
    return Error{
      "Cliff generated no valid brushes; try a larger bounding box or fewer chunks"};
  }

  if (skipped > 0u)
  {
    m_document.logger().debug()
      << "Cliff: skipped " << skipped << " degenerate chunk(s) of " << (cols * rows);
  }

  return brushes;
}

std::vector<std::unique_ptr<DrawShapeToolExtension>> createDrawShapeToolExtensions(
  MapDocument& document)
{
  auto result = std::vector<std::unique_ptr<DrawShapeToolExtension>>{};
  result.push_back(std::make_unique<DrawShapeToolCuboidExtension>(document));
  result.push_back(std::make_unique<DrawShapeToolCliffExtension>(document));
  result.push_back(std::make_unique<DrawShapeToolStairsExtension>(document));
  result.push_back(std::make_unique<DrawShapeToolArchExtension>(document));
  result.push_back(std::make_unique<DrawShapeToolCylinderExtension>(document));
  result.push_back(std::make_unique<DrawShapeToolConeExtension>(document));
  result.push_back(std::make_unique<DrawShapeToolUVSphereExtension>(document));
  result.push_back(std::make_unique<DrawShapeToolIcoSphereExtension>(document));
  return result;
}

} // namespace tb::ui
