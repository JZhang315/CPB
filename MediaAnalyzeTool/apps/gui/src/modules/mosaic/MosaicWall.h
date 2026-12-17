// The multiviewer wall: ONE widget painting all tiles of a free-form WallLayout with QPainter (scales to 50+ tiles).
// Only tiles whose channel changed are repainted. Layout editor mode: drag to move, bottom-right handle to resize
// (cell steps), selection; solo (double click) enlarges one tile; context menu is delegated to the module.
#pragma once
#include <QDateTime>
#include <QHash>
#include <QWidget>

#include "modules/mosaic/model/MosaicModel.h"

class QTimer;

namespace mats::gui::mosaic {

class MosaicWall : public QWidget {
  Q_OBJECT
 public:
  explicit MosaicWall(MosaicModel* model, QWidget* parent = nullptr);

  void setWallLayout(const WallLayout& layout);
  const WallLayout& wallLayout() const { return layout_; }
  bool updateTile(const TileConfig& tile);       // replaces the tile with the same id (rejects overlaps)
  int addTile(TileType type, const QString& channelId = QString());  // first free cell; returns id or -1
  bool removeTile(int tileId);

  void setEditMode(bool edit);
  bool editMode() const { return edit_; }
  void setSolo(int tileId);                       // -1 = none
  int soloTile() const { return solo_; }
  void setListening(int tileId);                  // -1 = none
  int listeningTile() const { return listening_; }
  void setSelectedTile(int tileId);
  int selectedTile() const { return selected_; }
  void setBlinkEnabled(bool enabled);
  bool blinkEnabled() const { return blink_; }
  int tileAt(const QPoint& pos) const;            // -1 if none
  QRect tileRect(const TileConfig& tile) const;   // widget coordinates
  qint64 paintedTiles() const { return paintedTiles_; }  // statistics for the status line

 signals:
  void selectionChanged(int tileId);
  void tileActivated(int tileId);                       // double click outside edit mode
  void contextMenuRequested(int tileId, const QPoint& globalPos);
  void layoutEdited();

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void contextMenuEvent(QContextMenuEvent* e) override;
  void keyPressEvent(QKeyEvent* e) override;

 private:
  QSizeF cellSize() const;
  QPoint cellAt(const QPoint& pos) const;
  void rebuildIndex();
  void updateChannelTiles(const QString& channelId);
  void updateTilesOfType(TileType type);

  MosaicModel* model_;
  WallLayout layout_;
  QHash<QString, QVector<int>> tilesByChannel_;
  bool edit_ = false;
  int solo_ = -1;
  int listening_ = -1;
  int selected_ = -1;
  bool blink_ = true;
  bool blinkPhase_ = true;
  QTimer* clockTimer_ = nullptr;
  QTimer* blinkTimer_ = nullptr;
  QDateTime now_;
  // drag state
  enum class Drag { None, Move, Resize } drag_ = Drag::None;
  QPoint dragStartCell_;
  QRect dragStartCells_;
  qint64 paintedTiles_ = 0;
};

}  // namespace mats::gui::mosaic
