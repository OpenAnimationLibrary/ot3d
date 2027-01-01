#pragma once

#include "tgeometry.h"

class QMimeData;
class QString;

namespace PrimitiveLibrary {
// Shared library model placement for regular and generated MDL assets.
QString modelsFolder();
bool canLoadModel();
bool loadModel(const QString &path, int row);
bool isDrag(const QMimeData *mime);
bool canDrop(const QMimeData *mime);
bool drop(const QMimeData *mime, const TPointD &position, bool bypassSnap);
}  // namespace PrimitiveLibrary
