

// TnzLib includes
#include "toonz/stage.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/textureutils.h"
#include "toonz/imagemanager.h"
#include "imagebuilders.h"

#include "toonz/stageplayer.h"
#include "toonz/tstageobjecttree.h"

using namespace Stage;

//*****************************************************************************************
//    Stage::Player  implementation
//*****************************************************************************************

double Player::m_onionSkinFrontSize   = 0;
double Player::m_onionSkinBackSize    = 0;
double Player::m_firstFrontOnionSkin  = 0;
double Player::m_firstBackOnionSkin   = 0;
double Player::m_lastBackVisibleSkin  = 0;
bool Player::m_isShiftAndTraceEnabled = false;

//-----------------------------------------------------------------------------

Stage::Player::Player()
    : m_placement()
    , m_dpiAff()
    , m_z(0)
    , m_onionSkinDistance(c_noOnionSkin)
    , m_onionSkinOpacity(-1.0)
    , m_ancestorColumnIndex(-1)
    , m_isCurrentColumn(false)
    , m_isCurrentXsheetLevel(false)
    , m_isEditingLevel(false)
    , m_isVisibleinOSM(false)
    , m_sl()
    , m_xsh()
    , m_column(-1)
    , m_frame(0)
    , m_isPlaying(false)
    , m_opacity(255)
    , m_bingoOrder(0) {}

//-----------------------------------------------------------------------------

TImageP Stage::Player::image() const {
  if (!m_sl) return TImageP();

  std::string id = m_sl->getImageId(m_fid);
  int slType     = m_sl->getType();
  ImageLoader::BuildExtData extData(m_sl, m_fid);

  if (slType == PLI_XSHLEVEL && m_xsh && !m_isEditingLevel && m_column >= 0) {
    auto *column      = m_xsh->getColumn(m_column);
    auto *levelColumn = column ? column->getLevelColumn() : nullptr;
    const TXshCell cell(TXshLevelP(m_sl), m_fid);
    if (levelColumn) {
      if (!levelColumn->actionArtworkVisible(cell, m_frame)) return TImageP();
      const auto binding = levelColumn->getVectorAction();
      // Earlier layers can already be playing before the edit target starts.
      if (binding.matches(cell) &&
          (!binding.others.empty() || m_frame >= binding.startRow)) {
        if (m_isCurrentColumn && m_onionSkinDistance == c_noOnionSkin) {
          if (auto preview = levelColumn->vectorActionPreview(binding, m_frame))
            return preview;
        }
        const auto source = ImageManager::instance()->getImage(
            id, ImageManager::none, &extData);
        const auto pose = levelColumn->vectorActionPose(cell, source, m_frame);
        if (pose != source || !TXshSimpleLevel::m_rasterizePli) return pose;
      }
    }
  }

  if (slType == PLI_XSHLEVEL && TXshSimpleLevel::m_rasterizePli) {
    if (!(m_isCurrentColumn && m_isCurrentXsheetLevel)) id = id + "_rasterized";
    if(m_xsh)
      extData.m_cameraDPI = m_xsh->getStageObjectTree()->getCurrentCamera()->getDpi();
  }  // use cameraDpi to rasterize vector
        

  if (TXshSimpleLevel::m_fillFullColorRaster &&
      (slType == OVL_XSHLEVEL || slType == TZI_XSHLEVEL))
    id = id + "_filled";

  return ImageManager::instance()->getImage(id, ImageManager::none, &extData);
}

//-----------------------------------------------------------------------------

DrawableTextureDataP Stage::Player::texture() const {
  if (m_sl) {
    if (m_sl->getType() == PLI_XSHLEVEL && m_xsh && !m_isEditingLevel &&
        m_column >= 0) {
      auto *column = m_xsh->getColumn(m_column);
      auto *level  = column ? column->getLevelColumn() : nullptr;
      if (level && !level->actionArtworkVisible(
                       TXshCell(TXshLevelP(m_sl), m_fid), m_frame))
        return DrawableTextureDataP();
    }
    // Ask the sLevel directly
    return texture_utils::getTextureData(
        m_sl, m_fid, -1);  // -1 stands for 'current subsampling'
  }

  // The level is supposedly a sub-xsheet one. It means we have to build the
  // texture
  // by rendering the sub-xsheet.
  const TXshCell &cell = m_xsh->getCell(m_frame, m_column);

  TXshChildLevel *cl = cell.getChildLevel();
  if (!cl) return DrawableTextureDataP();  // Should never happen, though

  // Fetch the xsheet data
  TXsheet *xsh = cl->getXsheet();
  int frame =
      cell.getFrameId().getNumber() - 1;  // frame 1 internally stands for 0

  return texture_utils::getTextureData(xsh, frame);
}
