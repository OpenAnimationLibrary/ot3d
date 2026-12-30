#include "ampaintdialog.h"

#include "amdecalcoverage.h"
#include "ampaintsurface.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>

#include <algorithm>
#include <limits>

namespace {
constexpr int side = 256;

// Both views use the same zero-based authored patch index. Zero in a pick
// image denotes background, so that a click in a gutter has no effect.
class PatchView final : public QLabel {
  QSpinBox *m_selection;
  QImage m_ids;

public:
  explicit PatchView(QSpinBox *selection) : m_selection(selection) {
    setFixedSize(side, side);
    setCursor(Qt::CrossCursor);
  }

  void setMap(QImage ids) { m_ids = std::move(ids); }

  void highlight(const otam::DecalCoverage &coverage) {
    if (m_ids.isNull()) {
      setText(QObject::tr("Preview unavailable"));
      setAlignment(Qt::AlignCenter);
      return;
    }
    QImage image(side, side, QImage::Format_RGB32);
    const auto background = palette().base().color().rgb();
    const auto selected   = palette().highlight().color().rgb();
    for (int y = 0; y < side; ++y) {
      auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
      for (int x = 0; x < side; ++x) {
        const int id = m_ids.pixel(x, y) & 0xffffff;
        if (!id) {
          row[x] = background;
          continue;
        }
        const auto patch = std::size_t(id - 1);
        const bool mapped =
            patch < coverage.mapped.size() && coverage.mapped[patch];
        const auto base = mapped ? QColor(68, 155, 123) : QColor(137, 140, 155);
        const bool boundary =
            (x && m_ids.pixel(x - 1, y) != m_ids.pixel(x, y)) ||
            (y && m_ids.pixel(x, y - 1) != m_ids.pixel(x, y));
        if (id - 1 == m_selection->value())
          row[x] = selected;
        else
          row[x] = boundary ? base.darker(140).rgb()
                            : base.lighter(89 + (id * 17) % 23).rgb();
      }
    }
    setPixmap(QPixmap::fromImage(image));
  }

protected:
  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() != Qt::LeftButton || m_ids.isNull() ||
        !m_ids.rect().contains(event->pos()))
      return;
    const int id = m_ids.pixel(event->pos()) & 0xffffff;
    if (id) m_selection->setValue(id - 1);
  }
};

QImage atlasMap(const otam::PaintLayout &layout) {
  QImage ids(side, side, QImage::Format_RGB32);
  ids.fill(Qt::black);
  QPainter painter(&ids);
  painter.setPen(Qt::NoPen);
  for (const auto &island : layout.islands) {
    QPolygonF polygon;
    for (const auto &uv : island.uv)
      polygon << QPointF(side * uv[0], side * uv[1]);
    painter.setBrush(QColor::fromRgb(QRgb(island.patch + 1)));
    painter.drawPolygon(polygon);
  }
  painter.end();
  return ids;
}

QImage modelMap(const otam::Mesh &mesh, const otam::Matrix &view) {
  if (mesh.triangles.empty()) return {};
  // Use the native depth-tested rasterizer as an ID pass. Patch indices
  // under the parser's record limit are exactly representable in a float.
  auto preview = otam::transformed(mesh, view);
  double x0 = std::numeric_limits<double>::max(), x1 = -x0;
  double y0 = x0, y1 = x1;
  for (auto &face : preview.triangles) {
    face.color = {{float(face.patch + 1), 0, 0}};
    for (const auto &p : face.vertices) {
      x0 = std::min(x0, p[0]);
      x1 = std::max(x1, p[0]);
      y0 = std::min(y0, p[1]);
      y1 = std::max(y1, p[1]);
    }
  }
  const double span = std::max(x1 - x0, y1 - y0);
  if (!(span > 0)) return {};
  const double scale = (side - 16) / span;
  // Keep pathological overdraw out of the modal UI. The layout and patch
  // number remain available even when a projection is too expensive.
  double budget = 32000000;
  for (auto &face : preview.triangles) {
    for (auto &p : face.vertices) {
      p[0] = side * .5 + scale * (p[0] - (x0 + x1) * .5);
      p[1] = side * .5 - scale * (p[1] - (y0 + y1) * .5);
    }
    const auto extent = [&](int axis) {
      const auto &v = face.vertices;
      auto bounds   = std::minmax({v[0][axis], v[1][axis], v[2][axis]});
      return bounds.second - bounds.first + 3;
    };
    budget -= extent(0) * extent(1);
    if (budget < 0) return {};
  }
  const auto pixels = otam::rasterize(preview, side, side);
  QImage ids(side, side, QImage::Format_RGB32);
  for (int i = 0; i < side * side; ++i)
    ids.setPixel(i % side, i / side, 0xff000000u | unsigned(pixels[i][0]));
  return ids;
}
}  // namespace

int chooseAMPaintSurface(QWidget *parent, const otam::Document &document,
                         const otam::Mesh &mesh, int savedResolution) {
  const auto &model   = document.models.at(0);
  const auto coverage = otam::inspectDecalCoverage(document);
  const auto count    = int(model.patches.size());
  QDialog dialog(parent);
  dialog.setWindowTitle(QObject::tr("Patch Painter"));
  auto *grid = new QGridLayout(&dialog);
  grid->setRowMinimumHeight(2, side);
  grid->setSizeConstraint(QLayout::SetFixedSize);
  QString summary;
  if (coverage.hasDecals || coverage.hasBake) {
    summary = (coverage.hasBake ? QObject::tr("Baked surface detected. ")
                                : QObject::tr("Decal detected. ")) +
              QObject::tr("Stamp records match %1 of %2 patches.")
                  .arg(int(std::count(coverage.mapped.begin(),
                                      coverage.mapped.end(), true)))
                  .arg(count);
    if (coverage.unresolved)
      summary += QObject::tr(" Unresolved records: %1.")
                     .arg(qulonglong(coverage.unresolved));
    summary += QObject::tr(
        " Green patches have a source stamp. The new layout is independent.");
  } else {
    summary =
        QObject::tr(
            "No decal or baked surface detected. This model has %1 patches.")
            .arg(count);
  }
  auto *info = new QLabel(summary);
  info->setWordWrap(true);
  grid->addWidget(info, 0, 0, 1, 2);
  auto *angle = new QComboBox;
  angle->setObjectName("AMPaintMappingView");
  angle->setAccessibleName(QObject::tr("Model view"));
  angle->setToolTip(QObject::tr("Choose which side of the model to inspect."));
  angle->addItems({QObject::tr("Model — Front"), QObject::tr("Model — Right"),
                   QObject::tr("Model — Back"), QObject::tr("Model — Left"),
                   QObject::tr("Model — Top"), QObject::tr("Model — Bottom")});
  grid->addWidget(angle, 1, 0);
  auto *size = new QComboBox;
  size->setObjectName("AMPaintResolution");
  size->setAccessibleName(QObject::tr("Paint surface resolution"));
  size->setToolTip(
      savedResolution
          ? QObject::tr("The existing paint surface has a fixed resolution.")
          : QObject::tr("Choose the texture size shared by all exposures of "
                        "this level."));
  for (const int n : {1024, 2048, 4096})
    size->addItem(QObject::tr("OT3D surface — %1 × %1").arg(n), n);
  size->setCurrentIndex(
      size->findData(savedResolution ? savedResolution : 2048));
  size->setEnabled(!savedResolution);
  grid->addWidget(size, 1, 1);

  auto *selection = new QSpinBox;
  selection->setObjectName("AMPaintPatch");
  selection->setAccessibleName(QObject::tr("Patch number"));
  selection->setToolTip(QObject::tr(
      "Enter a patch number to highlight it on the model and its texture."));
  selection->setPrefix(QObject::tr("Patch "));
  selection->setRange(0, std::max(0, count - 1));
  selection->setEnabled(count > 0);
  auto *modelView = new PatchView(selection);
  auto *atlasView = new PatchView(selection);
  modelView->setObjectName("AMPaintModelMap");
  modelView->setAccessibleName(QObject::tr("Model patch preview"));
  atlasView->setObjectName("AMPaintTextureMap");
  atlasView->setAccessibleName(QObject::tr("Texture patch preview"));
  grid->addWidget(modelView, 2, 0, Qt::AlignCenter);
  grid->addWidget(atlasView, 2, 1, Qt::AlignCenter);
  grid->addWidget(selection, 3, 0);
  auto *status = new QLabel;
  status->setWordWrap(true);
  grid->addWidget(status, 3, 1);
  auto *note = new QLabel;
  note->setWordWrap(true);
  grid->addWidget(note, 4, 0, 1, 2);

  auto *buttons = new QDialogButtonBox(
      savedResolution ? QDialogButtonBox::Close : QDialogButtonBox::Cancel);
  auto *create = savedResolution
                     ? nullptr
                     : buttons->addButton(QObject::tr("Create Paint Surface"),
                                          QDialogButtonBox::AcceptRole);
  grid->addWidget(buttons, 5, 0, 1, 2);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);

  const auto highlight = [&] {
    const auto p = std::size_t(selection->value());
    status->setText(!count                ? QObject::tr("No explicit patches")
                    : !coverage.hasDecals ? QObject::tr("No source decal")
                    : p < coverage.mapped.size() && coverage.mapped[p]
                        ? QObject::tr("Source stamp matched")
                        : QObject::tr("No matching source stamp"));
    modelView->highlight(coverage);
    atlasView->highlight(coverage);
  };
  const auto refreshModel = [&] {
    const int i     = angle->currentIndex();
    const auto view = i < 4 ? otam::rotation(0, -90 * i, 0)
                            : otam::rotation(i == 4 ? 90 : -90, 0, 0);
    try {
      modelView->setMap(modelMap(mesh, view));
      modelView->highlight(coverage);
    } catch (const std::exception &) {
      modelView->setMap({});
      modelView->highlight(coverage);
    }
  };
  const auto refreshAtlas = [&] {
    try {
      auto layout = otam::makePaintLayout(model, size->currentData().toInt());
      atlasView->setMap(atlasMap(layout));
      if (create) create->setEnabled(true);
      note->setText(
          savedResolution
              ? QObject::tr(
                    "This level already has an OT3D paint surface. "
                    "Select a patch in either view to inspect its mapping.")
              : QObject::tr("Create a transparent surface for all %1 patches "
                            "on this level? All exposures share it. The model "
                            "and decal files stay unchanged.")
                    .arg(count));
    } catch (const std::exception &e) {
      atlasView->setMap({});
      if (create) create->setEnabled(false);
      note->setText(QString::fromUtf8(e.what()));
    }
    highlight();
  };
  QObject::connect(selection, qOverload<int>(&QSpinBox::valueChanged), &dialog,
                   highlight);
  QObject::connect(angle, qOverload<int>(&QComboBox::currentIndexChanged),
                   &dialog, refreshModel);
  QObject::connect(size, qOverload<int>(&QComboBox::currentIndexChanged),
                   &dialog, refreshAtlas);
  refreshModel();
  refreshAtlas();
  return dialog.exec() == QDialog::Accepted && create && create->isEnabled()
             ? size->currentData().toInt()
             : 0;
}
