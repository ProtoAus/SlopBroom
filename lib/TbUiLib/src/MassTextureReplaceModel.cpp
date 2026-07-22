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

#include "ui/MassTextureReplaceModel.h"

#include <QBrush>
#include <QColor>
#include <QFont>

#include "gl/Material.h"
#include "gl/MaterialManager.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushFaceAttributes.h"
#include "mdl/BrushFaceHandle.h"
#include "mdl/BrushNode.h"
#include "mdl/Map.h"
#include "mdl/NodeQueries.h"
#include "mdl/Selection.h"
#include "mdl/WorldNode.h"
#include "ui/MapDocument.h"

#include <map>
#include <unordered_map>
#include <utility>

namespace tb::ui
{

MassTextureReplaceModel::MassTextureReplaceModel(MapDocument& document, QObject* parent)
  : QAbstractTableModel{parent}
  , m_document{document}
{
}

void MassTextureReplaceModel::updateFromMap(const bool selectionScope)
{
  // Carry pending replacements across the rebuild so a live refresh (triggered by an
  // unrelated map edit) never discards the user's queued edits.
  auto pending = std::unordered_map<std::string, std::pair<std::string, bool>>{};
  for (const auto& row : m_rows)
  {
    if (!row.replacement.empty())
    {
      pending.emplace(row.name, std::pair{row.replacement, row.nearMatch});
    }
  }

  beginResetModel();
  m_rows.clear();

  auto& map = m_document.map();

  auto faces = std::vector<mdl::BrushFaceHandle>{};
  if (selectionScope)
  {
    faces = map.selection().allBrushFaces();
  }
  else
  {
    faces = mdl::collectBrushFaces(std::vector<mdl::Node*>{&map.worldNode()});
  }

  // std::map keeps the rows sorted by texture name for a stable initial order.
  auto counts = std::map<std::string, std::size_t>{};
  for (const auto& handle : faces)
  {
    const auto& name = handle.face().attributes().materialName();
    if (name == mdl::BrushFaceAttributes::NoMaterialName)
    {
      continue;
    }
    ++counts[name];
  }

  const auto& manager = map.materialManager();
  m_rows.reserve(counts.size());
  for (const auto& [name, uses] : counts)
  {
    auto row = Row{};
    row.name = name;
    row.uses = uses;

    const auto* material = manager.material(name);
    row.missing = material == nullptr;
    row.source = material ? material->collectionName() : std::string{};

    if (const auto it = pending.find(name); it != pending.end())
    {
      row.replacement = it->second.first;
      row.nearMatch = it->second.second;
    }

    m_rows.push_back(std::move(row));
  }

  endResetModel();
}

const std::vector<MassTextureReplaceModel::Row>& MassTextureReplaceModel::rows() const
{
  return m_rows;
}

const MassTextureReplaceModel::Row* MassTextureReplaceModel::rowAt(const int row) const
{
  return (row >= 0 && row < static_cast<int>(m_rows.size()))
           ? &m_rows[static_cast<size_t>(row)]
           : nullptr;
}

void MassTextureReplaceModel::setReplacement(
  const int row, const std::string& replacement, const bool nearMatch)
{
  if (row < 0 || row >= static_cast<int>(m_rows.size()))
  {
    return;
  }
  auto& r = m_rows[static_cast<size_t>(row)];
  r.replacement = replacement;
  r.nearMatch = nearMatch;
  const auto idx = index(row, ColumnReplacement);
  emit dataChanged(idx, idx);
}

int MassTextureReplaceModel::rowCount(const QModelIndex& parent) const
{
  return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

int MassTextureReplaceModel::columnCount(const QModelIndex& parent) const
{
  return parent.isValid() ? 0 : ColumnCount;
}

QVariant MassTextureReplaceModel::data(const QModelIndex& index, const int role) const
{
  const auto* row = rowAt(index.row());
  if (!row)
  {
    return QVariant{};
  }

  if (role == Qt::DisplayRole || role == Qt::EditRole)
  {
    switch (index.column())
    {
    case ColumnTexture:
      return QString::fromStdString(row->name);
    case ColumnSource:
      return row->missing ? tr("(missing)") : QString::fromStdString(row->source);
    case ColumnUses:
      return static_cast<qulonglong>(row->uses);
    case ColumnReplacement:
      return QString::fromStdString(row->replacement);
    default:
      return QVariant{};
    }
  }

  // missing (unresolved) textures are highlighted so they stand out as replacement targets
  if (
    role == Qt::ForegroundRole && row->missing && index.column() != ColumnReplacement)
  {
    return QBrush{QColor{200, 80, 80}};
  }

  const auto isReplacementHint =
    index.column() == ColumnReplacement && row->nearMatch && !row->replacement.empty();
  if (role == Qt::FontRole && isReplacementHint)
  {
    auto font = QFont{};
    font.setItalic(true);
    return font;
  }
  if (role == Qt::ToolTipRole && isReplacementHint)
  {
    return tr("Suggested near match — review before replacing.");
  }

  return QVariant{};
}

bool MassTextureReplaceModel::setData(
  const QModelIndex& index, const QVariant& value, const int role)
{
  if (role != Qt::EditRole || index.column() != ColumnReplacement)
  {
    return false;
  }
  if (index.row() < 0 || index.row() >= static_cast<int>(m_rows.size()))
  {
    return false;
  }
  auto& row = m_rows[static_cast<size_t>(index.row())];
  row.replacement = value.toString().toStdString();
  row.nearMatch = false;
  emit dataChanged(index, index);
  return true;
}

Qt::ItemFlags MassTextureReplaceModel::flags(const QModelIndex& index) const
{
  auto f = QAbstractTableModel::flags(index);
  if (index.column() == ColumnReplacement)
  {
    f |= Qt::ItemIsEditable;
  }
  return f;
}

QVariant MassTextureReplaceModel::headerData(
  const int section, const Qt::Orientation orientation, const int role) const
{
  if (role != Qt::DisplayRole || orientation != Qt::Horizontal)
  {
    return QVariant{};
  }
  switch (section)
  {
  case ColumnTexture:
    return tr("Texture");
  case ColumnSource:
    return tr("From");
  case ColumnUses:
    return tr("Uses");
  case ColumnReplacement:
    return tr("Replace with");
  default:
    return QVariant{};
  }
}

} // namespace tb::ui
