#pragma once

#ifndef MENUBAR_H
#define MENUBAR_H

#include <QTabBar>
#include <QToolBar>
#include <QMenuBar>
#include <QFrame>

#include "toonzqt/lineedit.h"

#include <QStackedWidget>
#include <QContextMenuEvent>

// forward declaration
class QMenuBar;
class QAction;
class QMenu;
class TFilePath;
class QCheckBox;
class QXmlStreamReader;

//-----------------------------------------------------------------------------

class RoomTabWidget final : public QTabBar {
  Q_OBJECT

  int m_clickedTabIndex;
  int m_tabToDeleteIndex;
  int m_renameTabIndex;
  DVGui::LineEdit *m_renameTextField;
  bool m_isLocked;

public:
  RoomTabWidget(QWidget *parent);
  ~RoomTabWidget();

  bool isLocked() { return m_isLocked; }

protected:
  void swapIndex(int firstIndex, int secondIndex);

  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void contextMenuEvent(QContextMenuEvent *event) override;

protected slots:
  void updateTabName();
  void addNewTab();
  void deleteTab();
  void setIsLocked(bool lock);
  void onCustomizeMenuBar();

signals:
  void indexSwapped(int firstIndex, int secondIndex);
  void insertNewTabRoom();
  void deleteTabRoom(int index);
  void renameTabRoom(int index, const QString name);
  void customizeMenuBar(int index);
};

//-----------------------------------------------------------------------------
/*-- モジュールごとにMenubarの内容を切り替える --*/
class StackedMenuBar final : public QStackedWidget {
  Q_OBJECT

  void addSceneActions(QMenu *menu);
  QMenuBar *createCleanupMenuBar();
  QMenuBar *createPltEditMenuBar();
  QMenuBar *createInknPaintMenuBar();
  QMenuBar *createXsheetMenuBar();
  QMenuBar *createBatchesMenuBar();
  QMenuBar *createBrowserMenuBar();
  QMenuBar *createFullMenuBar();
  QMenuBar *loadMenuBar(const TFilePath &fp);

public:
  StackedMenuBar(QWidget *parent);
  ~StackedMenuBar(){};

  void createMenuBarByName(const QString &roomName);
  void loadAndAddMenubar(const TFilePath &fp);
  bool readMenuRecursive(QXmlStreamReader &, QMenu *);

  QMenu *addMenu(const QString &, QMenuBar *);
  void addMenuItem(QMenu *, const char *);

protected slots:
  void onIndexSwapped(int firstIndex, int secondIndex);
  void insertNewMenuBar();
  void deleteMenuBar(int index);
  void doCustomizeMenuBar(int index);
};

//-----------------------------------------------------------------------------

class TopBar final : public QToolBar {
  Q_OBJECT

  QFrame *m_containerFrame;
  RoomTabWidget *m_roomTabBar;
  StackedMenuBar *m_stackedMenuBar;
  QCheckBox *m_lockRoomCB;

public:
  TopBar(QWidget *parent);
  ~TopBar(){};

  QTabBar *getRoomTabWidget() const { return m_roomTabBar; }

  StackedMenuBar *getStackedMenuBar() const { return m_stackedMenuBar; }

protected:
  /*--  右クリックで消えないようにする--*/
  void contextMenuEvent(QContextMenuEvent *event) override { event->accept(); }
};

#endif  // MENUBAR_H
