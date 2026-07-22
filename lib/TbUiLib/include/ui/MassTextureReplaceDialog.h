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

#include <QDialog>

#include "NotifierConnection.h"

#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QPushButton;
class QSortFilterProxyModel;
class QTableView;

namespace tb::gl
{
class Material;
} // namespace tb::gl

namespace tb::ui
{
class AppController;
class MapDocument;
class MapWindow;
class MassTextureReplaceModel;
class MaterialBrowser;

/**
 * Hammer-style batch texture replace: a floating, non-modal window that lists every texture
 * used in the map, its source wad/folder, and a usage count, and lets the user queue a
 * replacement per texture (type it, click the embedded picker, or bulk auto-match against a
 * target wad with near-match fallback) then apply them all in a single undo step. Owned by
 * MapWindow as a QPointer member; sibling to the single-swap ReplaceMaterialDialog.
 */
class MassTextureReplaceDialog : public QDialog
{
  Q_OBJECT
public:
  MassTextureReplaceDialog(
    MapWindow& mapWindow,
    AppController& appController,
    MapDocument& document,
    QWidget* parent = nullptr);
  ~MassTextureReplaceDialog() override;

private:
  void createGui(AppController& appController);
  void connectObservers();

  void scheduleRefresh();
  void refreshNow();
  void refreshTargetCombo();
  void updateButtonState();

  std::vector<int> selectedSourceRows() const;
  std::vector<std::string> candidateNames() const;

  void pickerSelected(const gl::Material* material);
  void autoFill();
  void suggestSelected();
  void selectFacesForRow();
  void replaceAll();
  void replaceSelected();
  void applyRows(const std::vector<int>& modelRows);

  MapWindow& m_mapWindow;
  MapDocument& m_document;

  MassTextureReplaceModel* m_model = nullptr;
  QSortFilterProxyModel* m_proxy = nullptr;
  QTableView* m_table = nullptr;
  MaterialBrowser* m_picker = nullptr;

  QLineEdit* m_filterBox = nullptr;
  QCheckBox* m_selectionScopeCheck = nullptr;
  QCheckBox* m_usedOnlyCheck = nullptr;
  QComboBox* m_targetCombo = nullptr;

  QPushButton* m_autoFillButton = nullptr;
  QPushButton* m_suggestButton = nullptr;
  QPushButton* m_selectFacesButton = nullptr;
  QPushButton* m_replaceSelectedButton = nullptr;
  QPushButton* m_replaceAllButton = nullptr;

  bool m_refreshScheduled = false;
  NotifierConnection m_notifierConnection;
};

} // namespace tb::ui
