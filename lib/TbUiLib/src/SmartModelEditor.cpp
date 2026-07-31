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

#include "ui/SmartModelEditor.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "PreferenceManager.h"
#include "Preferences.h"
#include "fs/FileSystem.h"
#include "fs/PathInfo.h"
#include "fs/PathMatcher.h"
#include "fs/TraversalMode.h"
#include "mdl/EntityNodeBase.h"
#include "mdl/Map.h"
#include "mdl/Map_Entities.h"
#include "mdl/Map_Geometry.h"
#include "ui/MapDocument.h"
#include "ui/ModelPickerView.h"
#include "ui/SearchBox.h"
#include "ui/ViewConstants.h"

#include "kd/result.h"
#include "kd/vector_utils.h"

#include "vm/bbox.h"
#include "vm/scalar.h"
#include "vm/vec.h"

namespace tb::ui
{

SmartModelEditor::SmartModelEditor(
  AppController& appController,
  MapDocument& document,
  std::vector<std::filesystem::path> roots,
  std::vector<std::filesystem::path> extensions,
  bool usePickerBaseFolder,
  QWidget* parent)
  : SmartPropertyEditor{document, parent}
  , m_roots{std::move(roots)}
  , m_extensions{std::move(extensions)}
  , m_usePickerBaseFolder{usePickerBaseFolder}
{
  createGui(appController);
}

void SmartModelEditor::createGui(AppController& appController)
{
  m_scrollBar = new QScrollBar{Qt::Vertical};
  m_view = new ModelPickerView{appController, m_scrollBar, document(), m_extensions};
  connect(
    m_view, &ModelPickerView::modelSelected, this, &SmartModelEditor::onModelSelected);

  auto* browserPanelSizer = new QHBoxLayout{};
  browserPanelSizer->setContentsMargins(0, 0, 0, 0);
  browserPanelSizer->setSpacing(0);
  browserPanelSizer->addWidget(m_view, 1);
  browserPanelSizer->addWidget(m_scrollBar, 0);

  auto* browserPanel = new QWidget{};
  browserPanel->setLayout(browserPanelSizer);

  m_folderChoice = new QComboBox{};
  m_folderChoice->setToolTip(tr("Model folder (type in the search box to search every subfolder)"));
  connect(m_folderChoice, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
    // Selecting a folder always browses it flat; a live search term keeps filtering within it.
    m_view->setRecursive(false);
    m_view->setFolder(m_folderChoice->currentData().toString().toStdString());
  });

  m_extensionChoice = new QComboBox{};
  m_extensionChoice->setToolTip(tr("Filter by model type"));
  m_extensionChoice->addItem(tr("All types"), QString{});
  for (const auto& ext : m_extensions)
  {
    const auto extStr = QString::fromStdString(ext.generic_string());
    m_extensionChoice->addItem(extStr, extStr);
  }
  connect(m_extensionChoice, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
    m_view->setExtensionFilter(
      std::filesystem::path{m_extensionChoice->currentData().toString().toStdString()});
  });

  m_filterBox = createSearchBox();
  connect(m_filterBox, &QLineEdit::textEdited, this, [this]() {
    const auto text = m_filterBox->text().toStdString();
    m_view->setFilterText(text);
    // Prop picker: a non-empty search spans EVERY subfolder under the base folder (a real prop
    // search); clearing it returns to browsing the currently-selected folder flat.
    if (m_usePickerBaseFolder && !text.empty())
    {
      m_view->setRecursive(true);
      m_view->setFolder(m_baseFolder.generic_string());
    }
    else
    {
      m_view->setRecursive(false);
      m_view->setFolder(m_folderChoice->currentData().toString().toStdString());
    }
  });

  m_rotateButton = new QPushButton{tr("⟳ 90°")};
  m_rotateButton->setToolTip(
    tr("Rotate the previews 90° and turn the selected prop to match (Ctrl+R)"));
  m_rotateButton->setShortcut(QKeySequence{tr("Ctrl+R")});
  connect(m_rotateButton, &QPushButton::clicked, this, &SmartModelEditor::onRotate90);

  auto* controlSizer = new QHBoxLayout{};
  controlSizer->setContentsMargins(
    LayoutConstants::NarrowHMargin,
    LayoutConstants::NarrowVMargin,
    LayoutConstants::NarrowHMargin,
    LayoutConstants::NarrowVMargin);
  controlSizer->setSpacing(LayoutConstants::NarrowHMargin);
  controlSizer->addWidget(m_folderChoice, 0);
  controlSizer->addWidget(m_extensionChoice, 0);
  controlSizer->addWidget(m_rotateButton, 0);
  controlSizer->addWidget(m_filterBox, 1);

  auto* outerSizer = new QVBoxLayout{};
  outerSizer->setContentsMargins(0, 0, 0, 0);
  outerSizer->setSpacing(0);
  outerSizer->addWidget(browserPanel, 1);
  outerSizer->addLayout(controlSizer, 0);

  setLayout(outerSizer);

  // Rebuild the folder list whenever a document is (re)loaded, so switching games/maps
  // within one window (single-window mode) repopulates from the new game's filesystem.
  m_notifierConnection +=
    document().documentWasLoadedNotifier.connect([this]() { reloadFolders(); });

  reloadFolders();
}

void SmartModelEditor::reloadFolders()
{
  const auto previous =
    m_folderChoice->count() > 0 ? m_folderChoice->currentData().toString() : QString{};

  const auto& gameFs = document().map().gameFileSystem();
  // Discover every folder under a set of roots that actually contains a runtime model: one
  // recursive find per root (enumeration only — never loads a model, so it can't crash), grouped
  // by parent directory. Source-only folders (e.g. a folder of .smd) hold no runtime model and so
  // don't appear.
  const auto discover = [&](const std::vector<std::filesystem::path>& rs) {
    auto folders = std::vector<std::filesystem::path>{};
    for (const auto& root : rs)
    {
      const auto modelPaths =
        gameFs.find(
          root, fs::TraversalMode::Recursive, fs::makeExtensionPathMatcher(m_extensions))
        | kdl::value_or(std::vector<std::filesystem::path>{});
      for (const auto& modelPath : modelPaths)
      {
        folders.push_back(modelPath.parent_path());
      }
    }
    return kdl::vec_sort_and_remove_duplicates(std::move(folders));
  };

  // The prop picker roots at the ModelPickerBaseFolder pref (resolved live so it applies without a
  // restart); env_sprite keeps its fixed roots. Fall back to m_roots if the pref folder is
  // empty/absent in this game, so the picker is never blank.
  auto roots = m_usePickerBaseFolder
                 ? std::vector<std::filesystem::path>{pref(Preferences::ModelPickerBaseFolder)}
                 : m_roots;
  auto folders = discover(roots);
  if (m_usePickerBaseFolder && folders.empty() && roots != m_roots)
  {
    roots = m_roots;
    folders = discover(roots);
  }
  m_baseFolder = roots.empty() ? std::filesystem::path{} : roots.front();

  {
    const auto blocker = QSignalBlocker{m_folderChoice};
    m_folderChoice->clear();
    for (const auto& dir : folders)
    {
      // The item DATA is always the full gamedir-relative path (it drives setFolder). For the
      // prop picker we shorten the visible LABEL to the path below the base folder, so the
      // dropdown reads "industrial/mega" rather than restating "models/props/" on every row.
      const auto fullPath = QString::fromStdString(dir.generic_string());
      auto label = fullPath;
      if (m_usePickerBaseFolder && !m_baseFolder.empty())
      {
        const auto rel = dir.lexically_relative(m_baseFolder).generic_string();
        if (!rel.empty() && rel != "." && rel.rfind("..", 0) != 0)
        {
          label = QString::fromStdString(rel);
        }
      }
      m_folderChoice->addItem(label, fullPath);
    }
    if (!previous.isEmpty())
    {
      if (const auto idx = m_folderChoice->findData(previous); idx >= 0)
      {
        m_folderChoice->setCurrentIndex(idx);
      }
    }
  }

  if (m_folderChoice->count() > 0)
  {
    m_view->setRecursive(false);
    m_view->setFolder(m_folderChoice->currentData().toString().toStdString());
  }
}

void SmartModelEditor::onModelSelected(const std::filesystem::path& path)
{
  setEntityProperty(document().map(), propertyKey(), path.generic_string());
}

void SmartModelEditor::onRotate90()
{
  m_view->rotatePreview90();

  // Turn the selection to match, so the prop lands facing the way it previews. This goes
  // through rotateSelection rather than writing "angles" directly: it is one undoable step
  // and it routes through applyEntityRotation, which knows whether a given entity spells its
  // orientation angle / angles / mangle.
  auto& map = document().map();
  if (const auto& bounds = map.selectionBounds())
  {
    // Rotate about the selection's own centre, matching the rotate tool. One prop -- the usual
    // case here -- therefore spins in place; several selected props orbit their shared centre.
    mdl::rotateSelection(map, bounds->center(), vm::vec3d{0, 0, 1}, vm::to_radians(90.0));
  }
}

void SmartModelEditor::doUpdateVisual(const std::vector<mdl::EntityNodeBase*>& nodes)
{
  // The folder list is loaded lazily here too, since the game filesystem may not be ready
  // when the editor is first constructed.
  if (m_folderChoice->count() == 0)
  {
    reloadFolders();
  }

  // Open the picker on the folder of the prop's current model value, if any. If that
  // folder isn't listed (model outside models/, or a renamed folder), fall back to the
  // first folder so the grid shows a valid folder rather than a stale, unrelated one.
  const auto value = mdl::selectPropertyValue(propertyKey(), nodes);
  if (!value.empty() && m_folderChoice->count() > 0)
  {
    const auto folder = std::filesystem::path{value}.parent_path().generic_string();
    auto idx = m_folderChoice->findData(QString::fromStdString(folder));
    if (idx < 0)
    {
      idx = 0;
    }

    const auto blocker = QSignalBlocker{m_folderChoice};
    m_folderChoice->setCurrentIndex(idx);
    m_view->setRecursive(false);
    m_view->setFolder(m_folderChoice->currentData().toString().toStdString());
  }
}

} // namespace tb::ui
