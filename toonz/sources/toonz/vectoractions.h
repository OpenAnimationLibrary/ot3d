// SPDX-License-Identifier: BSD-3-Clause
#pragma once

class QWidget;
class TSceneHandle;
class TXsheetHandle;
class TColumnHandle;
class TFrameHandle;
class TXshLevelHandle;
class TXshLevelColumn;
class TXsheet;

// Keep the widget usable without a live Viewer. The dock supplies the same
// commands as the Xsheet and the native test drives the rest offscreen.
struct VectorActionsHandles {
  TSceneHandle *scene;
  TXsheetHandle *sheet;
  TColumnHandle *column;
  TFrameHandle *frame;
  TXshLevelHandle *level;
  void (*menu)(QWidget *, TXsheet *, int row, int column);
  void (*settings)(TXshLevelColumn *, QWidget *);
  void (*create)(TXshLevelColumn *, int row, QWidget *);
  void (*editPoints)();
};

QWidget *createVectorActions(QWidget *parent,
                             const VectorActionsHandles &handles);
