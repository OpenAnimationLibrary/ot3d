#pragma once

#include "amproject.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>

// Review the bake before changing any keys. Keep the file and column
// lifetimes outside the modal dialog.
class AMBoneActionDialog final : public QDialog {
  QComboBox m_mix;
  QDoubleSpinBox m_ratio;

public:
  AMBoneActionDialog(QWidget *parent, const QString &fileName,
                     const otam::BoneAction &clip, const std::string &model,
                     int row, double fps)
      : QDialog(parent) {
    setWindowTitle(tr("Import A:M Bone Action"));
    auto *form         = new QFormLayout(this);
    const auto addText = [&](const QString &text) {
      auto *label = new QLabel;
      label->setTextFormat(Qt::PlainText);
      label->setWordWrap(true);
      label->setMinimumWidth(360);
      label->setText(text);
      form->addRow(label);
    };
    addText(tr("%1\n%2 matched bones. Frames %3 to %4 at %5 fps.")
                .arg(fileName)
                .arg(qulonglong(clip.animation.tracks.size()))
                .arg(row + 1)
                .arg(row + clip.frames)
                .arg(fps));
    if (!clip.defaultModel.empty() && clip.defaultModel != model)
      addText(tr("Source model %1 differs from %2. Check the matching bone "
                 "names and orientations before using this motion.")
                  .arg(QString::fromStdString(clip.defaultModel).left(120),
                       QString::fromStdString(model).left(120)));
    m_mix.addItem(tr("Replace"), int(otam::BoneMix::Replace));
    m_mix.addItem(tr("Add"), int(otam::BoneMix::Add));
    m_mix.addItem(tr("Cross Blend"), int(otam::BoneMix::Blend));
    m_ratio.setRange(0, 500);
    m_ratio.setSuffix(tr("%"));
    m_ratio.setValue(100);
    m_ratio.setEnabled(false);
    form->addRow(tr("Method"), &m_mix);
    form->addRow(tr("Ratio"), &m_ratio);
    connect(&m_mix, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int) {
              m_ratio.setEnabled(method() != otam::BoneMix::Replace);
            });
    addText(tr(
        "This writes editable bone keys to the column. Only imported channels "
        "change. Extend the model exposure to see the full motion."));
    if (clip.interpolated)
      addText(
          tr("OT3D samples scalar channels linearly and uses spherical "
             "interpolation for quaternions. Native interpolation settings are "
             "omitted."));
    auto *buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Import Keys"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    form->addRow(buttons);
  }
  otam::BoneMix method() const {
    return otam::BoneMix(m_mix.currentData().toInt());
  }
  double ratio() const {
    return method() == otam::BoneMix::Replace ? 1 : m_ratio.value() / 100;
  }
};
