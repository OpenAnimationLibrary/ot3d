// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "toonz/txsheet.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"
#include "tfx.h"
#include <QString>
#include <QSet>
#include <vector>
#include <stdexcept>

namespace exrrender {
struct Pass {
  QString name;
  TFxP root;
  bool raw;
};

struct Plan {
  std::vector<Pass> passes{{QString(), TFxP(), false}};
  QSet<QString> names;

  void add(QString name, TFx *root, bool raw = false) {
    name = name.trimmed();
    if (!root || name.isEmpty() || name.contains('.') ||
        name.contains(QChar(0)) || name.toUtf8().size() > 250 ||
        names.contains(name.toCaseFolded()))
      throw std::runtime_error(
          "EXR layers need connected sources and unique names without dots "
          "(250 UTF-8 bytes maximum).");
    names.insert(name.toCaseFolded());
    passes.push_back({name, TFxP(root), raw});
  }

  void named(TXsheet *sheet) {
    auto nodes = sheet->getFxDag()->getInternalFxs();
    for (int i = 0; i < nodes->getFxCount(); ++i) {
      TFx *fx = nodes->getFx(i);
      if (fx->getFxType() != "STD_exrPassFx") continue;
      auto source = fx->getInputPort(0)->getFx();
      add(QString::fromStdWString(fx->getName().empty() ? fx->getFxId()
                                                        : fx->getName()),
          source, source && source->getFxType() == "STD_renderPass3DFx");
    }
    if (names.isEmpty())
      throw std::runtime_error(
          "Add an EXR Pass FX to the schematic and connect its Source.");
  }
};
}  // namespace exrrender
