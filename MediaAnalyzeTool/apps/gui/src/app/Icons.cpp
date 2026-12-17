#include "app/Icons.h"

#include <QBuffer>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QIconEngine>
#include <QImageReader>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#if MATS_GUI_HAVE_QTSVG
#include <QSvgRenderer>
#endif

#include "app/ThemeManager.h"

namespace mats::gui {

namespace {

int g_generation = 0;  // bumped on theme change so engines drop their pixmap caches

QByteArray loadSvg(const QString& name) {
  QFile f(QStringLiteral(":/icons/%1.svg").arg(name));
  if (!f.open(QIODevice::ReadOnly)) return QByteArray();
  return f.readAll();
}

// Renders the SVG into a square image of `px` device pixels. Uses QSvgRenderer when available, otherwise the SVG
// image format plugin through QImageReader.
QImage renderSvg(const QByteArray& svg, int px) {
  px = qMax(1, px);
  QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);
#if MATS_GUI_HAVE_QTSVG
  QSvgRenderer renderer(svg);
  if (renderer.isValid()) {
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    renderer.render(&p, QRectF(0, 0, px, px));
  }
#else
  QBuffer buf;
  buf.setData(svg);
  buf.open(QIODevice::ReadOnly);
  QImageReader reader(&buf, "svg");
  reader.setScaledSize(QSize(px, px));
  const QImage loaded = reader.read();
  if (!loaded.isNull()) {
    QPainter p(&img);
    p.drawImage(0, 0, loaded.convertToFormat(QImage::Format_ARGB32_Premultiplied));
  }
#endif
  return img;
}

// Recolours a monochrome rendering (keeps alpha, replaces RGB by `color`).
QImage tint(QImage img, const QColor& color) {
  if (!color.isValid()) return img;
  QPainter p(&img);
  p.setCompositionMode(QPainter::CompositionMode_SourceIn);
  p.fillRect(QRect(0, 0, img.width(), img.height()), color);
  return img;
}

// Icon engine that renders lazily with the *current* theme colour (unless a fixed colour is given), so every
// QIcon handed out stays correct after a theme switch.
class SvgIconEngine : public QIconEngine {
 public:
  SvgIconEngine(QByteArray svg, QColor fixedColor, bool multicolor)
      : svg_(std::move(svg)), fixed_(fixedColor), multicolor_(multicolor) {}

  QColor colorFor(QIcon::Mode mode) const {
    QColor c = multicolor_ ? QColor() : (fixed_.isValid() ? fixed_ : ThemeManager::instance().iconColor());
    if (!multicolor_ && mode == QIcon::Disabled) c.setAlphaF(0.4);
    return c;
  }

  QPixmap render(const QSize& size, QIcon::Mode mode, qreal scale) {
    if (generation_ != g_generation) {
      cache_.clear();
      generation_ = g_generation;
    }
    const int px = qMax(1, int(qMin(size.width(), size.height()) * scale));
    const QColor c = colorFor(mode);
    const QString key = QStringLiteral("%1|%2|%3").arg(px).arg(int(mode)).arg(c.isValid() ? c.name(QColor::HexArgb) : QStringLiteral("mc"));
    auto it = cache_.find(key);
    if (it != cache_.end()) return it.value();
    QPixmap pm = QPixmap::fromImage(tint(renderSvg(svg_, px), c));
    pm.setDevicePixelRatio(scale);
    cache_.insert(key, pm);
    return pm;
  }

  void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State) override {
    const qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : 1.0;
    const QPixmap pm = render(rect.size(), mode, dpr);
    const QSizeF logical = QSizeF(pm.size()) / pm.devicePixelRatio();
    const QRectF target(rect.left() + (rect.width() - logical.width()) / 2.0, rect.top() + (rect.height() - logical.height()) / 2.0,
                        logical.width(), logical.height());
    painter->drawPixmap(target, pm, QRectF(QPointF(0, 0), QSizeF(pm.size())));
  }
  QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State) override { return render(size, mode, 1.0); }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State, qreal scale) override { return render(size, mode, scale); }
#endif
  QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override {
    const int s = qMin(size.width(), size.height());
    return QSize(s, s);
  }
  QIconEngine* clone() const override { return new SvgIconEngine(svg_, fixed_, multicolor_); }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  bool isNull() override { return svg_.isEmpty(); }
#else
  // Qt 5: scaledPixmap()/isNull() are reached through virtual_hook().
  void virtual_hook(int id, void* data) override {
    if (id == QIconEngine::ScaledPixmapHook) {
      auto* arg = static_cast<QIconEngine::ScaledPixmapArgument*>(data);
      arg->pixmap = render(arg->size, arg->mode, arg->scale);
    } else if (id == QIconEngine::IsNullHook) {
      *static_cast<bool*>(data) = svg_.isEmpty();
    } else {
      QIconEngine::virtual_hook(id, data);
    }
  }
#endif

 private:
  QByteArray svg_;
  QColor fixed_;
  bool multicolor_;
  int generation_ = g_generation;
  QHash<QString, QPixmap> cache_;
};

}  // namespace

bool Icons::exists(const QString& name) { return QFile::exists(QStringLiteral(":/icons/%1.svg").arg(name)); }

void Icons::invalidateCache() { ++g_generation; }

QPixmap Icons::pixmap(const QString& name, int size, const QColor& color) {
  const QByteArray svg = loadSvg(name);
  if (svg.isEmpty()) return QPixmap();
  qreal dpr = 1.0;
  if (QGuiApplication::instance())
    for (QScreen* s : QGuiApplication::screens()) dpr = qMax(dpr, s->devicePixelRatio());
  QPixmap pm = QPixmap::fromImage(tint(renderSvg(svg, int(size * dpr)), color));
  pm.setDevicePixelRatio(dpr);
  return pm;
}

QIcon Icons::icon(const QString& name, const QColor& color) {
  const QByteArray svg = loadSvg(name);
  if (svg.isEmpty()) return QIcon();
  return QIcon(new SvgIconEngine(svg, color, false));
}

QIcon Icons::icon(const QString& name) { return icon(name, QColor()); }

QIcon Icons::appIcon() {
  const QByteArray svg = loadSvg(QStringLiteral("app"));
  if (svg.isEmpty()) return QIcon();
  return QIcon(new SvgIconEngine(svg, QColor(), true));
}

}  // namespace mats::gui
