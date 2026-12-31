// SPDX-License-Identifier: BSD-3-Clause
#include "../../toonz/decalmanager.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tpalettehandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshamlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshglblevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "trasterimage.h"
#include "tundo.h"

#include <QApplication>
#include <QComboBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTreeWidget>
#include <memory>
#include <stdexcept>

namespace {
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}
template <class T>
T *control(QWidget &widget, const char *name) {
  auto *item = widget.findChild<T *>(name);
  require(item, name);
  return item;
}
}  // namespace

// Drive the same widget as the docked panel, with no TApp or 3D Viewer.
void checkDecalManager() {
  ToonzScene scene;
  TSceneHandle scenes;
  TXsheetHandle sheets;
  TFrameHandle frames;
  TColumnHandle columns;
  TXshLevelHandle levels;
  TPaletteHandle palettes;
  auto *sheet = scene.getTopXsheet();
  scenes.setScene(&scene);
  sheets.setXsheet(sheet);
  columns.setColumnIndex(1);
  frames.setFrame(0);
  TXshSimpleLevelP art = new TXshSimpleLevel(L"Stripes");
  art->setScene(&scene);
  art->setType(OVL_XSHLEVEL);
  art->setPath(TFilePath("stripes..png"), true);
  TRaster32P pixels(8, 8);
  pixels->fill(TPixel32::Red);
  art->setFrame(4, TRasterImageP(pixels));
  const TXshCell stripes(art.getPointer(), 4);
  require(sheet->setCell(0, 0, TXshCell(new TXshAMLevel(L"Body"), 1)) &&
              sheet->setCell(0, 1, TXshCell(new TXshGlbLevel(L"Door"), 1)) &&
              sheet->setCell(0, 2, stripes) && sheet->setCell(2, 3, stripes),
          "could not prepare the manager columns");
  auto *model = sheet->getColumn(1)->getLevelColumn();
  sheet->getColumn(2)->setCamstandVisible(false);
  auto *undo = TUndoManager::manager();
  undo->reset();
  std::unique_ptr<QWidget> panel(createDecalManager(
      nullptr, {&scenes, &sheets, &columns, &frames, &levels, &palettes}));
  panel->resize(400, 520);
  panel->show();
  QApplication::processEvents();
  auto *receiver = control<QComboBox>(*panel, "decalModel");
  auto *source   = control<QComboBox>(*panel, "decalSource");
  auto *list     = control<QTreeWidget>(*panel, "decalLayers");
  auto *add      = control<QPushButton>(*panel, "addDecal");
  auto *opacity  = control<QSpinBox>(*panel, "decalOpacity");
  auto *time     = control<QSpinBox>(*panel, "decalFrame");
  auto *timing   = control<QComboBox>(*panel, "decalTiming");
  require(receiver->count() == 2 && receiver->currentData().toInt() == 1 &&
              source->count() == 2 && add->isEnabled() &&
              !scenes.getDirtyFlag() && undo->getHistoryCount() == 0,
          "opening the panel edited the scene or selected the wrong columns");
  add->click();
  opacity->setValue(60);
  time->setValue(2);
  timing->setCurrentIndex(1);
  require(time->value() == 3,
          "fixed timing did not preserve the current source row");
  source->setCurrentIndex(1);
  control<QPushButton>(*panel, "relinkDecal")->click();
  frames.setFrame(7);
  QApplication::processEvents();
  const auto initial = model->getDecalLayers();
  require(scenes.getDirtyFlag() && initial.size() == 1 &&
              initial[0].opacity == 60 && initial[0].fixedRow == 2 &&
              initial[0].source.columnIndex(*sheet) == 3 &&
              list->topLevelItemCount() == 1 &&
              list->topLevelItem(0)->text(1).contains("Stripes"),
          "panel lost the fixed exposure or relink settings");
  source->setCurrentIndex(0);
  add->click();
  control<QPushButton>(*panel, "lowerDecal")->click();
  require(list->topLevelItemCount() == 2 &&
              model->getDecalLayers().front() == initial[0],
          "layer order changed unexpectedly");
  list->topLevelItem(1)->setCheckState(0, Qt::Unchecked);
  const auto stacked = model->getDecalLayers();
  require(stacked.size() == 2 && !stacked[1].enabled &&
              sheet->getColumn(0)->getLevelColumn()->getDecalLayers().empty(),
          "muting a layer changed another column");
  control<QPushButton>(*panel, "removeDecal")->click();
  require(model->getDecalLayers() == initial && undo->undo() &&
              model->getDecalLayers() == stacked && undo->redo() &&
              model->getDecalLayers() == initial,
          "undo or redo failed to restore the decal stack");
  columns.setColumnIndex(0);
  add->click();
  require(model->getDecalLayers() == initial,
          "stale model picker allowed an edit during a column switch");
  columns.setColumnIndex(1);
  model->lock(true);
  sheets.notifyXsheetChanged();
  QApplication::processEvents();
  require(!add->isEnabled() && !opacity->isEnabled(),
          "locked model still editable");
  columns.setColumnIndex(0);
  QApplication::processEvents();
  require(receiver->currentData().toInt() == 0 &&
              list->topLevelItemCount() == 0 && add->isEnabled(),
          "changing the model did not change the displayed stack");
  frames.setPlaying(true);
  add->click();
  require(sheet->getColumn(0)->getLevelColumn()->getDecalLayers().empty(),
          "playback allowed a stale panel edit");
  frames.setPlaying(false);
  undo->reset();
}
