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

#include <QAbstractTableModel>

#include <string>
#include <vector>

namespace tb::ui
{
class MapDocument;

/**
 * One row per texture (material name) used in the map, for the Batch Replace Textures
 * dialog. Each row carries its source collection (wad/folder), a usage count in the current
 * scope, and an optional queued replacement name (empty = leave unchanged). The list is
 * rebuilt via begin/endResetModel, but queued replacements are carried across a rebuild by
 * name so a live refresh never discards the user's pending edits.
 */
class MassTextureReplaceModel : public QAbstractTableModel
{
  Q_OBJECT
public:
  enum Column
  {
    ColumnTexture = 0,
    ColumnSource = 1,
    ColumnUses = 2,
    ColumnReplacement = 3,
    ColumnCount = 4
  };

  struct Row
  {
    std::string name;        // material name the faces reference
    std::string source;      // collection name (wad/folder), empty when missing
    std::size_t uses = 0;    // face count in the current scope
    bool missing = false;    // no resolved material (not in any loaded collection)
    std::string replacement; // queued replacement (empty = leave unchanged)
    bool nearMatch = false;  // replacement was auto-filled by a fuzzy match
  };

  explicit MassTextureReplaceModel(MapDocument& document, QObject* parent = nullptr);

  /**
   * Rebuild the row list from the map. selectionScope == true tallies only the current face
   * selection; false tallies the whole map. Pending replacements are preserved by name.
   */
  void updateFromMap(bool selectionScope);

  const std::vector<Row>& rows() const;
  const Row* rowAt(int row) const;

  void setReplacement(int row, const std::string& replacement, bool nearMatch);

  int rowCount(const QModelIndex& parent = QModelIndex{}) const override;
  int columnCount(const QModelIndex& parent = QModelIndex{}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  bool setData(const QModelIndex& index, const QVariant& value, int role) override;
  Qt::ItemFlags flags(const QModelIndex& index) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
  MapDocument& m_document;
  std::vector<Row> m_rows;
};

} // namespace tb::ui
