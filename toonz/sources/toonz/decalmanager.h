// SPDX-License-Identifier: BSD-3-Clause
#pragma once

class QWidget;
class TSceneHandle;
class TXsheetHandle;
class TColumnHandle;
class TFrameHandle;
class TXshLevelHandle;
class TPaletteHandle;

// Application-owned handles. The same widget can be exercised in the
// offscreen regression without starting a Viewer or loading a model.
struct DecalManagerHandles {
  TSceneHandle *scene;
  TXsheetHandle *sheet;
  TColumnHandle *column;
  TFrameHandle *frame;
  TXshLevelHandle *level;
  TPaletteHandle *palette;
};

QWidget *createDecalManager(QWidget *parent,
                            const DecalManagerHandles &handles);
