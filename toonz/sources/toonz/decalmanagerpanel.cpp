// SPDX-License-Identifier: BSD-3-Clause
#include "decalmanager.h"
#include "floatingpanelcommand.h"
#include "menubarcommandids.h"
#include "pane.h"
#include "tapp.h"

namespace {
class DecalManagerFactory final : public TPanelFactory {
public:
  DecalManagerFactory() : TPanelFactory("DecalManager") {}
  void initialize(TPanel *panel) override {
    auto *app = TApp::instance();
    panel->setWidget(createDecalManager(
        panel, {app->getCurrentScene(), app->getCurrentXsheet(),
                app->getCurrentColumn(), app->getCurrentFrame(),
                app->getCurrentLevel(), app->getCurrentPalette()}));
    panel->setWindowTitle(QObject::tr("Decal Manager"));
    panel->allowMultipleInstances(false);
  }
} decalManagerFactory;

OpenFloatingPanel openDecalManager(MI_OpenDecalManager, "DecalManager",
                                   QObject::tr("Decal Manager"));
}  // namespace
