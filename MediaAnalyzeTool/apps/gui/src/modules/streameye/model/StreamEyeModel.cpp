#include "modules/streameye/model/StreamEyeModel.h"

#include <QMap>
#include <algorithm>
#include <cmath>
#include <utility>

namespace mats::gui::se {

namespace {
constexpr int kLazyBlocksCache = 6;
constexpr int kLazyImagesCache = 4;
constexpr int kTreeCache = 96;

template <typename K, typename V>
void lruInsert(QHash<K, V>& hash, QVector<K>& order, const K& key, const V& value, int capacity) {
  if (!hash.contains(key)) order.append(key);
  hash.insert(key, value);
  while (order.size() > capacity) hash.remove(order.takeFirst());
}

}  // namespace

// ================================================================================================ helpers

int TreeNode::nodeCount() const {
  int n = 1;
  for (const TreeNode& c : children) n += c.nodeCount();
  return n;
}

QColor pictureTypeColor(char type) {
  switch (type) {
    case 'I': return QColor(0xf0, 0x55, 0x2b);
    case 'P': return QColor(0x3b, 0x6c, 0xe8);
    case 'B': return QColor(0x3c, 0xc0, 0x4a);
    default: return QColor(0x9c, 0xa3, 0xaf);
  }
}

QString pictureTypeName(const PictureEntry& p) {
  QString t = QString(QLatin1Char(p.type == '?' ? '-' : p.type));
  QStringList deco;
  if (p.isIdr()) deco << QStringLiteral("IDR");
  else if (p.isKey() && p.type == 'I') deco << QStringLiteral("key");
  if (p.isHidden()) deco << QStringLiteral("hidden");
  if (p.type == 'B' && !p.isReference()) deco << QStringLiteral("non-ref");
  if (!deco.isEmpty()) t += QStringLiteral(" (") + deco.join(QStringLiteral(", ")) + QLatin1Char(')');
  return t;
}

QString formatTime(double seconds) {
  if (seconds < 0) seconds = 0;
  const qint64 ms = qint64(std::llround(seconds * 1000.0));
  const qint64 h = ms / 3600000, m = (ms / 60000) % 60, s = (ms / 1000) % 60, f = ms % 1000;
  return QStringLiteral("%1:%2:%3.%4")
      .arg(h, 2, 10, QLatin1Char('0'))
      .arg(m, 2, 10, QLatin1Char('0'))
      .arg(s, 2, 10, QLatin1Char('0'))
      .arg(f, 3, 10, QLatin1Char('0'));
}

QString formatThousands(qint64 v) {
  const bool neg = v < 0;
  QString digits = QString::number(neg ? -v : v);
  QString out;
  const int n = int(digits.size());
  for (int i = 0; i < n; ++i) {
    if (i > 0 && (n - i) % 3 == 0) out += QLatin1Char(' ');
    out += digits.at(i);
  }
  return neg ? QStringLiteral("-") + out : out;
}

QString blockCatName(BlockCat c) {
  switch (c) {
    case BlockCat::Intra: return QStringLiteral("intra");
    case BlockCat::InterL0: return QStringLiteral("Pred_L0");
    case BlockCat::InterL1: return QStringLiteral("Pred_L1");
    case BlockCat::InterBi: return QStringLiteral("Pred_BI");
    case BlockCat::Skip: return QStringLiteral("skip");
    case BlockCat::Merge: return QStringLiteral("merge/direct");
    case BlockCat::Pcm: return QStringLiteral("PCM");
    default: return QStringLiteral("unknown");
  }
}

QColor blockCatColor(BlockCat c) {
  switch (c) {
    case BlockCat::Intra: return QColor(0xe8, 0x2a, 0x2a);
    case BlockCat::InterL0: return QColor(0x2f, 0x6b, 0xff);
    case BlockCat::InterL1: return QColor(0x10, 0xb8, 0xc8);
    case BlockCat::InterBi: return QColor(0x30, 0xc0, 0x40);
    case BlockCat::Skip: return QColor(0xa0, 0xa8, 0xb4);
    case BlockCat::Merge: return QColor(0x8a, 0x5c, 0xf0);
    case BlockCat::Pcm: return QColor(0xf0, 0xc0, 0x20);
    default: return QColor(0x60, 0x60, 0x60);
  }
}

namespace {
template <typename Vec>
int indexAt(const Vec& v, const QPoint& p) {
  for (int i = 0; i < int(v.size()); ++i)
    if (v[i].r.contains(p)) return i;
  return -1;
}
}  // namespace

int PictureBlocks::cuIndexAt(const QPoint& p) const { return indexAt(cus, p); }
int PictureBlocks::puIndexAt(const QPoint& p) const { return indexAt(pus, p); }
int PictureBlocks::tuIndexAt(const QPoint& p) const { return indexAt(tus, p); }

QRect PictureBlocks::ctuRect(const QPoint& p) const {
  const int s = qMax(1, ctuSize);
  return QRect((p.x() / s) * s, (p.y() / s) * s, s, s);
}

SyntaxGroup syntaxGroupOf(const QString& elementName) {
  const QString n = elementName.toLower();
  auto has = [&n](const char* s) { return n.contains(QLatin1String(s)); };
  if (has("sao")) return SyntaxGroup::Filter;
  if (has("merge") || has("inter_pred") || has("ref_idx") || has("refidx") || has("mvd") || has("mvp")) return SyntaxGroup::Motion;
  if (has("coeff") || has("sig_") || has("cbf") || has("qp_delta") || has("qpdelta") || has("transform") || has("rdpcm") ||
      has("res_scale") || has("chroma_qp_offset") || has("cbp") || has("last_sig") || has("coded_sub_block") || has("pcm_sample"))
    return SyntaxGroup::Residual;
  if (has("split_cu") || has("skip") || has("pred_mode") || has("part_mode") || has("intra") || has("mpm") || has("mb_type") ||
      has("mbtype") || has("sub_mb") || has("submb") || has("field") || has("pcm") || has("bypass") || has("chromamode"))
    return SyntaxGroup::Mode;
  return SyntaxGroup::Other;
}

QString syntaxGroupName(SyntaxGroup g) {
  switch (g) {
    case SyntaxGroup::Mode: return QStringLiteral("partition / mode");
    case SyntaxGroup::Motion: return QStringLiteral("motion");
    case SyntaxGroup::Residual: return QStringLiteral("residual");
    case SyntaxGroup::Filter: return QStringLiteral("SAO / filter");
    default: return QStringLiteral("other");
  }
}

QString statCategoryName(StatCategory c) {
  switch (c) {
    case StatCategory::PuInter: return QStringLiteral("pu type inter");
    case StatCategory::PuIntra: return QStringLiteral("pu type intra");
    case StatCategory::CuSize: return QStringLiteral("cu size");
    case StatCategory::TuSize: return QStringLiteral("tu size");
    case StatCategory::Qp: return QStringLiteral("qp");
    case StatCategory::Mv: return QStringLiteral("mv");
    case StatCategory::RefIdx: return QStringLiteral("ref idx");
    case StatCategory::SyntaxBits: return QStringLiteral("syntax bits");
    default: return QString();
  }
}

LazySource::~LazySource() = default;
bool LazySource::syntaxTree(int, TreeNode*, QString* error) const {
  if (error) *error = QStringLiteral("syntax trees are not available for this source");
  return false;
}
bool LazySource::blockInfo(int, const PictureBlocks&, const QPoint&, TreeNode*) const { return false; }
std::shared_ptr<const PictureBlocks> LazySource::blocks(int) const { return nullptr; }
QImage LazySource::image(int) const { return QImage(); }
QImage LazySource::thumbnail(int) const { return QImage(); }

// ================================================================================================ model

StreamEyeModel::StreamEyeModel(QObject* parent) : QObject(parent) {}
StreamEyeModel::~StreamEyeModel() = default;

void StreamEyeModel::clear() {
  sourcePath_.clear();
  demo_ = false;
  streams_.clear();
  currentStream_ = 0;
  pictures_.clear();
  displayOrder_.clear();
  displayPos_.clear();
  maxBits_ = 0;
  summary_ = StreamSummary();
  headers_ = TreeNode();
  units_.clear();
  firstUnit_.clear();
  raw_.clear();
  dpb_.clear();
  buffer_ = BufferSeries();
  messages_.clear();
  blocks_.clear();
  images_.clear();
  lumas_.clear();
  thumbs_.clear();
  lumaBitDepth_ = 8;
  lazy_.reset();
  lazyBlocks_.clear();
  lazyBlocksOrder_.clear();
  lazyImages_.clear();
  lazyImagesOrder_.clear();
  lazyThumbs_.clear();
  treeCache_.clear();
  treeCacheOrder_.clear();
  streamStatsCache_.clear();
  current_ = -1;
  selectedBlock_ = QPoint(-1, -1);
  selectedUnit_ = -1;
  hexByte_ = -1;
  hexBitOffset_ = hexBitLength_ = 0;
  comments_.clear();
  progressStage_.clear();
  progress_ = -1.0;
  Q_EMIT cleared();
  Q_EMIT sourceChanged();
  Q_EMIT streamsChanged();
  Q_EMIT picturesChanged();
  Q_EMIT summaryChanged();
  Q_EMIT headersChanged();
  Q_EMIT unitsChanged();
  Q_EMIT rawBytesChanged();
  Q_EMIT dpbChanged();
  Q_EMIT bufferChanged();
  Q_EMIT messagesChanged();
  Q_EMIT blocksChanged(-1);
  Q_EMIT imageChanged(-1);
  Q_EMIT currentPictureChanged(-1);
  Q_EMIT selectedBlockChanged(selectedBlock_);
  Q_EMIT selectedUnitChanged(-1);
  Q_EMIT hexHighlightChanged();
  Q_EMIT commentsChanged();
  Q_EMIT progressChanged(QString(), -1.0);
}

void StreamEyeModel::setSourceInfo(const QString& path, bool demo) {
  sourcePath_ = path;
  demo_ = demo;
  Q_EMIT sourceChanged();
}

void StreamEyeModel::setStreams(const QStringList& names, int current) {
  streams_ = names;
  currentStream_ = current;
  Q_EMIT streamsChanged();
}

// ------------------------------------------------------------------------------------------------ pictures

void StreamEyeModel::setPictures(const QVector<PictureEntry>& pictures) {
  pictures_ = pictures;
  maxBits_ = 0;
  for (const PictureEntry& p : pictures_) maxBits_ = qMax(maxBits_, p.bits());
  rebuildOrder();
  streamStatsCache_.clear();
  Q_EMIT picturesChanged();
  if (current_ >= pictureCount()) setCurrentPicture(pictureCount() - 1);
}

void StreamEyeModel::rebuildOrder() {
  const int n = pictureCount();
  displayOrder_.resize(n);
  for (int i = 0; i < n; ++i) displayOrder_[i] = i;
  std::stable_sort(displayOrder_.begin(), displayOrder_.end(), [this](int a, int b) {
    const int da = pictures_[a].displayIndex, db = pictures_[b].displayIndex;
    if (da < 0 || db < 0) return da >= 0 && db < 0;
    return da < db;
  });
  displayPos_.fill(0, n);
  for (int i = 0; i < n; ++i) displayPos_[displayOrder_[i]] = i;
}

const PictureEntry* StreamEyeModel::picture(int decodeIndex) const {
  if (decodeIndex < 0 || decodeIndex >= pictureCount()) return nullptr;
  return &pictures_[decodeIndex];
}

int StreamEyeModel::decodeIndexAtDisplay(int displayPosition) const {
  if (displayPosition < 0 || displayPosition >= int(displayOrder_.size())) return -1;
  return displayOrder_[displayPosition];
}

int StreamEyeModel::displayPositionOf(int decodeIndex) const {
  if (decodeIndex < 0 || decodeIndex >= int(displayPos_.size())) return -1;
  return displayPos_[decodeIndex];
}

// ------------------------------------------------------------------------------------------------ summary / units

void StreamEyeModel::setSummary(const StreamSummary& s) {
  summary_ = s;
  Q_EMIT summaryChanged();
}

void StreamEyeModel::setHeaders(const TreeNode& headers) {
  headers_ = headers;
  Q_EMIT headersChanged();
}

void StreamEyeModel::setUnits(const QVector<SyntaxUnitEntry>& units) {
  units_ = units;
  treeCache_.clear();
  treeCacheOrder_.clear();
  firstUnit_.fill(-1, pictureCount());
  for (const SyntaxUnitEntry& u : units_)
    if (u.picture >= 0 && u.picture < int(firstUnit_.size()) && firstUnit_[u.picture] < 0) firstUnit_[u.picture] = u.index;
  Q_EMIT unitsChanged();
}

int StreamEyeModel::firstUnitOfPicture(int decodeIndex) const {
  if (decodeIndex < 0 || decodeIndex >= int(firstUnit_.size())) return -1;
  return firstUnit_[decodeIndex];
}

void StreamEyeModel::setRawBytes(const QByteArray& bytes) {
  raw_ = bytes;
  Q_EMIT rawBytesChanged();
}

bool StreamEyeModel::syntaxTree(int unitIndex, TreeNode* out, QString* error) const {
  auto it = treeCache_.constFind(unitIndex);
  if (it != treeCache_.constEnd()) {
    *out = it.value();
    return true;
  }
  if (!lazy_) {
    if (error) *error = tr("no syntax source");
    return false;
  }
  TreeNode t;
  if (!lazy_->syntaxTree(unitIndex, &t, error)) return false;
  lruInsert(treeCache_, treeCacheOrder_, unitIndex, t, kTreeCache);
  *out = t;
  return true;
}

// ------------------------------------------------------------------------------------------------ DPB / buffer / messages

void StreamEyeModel::setDpb(const QVector<DpbView>& dpb) {
  dpb_.clear();
  for (const DpbView& d : dpb) dpb_.insert(d.decodeIndex, d);
  Q_EMIT dpbChanged();
}

const DpbView* StreamEyeModel::dpb(int decodeIndex) const {
  auto it = dpb_.constFind(decodeIndex);
  return it == dpb_.constEnd() ? nullptr : &it.value();
}

void StreamEyeModel::setBuffer(const BufferSeries& buffer) {
  buffer_ = buffer;
  Q_EMIT bufferChanged();
}

void StreamEyeModel::addMessages(const QVector<Message>& messages) {
  if (messages.isEmpty()) return;
  messages_ += messages;
  Q_EMIT messagesChanged();
}

// ------------------------------------------------------------------------------------------------ blocks

void StreamEyeModel::setBlocks(int decodeIndex, std::shared_ptr<const PictureBlocks> blocks) {
  if (blocks)
    blocks_.insert(decodeIndex, std::move(blocks));
  else
    blocks_.remove(decodeIndex);
  streamStatsCache_.clear();
  Q_EMIT blocksChanged(decodeIndex);
}

std::shared_ptr<const PictureBlocks> StreamEyeModel::blocks(int decodeIndex) const {
  auto it = blocks_.constFind(decodeIndex);
  if (it != blocks_.constEnd()) return it.value();
  auto lit = lazyBlocks_.constFind(decodeIndex);
  if (lit != lazyBlocks_.constEnd()) return lit.value();
  if (!lazy_ || decodeIndex < 0 || decodeIndex >= pictureCount()) return nullptr;
  std::shared_ptr<const PictureBlocks> b = lazy_->blocks(decodeIndex);
  if (b) lruInsert(lazyBlocks_, lazyBlocksOrder_, decodeIndex, b, kLazyBlocksCache);
  return b;
}

bool StreamEyeModel::hasBlockData() const {
  if (!blocks_.isEmpty()) return true;
  return current_ >= 0 && blocks(current_) != nullptr;
}

TreeNode StreamEyeModel::blockInfo(int decodeIndex, const QPoint& pos) const {
  TreeNode root;
  std::shared_ptr<const PictureBlocks> b = blocks(decodeIndex);
  if (!b) {
    root.add(tr("no block data"), tr("for picture %1").arg(decodeIndex));
    return root;
  }
  if (lazy_ && lazy_->blockInfo(decodeIndex, *b, pos, &root)) return root;
  // Generic description from the block structures.
  const int cuIdx = b->cuIndexAt(pos);
  const int puIdx = b->puIndexAt(pos);
  const int tuIdx = b->tuIndexAt(pos);
  const QRect ctu = b->ctuRect(pos);
  const int ctuCols = qMax(1, (b->size.width() + b->ctuSize - 1) / qMax(1, b->ctuSize));
  const int ctuAddr = (ctu.y() / qMax(1, b->ctuSize)) * ctuCols + ctu.x() / qMax(1, b->ctuSize);
  root.add(tr("location / idx"), QStringLiteral("%1x%2 / %3").arg(pos.x()).arg(pos.y()).arg(cuIdx));
  root.add(b->macroblocks ? tr("mb addr") : tr("ctu addr"), QString::number(ctuAddr));
  if (!b->ctuSlice.isEmpty() && ctuAddr < int(b->ctuSlice.size())) root.add(tr("slice idx"), QString::number(b->ctuSlice[ctuAddr]));
  if (cuIdx >= 0) {
    const Block& cu = b->cus[cuIdx];
    TreeNode& s = root.addSection(b->macroblocks ? tr("macroblock") : tr("coding unit"));
    s.add(tr("location"), QStringLiteral("%1x%2 / %3x%4").arg(cu.r.width()).arg(cu.r.height()).arg(cu.r.x()).arg(cu.r.y()));
    s.add(tr("type"), blockCatName(cu.cat));
    if (!b->macroblocks) s.add(tr("depth"), QString::number(cu.depth));
    s.add(tr("qp"), QString::number(cu.qp));
    if (cu.bits > 0) s.add(tr("bits"), QString::number(cu.bits));
  }
  if (puIdx >= 0) {
    const Block& pu = b->pus[puIdx];
    TreeNode& s = root.addSection(b->macroblocks ? tr("partition") : tr("prediction unit"));
    s.add(tr("dimensions"), QStringLiteral("%1x%2").arg(pu.r.width()).arg(pu.r.height()));
    s.add(tr("inter type"), blockCatName(pu.cat));
    if (pu.cat != BlockCat::Intra) s.add(tr("merge_flag"), pu.merge ? QStringLiteral("1") : QStringLiteral("0"));
    if (pu.ref0 >= 0) s.add(tr("ref_idx_l0"), QString::number(pu.ref0));
    if (pu.ref1 >= 0) s.add(tr("ref_idx_l1"), QString::number(pu.ref1));
    for (const MotionVec& mv : b->mvs) {
      if (!pu.r.contains(mv.origin.toPoint())) continue;
      s.add(mv.list == 0 ? tr("L0 mv") : tr("L1 mv"), QStringLiteral("%1, %2 (px)").arg(mv.delta.x(), 0, 'f', 2).arg(mv.delta.y(), 0, 'f', 2));
    }
  }
  if (tuIdx >= 0) {
    const Block& tu = b->tus[tuIdx];
    TreeNode& s = root.addSection(tr("transform unit"));
    s.add(tr("dimensions"), QStringLiteral("%1x%2").arg(tu.r.width()).arg(tu.r.height()));
    s.add(tr("residual"), tu.cbf ? tr("yes") : tr("no"));
  }
  if (!b->source.isEmpty()) root.add(tr("source"), b->source);
  if (!b->note.isEmpty()) root.add(tr("note"), b->note);
  return root;
}

// ------------------------------------------------------------------------------------------------ images

void StreamEyeModel::setImage(int decodeIndex, const QImage& image, const QImage& luma) {
  images_.insert(decodeIndex, image);
  if (!luma.isNull()) lumas_.insert(decodeIndex, luma);
  Q_EMIT imageChanged(decodeIndex);
}

void StreamEyeModel::setThumbnail(int decodeIndex, const QImage& thumb) {
  thumbs_.insert(decodeIndex, thumb);
}

QImage StreamEyeModel::image(int decodeIndex) const {
  auto it = images_.constFind(decodeIndex);
  if (it != images_.constEnd()) return it.value();
  auto lit = lazyImages_.constFind(decodeIndex);
  if (lit != lazyImages_.constEnd()) return lit.value();
  if (!lazy_ || decodeIndex < 0 || decodeIndex >= pictureCount()) return QImage();
  QImage img = lazy_->image(decodeIndex);
  if (!img.isNull()) lruInsert(lazyImages_, lazyImagesOrder_, decodeIndex, img, kLazyImagesCache);
  return img;
}

QImage StreamEyeModel::luma(int decodeIndex) const { return lumas_.value(decodeIndex); }

QImage StreamEyeModel::thumbnail(int decodeIndex) const {
  auto it = thumbs_.constFind(decodeIndex);
  if (it != thumbs_.constEnd()) return it.value();
  auto lit = lazyThumbs_.constFind(decodeIndex);
  if (lit != lazyThumbs_.constEnd()) return lit.value();
  if (!lazy_ || decodeIndex < 0 || decodeIndex >= pictureCount()) return QImage();
  QImage t = lazy_->thumbnail(decodeIndex);
  if (!t.isNull()) lazyThumbs_.insert(decodeIndex, t);
  return t;
}

void StreamEyeModel::setLazySource(std::shared_ptr<LazySource> source) {
  lazy_ = std::move(source);
  lazyBlocks_.clear();
  lazyBlocksOrder_.clear();
  lazyImages_.clear();
  lazyImagesOrder_.clear();
  lazyThumbs_.clear();
  treeCache_.clear();
  treeCacheOrder_.clear();
  streamStatsCache_.clear();
  Q_EMIT blocksChanged(-1);
  Q_EMIT imageChanged(-1);
}

// ------------------------------------------------------------------------------------------------ selection

void StreamEyeModel::setCurrentPicture(int decodeIndex) {
  if (pictures_.isEmpty()) decodeIndex = -1;
  else decodeIndex = qBound(0, decodeIndex, pictureCount() - 1);
  if (decodeIndex == current_) return;
  current_ = decodeIndex;
  Q_EMIT currentPictureChanged(current_);
}

void StreamEyeModel::setSelectedBlock(const QPoint& pos) {
  if (pos == selectedBlock_) return;
  selectedBlock_ = pos;
  Q_EMIT selectedBlockChanged(pos);
}

void StreamEyeModel::setSelectedUnit(int unitIndex) {
  if (unitIndex == selectedUnit_) return;
  selectedUnit_ = unitIndex;
  Q_EMIT selectedUnitChanged(unitIndex);
}

void StreamEyeModel::setHexHighlight(qint64 byteOffset, qint64 bitOffset, qint64 bitLength) {
  hexByte_ = byteOffset;
  hexBitOffset_ = bitOffset;
  hexBitLength_ = bitLength;
  Q_EMIT hexHighlightChanged();
}

void StreamEyeModel::setDisplayOrderMode(bool display) {
  if (display == displayMode_) return;
  displayMode_ = display;
  Q_EMIT displayOrderModeChanged(display);
}

void StreamEyeModel::setOverlay(const OverlayOptions& o) {
  overlay_ = o;
  Q_EMIT overlayChanged();
}

void StreamEyeModel::setComment(int decodeIndex, const QString& text) {
  if (text.trimmed().isEmpty())
    comments_.remove(decodeIndex);
  else
    comments_.insert(decodeIndex, text);
  Q_EMIT commentsChanged();
}

void StreamEyeModel::setComments(const QMap<int, QString>& comments) {
  comments_ = comments;
  Q_EMIT commentsChanged();
}

void StreamEyeModel::setProgress(const QString& stage, double fraction) {
  progressStage_ = stage;
  progress_ = fraction;
  Q_EMIT progressChanged(stage, fraction);
}

// ================================================================================================ statistics

QVector<double> StreamEyeModel::syntaxGroupBits(int decodeIndex) const {
  auto it = blocks_.constFind(decodeIndex);
  std::shared_ptr<const PictureBlocks> b = it != blocks_.constEnd() ? it.value() : nullptr;
  if (!b && lazy_ && demo_) b = blocks(decodeIndex);
  QVector<double> out;
  if (!b || b->syntaxBits.isEmpty()) return out;
  out.fill(0.0, int(SyntaxGroup::Count));
  for (const auto& kv : b->syntaxBits) out[int(syntaxGroupOf(kv.first))] += kv.second;
  return out;
}

QVector<StatRow> StreamEyeModel::statistics(StatScope scope, StatCategory category, bool byArea) const {
  QVector<std::shared_ptr<const PictureBlocks>> pics;
  if (scope == StatScope::Picture) {
    if (std::shared_ptr<const PictureBlocks> b = blocks(current_)) pics.append(b);
    return computeStats(pics, category, byArea);
  }
  const int key = int(category) * 2 + (byArea ? 1 : 0);
  auto it = streamStatsCache_.constFind(key);
  if (it != streamStatsCache_.constEnd()) return it.value();
  if (!blocks_.isEmpty()) {
    QList<int> keys = blocks_.keys();
    std::sort(keys.begin(), keys.end());
    for (int k : keys) pics.append(blocks_.value(k));
  } else if (lazy_) {
    for (int i = 0; i < pictureCount(); ++i)
      if (std::shared_ptr<const PictureBlocks> b = lazy_->blocks(i)) pics.append(b);
  }
  QVector<StatRow> rows = computeStats(pics, category, byArea);
  if (!pics.isEmpty()) {
    StatRow r;
    r.name = tr("pictures with block data");
    r.value = QString::number(pics.size());
    rows.prepend(r);
  }
  streamStatsCache_.insert(key, rows);
  return rows;
}

QVector<StatRow> StreamEyeModel::computeStats(const QVector<std::shared_ptr<const PictureBlocks>>& pics, StatCategory category,
                                              bool byArea) const {
  QVector<StatRow> rows;
  auto row = [&rows](const QString& name, const QString& value, double percent = -1.0, int level = 0, const QColor& c = QColor()) {
    StatRow r;
    r.name = name;
    r.value = value;
    r.percent = percent;
    r.level = level;
    r.color = c;
    rows.append(r);
  };
  auto section = [&rows](const QString& name) {
    StatRow r;
    r.name = name;
    r.section = true;
    rows.append(r);
  };
  if (pics.isEmpty()) {
    row(tr("no block data"), tr("block level data is not available for this picture / stream"));
    return rows;
  }
  auto measure = [byArea](const Block& b) -> double { return byArea ? double(b.r.width()) * double(b.r.height()) : 1.0; };
  auto valueText = [](double v) { return formatThousands(qint64(std::llround(v))); };
  const bool mb = pics.first()->macroblocks;

  switch (category) {
    case StatCategory::PuInter: {
      double total = 0, l0 = 0, l1 = 0, bi = 0, skip = 0, merged = 0;
      QMap<int, double> ref0, ref1;
      for (const auto& p : pics)
        for (const Block& b : p->pus) {
          if (b.cat == BlockCat::Intra || b.cat == BlockCat::Pcm || b.cat == BlockCat::Unknown) continue;
          const double m = measure(b);
          total += m;
          if (b.cat == BlockCat::Skip) skip += m;
          else if (b.cat == BlockCat::InterL1) l1 += m;
          else if (b.cat == BlockCat::InterBi) bi += m;
          else l0 += m;
          if (b.merge && b.cat != BlockCat::Skip) merged += m;
          if (b.ref0 >= 0) ref0[b.ref0] += m;
          if (b.ref1 >= 0) ref1[b.ref1] += m;
        }
      auto p = [total](double v) { return total > 0 ? 100.0 * v / total : 0.0; };
      row(tr("total"), valueText(total), total > 0 ? 100.0 : 0.0, 0, blockCatColor(BlockCat::InterL0));
      section(tr("type"));
      row(QStringLiteral("Pred_L0"), valueText(l0), p(l0), 1, blockCatColor(BlockCat::InterL0));
      row(QStringLiteral("Pred_L1"), valueText(l1), p(l1), 1, blockCatColor(BlockCat::InterL1));
      row(QStringLiteral("Pred_BI"), valueText(bi), p(bi), 1, blockCatColor(BlockCat::InterBi));
      row(mb ? QStringLiteral("skip / direct") : QStringLiteral("skip"), valueText(skip), p(skip), 1, blockCatColor(BlockCat::Skip));
      row(mb ? tr("direct (non skip)") : tr("merged"), valueText(merged), p(merged), 0, blockCatColor(BlockCat::Merge));
      // mv summary
      double maxX = 0, maxY = 0, sumX = 0, sumY = 0, zero = 0;
      int n = 0;
      for (const auto& pp : pics)
        for (const MotionVec& v : pp->mvs) {
          maxX = qMax(maxX, std::abs(v.delta.x()));
          maxY = qMax(maxY, std::abs(v.delta.y()));
          sumX += std::abs(v.delta.x());
          sumY += std::abs(v.delta.y());
          if (v.delta.isNull()) zero += 1;
          ++n;
        }
      section(tr("mv"));
      row(tr("max x / y (px)"), QStringLiteral("%1 / %2").arg(maxX, 0, 'f', 2).arg(maxY, 0, 'f', 2), -1, 1);
      row(tr("avg x / y (px)"), n ? QStringLiteral("%1 / %2").arg(sumX / n, 0, 'f', 2).arg(sumY / n, 0, 'f', 2) : QStringLiteral("-"), -1, 1);
      row(tr("zero vectors"), QString::number(qint64(zero)), n ? 100.0 * zero / n : 0.0, 1);
      for (auto it = ref0.constBegin(); it != ref0.constEnd(); ++it)
        row(QStringLiteral("ref_idx_0[%1]").arg(it.key()), valueText(it.value()), p(it.value()), 1, blockCatColor(BlockCat::InterL0));
      for (auto it = ref1.constBegin(); it != ref1.constEnd(); ++it)
        row(QStringLiteral("ref_idx_1[%1]").arg(it.key()), valueText(it.value()), p(it.value()), 1, blockCatColor(BlockCat::InterL1));
      break;
    }
    case StatCategory::PuIntra: {
      double total = 0, pcm = 0;
      QMap<int, double> modes;
      QMap<QString, double> sizes;
      for (const auto& pp : pics)
        for (const Block& b : pp->pus) {
          if (b.cat != BlockCat::Intra && b.cat != BlockCat::Pcm) continue;
          const double m = measure(b);
          total += m;
          if (b.cat == BlockCat::Pcm) pcm += m;
          modes[b.intraMode] += m;
          sizes[QStringLiteral("%1x%2").arg(b.r.width(), 2, 10, QLatin1Char(' ')).arg(b.r.height())] += m;
        }
      auto p = [total](double v) { return total > 0 ? 100.0 * v / total : 0.0; };
      row(tr("total"), valueText(total), total > 0 ? 100.0 : 0.0, 0, blockCatColor(BlockCat::Intra));
      if (pcm > 0) row(QStringLiteral("PCM"), valueText(pcm), p(pcm), 0, blockCatColor(BlockCat::Pcm));
      section(tr("size"));
      QStringList sk = sizes.keys();
      std::sort(sk.begin(), sk.end(), [](const QString& a, const QString& b) { return a > b; });
      for (const QString& k : sk) row(k.trimmed(), valueText(sizes.value(k)), p(sizes.value(k)), 1, blockCatColor(BlockCat::Intra));
      section(tr("luma mode"));
      for (auto it = modes.constBegin(); it != modes.constEnd(); ++it) {
        QString name;
        if (it.key() < 0) name = tr("unknown");
        else if (mb) name = QStringLiteral("mode %1").arg(it.key());
        else if (it.key() == 0) name = QStringLiteral("PLANAR");
        else if (it.key() == 1) name = QStringLiteral("DC");
        else name = QStringLiteral("ANG_%1").arg(it.key());
        row(name, valueText(it.value()), p(it.value()), 1, blockCatColor(BlockCat::Intra));
      }
      break;
    }
    case StatCategory::CuSize: {
      struct Acc {
        double total = 0, intra = 0, inter = 0, skip = 0;
      };
      QMap<int, Acc> bySize;   // key: -(w*1000+h) for descending order
      double total = 0;
      for (const auto& pp : pics)
        for (const Block& b : pp->cus) {
          const double m = measure(b);
          Acc& a = bySize[-(b.r.width() * 1000 + b.r.height())];
          a.total += m;
          if (b.cat == BlockCat::Intra || b.cat == BlockCat::Pcm) a.intra += m;
          else if (b.cat == BlockCat::Skip) a.skip += m;
          else a.inter += m;
          total += m;
        }
      auto p = [total](double v) { return total > 0 ? 100.0 * v / total : 0.0; };
      row(tr("total"), valueText(total), total > 0 ? 100.0 : 0.0);
      for (auto it = bySize.constBegin(); it != bySize.constEnd(); ++it) {
        const int w = (-it.key()) / 1000, h = (-it.key()) % 1000;
        section(QStringLiteral("%1x%2").arg(w).arg(h));
        rows.last().value = valueText(it.value().total);
        rows.last().percent = p(it.value().total);
        row(tr("intra"), valueText(it.value().intra), p(it.value().intra), 1, blockCatColor(BlockCat::Intra));
        row(tr("inter"), valueText(it.value().inter), p(it.value().inter), 1, blockCatColor(BlockCat::InterL0));
        row(tr("skip"), valueText(it.value().skip), p(it.value().skip), 1, blockCatColor(BlockCat::Skip));
      }
      break;
    }
    case StatCategory::TuSize: {
      QMap<int, QPair<double, double>> bySize;   // total, with residual
      double total = 0, cbf = 0;
      for (const auto& pp : pics)
        for (const Block& b : pp->tus) {
          const double m = measure(b);
          auto& a = bySize[-(b.r.width() * 1000 + b.r.height())];
          a.first += m;
          if (b.cbf) {
            a.second += m;
            cbf += m;
          }
          total += m;
        }
      auto p = [total](double v) { return total > 0 ? 100.0 * v / total : 0.0; };
      row(tr("total"), valueText(total), total > 0 ? 100.0 : 0.0);
      row(tr("with residual (cbf)"), valueText(cbf), p(cbf));
      section(tr("size"));
      for (auto it = bySize.constBegin(); it != bySize.constEnd(); ++it) {
        const int w = (-it.key()) / 1000, h = (-it.key()) % 1000;
        row(QStringLiteral("%1x%2").arg(w).arg(h), valueText(it.value().first), p(it.value().first), 1);
        row(tr("coded"), valueText(it.value().second), p(it.value().second), 2, blockCatColor(BlockCat::InterBi));
      }
      if (total == 0) row(tr("note"), tr("no transform units in the block data"));
      break;
    }
    case StatCategory::Qp: {
      QMap<int, double> hist;
      double total = 0, sum = 0;
      int qmin = 1000, qmax = -1000;
      for (const auto& pp : pics)
        for (const Block& b : pp->cus) {
          const double m = measure(b);
          hist[b.qp] += m;
          total += m;
          sum += m * b.qp;
          qmin = qMin(qmin, int(b.qp));
          qmax = qMax(qmax, int(b.qp));
        }
      auto p = [total](double v) { return total > 0 ? 100.0 * v / total : 0.0; };
      row(tr("qp max / min"), total > 0 ? QStringLiteral("%1 / %2").arg(qmax).arg(qmin) : QStringLiteral("-"));
      row(byArea ? tr("qp avg (area weighted)") : tr("qp avg"), total > 0 ? QString::number(sum / total, 'f', 2) : QStringLiteral("-"));
      section(tr("distribution"));
      for (auto it = hist.constBegin(); it != hist.constEnd(); ++it)
        row(QStringLiteral("qp %1").arg(it.key()), valueText(it.value()), p(it.value()), 1, QColor(0xe0, 0x90, 0x30));
      break;
    }
    case StatCategory::Mv: {
      double n[2] = {0, 0}, zero[2] = {0, 0}, maxX[2] = {0, 0}, maxY[2] = {0, 0}, sx[2] = {0, 0}, sy[2] = {0, 0};
      double buckets[6] = {0, 0, 0, 0, 0, 0};
      double total = 0;
      for (const auto& pp : pics)
        for (const MotionVec& v : pp->mvs) {
          const int l = v.list ? 1 : 0;
          const double m = byArea ? double(v.blockSize.width()) * double(v.blockSize.height()) : 1.0;
          n[l] += m;
          total += m;
          if (v.delta.isNull()) zero[l] += m;
          maxX[l] = qMax(maxX[l], std::abs(v.delta.x()));
          maxY[l] = qMax(maxY[l], std::abs(v.delta.y()));
          sx[l] += std::abs(v.delta.x()) * m;
          sy[l] += std::abs(v.delta.y()) * m;
          const double len = std::hypot(v.delta.x(), v.delta.y());
          const int bk = len == 0 ? 0 : len < 1 ? 1 : len < 4 ? 2 : len < 16 ? 3 : len < 64 ? 4 : 5;
          buckets[bk] += m;
        }
      auto p = [total](double v) { return total > 0 ? 100.0 * v / total : 0.0; };
      row(tr("total"), valueText(total), total > 0 ? 100.0 : 0.0);
      for (int l = 0; l < 2; ++l) {
        section(l == 0 ? QStringLiteral("L0") : QStringLiteral("L1"));
        const QColor c = l == 0 ? QColor(0x30, 0xd0, 0x40) : QColor(0xe8, 0x30, 0x30);
        row(tr("count"), valueText(n[l]), p(n[l]), 1, c);
        row(tr("zero vectors"), valueText(zero[l]), p(zero[l]), 1, c);
        row(tr("max x / y (px)"), QStringLiteral("%1 / %2").arg(maxX[l], 0, 'f', 2).arg(maxY[l], 0, 'f', 2), -1, 1);
        row(tr("avg x / y (px)"), n[l] > 0 ? QStringLiteral("%1 / %2").arg(sx[l] / n[l], 0, 'f', 2).arg(sy[l] / n[l], 0, 'f', 2) : QStringLiteral("-"), -1, 1);
      }
      section(tr("magnitude"));
      static const char* names[6] = {"0", "< 1 px", "1 - 4 px", "4 - 16 px", "16 - 64 px", ">= 64 px"};
      for (int i = 0; i < 6; ++i) row(QLatin1String(names[i]), valueText(buckets[i]), p(buckets[i]), 1, QColor(0x50, 0x90, 0xe0));
      if (total == 0) row(tr("note"), tr("no motion vectors"));
      break;
    }
    case StatCategory::RefIdx: {
      QMap<int, double> ref[2];
      double total = 0;
      for (const auto& pp : pics)
        for (const Block& b : pp->pus) {
          const double m = measure(b);
          if (b.ref0 >= 0) {
            ref[0][b.ref0] += m;
            total += m;
          }
          if (b.ref1 >= 0) {
            ref[1][b.ref1] += m;
            total += m;
          }
        }
      auto p = [total](double v) { return total > 0 ? 100.0 * v / total : 0.0; };
      row(tr("total references"), valueText(total), total > 0 ? 100.0 : 0.0);
      for (int l = 0; l < 2; ++l) {
        section(l == 0 ? QStringLiteral("ref_idx_l0") : QStringLiteral("ref_idx_l1"));
        for (auto it = ref[l].constBegin(); it != ref[l].constEnd(); ++it)
          row(QStringLiteral("[%1]").arg(it.key()), valueText(it.value()), p(it.value()), 1,
              blockCatColor(l == 0 ? BlockCat::InterL0 : BlockCat::InterL1));
      }
      if (total == 0) row(tr("note"), tr("no reference indices (intra only or not exported)"));
      break;
    }
    case StatCategory::SyntaxBits: {
      QMap<QString, double> bits;
      QStringList order;
      double total = 0;
      for (const auto& pp : pics)
        for (const auto& kv : pp->syntaxBits) {
          if (!bits.contains(kv.first)) order << kv.first;
          bits[kv.first] += kv.second;
          total += kv.second;
        }
      if (total == 0) {
        row(tr("note"), tr("no syntax element bit accounting for this source"));
        break;
      }
      auto p = [total](double v) { return total > 0 ? 100.0 * v / total : 0.0; };
      row(tr("total (estimated bits)"), valueText(total), 100.0);
      double groups[int(SyntaxGroup::Count)] = {0, 0, 0, 0, 0};
      for (auto it = bits.constBegin(); it != bits.constEnd(); ++it) groups[int(syntaxGroupOf(it.key()))] += it.value();
      section(tr("groups"));
      for (int g = 0; g < int(SyntaxGroup::Count); ++g)
        row(syntaxGroupName(SyntaxGroup(g)), valueText(groups[g]), p(groups[g]), 1, QColor(0x50, 0x90, 0xe0));
      section(tr("elements"));
      std::sort(order.begin(), order.end(), [&bits](const QString& a, const QString& b) { return bits.value(a) > bits.value(b); });
      for (const QString& k : order)
        if (bits.value(k) > 0) row(k, valueText(bits.value(k)), p(bits.value(k)), 1, QColor(0xe0, 0x90, 0x30));
      break;
    }
    default: break;
  }
  return rows;
}

}  // namespace mats::gui::se
