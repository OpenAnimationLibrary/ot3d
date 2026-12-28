#pragma once

#include "tools/rasterbrushpreset.h"
#include "tproperty.h"
#include <QObject>

// The model has its own controls. A preset is an input to these controls,
// never a request to switch 2D tools, change styles or save the preset.
class AMPaintBrush {
public:
  TEnumProperty preset{"Preset:"};
  TIntPairProperty size;
  TDoublePairProperty opacity{"Opacity", 0, 100, 100, 100};
  TDoubleProperty hardness{"Hardness:", 0, 100, 100};
  TBoolProperty pressure{"Pressure", true}, lockAlpha{"Lock Alpha", false};

  explicit AMPaintBrush(bool brush = true)
      : size("Size", 1, brush ? 1000 : 512, 2, 18), m_custom(settings()) {
    size.setNonLinearSlider();
    preset.setId("BrushPreset");
    preset.addValue(L"<custom>");
    pressure.setId("PressureSensitivity");
    lockAlpha.setId("LockAlpha");
  }

  // Reconcile by name when returning from a Raster level. The same preset
  // may now have different settings or a different index, or be gone.
  void refresh(RasterBrushPresets presets) {
    const auto name = preset.getValue();
    m_presets       = std::move(presets);
    preset.deleteAllValues();
    preset.addValueWithUIName(L"<custom>", QObject::tr("<custom>"));
    for (const auto &entry : m_presets) {
      const auto label = QString::fromStdWString(entry.first);
      preset.addValueWithUIName(entry.first,
                                entry.second.hasStyle
                                    ? QObject::tr("%1 (round tip)").arg(label)
                                    : label);
    }
    if (preset.isValue(name)) preset.setValue(name);
    applySelection();
  }

  // Return true if the other tool controls also need to refresh.
  bool changed(const std::string &property) {
    if (property == preset.getName()) {
      applySelection();
      return true;
    }
    if (property != size.getName() && property != opacity.getName() &&
        property != hardness.getName() && property != pressure.getName() &&
        property != lockAlpha.getName())
      return false;

    m_custom = settings();
    if (preset.getIndex() == 0) return false;
    // Keep the Raster pressure curve when fine-tuning a preset.
    m_customRaster = true;
    preset.setIndex(0);
    return true;
  }

  bool rasterPressure() const {
    return preset.getIndex() > 0 || m_customRaster;
  }

  RasterBrushPreset settings() const {
    return {size.getValue(),     opacity.getValue(),   hardness.getValue(),
            pressure.getValue(), lockAlpha.getValue(), false};
  }

private:
  RasterBrushPresets m_presets;
  RasterBrushPreset m_custom;
  bool m_customRaster = false;

  void applySelection() {
    auto it       = m_presets.find(preset.getValue());
    const auto &p = it == m_presets.end() ? m_custom : it->second;
    size.setValue(p.size);
    opacity.setValue(p.opacity);
    hardness.setValue(p.hardness);
    pressure.setValue(p.pressure);
    lockAlpha.setValue(p.lockAlpha);
  }
};
