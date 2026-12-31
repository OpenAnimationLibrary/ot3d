// SPDX-License-Identifier: BSD-3-Clause
#include "vectoractions.h"
#include "vectoractionmenu.h"
#include "floatingpanelcommand.h"
#include "menubarcommandids.h"
#include "pane.h"
#include "tapp.h"
#include "tools/toolcommandids.h"
#include "tools/toolhandle.h"

#include <QMenu>

namespace {
void showActions(QWidget *button, TXsheet *sheet, int row, int index) {
  QMenu menu(button);
  addVectorActionMenu(menu, sheet, row, index);
  // Open the Action submenu directly, without an extra menu level.
  for (auto *item : menu.actions())
    if (auto *actions = item->menu()) {
      actions->exec(button->mapToGlobal(button->rect().bottomLeft()));
      return;
    }
}

class VectorActionsFactory final : public TPanelFactory {
public:
  VectorActionsFactory() : TPanelFactory("VectorActions") {}
  void initialize(TPanel *panel) override {
    auto *app = TApp::instance();
    panel->setWidget(createVectorActions(
        panel, {app->getCurrentScene(), app->getCurrentXsheet(),
                app->getCurrentColumn(), app->getCurrentFrame(),
                app->getCurrentLevel(), showActions, editVectorActionLayer,
                createVectorAction, [] {
                  TApp::instance()->getCurrentTool()->setTool(
                      T_ControlPointEditor);
                }}));
    panel->setWindowTitle(QObject::tr("Vector Actions"));
    panel->allowMultipleInstances(false);
  }
} vectorActionsFactory;

OpenFloatingPanel openVectorActions(MI_OpenVectorActions, "VectorActions",
                                    QObject::tr("Vector Actions"));
}  // namespace
