// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include "toonz/decalsource.h"
#include <QImage>

namespace DecalPreview {

// Scene-thread, flat source art only. Do not retain images across edits.
// The first layer is drawn on top. Optional states use the same order,
// reporting Blank for muted or fully transparent layers.
QImage compose(const TXsheet &sheet, const DecalLayers &layers,
               double localFrame, const QSize &size,
               std::vector<DecalExposure::State> *states = nullptr);

}  // namespace DecalPreview
