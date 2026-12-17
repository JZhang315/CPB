// StreamEye model seam: plain data structs + a QObject with change signals that every StreamEye panel reads.
//
// Producers:
//   * StreamEyeController (model/StreamEyeController.h) fills it from mats_codec (VideoEsAnalyzer, HevcBlockParser,
//     DPB / CPB models, syntax tracer) and mats_media (VideoDecoder pictures, H.264 / MPEG-2 MV + QP export) in a
//     worker thread.
//   * DemoData (model/DemoData.h) fills it with a synthetic HEVC 3840x2160 B-pyramid stream for the selftest and when
//     no file is open.
//
// Bulky or per-picture data that is expensive to keep for every picture (block structures, decoded pictures, syntax
// trees) can be supplied lazily through a se::LazySource; the model caches what the panels ask for.
//
// All pictures are addressed by their decode (stream) index "Strm"; displayIndex is "Disp".
#pragma once
#include <QByteArray>
#include <QColor>
#include <QHash>
#include <QImage>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>
#include <climits>
#include <cstdint>
#include <memory>

namespace mats::gui::se {

// ------------------------------------------------------------------------------------------------ generic trees

// Name / value tree node (headers, syntax elements, block info). bitOffset / bitLength locate a syntax element inside
// its syntax unit (raw bytes, start code included) so the HEX viewer can highlight it.
struct TreeNode {
  QString name;
  QString value;
  qint64 bitOffset = -1;
  qint64 bitLength = 0;
  bool section = false;   // structure / group header (drawn highlighted)
  bool derived = false;   // informational value (no bits)
  QVector<TreeNode> children;

  TreeNode() = default;
  TreeNode(const QString& n, const QString& v = QString(), bool isSection = false) : name(n), value(v), section(isSection) {}
  TreeNode& add(const QString& n, const QString& v = QString()) {
    children.append(TreeNode(n, v));
    return children.last();
  }
  TreeNode& addSection(const QString& n, const QString& v = QString()) {
    children.append(TreeNode(n, v, true));
    return children.last();
  }
  int nodeCount() const;
};

// ------------------------------------------------------------------------------------------------ pictures

enum PictureFlags : quint32 {
  kPicIdr = 1u << 0,
  kPicKey = 1u << 1,       // random access point
  kPicHidden = 1u << 2,    // not shown (AV1 show_frame = 0)
  kPicReference = 1u << 3,
  kPicError = 1u << 4,     // parse error in this picture
  kPicField = 1u << 5,
};

struct PictureEntry {
  int decodeIndex = 0;      // "Strm"
  int displayIndex = -1;    // "Disp"
  int poc = 0;
  char type = '?';          // 'I', 'P', 'B' (others: '?')
  quint32 flags = 0;        // PictureFlags
  int temporalId = 0;       // temporal layer (B-pyramid level for display)
  qint64 sizeBytes = 0;
  qint64 offset = -1;       // byte offset of the access unit in model raw bytes
  double qp = -1.0;         // representative QP (-1 unknown)
  double qpMin = -1.0, qpMax = -1.0;
  qint64 pts = INT64_MIN;   // 90 kHz
  qint64 dts = INT64_MIN;
  double timeSec = 0.0;     // presentation time (display slot / fps when no pts)
  double instantBitrate = 0.0;  // bit/s (sliding 1 s window)
  int slices = 0;
  int nalCount = 0;
  QString codecType;        // "IDR_N_LP", "TRAIL_R", ...
  QVector<int> refs0, refs1;  // decode indices of RefPicList0 / RefPicList1 entries (-1 missing)

  bool isIdr() const { return (flags & kPicIdr) != 0; }
  bool isKey() const { return (flags & kPicKey) != 0; }
  bool isHidden() const { return (flags & kPicHidden) != 0; }
  bool isReference() const { return (flags & kPicReference) != 0; }
  qint64 bits() const { return sizeBytes * 8; }
};

QColor pictureTypeColor(char type);
QString pictureTypeName(const PictureEntry& p);   // "I (IDR)", "B", "P (hidden)"
QString formatTime(double seconds);               // "00:00:01.233"
QString formatThousands(qint64 v);                // "1 234 567"

// ------------------------------------------------------------------------------------------------ stream summary

struct TypeSummary {
  qint64 count = 0;
  double countShare = 0.0;    // 0..1
  qint64 bytes = 0;
  double sizeAvg = 0.0;       // bytes
  double encodeRatio = 0.0;   // raw / coded
  double bitsShare = 0.0;     // 0..1
  double avgBits = 0.0;       // bits per frame
  double qpAvg = -1.0, qpMin = -1.0, qpMax = -1.0;
};

struct StreamSummary {
  QString fileName;
  QString container;           // "elementary stream", "mp4"...
  QString streamType;          // "HEVC/H.265"
  QString profile, compatibility, levelTier, chromaFormat, codingMode;
  int width = 0, height = 0, bitDepth = 8;
  double frameRate = 0.0;
  double declaredBitrateBps = 0.0;   // 0 = undefined
  double durationSec = 0.0;
  double muxDurationSec = 0.0;
  double avgBitrateBps = 0.0;
  qint64 totalBytes = 0;
  int ctuSize = 0;
  TypeSummary all, i, p, b;
  qint64 bitsMax = 0, bitsMaxIndex = -1, bitsMin = 0, bitsMinIndex = -1;
  double bitsAvg = 0.0;
  double instantMax = 0.0, instantMin = 0.0;
  qint64 instantMaxIndex = -1, instantMinIndex = -1;
  double qpMin = -1, qpMax = -1, qpAvg = -1;
  QString gopStructure;
  QString encoder;
  QVector<QPair<QString, QString>> parameters;   // encoder parameter summary (name, value)
};

// ------------------------------------------------------------------------------------------------ stream viewer

struct SyntaxUnitEntry {
  int index = 0;
  qint64 offset = 0;        // in model raw bytes
  qint64 size = 0;
  QString name;             // "slice_segment_layer_rbsp() { TRAIL_R }"
  QString typeName;         // "TRAIL_R"
  int picture = -1;         // decode index of the picture containing the unit
  int temporalId = 0;
  bool vcl = false;
  bool header = false;
};

// ------------------------------------------------------------------------------------------------ DPB

struct DpbEntryView {
  int decodeIndex = -1, displayIndex = -1, poc = 0;
  char type = '?';
  QString marking;          // "short term reference, needed for output, used by current"
  bool longTerm = false, usedByCurrent = false, neededForOutput = false, nonExisting = false;
  QString label;
};
struct RefEntryView {
  int decodeIndex = -1, displayIndex = -1, poc = 0;
  bool longTerm = false, missing = false;
  QString name;             // AV1 slot names
};
struct DpbView {
  int decodeIndex = -1;
  int capacity = 0;
  QVector<DpbEntryView> entries;
  QVector<RefEntryView> list0, list1;
  QVector<int> outputs;     // decode indices output while this picture was processed
  QString note;
  bool partial = false;
};

// ------------------------------------------------------------------------------------------------ CPB / VBV buffer

struct BufferSample {
  int decodeIndex = 0;
  char type = '?';
  qint64 bits = 0;
  double removalSec = 0.0;
  double before = 0.0, after = 0.0;   // fullness in bits
  bool underflow = false, overflow = false;
};
struct BufferSeries {
  QString description;      // "estimated, CBR, 991 kbit/s, buffer 991 kbit"
  QString source;           // "HRD", "VBV", "estimated"
  double bufferSizeBits = 0.0;
  double bitRateBps = 0.0;
  int underflows = 0, overflows = 0;
  QVector<BufferSample> samples;
};

// ------------------------------------------------------------------------------------------------ messages

struct Message {
  enum class Severity { Info = 0, Warning, Error };
  Severity severity = Severity::Info;
  int picture = -1;          // decode index (-1 none)
  qint64 offset = -1;        // byte offset (-1 none)
  QString category;          // "parser", "decoder", "cpb", "blocks"...
  QString text;
};

// ------------------------------------------------------------------------------------------------ blocks / overlays

enum class BlockCat : quint8 { Intra = 0, InterL0, InterL1, InterBi, Skip, Merge, Pcm, Unknown, Count };
QString blockCatName(BlockCat c);
QColor blockCatColor(BlockCat c);

struct Block {
  QRect r;                  // luma samples
  BlockCat cat = BlockCat::Unknown;
  qint16 qp = 0;
  quint8 depth = 0;         // CU quadtree depth / TU depth / H.264 partition level
  bool merge = false;       // PU merge flag (HEVC) / direct (H.264)
  bool cbf = false;         // TU: residual present
  qint8 intraMode = -1;     // luma intra mode (HEVC 0..34, H.264 4x4/8x8/16x16 modes)
  qint8 ref0 = -1, ref1 = -1;   // PU ref_idx
  int index = 0;            // codec index (CU / PU / TU / mbAddr)
  int ctu = 0;              // CTU raster address / mbAddr
  quint32 bits = 0;         // coded bits of the block (CU / MB)
};

struct MotionVec {
  QPointF origin;           // luma samples (block centre)
  QPointF delta;            // luma samples
  quint8 list = 0;          // 0 = L0 (forward), 1 = L1 (backward)
  qint8 refIdx = -1;
  int refPoc = 0;
  QSize blockSize;
};

struct PictureBlocks {
  QString codec;            // "HEVC", "H.264", "demo HEVC"
  QString source;           // "mats_codec HevcBlockParser", "FFmpeg MV/QP export", "demo"
  QSize size;               // luma
  int ctuSize = 16;         // CTU (HEVC) / MB (16)
  bool macroblocks = false; // H.264 / MPEG-2 style 16x16 grid
  QVector<Block> cus;       // coding units / macroblocks
  QVector<Block> pus;       // prediction units / partitions
  QVector<Block> tus;       // transform units
  QVector<MotionVec> mvs;
  QVector<int> ctuSlice;    // raster CTU -> slice index (slice boundaries), may be empty
  QVector<int> tileColumns; // luma x of internal tile column boundaries
  QVector<int> tileRows;    // luma y of internal tile row boundaries
  int qpMin = 0, qpMax = 51;
  QVector<QPair<QString, double>> syntaxBits;   // estimated bits per syntax element (spec names)
  QString note;             // limitations of the source

  int cuIndexAt(const QPoint& p) const;
  int puIndexAt(const QPoint& p) const;
  int tuIndexAt(const QPoint& p) const;
  QRect ctuRect(const QPoint& p) const;
};

// Bits-per-category grouping used by the AreaChart "syntax element" mode.
enum class SyntaxGroup { Mode = 0, Motion, Residual, Filter, Other, Count };
SyntaxGroup syntaxGroupOf(const QString& elementName);
QString syntaxGroupName(SyntaxGroup g);

// ------------------------------------------------------------------------------------------------ statistics

enum class StatScope { Picture = 0, Stream };
enum class StatCategory { PuInter = 0, PuIntra, CuSize, TuSize, Qp, Mv, RefIdx, SyntaxBits, Count };
QString statCategoryName(StatCategory c);

struct StatRow {
  QString name;
  QString value;
  double percent = -1.0;    // < 0: no % column
  int level = 0;            // indentation
  bool section = false;
  QColor color;             // bar colour (invalid: default)
};

// ------------------------------------------------------------------------------------------------ overlays

struct OverlayOptions {
  bool cuGrid = true;        // CU / MB boundaries
  bool predFill = true;      // fill by prediction category
  bool mvL0 = true;
  bool mvL1 = true;
  bool qpMap = false;        // QP heat map
  bool tuGrid = false;       // TU boundaries
  bool ctuGrid = true;       // CTU grid
  bool slices = false;       // slice / tile boundaries
  bool numbers = true;       // QP / size numbers (Block Presenter)
  int fillAlpha = 90;        // 0..255
  bool anyBlocks() const { return cuGrid || predFill || mvL0 || mvL1 || qpMap || tuGrid || ctuGrid || slices; }
};

// ------------------------------------------------------------------------------------------------ lazy source

// Optional provider of data computed on demand (all calls on the GUI thread).
class LazySource {
 public:
  virtual ~LazySource();
  // Syntax element tree of a unit; false when not available.
  virtual bool syntaxTree(int unitIndex, TreeNode* out, QString* error) const;
  // Block info tree of the block at a luma position. `blocks` are the picture's blocks as held by the model.
  virtual bool blockInfo(int picture, const PictureBlocks& blocks, const QPoint& pos, TreeNode* out) const;
  virtual std::shared_ptr<const PictureBlocks> blocks(int picture) const;
  virtual QImage image(int picture) const;
  virtual QImage thumbnail(int picture) const;
};

// ------------------------------------------------------------------------------------------------ model

class StreamEyeModel : public QObject {
  Q_OBJECT
 public:
  explicit StreamEyeModel(QObject* parent = nullptr);
  ~StreamEyeModel() override;

  void clear();

  // ---- source ----
  void setSourceInfo(const QString& path, bool demo);
  QString sourcePath() const { return sourcePath_; }
  bool isDemo() const { return demo_; }
  void setStreams(const QStringList& names, int current);   // stream selector entries ("#0 hevc 640x360")
  QStringList streams() const { return streams_; }
  int currentStream() const { return currentStream_; }

  // ---- pictures (decode order) ----
  void setPictures(const QVector<PictureEntry>& pictures);
  const QVector<PictureEntry>& pictures() const { return pictures_; }
  int pictureCount() const { return int(pictures_.size()); }
  const PictureEntry* picture(int decodeIndex) const;
  // Decode indices in display order (pictures without display index are appended in decode order).
  const QVector<int>& displayOrder() const { return displayOrder_; }
  int decodeIndexAtDisplay(int displayPosition) const;
  int displayPositionOf(int decodeIndex) const;
  qint64 maxPictureBits() const { return maxBits_; }

  // ---- summary / headers ----
  void setSummary(const StreamSummary& s);
  const StreamSummary& summary() const { return summary_; }
  void setHeaders(const TreeNode& headers);
  const TreeNode& headers() const { return headers_; }

  // ---- stream viewer / raw bytes ----
  void setUnits(const QVector<SyntaxUnitEntry>& units);
  const QVector<SyntaxUnitEntry>& units() const { return units_; }
  int firstUnitOfPicture(int decodeIndex) const;
  void setRawBytes(const QByteArray& bytes);
  const QByteArray& rawBytes() const { return raw_; }
  bool syntaxTree(int unitIndex, TreeNode* out, QString* error = nullptr) const;   // cached

  // ---- DPB / buffer / messages ----
  void setDpb(const QVector<DpbView>& dpb);
  const DpbView* dpb(int decodeIndex) const;
  bool hasDpb() const { return !dpb_.isEmpty(); }
  void setBuffer(const BufferSeries& buffer);
  const BufferSeries& buffer() const { return buffer_; }
  void addMessages(const QVector<Message>& messages);
  const QVector<Message>& messages() const { return messages_; }

  // ---- blocks ----
  void setBlocks(int decodeIndex, std::shared_ptr<const PictureBlocks> blocks);
  std::shared_ptr<const PictureBlocks> blocks(int decodeIndex) const;   // stored, else lazy (cached)
  bool hasBlockData() const;
  int storedBlockPictures() const { return int(blocks_.size()); }
  TreeNode blockInfo(int decodeIndex, const QPoint& pos) const;

  // ---- pictures (images) ----
  void setImage(int decodeIndex, const QImage& image, const QImage& luma = QImage());
  void setThumbnail(int decodeIndex, const QImage& thumb);
  QImage image(int decodeIndex) const;
  QImage luma(int decodeIndex) const;      // Grayscale8 / Grayscale16 luma plane (empty when unknown)
  QImage thumbnail(int decodeIndex) const;
  int lumaBitDepth() const { return lumaBitDepth_; }
  void setLumaBitDepth(int bits) { lumaBitDepth_ = bits; }

  // ---- lazy source ----
  void setLazySource(std::shared_ptr<LazySource> source);
  std::shared_ptr<LazySource> lazySource() const { return lazy_; }

  // ---- statistics ----
  QVector<StatRow> statistics(StatScope scope, StatCategory category, bool byArea) const;
  // Bits per syntax group (AreaChart); empty when no block data of the picture.
  QVector<double> syntaxGroupBits(int decodeIndex) const;

  // ---- selection / view state ----
  int currentPicture() const { return current_; }
  void setCurrentPicture(int decodeIndex);
  QPoint selectedBlock() const { return selectedBlock_; }    // luma position (-1,-1 none)
  void setSelectedBlock(const QPoint& pos);
  int selectedUnit() const { return selectedUnit_; }
  void setSelectedUnit(int unitIndex);
  // HEX highlight: absolute byte offset + bit range relative to that offset.
  void setHexHighlight(qint64 byteOffset, qint64 bitOffset, qint64 bitLength);
  qint64 hexHighlightByte() const { return hexByte_; }
  qint64 hexHighlightBitOffset() const { return hexBitOffset_; }
  qint64 hexHighlightBitLength() const { return hexBitLength_; }
  bool displayOrderMode() const { return displayMode_; }
  void setDisplayOrderMode(bool display);
  const OverlayOptions& overlay() const { return overlay_; }
  void setOverlay(const OverlayOptions& o);

  // ---- comments ----
  QMap<int, QString> comments() const { return comments_; }
  QString comment(int decodeIndex) const { return comments_.value(decodeIndex); }
  void setComment(int decodeIndex, const QString& text);
  void setComments(const QMap<int, QString>& comments);

  // ---- progress ----
  void setProgress(const QString& stage, double fraction);   // fraction < 0: idle
  QString progressStage() const { return progressStage_; }
  double progress() const { return progress_; }

 signals:
  void cleared();
  void sourceChanged();
  void streamsChanged();
  void picturesChanged();
  void summaryChanged();
  void headersChanged();
  void unitsChanged();
  void rawBytesChanged();
  void dpbChanged();
  void bufferChanged();
  void messagesChanged();
  void blocksChanged(int decodeIndex);    // -1: several pictures
  void imageChanged(int decodeIndex);     // -1: several pictures
  void currentPictureChanged(int decodeIndex);
  void selectedBlockChanged(const QPoint& pos);
  void selectedUnitChanged(int unitIndex);
  void hexHighlightChanged();
  void displayOrderModeChanged(bool display);
  void overlayChanged();
  void commentsChanged();
  void progressChanged(const QString& stage, double fraction);

 private:
  void rebuildOrder();
  QVector<StatRow> computeStats(const QVector<std::shared_ptr<const PictureBlocks>>& pics, StatCategory category, bool byArea) const;

  QString sourcePath_;
  bool demo_ = false;
  QStringList streams_;
  int currentStream_ = 0;
  QVector<PictureEntry> pictures_;
  QVector<int> displayOrder_;
  QVector<int> displayPos_;
  qint64 maxBits_ = 0;
  StreamSummary summary_;
  TreeNode headers_;
  QVector<SyntaxUnitEntry> units_;
  QVector<int> firstUnit_;
  QByteArray raw_;
  QHash<int, DpbView> dpb_;
  BufferSeries buffer_;
  QVector<Message> messages_;
  QHash<int, std::shared_ptr<const PictureBlocks>> blocks_;
  QHash<int, QImage> images_;
  QHash<int, QImage> lumas_;
  QHash<int, QImage> thumbs_;
  int lumaBitDepth_ = 8;
  std::shared_ptr<LazySource> lazy_;
  // lazy caches
  mutable QHash<int, std::shared_ptr<const PictureBlocks>> lazyBlocks_;
  mutable QVector<int> lazyBlocksOrder_;
  mutable QHash<int, QImage> lazyImages_;
  mutable QVector<int> lazyImagesOrder_;
  mutable QHash<int, QImage> lazyThumbs_;
  mutable QHash<int, TreeNode> treeCache_;
  mutable QVector<int> treeCacheOrder_;
  mutable QHash<int, QVector<StatRow>> streamStatsCache_;   // key: category * 2 + byArea
  int current_ = -1;
  QPoint selectedBlock_{-1, -1};
  int selectedUnit_ = -1;
  qint64 hexByte_ = -1, hexBitOffset_ = 0, hexBitLength_ = 0;
  bool displayMode_ = false;
  OverlayOptions overlay_;
  QMap<int, QString> comments_;
  QString progressStage_;
  double progress_ = -1.0;
};

}  // namespace mats::gui::se
