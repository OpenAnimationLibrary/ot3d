#include "primitivelibrary.h"

#include "floatingpanelcommand.h"
#include "iocommand.h"
#include "menubarcommandids.h"
#include "pane.h"
#include "tapp.h"
#include "texception.h"
#include "toonz/amlevelrender.h"
#include "toonz/stage.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzfolders.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/gutil.h"

#include <QCheckBox>
#include <QDir>
#include <QDrag>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QLabel>
#include <QMimeData>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>
#include <iterator>

namespace {
constexpr auto PrimitiveMime   = "application/x-ot3d-primitive";
constexpr auto SnapMime        = "application/x-ot3d-primitive-snap";
constexpr const char *Shapes[] = {
    QT_TRANSLATE_NOOP("PrimitiveLibrary", "Cube"),
    QT_TRANSLATE_NOOP("PrimitiveLibrary", "Sphere"),
    QT_TRANSLATE_NOOP("PrimitiveLibrary", "Cylinder"),
    QT_TRANSLATE_NOOP("PrimitiveLibrary", "Cone"),
};

QString translate(const char *text) {
  return QCoreApplication::translate("PrimitiveLibrary", text);
}

// The list is built into the application. Only the listed assets are copied
// from the installed library, and an incomplete install fails before loading.
bool copyExample(const QDir &source, const QDir &destination) {
  QFile files(":/3dlibrary/" + source.dirName() + ".txt");
  if (!files.open(QIODevice::ReadOnly) || !destination.mkdir("outputs"))
    return false;
  while (!files.atEnd()) {
    const auto name   = QString::fromUtf8(files.readLine()).trimmed();
    const auto target = destination.filePath(name);
    if (QFileInfo(source.filePath(name)).size() <= 0 ||
        !destination.mkpath(QFileInfo(name).path()) ||
        !QFile::copy(source.filePath(name), target) ||
        !QFile::setPermissions(
            target, QFile::permissions(target) | QFileDevice::WriteOwner))
      return false;
  }
  return files.error() == QFileDevice::NoError &&
         destination.exists(source.dirName() + ".tnz");
}

void openExample(const QString &folder) {
  if (TApp::instance()->getCurrentFrame()->isPlaying()) {
    DVGui::warning(translate("Stop playback before opening a scene."));
    return;
  }
  try {
    auto *manager     = TProjectManager::instance();
    const auto scenes = manager->getCurrentProject()->getScenesPath();
    const QDir source((ToonzFolder::getLibraryFolder() + "3d" +
                       TFilePath(folder.toStdWString()))
                          .getQString());
    const QString name = source.dirName();
    QTemporaryDir copy(QDir(scenes.getQString()).filePath(name + "-XXXXXX"));
    if (!copy.isValid() || !copyExample(source, QDir(copy.path()))) {
      DVGui::error(translate("Could not copy the example from %1 to %2. "
                             "Check the library files and project permissions.")
                       .arg(source.path(), scenes.getQString()));
      return;
    }

    const TFilePath path(copy.filePath(name + ".tnz").toStdWString());
    auto project = manager->loadSceneProject(path);
    if (!project || !project->isCurrent()) {
      DVGui::error(
          translate("The scenes folder does not belong to the current "
                    "project. Check the project settings."));
      return;
    }
    // loadScene handles unsaved work. Discard only our new copy on Cancel.
    if (IoCmd::loadScene(path)) copy.setAutoRemove(false);
  } catch (const TException &error) {
    DVGui::error(QString::fromStdWString(error.getMessage()));
  } catch (const std::exception &error) {
    DVGui::error(QString::fromUtf8(error.what()));
  }
}

class LibraryTree final : public QTreeWidget {
  enum { Primitive = QTreeWidgetItem::UserType, Scene, Model };
  QTreeWidgetItem *m_models   = nullptr;
  QFileSystemWatcher *m_watch = nullptr;
  QCheckBox *m_snap;

  QTreeWidgetItem *addSection(const QString &label) {
    auto *section = new QTreeWidgetItem(this, {label});
    auto font     = section->font(0);
    font.setBold(true);
    section->setFont(0, font);
    section->setFlags(Qt::ItemIsEnabled);
    return section;
  }

  void addEmptySection(const QString &label) {
    auto *empty =
        new QTreeWidgetItem(addSection(label), {translate("No items yet")});
    empty->setFlags(Qt::NoItemFlags);
  }

  void refreshModels() {
    if (!m_models) return;
    qDeleteAll(m_models->takeChildren());
    QDir dir(PrimitiveLibrary::modelsFolder());
    if (dir.exists() && !m_watch->directories().contains(dir.path()))
      m_watch->addPath(dir.path());
    for (const auto &file : dir.entryInfoList(
             {"*.mdl"}, QDir::Files | QDir::Readable | QDir::NoSymLinks,
             QDir::Name | QDir::IgnoreCase)) {
      auto *item =
          new QTreeWidgetItem(m_models, {file.completeBaseName()}, Model);
      item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      item->setData(0, Qt::UserRole, file.absoluteFilePath());
      item->setIcon(0, createQIcon("3dview"));
      item->setToolTip(0, file.absoluteFilePath());
    }
    if (!m_models->childCount()) {
      auto *empty = new QTreeWidgetItem(m_models, {translate("No items yet")});
      empty->setFlags(Qt::NoItemFlags);
    }
  }

public:
  LibraryTree(QCheckBox *snap, QLabel *hint, QPushButton *open, QWidget *parent)
      : QTreeWidget(parent), m_snap(snap) {
    setAccessibleName(translate("3D Library"));
    setAccessibleDescription(
        translate("Drag a primitive into the Viewer or press Enter on a scene "
                  "to open a copy."));
    setHeaderHidden(true);
    setIndentation(16);
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragOnly);
    auto *primitives = addSection(translate("Primitives"));
    const auto icon  = createQIcon("3dview");
    for (const auto *shape : Shapes) {
      auto *item =
          new QTreeWidgetItem(primitives, {translate(shape)}, Primitive);
      item->setIcon(0, icon);
      item->setData(0, Qt::UserRole, QString::fromLatin1(shape));
    }
    primitives->setExpanded(true);
    m_models = addSection(translate("Models"));
    m_models->setExpanded(true);
    m_watch = new QFileSystemWatcher(this);
    // Watching the parent also notices the first creation of models/.
    const auto parentPath =
        QFileInfo(PrimitiveLibrary::modelsFolder()).absolutePath();
    if (QDir(parentPath).exists()) m_watch->addPath(parentPath);
    connect(m_watch, &QFileSystemWatcher::directoryChanged, this,
            [this] { refreshModels(); });
    refreshModels();
    addEmptySection(translate("Character"));
    auto *sets = addSection(translate("Sets"));
    auto *tank = new QTreeWidgetItem(sets, {translate("Badger Tank")}, Scene);
    tank->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    tank->setIcon(0, createQIcon("clapboard"));
    tank->setData(0, Qt::UserRole, "Sets/BadgerTank");
    tank->setToolTip(
        0, translate("A:M animation with 2D effects.\n42 frames at 24 fps."));
    auto *truck = new QTreeWidgetItem(sets, {translate("Red Truck")}, Scene);
    truck->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    truck->setIcon(0, createQIcon("clapboard"));
    truck->setData(0, Qt::UserRole, "Sets/RedTruck");
    truck->setToolTip(
        0, translate("Ruts and Roll: wheels, suspension and antenna.\n"
                     "90 frames at 30 fps. Use Loop playback."));
    sets->setExpanded(true);
    addEmptySection(translate("Props"));

    connect(this, &QTreeWidget::currentItemChanged, this,
            [=](QTreeWidgetItem *item) {
              const bool scene     = item && item->type() == Scene;
              const bool primitive = item && item->type() == Primitive;
              const bool model     = item && item->type() == Model;
              snap->setVisible(primitive);
              open->setVisible(scene || model);
              open->setText(model ? translate("Load Model into Xsheet")
                                  : translate("Open Scene Copy"));
              open->setToolTip(model
                                   ? translate("Load into a new Xsheet column.")
                                   : translate("Open a fresh copy in this "
                                               "project's scenes folder."));
              hint->setVisible(primitive || scene || model);
              hint->setText(scene || model
                                ? item->toolTip(0)
                                : translate("Drag into the Viewer. Hold Shift "
                                            "to bypass snapping."));
            });
    connect(this, &QTreeWidget::itemActivated, this,
            [=](QTreeWidgetItem *item) {
              if (item->type() == Scene || item->type() == Model) open->click();
            });
    connect(open, &QPushButton::clicked, this, [this] {
      auto *item = currentItem();
      if (item && item->type() == Scene)
        openExample(item->data(0, Qt::UserRole).toString());
      else if (item && item->type() == Model) {
        try {
          const auto *frame = TApp::instance()->getCurrentFrame();
          if (!PrimitiveLibrary::loadModel(
                  item->data(0, Qt::UserRole).toString(),
                  frame->isEditingScene() ? frame->getFrame() : 0))
            DVGui::warning(
                translate("Could not load the model. Stop playback and select "
                          "the top-level Xsheet."));
        } catch (...) {
          DVGui::error(translate("Could not load the library model."));
        }
      }
    });
    setCurrentItem(primitives->child(0));
  }

protected:
  void showEvent(QShowEvent *event) override {
    refreshModels();
    QTreeWidget::showEvent(event);
  }
  void startDrag(Qt::DropActions) override {
    auto *item = currentItem();
    if (!item || item->type() != Primitive) return;
    auto *mime = new QMimeData;
    mime->setData(PrimitiveMime,
                  item->data(0, Qt::UserRole).toString().toLatin1());
    if (m_snap->isChecked()) mime->setData(SnapMime, "1");
    auto *drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->exec(Qt::CopyAction);
    drag->deleteLater();
  }
};

// Keep the internal panel type and command ID for existing rooms and shortcuts.
class LibraryFactory final : public TPanelFactory {
public:
  LibraryFactory() : TPanelFactory("PrimitiveLibrary") {}
  void initialize(TPanel *panel) override {
    auto *widget = new QWidget(panel);
    auto *layout = new QVBoxLayout(widget);
    layout->setContentsMargins(6, 6, 6, 6);
    auto *hint = new QLabel(widget);
    hint->setWordWrap(true);
    auto *snap = new QCheckBox(translate("Snap to model surfaces"), widget);
    snap->setChecked(true);
    auto *open = new QPushButton(translate("Open Scene Copy"), widget);
    open->setToolTip(
        translate("Open a fresh copy in this project's scenes folder."));
    auto *tree = new LibraryTree(snap, hint, open, widget);
    layout->addWidget(tree);
    layout->addWidget(hint);
    layout->addWidget(snap);
    layout->addWidget(open);
    widget->setFocusProxy(tree);
    QWidget::setTabOrder(tree, snap);
    QWidget::setTabOrder(snap, open);
    panel->setWidget(widget);
    panel->setWindowTitle(translate("3D Library"));
    panel->allowMultipleInstances(false);
  }
} libraryFactory;

OpenFloatingPanel openLibrary(MI_OpenPrimitiveLibrary, "PrimitiveLibrary",
                              translate("3D Library"));

// Publish the project copy atomically without replacing an existing model.
bool materialize(const QString &target, const QByteArray &bytes) {
  auto matches = [&] {
    QFile existing(target);
    return existing.open(QIODevice::ReadOnly) &&
           existing.size() == bytes.size() && existing.readAll() == bytes;
  };
  if (QFileInfo::exists(target)) return matches();
  if (!QDir().mkpath(QFileInfo(target).absolutePath())) return false;
  QTemporaryFile temp(target + ".XXXXXX");
  if (!temp.open() || temp.write(bytes) != bytes.size() || !temp.flush())
    return false;
  temp.close();
  if (!temp.rename(target)) return matches();
  temp.setAutoRemove(false);
  return true;
}

}  // namespace

QString PrimitiveLibrary::modelsFolder() {
  return (ToonzFolder::getLibraryFolder() + "3d" + "models").getQString();
}

bool PrimitiveLibrary::canLoadModel() {
  auto *app         = TApp::instance();
  const auto *scene = app->getCurrentScene()->getScene();
  return scene && !app->getCurrentFrame()->isPlaying() &&
         app->getCurrentXsheet()->getXsheet() == scene->getTopXsheet();
}

bool PrimitiveLibrary::loadModel(const QString &path, int row) {
  if (!canLoadModel() || !QFileInfo(path).isFile()) return false;
  auto *app   = TApp::instance();
  auto *sheet = app->getCurrentXsheet()->getXsheet();
  IoCmd::LoadResourceArguments args;
  args.resourceDatas.emplace_back(TFilePath(path.toStdWString()));
  args.importPolicy   = IoCmd::LoadResourceArguments::LOAD;
  args.renamePolicy   = IoCmd::LoadResourceArguments::RenamePolicy::NEVER;
  args.convertPolicy  = IoCmd::LoadResourceArguments::ConvertPolicy::NEVER;
  args.expose         = true;
  args.row0           = std::max(0, row);
  args.col0           = sheet->getColumnCount();
  const int targetRow = args.row0, targetColumn = args.col0;
  if (!IoCmd::loadResources(args, false) || args.loadedLevels.size() != 1 ||
      app->getCurrentXsheet()->getXsheet() != sheet)
    return false;
  // A cast entry alone does not prove that an exposure was created.
  const auto cell = sheet->getCell(targetRow, targetColumn);
  if (cell.isEmpty() ||
      cell.m_level.getPointer() != args.loadedLevels.front() ||
      !cell.m_level->getAMLevel())
    return false;
  app->getCurrentColumn()->setColumnIndex(targetColumn);
  return true;
}

bool PrimitiveLibrary::isDrag(const QMimeData *mime) {
  return mime->hasFormat(PrimitiveMime);
}

bool PrimitiveLibrary::canDrop(const QMimeData *mime) {
  const auto name = mime->data(PrimitiveMime);
  auto *app       = TApp::instance();
  auto *scene     = app->getCurrentScene()->getScene();
  return scene &&
         app->getCurrentXsheet()->getXsheet() == scene->getTopXsheet() &&
         std::any_of(std::begin(Shapes), std::end(Shapes),
                     [&](const char *shape) { return name == shape; });
}

bool PrimitiveLibrary::drop(const QMimeData *mime, const TPointD &position,
                            bool bypassSnap) {
  if (!canDrop(mime)) return false;
  auto *app    = TApp::instance();
  auto *scene  = app->getCurrentScene()->getScene();
  auto *xsheet = app->getCurrentXsheet()->getXsheet();

  const auto name = QString::fromLatin1(mime->data(PrimitiveMime));
  const auto file = name + ".glb";
  QFile source(":/primitives/" + file);
  const TFilePath path(("+extras/OT3D Primitives/" + file).toStdWString());
  const TFilePath target = scene->decodeFilePath(path);
  try {
    const bool snap = !bypassSnap && mime->hasFormat(SnapMime);
    // Each bundled model fits a centered unit cube in GLB coordinates.
    const double halfExtent =
        0.5 * otglb::ProjectionHeight / otglb::RenderOptions().orthoHeight;
    const int frame = app->getCurrentFrame()->getFrameIndex();
    auto placement =
        nativeModelDropPosition(xsheet, frame, position, snap, halfExtent);
    placement[0] /= Stage::inch;
    placement[1] /= Stage::inch;
    if (!target.isAbsolute() || !source.open(QIODevice::ReadOnly) ||
        source.size() <= 0 ||
        !materialize(target.getQString(), source.readAll())) {
      DVGui::error(translate("Could not copy the primitive to %1.")
                       .arg(target.getQString()));
      return false;
    }

    IoCmd::LoadResourceArguments args;
    args.resourceDatas.emplace_back(path);
    args.importPolicy  = IoCmd::LoadResourceArguments::LOAD;
    args.renamePolicy  = IoCmd::LoadResourceArguments::RenamePolicy::NEVER;
    args.convertPolicy = IoCmd::LoadResourceArguments::ConvertPolicy::NEVER;
    args.expose        = true;
    args.modelPosition = placement;
    args.row0          = frame;
    args.col0          = xsheet->getColumnCount();
    if (!IoCmd::loadResources(args, false)) return false;
    app->getCurrentColumn()->setColumnIndex(args.col0);
    return true;
  } catch (const TException &error) {
    DVGui::error(QString::fromStdWString(error.getMessage()));
  } catch (const std::exception &error) {
    DVGui::error(QString::fromUtf8(error.what()));
  }
  return false;
}
