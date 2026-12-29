#pragma once

#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include <string>

namespace modelpreview {
enum class Update { Refresh, Scene, Level };
enum class Action { Keep, Compare, Discard };

// Building a native alias poses, tessellates and hashes the model. On an edit
// let the next render request do that work, once, for the requested frame.
inline Action action(const TXsheet &sheet, int frame, const std::string &alias,
                     Update update, const std::string &keyword = {}) {
  if (update == Update::Level && alias.find(keyword) == std::string::npos)
    return Action::Keep;

  // The previous tree can include a nested or now-hidden model. Refresh is
  // also called immediately after a preview range has just been queued.
  const auto native =
      update == Update::Refresh ? Action::Keep : Action::Discard;
  if (alias.find("amModelSnapshot[") != std::string::npos ||
      alias.find("modelProxy[") != std::string::npos)
    return native;

  // A newly enabled column has no model in the old alias yet.
  for (int col = 0; col < sheet.getColumnCount(); ++col) {
    auto *column = sheet.getColumn(col);
    if (!column || !column->isPreviewVisible()) continue;
    const auto &cell = sheet.getCell(frame, col);
    if (!cell.isEmpty() && isNativeModelLevel(cell.m_level->getType()))
      return native;
  }
  return Action::Compare;
}
}  // namespace modelpreview
