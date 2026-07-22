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

#include "ui/MassTextureReplaceDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include "gl/Material.h"
#include "gl/MaterialCollection.h"
#include "gl/MaterialManager.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushFaceAttributes.h"
#include "mdl/BrushFaceHandle.h"
#include "mdl/BrushNode.h"
#include "mdl/Map.h"
#include "mdl/Map_Brushes.h"
#include "mdl/Map_Selection.h"
#include "mdl/NodeQueries.h"
#include "mdl/PushSelection.h"
#include "mdl/Selection.h"
#include "mdl/Transaction.h"
#include "mdl/UpdateBrushFaceAttributes.h"
#include "mdl/WorldNode.h"
#include "ui/MapDocument.h"
#include "ui/MapWindow.h"
#include "ui/MassTextureReplaceModel.h"
#include "ui/MaterialBrowser.h"

#include "kd/string_compare.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <limits>
#include <optional>
#include <string_view>

namespace tb::ui
{
namespace
{

std::string toLower(const std::string_view s)
{
  auto result = std::string{};
  result.reserve(s.size());
  for (const auto c : s)
  {
    result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  return result;
}

// A comparison key: drop any directory prefix and a leading special char (+ * { -) that
// Quake uses for animated/toggling/liquid textures, then lowercase, so
// "textures/base/+0button" compares equal to "oldwad/button".
std::string baseKey(std::string_view name)
{
  if (const auto slash = name.find_last_of("/\\"); slash != std::string_view::npos)
  {
    name = name.substr(slash + 1);
  }
  while (!name.empty()
         && (name.front() == '+' || name.front() == '*' || name.front() == '{'
             || name.front() == '-'))
  {
    name.remove_prefix(1);
  }
  return toLower(name);
}

std::size_t editDistance(const std::string_view a, const std::string_view b)
{
  const auto n = a.size();
  const auto m = b.size();
  if (n == 0)
  {
    return m;
  }
  if (m == 0)
  {
    return n;
  }

  auto prev = std::vector<std::size_t>(m + 1);
  auto curr = std::vector<std::size_t>(m + 1);
  for (std::size_t j = 0; j <= m; ++j)
  {
    prev[j] = j;
  }
  for (std::size_t i = 1; i <= n; ++i)
  {
    curr[0] = i;
    for (std::size_t j = 1; j <= m; ++j)
    {
      const auto cost = a[i - 1] == b[j - 1] ? std::size_t{0} : std::size_t{1};
      curr[j] = std::min({prev[j] + 1, curr[j - 1] + 1, prev[j - 1] + cost});
    }
    std::swap(prev, curr);
  }
  return prev[m];
}

// Best candidate for `subject` among `candidates`. An exact basename match wins; otherwise
// the lowest edit distance within a size-scaled threshold. `outNear` is set true when the
// result came from the fuzzy fallback (so the UI can flag it for review).
std::optional<std::string> bestMatch(
  const std::string_view subject,
  const std::vector<std::string>& candidates,
  bool& outNear)
{
  const auto subjectBase = baseKey(subject);
  if (subjectBase.empty())
  {
    return std::nullopt;
  }

  const std::string* bestExact = nullptr;
  const std::string* best = nullptr;
  auto bestDist = std::numeric_limits<std::size_t>::max();

  for (const auto& candidate : candidates)
  {
    if (kdl::ci::str_is_equal(candidate, subject))
    {
      continue; // identical to the subject -- nothing to replace
    }
    const auto candidateBase = baseKey(candidate);
    if (candidateBase.empty())
    {
      continue;
    }
    if (candidateBase == subjectBase)
    {
      bestExact = &candidate;
      break;
    }
    if (const auto d = editDistance(subjectBase, candidateBase); d < bestDist)
    {
      bestDist = d;
      best = &candidate;
    }
  }

  if (bestExact)
  {
    outNear = false;
    return *bestExact;
  }

  const auto maxDist =
    std::max<std::size_t>(1, std::min<std::size_t>(4, subjectBase.size() / 3));
  if (best && bestDist <= maxDist)
  {
    outNear = true;
    return *best;
  }
  return std::nullopt;
}

} // namespace

MassTextureReplaceDialog::MassTextureReplaceDialog(
  MapWindow& mapWindow,
  AppController& appController,
  MapDocument& document,
  QWidget* parent)
  : QDialog{parent}
  , m_mapWindow{mapWindow}
  , m_document{document}
{
  setWindowTitle(tr("Batch Replace Textures"));
  createGui(appController);
  connectObservers();
  refreshNow();
  resize(880, 560);
}

MassTextureReplaceDialog::~MassTextureReplaceDialog() = default;

void MassTextureReplaceDialog::createGui(AppController& appController)
{
  m_model = new MassTextureReplaceModel{m_document, this};
  m_proxy = new QSortFilterProxyModel{this};
  m_proxy->setSourceModel(m_model);
  m_proxy->setFilterKeyColumn(MassTextureReplaceModel::ColumnTexture);
  m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);

  m_table = new QTableView{};
  m_table->setModel(m_proxy);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_table->setSortingEnabled(true);
  m_table->verticalHeader()->setVisible(false);
  auto* header = m_table->horizontalHeader();
  header->setSectionResizeMode(
    MassTextureReplaceModel::ColumnTexture, QHeaderView::ResizeToContents);
  header->setSectionResizeMode(
    MassTextureReplaceModel::ColumnSource, QHeaderView::ResizeToContents);
  header->setSectionResizeMode(
    MassTextureReplaceModel::ColumnUses, QHeaderView::ResizeToContents);
  header->setSectionResizeMode(
    MassTextureReplaceModel::ColumnReplacement, QHeaderView::Stretch);
  m_table->sortByColumn(MassTextureReplaceModel::ColumnTexture, Qt::AscendingOrder);

  connect(
    m_table->selectionModel(),
    &QItemSelectionModel::selectionChanged,
    this,
    [this](const QItemSelection&, const QItemSelection&) { updateButtonState(); });

  m_picker = new MaterialBrowser{appController, m_document};
  m_picker->setSelectedMaterial(nullptr);
  connect(
    m_picker,
    &MaterialBrowser::materialSelected,
    this,
    &MassTextureReplaceDialog::pickerSelected);

  // top row: filter + scope
  m_filterBox = new QLineEdit{};
  m_filterBox->setPlaceholderText(tr("Filter textures..."));
  m_filterBox->setClearButtonEnabled(true);
  connect(m_filterBox, &QLineEdit::textChanged, this, [this](const QString& text) {
    m_proxy->setFilterFixedString(text);
  });

  m_selectionScopeCheck = new QCheckBox{tr("Current selection only")};
  connect(m_selectionScopeCheck, &QCheckBox::toggled, this, [this](bool) { refreshNow(); });

  auto* topRow = new QHBoxLayout{};
  topRow->addWidget(new QLabel{tr("Filter:")});
  topRow->addWidget(m_filterBox, 1);
  topRow->addWidget(m_selectionScopeCheck);

  // match row: target collection + auto-fill/suggest
  m_targetCombo = new QComboBox{};
  connect(m_targetCombo, &QComboBox::currentIndexChanged, this, [this](int) {
    const auto data = m_targetCombo->currentData().toString();
    if (data.isEmpty())
    {
      m_picker->setScopeCollection(std::nullopt);
    }
    else
    {
      m_picker->setScopeCollection(std::filesystem::path{data.toStdString()});
    }
  });

  m_autoFillButton = new QPushButton{tr("Auto-fill from target")};
  m_autoFillButton->setToolTip(
    tr("Match every used texture to the target wad/folder by name (exact, then near)."));
  m_suggestButton = new QPushButton{tr("Suggest for selected")};
  connect(m_autoFillButton, &QPushButton::clicked, this, &MassTextureReplaceDialog::autoFill);
  connect(
    m_suggestButton, &QPushButton::clicked, this, &MassTextureReplaceDialog::suggestSelected);

  auto* matchRow = new QHBoxLayout{};
  matchRow->addWidget(new QLabel{tr("Target wad/folder:")});
  matchRow->addWidget(m_targetCombo, 1);
  matchRow->addWidget(m_autoFillButton);
  matchRow->addWidget(m_suggestButton);

  // center: table | picker
  m_usedOnlyCheck = new QCheckBox{tr("Used in map only")};
  connect(m_usedOnlyCheck, &QCheckBox::toggled, this, [this](bool on) {
    m_picker->setHideUnused(on);
  });

  auto* pickerLayout = new QVBoxLayout{};
  pickerLayout->addWidget(
    new QLabel{tr("Replacement picker (click sets the selected rows):")});
  pickerLayout->addWidget(m_usedOnlyCheck);
  pickerLayout->addWidget(m_picker, 1);
  auto* pickerWidget = new QWidget{};
  pickerWidget->setLayout(pickerLayout);

  auto* splitter = new QSplitter{Qt::Horizontal};
  splitter->addWidget(m_table);
  splitter->addWidget(pickerWidget);
  splitter->setStretchFactor(0, 3);
  splitter->setStretchFactor(1, 2);

  // bottom: actions
  m_selectFacesButton = new QPushButton{tr("Select faces")};
  m_selectFacesButton->setToolTip(tr("Select every face using the highlighted texture."));
  m_replaceSelectedButton = new QPushButton{tr("Replace selected")};
  m_replaceAllButton = new QPushButton{tr("Replace all")};
  auto* closeButton = new QPushButton{tr("Close")};
  connect(
    m_selectFacesButton,
    &QPushButton::clicked,
    this,
    &MassTextureReplaceDialog::selectFacesForRow);
  connect(
    m_replaceSelectedButton,
    &QPushButton::clicked,
    this,
    &MassTextureReplaceDialog::replaceSelected);
  connect(
    m_replaceAllButton, &QPushButton::clicked, this, &MassTextureReplaceDialog::replaceAll);
  connect(closeButton, &QPushButton::clicked, this, &QDialog::close);

  auto* buttonRow = new QHBoxLayout{};
  buttonRow->addWidget(m_selectFacesButton);
  buttonRow->addStretch(1);
  buttonRow->addWidget(m_replaceSelectedButton);
  buttonRow->addWidget(m_replaceAllButton);
  buttonRow->addWidget(closeButton);

  auto* mainLayout = new QVBoxLayout{};
  mainLayout->addLayout(topRow);
  mainLayout->addLayout(matchRow);
  mainLayout->addWidget(splitter, 1);
  mainLayout->addLayout(buttonRow);
  setLayout(mainLayout);
}

void MassTextureReplaceDialog::connectObservers()
{
  m_notifierConnection +=
    m_document.documentWasLoadedNotifier.connect([this]() { scheduleRefresh(); });
  m_notifierConnection +=
    m_document.documentDidChangeNotifier.connect([this]() { scheduleRefresh(); });
  m_notifierConnection += m_document.nodesWereAddedNotifier.connect(
    [this](const std::vector<mdl::Node*>&) { scheduleRefresh(); });
  m_notifierConnection += m_document.nodesWereRemovedNotifier.connect(
    [this](const std::vector<mdl::Node*>&) { scheduleRefresh(); });
  m_notifierConnection += m_document.nodesDidChangeNotifier.connect(
    [this](const std::vector<mdl::Node*>&) { scheduleRefresh(); });
  // selection changes only affect the table when it is scoped to the selection
  m_notifierConnection += m_document.selectionDidChangeNotifier.connect(
    [this](const mdl::SelectionChange&) {
      if (m_selectionScopeCheck->isChecked())
      {
        scheduleRefresh();
      }
    });
}

void MassTextureReplaceDialog::scheduleRefresh()
{
  // Coalesce the burst of notifiers a single edit fires into one rebuild, run after the
  // current command finishes so node pointers are valid when refreshNow() reads them.
  if (m_refreshScheduled)
  {
    return;
  }
  m_refreshScheduled = true;
  QTimer::singleShot(0, this, [this]() {
    m_refreshScheduled = false;
    refreshNow();
  });
}

void MassTextureReplaceDialog::refreshNow()
{
  m_model->updateFromMap(m_selectionScopeCheck->isChecked());
  refreshTargetCombo();
  updateButtonState();
}

void MassTextureReplaceDialog::refreshTargetCombo()
{
  const auto previous = m_targetCombo->currentData().toString();

  const auto blocker = QSignalBlocker{m_targetCombo};
  m_targetCombo->clear();
  m_targetCombo->addItem(tr("(any collection)"), QString{});
  for (const auto& collection : m_document.map().materialManager().collections())
  {
    const auto& path = collection.path();
    const auto full = QString::fromStdString(path.generic_string());
    auto label = QString::fromStdString(path.filename().generic_string());
    if (label.isEmpty())
    {
      label = full;
    }
    m_targetCombo->addItem(label, full);
  }

  const auto restored = previous.isEmpty() ? 0 : m_targetCombo->findData(previous);
  m_targetCombo->setCurrentIndex(restored < 0 ? 0 : restored);
}

void MassTextureReplaceDialog::updateButtonState()
{
  const auto hasSelection = m_table->selectionModel()->hasSelection();
  m_suggestButton->setEnabled(hasSelection);
  m_selectFacesButton->setEnabled(hasSelection);
  m_replaceSelectedButton->setEnabled(hasSelection);
  m_replaceAllButton->setEnabled(m_model->rowCount() > 0);
}

std::vector<int> MassTextureReplaceDialog::selectedSourceRows() const
{
  auto result = std::vector<int>{};
  const auto rows = m_table->selectionModel()->selectedRows();
  result.reserve(static_cast<size_t>(rows.size()));
  for (const auto& proxyIndex : rows)
  {
    result.push_back(m_proxy->mapToSource(proxyIndex).row());
  }
  return result;
}

std::vector<std::string> MassTextureReplaceDialog::candidateNames() const
{
  const auto& manager = m_document.map().materialManager();
  const auto target = m_targetCombo->currentData().toString();

  auto names = std::vector<std::string>{};
  if (target.isEmpty())
  {
    for (const auto* material : manager.materials())
    {
      names.push_back(material->name());
    }
  }
  else
  {
    const auto targetPath = std::filesystem::path{target.toStdString()};
    for (const auto& collection : manager.collections())
    {
      if (collection.path() == targetPath)
      {
        for (const auto& material : collection.materials())
        {
          names.push_back(material.name());
        }
        break;
      }
    }
  }
  return names;
}

void MassTextureReplaceDialog::pickerSelected(const gl::Material* material)
{
  if (!material)
  {
    return;
  }
  const auto rows = selectedSourceRows();
  for (const auto row : rows)
  {
    m_model->setReplacement(row, material->name(), false);
  }
}

void MassTextureReplaceDialog::autoFill()
{
  const auto candidates = candidateNames();
  if (candidates.empty())
  {
    QMessageBox::information(
      this,
      tr("Batch Replace Textures"),
      tr("The target collection has no textures to match against."));
    return;
  }

  auto filled = std::size_t{0};
  const auto& rows = m_model->rows();
  for (int r = 0; r < static_cast<int>(rows.size()); ++r)
  {
    auto near = false;
    if (auto match = bestMatch(rows[static_cast<size_t>(r)].name, candidates, near))
    {
      m_model->setReplacement(r, *match, near);
      ++filled;
    }
  }

  QMessageBox::information(
    this,
    tr("Batch Replace Textures"),
    tr("Auto-filled %1 of %2 textures. Review the highlighted near matches, then Replace "
       "all.")
      .arg(static_cast<qulonglong>(filled))
      .arg(static_cast<qulonglong>(rows.size())));
}

void MassTextureReplaceDialog::suggestSelected()
{
  const auto candidates = candidateNames();
  if (candidates.empty())
  {
    return;
  }
  for (const auto r : selectedSourceRows())
  {
    if (const auto* row = m_model->rowAt(r))
    {
      auto near = false;
      if (auto match = bestMatch(row->name, candidates, near))
      {
        m_model->setReplacement(r, *match, near);
      }
    }
  }
}

void MassTextureReplaceDialog::selectFacesForRow()
{
  const auto rows = selectedSourceRows();
  if (rows.empty())
  {
    return;
  }
  if (const auto* row = m_model->rowAt(rows.front()))
  {
    mdl::selectBrushFacesWithMaterial(m_document.map(), row->name);
  }
}

void MassTextureReplaceDialog::replaceAll()
{
  auto rows = std::vector<int>{};
  rows.reserve(m_model->rows().size());
  for (int r = 0; r < static_cast<int>(m_model->rows().size()); ++r)
  {
    rows.push_back(r);
  }
  applyRows(rows);
}

void MassTextureReplaceDialog::replaceSelected()
{
  applyRows(selectedSourceRows());
}

void MassTextureReplaceDialog::applyRows(const std::vector<int>& modelRows)
{
  auto& map = m_document.map();

  const auto selectionScope = m_selectionScopeCheck->isChecked();
  auto scoped = std::vector<mdl::BrushFaceHandle>{};
  if (selectionScope)
  {
    scoped = map.selection().allBrushFaces();
  }
  else
  {
    scoped = mdl::collectBrushFaces(std::vector<mdl::Node*>{&map.worldNode()});
  }

  struct Job
  {
    std::string replacement;
    std::vector<mdl::BrushFaceHandle> faces;
  };

  // Snapshot each subject's faces up front (by original material name) so a chain like
  // A->B, B->C never cascades: each face belongs to exactly one subject snapshot.
  auto jobs = std::vector<Job>{};
  for (const auto r : modelRows)
  {
    const auto* row = m_model->rowAt(r);
    if (!row || row->replacement.empty()
        || kdl::ci::str_is_equal(row->replacement, row->name))
    {
      continue;
    }
    auto job = Job{};
    job.replacement = row->replacement;
    for (const auto& handle : scoped)
    {
      if (kdl::ci::str_is_equal(handle.face().attributes().materialName(), row->name))
      {
        job.faces.push_back(handle);
      }
    }
    if (!job.faces.empty())
    {
      jobs.push_back(std::move(job));
    }
  }

  if (jobs.empty())
  {
    QMessageBox::information(
      this,
      tr("Batch Replace Textures"),
      tr("No pending replacements to apply."));
    return;
  }

  auto totalFaces = std::size_t{0};
  {
    // PushSelection (declared first, destroyed last) restores the user's selection after
    // the transaction commits, matching ReplaceMaterialDialog.
    const auto pushSelection = mdl::PushSelection{map};
    auto transaction = mdl::Transaction{map, "Batch Replace Textures"};
    for (const auto& job : jobs)
    {
      mdl::deselectAll(map);
      mdl::selectBrushFaces(map, job.faces);
      if (!mdl::setBrushFaceAttributes(map, {.materialName = job.replacement}))
      {
        transaction.cancel();
        QMessageBox::warning(
          this,
          tr("Batch Replace Textures"),
          tr("Failed to apply the replacements."));
        return;
      }
      totalFaces += job.faces.size();
    }
    if (!transaction.commit())
    {
      QMessageBox::warning(
        this,
        tr("Batch Replace Textures"),
        tr("Failed to commit the replacements."));
      return;
    }
  }

  QMessageBox::information(
    this,
    tr("Batch Replace Textures"),
    tr("Replaced %1 textures on %2 faces.")
      .arg(static_cast<qulonglong>(jobs.size()))
      .arg(static_cast<qulonglong>(totalFaces)));
  refreshNow();
}

} // namespace tb::ui
