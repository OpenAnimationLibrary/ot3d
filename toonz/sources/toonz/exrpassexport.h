// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "../exr/exrpack.h"
#include <QApplication>
#include <QFileDialog>
#include <QFile>
#include <QLineEdit>
#include <stdexcept>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QTemporaryDir>

namespace {
void addExrPassExport(QMenu *menu) {
  auto *action = menu->addAction(QObject::tr("Export Multi-Pass EXR..."));
  QObject::connect(action, &QAction::triggered, menu, [] {
    auto *parent = QApplication::activeWindow();
    auto beauty  = QFileDialog::getOpenFileName(
         parent, QObject::tr("Choose beauty EXR"), {}, "EXR (*.exr *.EXR)");
    if (beauty.isEmpty()) return;
    auto others = QFileDialog::getOpenFileNames(
        parent, QObject::tr("Choose additional EXR passes"),
        QFileInfo(beauty).absolutePath(), "EXR (*.exr *.EXR)");
    if (others.isEmpty()) return;
    std::vector<otexr::PassFile> passes{{"", beauty.toStdString()}};
    for (const auto &path : others) {
      bool ok = false;
      auto label =
          QInputDialog::getText(parent, QObject::tr("EXR layer"),
                                QFileInfo(path).fileName(), QLineEdit::Normal,
                                QFileInfo(path).completeBaseName(), &ok)
              .trimmed();
      if (!ok || label.isEmpty()) return;
      passes.push_back({label.toStdString(), path.toStdString()});
    }
    auto dest = QFileDialog::getSaveFileName(
        parent, QObject::tr("Save to a new EXR file"), {}, "EXR (*.exr)",
        nullptr, QFileDialog::DontConfirmOverwrite);
    if (dest.isEmpty()) return;
    if (!dest.endsWith(".exr", Qt::CaseInsensitive)) dest += ".exr";
    QTemporaryDir dir(QFileInfo(dest).absolutePath() + "/.ot3d-XXXXXX");
    try {
      if (!dir.isValid() || QFileInfo::exists(dest))
        throw std::runtime_error("Choose a new file in a writable folder");
      const auto tmp = dir.filePath("packed.exr");
      otexr::packPasses(passes, tmp.toStdString());
      if (!QFile::rename(tmp, dest))
        throw std::runtime_error("Could not finalize EXR");
    } catch (const std::exception &e) {
      QMessageBox::warning(parent, QObject::tr("EXR export"),
                           QString::fromUtf8(e.what()));
    }
  });
}
}  // namespace
