// SPDX-License-Identifier: BSD-3-Clause
#include "../../toonz/vectoractions.h"
#include "toonz/levelset.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/vectoraction.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tundo.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QSpinBox>
#include <QTimer>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <memory>
#include <stdexcept>

namespace {
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}
}  // namespace

void checkVectorActions(const QTemporaryDir &temp) {
  ToonzScene scene;
  scene.setScenePath(TFilePath(temp.filePath("actions.tnz")));
  TSceneHandle scenes;
  TXsheetHandle sheets;
  TColumnHandle columns;
  TFrameHandle frames;
  TXshLevelHandle levels;
  auto *sheet = scene.getTopXsheet();
  scenes.setScene(&scene);
  sheets.setXsheet(sheet);
  columns.setColumnIndex(0);
  frames.setFrame(0);
  TXshSimpleLevelP level = new TXshSimpleLevel(L"Wave");
  level->setScene(&scene);
  level->setType(PLI_XSHLEVEL);
  level->setPath(TFilePath(temp.filePath("wave.pli")), true);
  level->setPalette(new TPalette);
  TVectorImageP drawing(new TVectorImage);
  drawing->addStroke(new TStroke({{0, 0, 1}, {5, 0, 1}, {10, 0, 1}}), false);
  drawing->getStroke(0)->setStyle(1);
  level->setFrame(1, drawing);
  levels.setLevel(level.getPointer());
  const TXshCell cell(level.getPointer(), 1);
  require(sheet->setCell(0, 0, cell) && sheet->setCell(2, 0, cell) &&
              sheet->setCell(3, 0, TXshCell(level.getPointer(), 2)) &&
              sheet->setCell(0, 1, cell),
          "could not prepare Vector Action exposures");
  auto *column = sheet->getColumn(0)->getLevelColumn();
  auto first   = VectorAction::forDrawing(drawing);
  auto second  = first;
  first.setKeys(0, {{{0, 0}, TPointD(5, 0)}});
  second.setKeys(0, {{{0, 0}, TPointD(12, 0)}});
  VectorActionBinding binding;
  binding.level = level.getPointer();
  binding.fid   = 1;
  binding.setLayers(
      {{TFilePath("A.vact"), 1, std::make_shared<VectorAction>(first)},
       {TFilePath("B.vact"), 1, std::make_shared<VectorAction>(second)}},
      1);
  binding.playback.mode = VectorActionMode::Replace;
  column->setVectorAction(binding);
  auto *undo = TUndoManager::manager();
  undo->reset();
  std::unique_ptr<QWidget> panel(createVectorActions(
      nullptr, {&scenes, &sheets, &columns, &frames, &levels,
                [](QWidget *, TXsheet *, int, int) {},
                [](TXshLevelColumn *, QWidget *) {},
                [](TXshLevelColumn *, int, QWidget *) {}, [] {}}));
  panel->show();
  QApplication::processEvents();
  auto *list  = panel->findChild<QTreeWidget *>("actionLayers");
  auto button = [&](const char *name) {
    auto *control = panel->findChild<QPushButton *>(name);
    require(control, name);
    return control;
  };
  require(list && list->topLevelItemCount() == 2 &&
              list->currentItem() == list->topLevelItem(1) &&
              !scenes.getDirtyFlag() && undo->getHistoryCount() == 0,
          "opening the panel changed the scene or layer selection");
  button("actionBase")->click();
  require(frames.isEditingLevel() && frames.getFid() == cell.m_frameId &&
              levels.getLevel() == cell.m_level.getPointer() &&
              !button("actionBake")->isEnabled() &&
              !button("actionCreate")->isEnabled(),
          "Edit Base did not isolate the source drawing");
  frames.setFid(2);
  require(!button("actionCurrent")->isEnabled(),
          "Edit Current Action accepted an unrelated drawing");
  frames.setFid(1);
  button("actionCurrent")->click();
  require(frames.isEditingScene() && frames.getFrame() == 0 &&
              !scenes.getDirtyFlag() && undo->getHistoryCount() == 0,
          "switching edit modes changed the pose or scene");
  list->setCurrentItem(list->topLevelItem(0));
  require(column->getVectorAction().activeIndex() == 0 &&
              column->getVectorAction().layers().front().path ==
                  TFilePath("A.vact"),
          "selection reordered the stack");
  button("actionDown")->click();
  require(column->getVectorAction().activeIndex() == 1 &&
              column->getVectorAction().layers().front().path ==
                  TFilePath("B.vact") &&
              undo->undo() && column->getVectorAction().activeIndex() == 0 &&
              undo->redo() && column->getVectorAction().activeIndex() == 1,
          "reorder or undo/redo lost the active layer");
  button("actionMute")->click();
  require(column->getVectorAction().playback.mute && undo->undo() &&
              !button("actionMute")->isChecked(),
          "mute did not follow undo");
  button("actionSolo")->click();
  require(column->getVectorAction().playback.solo && undo->undo() &&
              !button("actionSolo")->isChecked(),
          "solo did not follow undo");
  frames.setFrame(3);
  require(list->topLevelItemCount() == 0 && !button("actionBake")->isEnabled(),
          "another drawing enabled baking");
  columns.setColumnIndex(1);
  frames.setFrame(0);
  require(list->topLevelItemCount() == 0 && !button("actionMute")->isEnabled(),
          "another column inherited the stack");
  columns.setColumnIndex(0);
  column->lock(true);
  sheets.notifyXsheetChanged();
  require(!button("actionSettings")->isEnabled(),
          "locked column remained editable");
  column->lock(false);
  frames.setPlaying(true);
  require(!button("actionBake")->isEnabled(), "baking allowed during playback");
  frames.setPlaying(false);
  button("actionBake")->click();
  auto *bake = undo->getUndoItem(undo->getCurrentHistoryIndex());
  require(bake && bake->getSize() >=
                      int(2 * (sizeof(TVectorImage) + sizeof(TStroke)) +
                          3 * sizeof(TXshCell)),
          "bake omitted retained geometry from undo memory");
  auto *output = sheet->getColumn(2);
  require(output && !output->isCamstandVisible() &&
              !output->isPreviewVisible() &&
              !output->getLevelColumn()->getVectorAction().action &&
              sheet->getCell(1, 2).isEmpty() && sheet->getCell(3, 2).isEmpty(),
          "bake changed the composite or filled gaps or unrelated exposures");
  const auto start = sheet->getCell(0, 2);
  const auto end   = sheet->getCell(2, 2);
  const TVectorImageP held(start.getImage(false)), posed(end.getImage(false));
  require(
      start.getSimpleLevel() && start.getSimpleLevel() != level.getPointer() &&
          start.m_level == end.m_level && start.m_frameId == TFrameId(1) &&
          end.m_frameId == TFrameId(3) && held && posed &&
          held->getPalette() != drawing->getPalette() && held != drawing &&
          held->getStroke(0)->getControlPoint(0) == TThickPoint(0, 0, 1) &&
          posed->getStroke(0)->getControlPoint(0) == TThickPoint(17, 0, 1) &&
          drawing->getStroke(0)->getControlPoint(0) == TThickPoint(0, 0, 1),
      "bake aliased the source, lost timing or mixed the wrong order");
  auto *cast = scene.getLevelSet();
  require(undo->undo() && sheet->getColumnCount() == 2 &&
              !cast->hasLevel(start.m_level->getName()) && undo->redo() &&
              sheet->getCell(2, 2) == end &&
              cast->getLevel(start.m_level->getName()) ==
                  start.m_level.getPointer(),
          "undo/redo did not restore the same baked level");
  auto companion = [&](int first, int last, bool parent) {
    auto *create = button("actionArtwork");
    require(create->isEnabled(), "artwork button unavailable");
    QTimer::singleShot(0, panel.get(), [=, owner = panel.get()] {
      auto *dialog = owner->findChild<QDialog *>("companionDialog");
      if (!dialog) return;
      auto *start  = dialog->findChild<QSpinBox *>("artworkStart");
      auto *end    = dialog->findChild<QSpinBox *>("artworkEnd");
      auto *follow = dialog->findChild<QCheckBox *>("artworkFollow");
      if (!start || !end || !follow) return dialog->reject();
      start->setValue(first);
      end->setValue(last);
      follow->setChecked(parent);
      dialog->accept();
    });
    create->click();
  };
  companion(2, 2, true);
  require(sheet->getColumnCount() == 3, "blank range created artwork");
  companion(1, 3, true);
  const auto artwork = sheet->getCell(0, 3);
  const TVectorImageP blank(artwork.getImage(false));
  const auto id = TStageObjectId::ColumnId(3);
  require(
      blank && blank->getStrokeCount() == 0 &&
          blank->getPalette() != drawing->getPalette() &&
          columns.getColumnIndex() == 3 && sheet->getCell(1, 3).isEmpty() &&
          sheet->getCell(2, 3) == artwork && sheet->getCell(3, 3).isEmpty() &&
          sheet->getStageObject(id)->getParent() ==
              TStageObjectId::ColumnId(0) &&
          !sheet->getColumn(3)->getLevelColumn()->getVectorAction().action &&
          sheet->getColumn(3)->isPreviewVisible() &&
          sheet->getColumn(3)->isCamstandVisible(),
      "companion did not preserve gaps, parent or independent art");
  require(undo->undo() && columns.getColumnIndex() == 0 &&
              sheet->getColumnCount() == 3 && undo->redo() &&
              sheet->getCell(2, 3) == artwork &&
              sheet->getStageObject(id)->getParent() ==
                  TStageObjectId::ColumnId(0) &&
              undo->undo(),
          "companion undo or redo lost its drawing or parent");
  companion(3, 3, false);
  require(sheet->getCell(0, 3).isEmpty() && !sheet->getCell(2, 3).isEmpty() &&
              frames.getFrame() == 2 &&
              sheet->getStageObject(id)->getParent() == TStageObjectId::TableId,
          "single-frame or unparented companion ignored its settings");
  undo->reset();
}
