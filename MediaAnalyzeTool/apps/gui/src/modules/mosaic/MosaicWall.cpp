#include "modules/mosaic/MosaicWall.h"

#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QTimer>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "modules/mosaic/TilePainter.h"

namespace mats::gui::mosaic {

namespace {
constexpr int kGap = 2;
constexpr int kHandle = 12;
}  // namespace

MosaicWall::MosaicWall(MosaicModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  setMinimumSize(320, 200);
  now_ = QDateTime::currentDateTime();
  clockTimer_ = new QTimer(this);
  clockTimer_->setInterval(1000);
  connect(clockTimer_, &QTimer::timeout, this, [this]() {
    now_ = QDateTime::currentDateTime();
    updateTilesOfType(TileType::AnalogClock);
    updateTilesOfType(TileType::DigitalClock);
  });
  clockTimer_->start();
  blinkTimer_ = new QTimer(this);
  blinkTimer_->setInterval(500);
  connect(blinkTimer_, &QTimer::timeout, this, [this]() {
    blinkPhase_ = !blinkPhase_;
    for (const TileConfig& t : layout_.tiles) {
      if (t.type != TileType::Video) continue;
      const ChannelState* c = model_->channel(t.channelId);
      if (c && c->hasAlarm() && !c->acknowledged) update(tileRect(t));
    }
  });
  blinkTimer_->start();
  connect(model_, &MosaicModel::channelChanged, this, &MosaicWall::updateChannelTiles);
  connect(model_, &MosaicModel::channelsChanged, this, [this]() {
    rebuildIndex();
    update();
  });
  connect(model_, &MosaicModel::etr290Changed, this, [this]() { updateTilesOfType(TileType::Etr290Status); });
  auto alarmsChanged = [this](const QString&, AlarmType) { updateTilesOfType(TileType::AlarmSummary); };
  connect(model_, &MosaicModel::alarmRaised, this, alarmsChanged);
  connect(model_, &MosaicModel::alarmCleared, this, alarmsChanged);
}

// ------------------------------------------------------------------------------------------- layout

void MosaicWall::setWallLayout(const WallLayout& layout) {
  layout_ = layout;
  solo_ = -1;
  if (!layout_.tile(selected_)) selected_ = -1;
  if (!layout_.tile(listening_)) listening_ = -1;
  rebuildIndex();
  update();
  Q_EMIT selectionChanged(selected_);
}

bool MosaicWall::updateTile(const TileConfig& tile) {
  TileConfig* t = layout_.tile(tile.id);
  if (!t || !layout_.isFree(tile.cells, tile.id)) return false;
  *t = tile;
  rebuildIndex();
  update();
  Q_EMIT layoutEdited();
  return true;
}

int MosaicWall::addTile(TileType type, const QString& channelId) {
  const QPoint cell = layout_.firstFreeCell();
  if (cell.x() < 0) return -1;
  TileConfig t;
  t.id = layout_.nextTileId();
  t.type = type;
  t.cells = QRect(cell, QSize(1, 1));
  t.channelId = channelId;
  layout_.tiles.append(t);
  rebuildIndex();
  setSelectedTile(t.id);
  update();
  Q_EMIT layoutEdited();
  return t.id;
}

bool MosaicWall::removeTile(int tileId) {
  for (int i = 0; i < layout_.tiles.size(); ++i) {
    if (layout_.tiles[i].id != tileId) continue;
    layout_.tiles.removeAt(i);
    if (selected_ == tileId) selected_ = -1;
    if (solo_ == tileId) solo_ = -1;
    if (listening_ == tileId) listening_ = -1;
    rebuildIndex();
    update();
    Q_EMIT selectionChanged(selected_);
    Q_EMIT layoutEdited();
    return true;
  }
  return false;
}

void MosaicWall::rebuildIndex() {
  tilesByChannel_.clear();
  for (const TileConfig& t : layout_.tiles) {
    if (!t.channelId.isEmpty()) tilesByChannel_[t.channelId].append(t.id);
    if (t.type == TileType::RadioList)
      for (const ChannelState& c : model_->channels())
        if (c.radio) tilesByChannel_[c.id].append(t.id);
  }
}

// ------------------------------------------------------------------------------------------- state

void MosaicWall::setEditMode(bool edit) {
  edit_ = edit;
  if (edit) solo_ = -1;
  update();
}

void MosaicWall::setSolo(int tileId) {
  solo_ = layout_.tile(tileId) ? tileId : -1;
  update();
}

void MosaicWall::setListening(int tileId) {
  const int old = listening_;
  listening_ = layout_.tile(tileId) ? tileId : -1;
  if (const TileConfig* t = layout_.tile(old)) update(tileRect(*t));
  if (const TileConfig* t = layout_.tile(listening_)) update(tileRect(*t));
}

void MosaicWall::setSelectedTile(int tileId) {
  if (selected_ == tileId) return;
  selected_ = layout_.tile(tileId) ? tileId : -1;
  update();
  Q_EMIT selectionChanged(selected_);
}

void MosaicWall::setBlinkEnabled(bool enabled) {
  blink_ = enabled;
  update();
}

QSizeF MosaicWall::cellSize() const {
  return QSizeF(double(width()) / qMax(1, layout_.columns), double(height()) / qMax(1, layout_.rows));
}

QRect MosaicWall::tileRect(const TileConfig& t) const {
  if (solo_ >= 0) return t.id == solo_ ? rect() : QRect();
  const QSizeF cs = cellSize();
  const int x0 = int(t.cells.x() * cs.width()), y0 = int(t.cells.y() * cs.height());
  const int x1 = int((t.cells.x() + t.cells.width()) * cs.width()), y1 = int((t.cells.y() + t.cells.height()) * cs.height());
  return QRect(x0, y0, x1 - x0 - kGap, y1 - y0 - kGap);
}

QPoint MosaicWall::cellAt(const QPoint& pos) const {
  const QSizeF cs = cellSize();
  return QPoint(qBound(0, int(pos.x() / cs.width()), layout_.columns - 1), qBound(0, int(pos.y() / cs.height()), layout_.rows - 1));
}

int MosaicWall::tileAt(const QPoint& pos) const {
  for (const TileConfig& t : layout_.tiles)
    if (tileRect(t).contains(pos)) return t.id;
  return -1;
}

void MosaicWall::updateChannelTiles(const QString& channelId) {
  const auto it = tilesByChannel_.constFind(channelId);
  if (it == tilesByChannel_.constEnd()) return;
  for (int id : it.value())
    if (const TileConfig* t = layout_.tile(id)) update(tileRect(*t));
}

void MosaicWall::updateTilesOfType(TileType type) {
  for (const TileConfig& t : layout_.tiles)
    if (t.type == type) update(tileRect(t));
}

// ------------------------------------------------------------------------------------------- painting

void MosaicWall::paintEvent(QPaintEvent* e) {
  QPainter p(this);
  p.fillRect(e->rect(), QColor(0x05, 0x05, 0x07));
  TilePaintContext ctx;
  ctx.model = model_;
  ctx.now = now_;
  ctx.blinkPhase = blinkPhase_;
  ctx.blinkEnabled = blink_;
  const QSizeF cs = cellSize();
  if (edit_) {
    p.setPen(QPen(QColor(0x3b, 0x82, 0xf6, 90), 1, Qt::DotLine));
    for (int x = 1; x < layout_.columns; ++x) p.drawLine(QPointF(x * cs.width() - kGap / 2.0, 0), QPointF(x * cs.width() - kGap / 2.0, height()));
    for (int y = 1; y < layout_.rows; ++y) p.drawLine(QPointF(0, y * cs.height() - kGap / 2.0), QPointF(width(), y * cs.height() - kGap / 2.0));
  }
  for (const TileConfig& t : layout_.tiles) {
    const QRect r = tileRect(t);
    if (r.isEmpty() || !r.intersects(e->rect())) continue;
    ctx.listening = t.id == listening_;
    ctx.solo = t.id == solo_;
    paintTile(p, r, t, ctx);
    ++paintedTiles_;
    if (edit_ || t.id == selected_) {
      const ThemeManager& tm = ThemeManager::instance();
      p.setPen(QPen(t.id == selected_ ? tm.accent() : QColor(0x9c, 0xa3, 0xaf), t.id == selected_ ? 3 : 1));
      p.setBrush(Qt::NoBrush);
      p.drawRect(r.adjusted(1, 1, -2, -2));
      if (edit_) {
        p.fillRect(QRect(r.right() - kHandle, r.bottom() - kHandle, kHandle, kHandle), t.id == selected_ ? tm.accent() : QColor(0x9c, 0xa3, 0xaf));
        p.setPen(Qt::white);
        p.setFont(font());
        p.fillRect(QRect(r.left() + 2, r.top() + 2, 150, 16), QColor(0, 0, 0, 170));
        p.drawText(QRect(r.left() + 5, r.top() + 2, 150, 16), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("#%1 %2 %3x%4").arg(t.id).arg(tileTypeName(t.type)).arg(t.cells.width()).arg(t.cells.height()));
      }
    }
  }
}

// ------------------------------------------------------------------------------------------- interaction

void MosaicWall::mousePressEvent(QMouseEvent* e) {
  const QPoint pos = compat::pos(e).toPoint();
  const int id = tileAt(pos);
  setSelectedTile(id);
  setFocus();
  if (!edit_ || id < 0 || e->button() != Qt::LeftButton) return;
  const TileConfig* t = layout_.tile(id);
  const QRect r = tileRect(*t);
  drag_ = QRect(r.right() - kHandle, r.bottom() - kHandle, kHandle + 1, kHandle + 1).contains(pos) ? Drag::Resize : Drag::Move;
  dragStartCell_ = cellAt(pos);
  dragStartCells_ = t->cells;
}

void MosaicWall::mouseMoveEvent(QMouseEvent* e) {
  const QPoint pos = compat::pos(e).toPoint();
  if (edit_ && drag_ == Drag::None) {
    const int id = tileAt(pos);
    const TileConfig* t = layout_.tile(id);
    const bool onHandle = t && QRect(tileRect(*t).right() - kHandle, tileRect(*t).bottom() - kHandle, kHandle + 1, kHandle + 1).contains(pos);
    setCursor(onHandle ? Qt::SizeFDiagCursor : (t ? Qt::SizeAllCursor : Qt::ArrowCursor));
    return;
  }
  if (!edit_ || drag_ == Drag::None) return;
  TileConfig* t = layout_.tile(selected_);
  if (!t) return;
  const QPoint cell = cellAt(pos);
  const QPoint delta = cell - dragStartCell_;
  QRect candidate = dragStartCells_;
  if (drag_ == Drag::Move)
    candidate.moveTopLeft(dragStartCells_.topLeft() + delta);
  else
    candidate.setSize(QSize(qMax(1, dragStartCells_.width() + delta.x()), qMax(1, dragStartCells_.height() + delta.y())));
  if (candidate != t->cells && layout_.isFree(candidate, t->id)) {
    t->cells = candidate;
    update();
  }
}

void MosaicWall::mouseReleaseEvent(QMouseEvent*) {
  if (drag_ != Drag::None) {
    drag_ = Drag::None;
    if (const TileConfig* t = layout_.tile(selected_))
      if (t->cells != dragStartCells_) Q_EMIT layoutEdited();
  }
}

void MosaicWall::mouseDoubleClickEvent(QMouseEvent* e) {
  if (edit_) return;
  const int id = tileAt(compat::pos(e).toPoint());
  if (id >= 0) Q_EMIT tileActivated(id);
}

void MosaicWall::contextMenuEvent(QContextMenuEvent* e) {
  const int id = tileAt(e->pos());
  setSelectedTile(id);
  Q_EMIT contextMenuRequested(id, e->globalPos());
}

void MosaicWall::keyPressEvent(QKeyEvent* e) {
  if (e->key() == Qt::Key_Escape && solo_ >= 0) {
    setSolo(-1);
    return;
  }
  if (edit_ && (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && selected_ >= 0) {
    removeTile(selected_);
    return;
  }
  QWidget::keyPressEvent(e);
}

}  // namespace mats::gui::mosaic
