#include "modules/streameye/model/StreamEyeController.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QHash>
#include <QPointer>
#include <QVector>
#include <QtConcurrent>
#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstring>
#include <functional>
#include <utility>
#include <vector>

#include "modules/streameye/model/StreamEyeModel.h"

#if defined(MATS_GUI_HAVE_CODEC)
#include "mats/codec/CodecId.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/core/Event.h"
#if defined(__has_include)
#if __has_include("mats/codec/HevcBlockParser.h")
#include "mats/codec/HevcBlockParser.h"
#define MATS_SE_HEVC_BLOCKS 1
#endif
#if __has_include("mats/codec/H264BlockInfo.h") && __has_include("mats/codec/BlockOverlay.h")
#include "mats/codec/BlockOverlay.h"
#include "mats/codec/H264BlockInfo.h"
#define MATS_SE_H264_BLOCKS 1
#endif
#endif
#endif

#if defined(MATS_GUI_HAVE_MEDIA)
#include "mats/media/Demuxer.h"
#include "mats/media/Scaler.h"
#include "mats/media/VideoDecoder.h"
#endif
#if defined(MATS_GUI_HAVE_MEDIA) && defined(MATS_GUI_HAVE_CONTAINER)
#include "mats/container/ContainerInspector.h"
#define MATS_SE_NAL_CONFIG 1
#endif

namespace mats::gui::se {

struct StreamEyeController::Job {
  std::atomic<bool> cancel{false};
  QString path;
  int streamIndex = -1;
  quint64 generation = 0;
};

struct StreamEyeController::Impl {
  QVector<QFuture<void>> futures;
  std::shared_ptr<Job> job;
#if defined(MATS_GUI_HAVE_CODEC)
  static void run(StreamEyeController* c, std::shared_ptr<Job> job);
#endif
};

bool StreamEyeController::analysisAvailable() {
#if defined(MATS_GUI_HAVE_CODEC)
  return true;
#else
  return false;
#endif
}

bool StreamEyeController::decodingAvailable() {
#if defined(MATS_GUI_HAVE_MEDIA)
  return true;
#else
  return false;
#endif
}

StreamEyeController::StreamEyeController(StreamEyeModel* model, QObject* parent)
    : QObject(parent), model_(model), impl_(std::make_unique<Impl>()) {}

StreamEyeController::~StreamEyeController() {
  // no model access here: the model may already be destroyed (sibling QObject children are deleted in creation order)
  if (impl_->job) impl_->job->cancel = true;
  ++generation_;
  running_ = false;
  for (QFuture<void>& f : impl_->futures) f.waitForFinished();
}

void StreamEyeController::cancel() {
  if (impl_->job) impl_->job->cancel = true;
  ++generation_;
  if (running_) {
    running_ = false;
    model_->setProgress(QString(), -1.0);
    Q_EMIT finished(false, tr("analysis cancelled"));
  }
}

bool StreamEyeController::waitForIdle(int timeoutMs) {
  QElapsedTimer t;
  t.start();
  for (QFuture<void>& f : impl_->futures) {
    while (!f.isFinished()) {
      if (t.elapsed() > timeoutMs) return false;
      QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
  }
  QCoreApplication::processEvents();
  return true;
}

bool StreamEyeController::open(const QString& path, int streamIndex, QString* error) {
  cancel();
  // drop finished futures
  for (int i = int(impl_->futures.size()) - 1; i >= 0; --i)
    if (impl_->futures[i].isFinished()) impl_->futures.remove(i);
  if (!QFileInfo(path).isFile()) {
    if (error) *error = tr("file not found: %1").arg(path);
    return false;
  }
#if defined(MATS_GUI_HAVE_CODEC)
  auto job = std::make_shared<Job>();
  job->path = path;
  job->streamIndex = streamIndex;
  job->generation = ++generation_;
  impl_->job = job;
  running_ = true;
  Q_EMIT started();
  impl_->futures.append(QtConcurrent::run([this, job]() { Impl::run(this, job); }));
  return true;
#else
  Q_UNUSED(streamIndex);
  if (error) *error = tr("mats_codec is not linked into this build: StreamEye can only show demo data");
  return false;
#endif
}

#if defined(MATS_GUI_HAVE_CODEC)

// ================================================================================================= helpers

namespace {

using mats::codec::CodecId;

QString qs(const std::string& s) { return QString::fromStdString(s); }

QString codecDisplayName(CodecId c) {
  switch (c) {
    case CodecId::H264: return QStringLiteral("AVC/H.264");
    case CodecId::HEVC: return QStringLiteral("HEVC/H.265");
    case CodecId::VVC: return QStringLiteral("VVC/H.266");
    case CodecId::MPEG2Video: return QStringLiteral("MPEG-2 Video");
    case CodecId::MPEG1Video: return QStringLiteral("MPEG-1 Video");
    case CodecId::AV1: return QStringLiteral("AV1");
    case CodecId::VP9: return QStringLiteral("VP9");
    case CodecId::AVS3: return QStringLiteral("AVS3");
    default: return QStringLiteral("unknown");
  }
}

[[maybe_unused]] const char* decoderName(CodecId c) {
  switch (c) {
    case CodecId::H264: return "h264";
    case CodecId::HEVC: return "hevc";
    case CodecId::VVC: return "vvc";
    case CodecId::MPEG2Video: return "mpeg2video";
    case CodecId::MPEG1Video: return "mpeg1video";
    case CodecId::AV1: return "av1";
    case CodecId::VP9: return "vp9";
    default: return nullptr;
  }
}

char typeChar(mats::PictureType t) {
  switch (t) {
    case mats::PictureType::I:
    case mats::PictureType::SI: return 'I';
    case mats::PictureType::P:
    case mats::PictureType::SP:
    case mats::PictureType::S: return 'P';
    case mats::PictureType::B:
    case mats::PictureType::BI: return 'B';
    default: return '?';
  }
}

QString numberText(double v) {
  if (std::abs(v - std::round(v)) < 1e-9 && std::abs(v) < 9.0e15) return QString::number(qint64(std::llround(v)));
  return QString::number(v, 'g', 10);
}

void jsonToTree(const mats::Json& j, TreeNode* node) {
  if (j.isObject()) {
    for (const auto& kv : j.asObject()) {
      const QString key = qs(kv.first);
      if (kv.second.isObject() || kv.second.isArray()) {
        TreeNode& c = node->addSection(key);
        jsonToTree(kv.second, &c);
      } else {
        TreeNode leaf(key);
        jsonToTree(kv.second, &leaf);
        node->children.append(leaf);
      }
    }
  } else if (j.isArray()) {
    int i = 0;
    for (const mats::Json& e : j.asArray()) {
      if (e.isObject() || e.isArray()) {
        TreeNode& c = node->addSection(QStringLiteral("[%1]").arg(i));
        jsonToTree(e, &c);
      } else {
        TreeNode leaf(QStringLiteral("[%1]").arg(i));
        jsonToTree(e, &leaf);
        node->children.append(leaf);
      }
      ++i;
    }
  } else if (j.isBool()) {
    node->value = j.asBool() ? QStringLiteral("1 (true)") : QStringLiteral("0 (false)");
  } else if (j.isNumber()) {
    node->value = numberText(j.asDouble());
  } else if (j.isString()) {
    node->value = qs(j.asString());
  }
}

void syntaxToTree(const mats::codec::SyntaxElement& e, TreeNode* out) {
  out->name = qs(e.name);
  out->value = qs(e.value);
  out->bitOffset = e.derived ? -1 : qint64(e.bitOffset);
  out->bitLength = e.derived ? 0 : qint64(e.bitLength);
  out->section = e.isStructure;
  out->derived = e.derived;
  out->children.reserve(int(e.children.size()));
  for (const mats::codec::SyntaxElement& c : e.children) {
    TreeNode n;
    syntaxToTree(c, &n);
    out->children.append(n);
  }
}

class EventCollector : public mats::EventSink {
 public:
  void onEvent(const mats::Event& e) override {
    if (events.size() < 5000) events.push_back(e);
  }
  std::vector<mats::Event> events;
};

Message toMessage(const mats::Event& e, int picture) {
  Message m;
  m.severity = e.severity == mats::Severity::Info ? Message::Severity::Info
               : e.severity == mats::Severity::Warning ? Message::Severity::Warning
                                                       : Message::Severity::Error;
  m.picture = picture;
  m.offset = e.byteOffset;
  m.category = qs(e.category.empty() ? e.code : e.category + "/" + e.code);
  m.text = qs(e.message);
  return m;
}

// ------------------------------------------------------------------------------------------- AVCC / HVCC -> Annex B
// Same conversion as apps/cli/streameye (ISO/IEC 14496-15 configuration records found with mats_container).

struct NalConfig {
  int lengthSize = 0;
  std::vector<uint8_t> parameterSets;
};

void appendNal(std::vector<uint8_t>* out, const uint8_t* d, size_t n) {
  static const uint8_t kStart[4] = {0, 0, 0, 1};
  out->insert(out->end(), kStart, kStart + 4);
  out->insert(out->end(), d, d + n);
}

[[maybe_unused]] bool looksAnnexB(const uint8_t* d, size_t n) { return n >= 4 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || (d[2] == 0 && d[3] == 1)); }

[[maybe_unused]] bool lengthPrefixedToAnnexB(const uint8_t* d, size_t n, int lengthSize, std::vector<uint8_t>* out) {
  size_t pos = 0;
  while (pos < n) {
    if (pos + size_t(lengthSize) > n) return false;
    size_t len = 0;
    for (int i = 0; i < lengthSize; ++i) len = (len << 8) | d[pos + size_t(i)];
    pos += size_t(lengthSize);
    if (len > n - pos) return false;
    if (len > 0) appendNal(out, d + pos, len);
    pos += len;
  }
  return true;
}

#if defined(MATS_SE_NAL_CONFIG)
uint16_t rd16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }

bool parseAvcC(const std::vector<uint8_t>& d, NalConfig* out) {
  if (d.size() < 7 || d[0] != 1) return false;
  NalConfig cfg;
  cfg.lengthSize = (d[4] & 3) + 1;
  size_t pos = 5;
  const int numSps = d[pos++] & 0x1F;
  bool haveSps = false;
  for (int i = 0; i < numSps; ++i) {
    if (pos + 2 > d.size()) return false;
    const size_t len = rd16(&d[pos]);
    pos += 2;
    if (len == 0 || pos + len > d.size()) return false;
    if ((d[pos] & 0x1F) == 7) haveSps = true;
    appendNal(&cfg.parameterSets, &d[pos], len);
    pos += len;
  }
  if (pos < d.size()) {
    const int numPps = d[pos++];
    for (int i = 0; i < numPps; ++i) {
      if (pos + 2 > d.size()) return false;
      const size_t len = rd16(&d[pos]);
      pos += 2;
      if (len == 0 || pos + len > d.size()) return false;
      appendNal(&cfg.parameterSets, &d[pos], len);
      pos += len;
    }
  }
  if (!haveSps) return false;
  *out = std::move(cfg);
  return true;
}

bool parseHvcC(const std::vector<uint8_t>& d, NalConfig* out) {
  if (d.size() < 23 || d[0] != 1) return false;
  NalConfig cfg;
  cfg.lengthSize = (d[21] & 3) + 1;
  size_t pos = 22;
  const int numArrays = d[pos++];
  bool haveSps = false;
  for (int a = 0; a < numArrays; ++a) {
    if (pos + 3 > d.size()) return false;
    pos += 1;
    const int numNalus = rd16(&d[pos]);
    pos += 2;
    for (int i = 0; i < numNalus; ++i) {
      if (pos + 2 > d.size()) return false;
      const size_t len = rd16(&d[pos]);
      pos += 2;
      if (len < 2 || pos + len > d.size()) return false;
      if (((d[pos] >> 1) & 0x3F) == 33) haveSps = true;
      appendNal(&cfg.parameterSets, &d[pos], len);
      pos += len;
    }
  }
  if (!haveSps) return false;
  *out = std::move(cfg);
  return true;
}

void collectConfigNodes(const mats::container::Node& n, std::vector<const mats::container::Node*>* out) {
  if (n.type == "avcC" || n.type == "hvcC" || n.type == "CodecPrivate") out->push_back(&n);
  for (const auto& c : n.children) collectConfigNodes(c, out);
}

bool findNalConfig(const QString& path, CodecId codec, NalConfig* out) {
  mats::container::ContainerInspector inspector;
  mats::container::InspectorOptions opt;
  opt.maxClusters = 1;
  opt.maxChunks = 1;
  opt.maxTreeClusters = 0;
  opt.maxTreeFragments = 0;
  opt.parseFragments = false;
  opt.verifyCrc = false;
  mats::container::ContainerReport report;
  const std::string p = QFile::encodeName(path).toStdString();
  if (!inspector.analyze(p, opt, &report).ok()) return false;
  std::vector<const mats::container::Node*> nodes;
  collectConfigNodes(report.root, &nodes);
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return false;
  for (const auto* n : nodes) {
    if (n->payloadSize() == 0 || n->payloadSize() > (uint64_t(1) << 20)) continue;
    if (!f.seek(qint64(n->payloadOffset()))) continue;
    const QByteArray b = f.read(qint64(n->payloadSize()));
    std::vector<uint8_t> payload(b.begin(), b.end());
    if (codec == CodecId::H264 && parseAvcC(payload, out)) return true;
    if (codec == CodecId::HEVC && parseHvcC(payload, out)) return true;
  }
  return false;
}
#endif

// ------------------------------------------------------------------------------------------- real lazy source

class RealSource : public LazySource {
 public:
  std::shared_ptr<mats::codec::VideoEsAnalyzer> analyzer;
  QByteArray bytes;
  QVector<SyntaxUnitEntry> units;
  CodecId codec = CodecId::Unknown;
#if defined(MATS_SE_HEVC_BLOCKS)
  QHash<int, std::shared_ptr<const mats::codec::HevcPictureBlocks>> hevc;
#endif
#if defined(MATS_SE_H264_BLOCKS)
  QHash<int, std::shared_ptr<const mats::codec::H264PictureBlocks>> h264;
#endif

  bool syntaxTree(int unitIndex, TreeNode* out, QString* error) const override {
    if (!analyzer || unitIndex < 0 || unitIndex >= int(units.size())) {
      if (error) *error = QStringLiteral("unknown unit");
      return false;
    }
    const SyntaxUnitEntry& u = units[unitIndex];
    if (u.offset < 0 || u.offset + u.size > bytes.size()) {
      if (error) *error = QStringLiteral("unit bytes not available");
      return false;
    }
    mats::codec::SyntaxElement root;
    const mats::Status st = analyzer->syntaxTree(unitIndex, reinterpret_cast<const uint8_t*>(bytes.constData()) + u.offset, size_t(u.size), &root);
    if (!st.ok() && root.children.empty()) {
      if (error) *error = qs(st.message());
      return false;
    }
    syntaxToTree(root, out);
    if (out->name.isEmpty()) out->name = u.name;
    return true;
  }

  bool blockInfo(int picture, const PictureBlocks& blocks, const QPoint& pos, TreeNode* out) const override;
};

QString mvText(int x, int y) { return QStringLiteral("%1, %2").arg(x).arg(y); }

#if defined(MATS_SE_HEVC_BLOCKS)
TreeNode hevcBlockInfo(const mats::codec::HevcPictureBlocks& pic, const QPoint& pos) {
  using namespace mats::codec;
  TreeNode root;
  const HevcCtuInfo* ctu = pic.ctuAt(pos.x(), pos.y());
  if (!ctu) {
    root.add(QStringLiteral("location"), QStringLiteral("%1x%2 (not parsed)").arg(pos.x()).arg(pos.y()));
    return root;
  }
  root.add(QStringLiteral("location / idx"), QStringLiteral("%1x%2 / %3").arg(ctu->x).arg(ctu->y).arg(ctu->addrRs));
  root.add(QStringLiteral("slice idx"), QString::number(ctu->sliceIdx));
  root.add(QStringLiteral("tile idx"), QString::number(ctu->tileIdx));
  TreeNode& size = root.addSection(QStringLiteral("size"));
  size.add(QStringLiteral("ctu"), QString::number(ctu->bits));
  size.add(QStringLiteral("prediction"), QString::number(ctu->predBits));
  size.add(QStringLiteral("transform"), QString::number(ctu->transformBits));
  size.add(QStringLiteral("other (sao, split flags)"), QString::number(ctu->otherBits));
  const HevcCuInfo* cu = pic.cuAt(pos.x(), pos.y());
  if (cu) {
    TreeNode& c = root.addSection(QStringLiteral("coding unit"));
    c.add(QStringLiteral("location"), QStringLiteral("%1x%1 / %2x%3").arg(cu->size()).arg(cu->x).arg(cu->y));
    c.add(QStringLiteral("type"), QStringLiteral("%1, %2").arg(QLatin1String(hevcPredModeName(cu->predMode)), QLatin1String(hevcPartModeName(cu->partMode))));
    c.add(QStringLiteral("dimensions"), QStringLiteral("%1x%1").arg(cu->size()));
    c.add(QStringLiteral("depth"), QString::number(cu->depth));
    c.add(QStringLiteral("qp (Y / Cb / Cr)"), QStringLiteral("%1 / %2 / %3").arg(cu->qpY).arg(cu->qpCb).arg(cu->qpCr));
    if (cu->cuQpDeltaCoded) c.add(QStringLiteral("cu_qp_delta"), QString::number(cu->cuQpDelta));
    if (cu->transquantBypass) c.add(QStringLiteral("cu_transquant_bypass_flag"), QStringLiteral("1"));
    if (cu->pcm) c.add(QStringLiteral("pcm_flag"), QStringLiteral("1"));
    c.add(QStringLiteral("rqt_root_cbf"), cu->rqtRootCbf ? QStringLiteral("1") : QStringLiteral("0"));
    TreeNode& cs = c.addSection(QStringLiteral("size"));
    cs.add(QStringLiteral("total"), QString::number(cu->bits));
    cs.add(QStringLiteral("prediction"), QString::number(cu->predBits));
    cs.add(QStringLiteral("transform"), QString::number(cu->transformBits));
    if (cu->isIntra()) {
      TreeNode& im = c.addSection(QStringLiteral("intra modes"));
      for (int i = 0; i < cu->numIntraPu(); ++i)
        im.add(QStringLiteral("luma [%1]").arg(i), QLatin1String(hevcIntraModeName(cu->intraLuma[i])));
      im.add(QStringLiteral("chroma"), QStringLiteral("%1 (intra_chroma_pred_mode %2)")
                                           .arg(QLatin1String(hevcIntraModeName(cu->intraChroma[0])))
                                           .arg(cu->intraChromaSyntax[0]));
    }
  }
  if (const HevcTuInfo* tu = pic.tuAt(pos.x(), pos.y())) {
    TreeNode& t = root.addSection(QStringLiteral("transform unit"));
    t.add(QStringLiteral("dimensions"), QStringLiteral("%1x%1").arg(tu->size()));
    t.add(QStringLiteral("depth"), QString::number(tu->depth));
    t.add(QStringLiteral("qp"), QString::number(tu->qpY));
    t.add(QStringLiteral("cbf (Y / Cb / Cr)"), QStringLiteral("%1 / %2 / %3").arg(tu->cbfLuma() ? 1 : 0).arg(tu->cbfCb() ? 1 : 0).arg(tu->cbfCr() ? 1 : 0));
    t.add(QStringLiteral("non-zero coeffs (Y / Cb / Cr)"), QStringLiteral("%1 / %2 / %3").arg(tu->nonZero[0]).arg(tu->nonZero[1]).arg(tu->nonZero[2]));
    if (tu->transformSkip[0]) t.add(QStringLiteral("transform_skip_flag (luma)"), QStringLiteral("1"));
    t.add(QStringLiteral("bits"), QString::number(tu->bits));
  }
  if (const HevcPuInfo* pu = pic.puAt(pos.x(), pos.y())) {
    TreeNode& p = root.addSection(QStringLiteral("prediction unit"));
    p.add(QStringLiteral("dimensions"), QStringLiteral("%1x%2").arg(pu->w).arg(pu->h));
    p.add(QStringLiteral("merge_flag"), QString::number(pu->merge ? 1 : 0));
    if (pu->merge) p.add(QStringLiteral("merge_idx"), QString::number(pu->mergeIdx));
    p.add(QStringLiteral("mvp_l0_flag"), QString::number(pu->mvpFlag[0]));
    p.add(QStringLiteral("mvp_l1_flag"), QString::number(pu->mvpFlag[1]));
    p.add(QStringLiteral("inter type"), QStringLiteral("%1 (%2)").arg(pu->interDir).arg(QLatin1String(hevcInterDirName(pu->interDir))));
    for (int l = 0; l < 2; ++l) {
      if (!pu->usesList(l)) continue;
      const QString L = QStringLiteral("L%1").arg(l);
      p.add(L + QStringLiteral(" mv/mvd"), QStringLiteral("%1 / %2").arg(mvText(pu->mv[l].x, pu->mv[l].y), mvText(pu->mvd[l].x, pu->mvd[l].y)));
      p.add(L + QStringLiteral(" ref idx / poc"), QStringLiteral("%1 / %2").arg(pu->refIdx[l]).arg(pu->refPoc[l]));
      if (!pu->merge) p.add(L + QStringLiteral(" mvp"), mvText(pu->mvp[l].x, pu->mvp[l].y));
    }
    if (pu->numCand > 0) {
      TreeNode& cand = p.addSection(QStringLiteral("candidates"));
      for (int i = 0; i < pu->numCand; ++i) {
        const int ci = pu->firstCand + i;
        if (ci < 0 || ci >= int(pic.candidates.size())) break;
        const HevcMvCandidate& c = pic.candidates[size_t(ci)];
        TreeNode& cn = cand.addSection(QStringLiteral("[%1] %2").arg(i).arg(QLatin1String(hevcCandTypeName(c.type))));
        for (int l = 0; l < 2; ++l)
          if (c.predFlags & (1 << l))
            cn.add(QStringLiteral("mvL%1").arg(l), QStringLiteral("%1 (ref %2)").arg(mvText(c.mv[l].x, c.mv[l].y)).arg(c.refIdx[l]));
      }
    }
  }
  TreeNode& sao = root.addSection(QStringLiteral("sao"));
  static const char* comp[3] = {"luma", "cb", "cr"};
  for (int ci = 0; ci < 3; ++ci) {
    const HevcSaoType t = ctu->sao.type[ci];
    QString v = QLatin1String(hevcSaoTypeName(t));
    if (t == HevcSaoType::Edge) v = QLatin1String(hevcSaoEoClassName(ctu->sao.eoClass[ci]));
    if (t == HevcSaoType::Band) v += QStringLiteral(" (position %1)").arg(ctu->sao.bandPosition[ci]);
    TreeNode& s = sao.addSection(QLatin1String(comp[ci]), v);
    if (t != HevcSaoType::NotApplied) s.add(QStringLiteral("offset"), qs(ctu->sao.offsetsString(ci)));
  }
  if (ctu->sao.mergeLeft || ctu->sao.mergeUp)
    sao.add(QStringLiteral("merge"), ctu->sao.mergeLeft ? QStringLiteral("left") : QStringLiteral("up"));
  return root;
}
#endif

#if defined(MATS_SE_H264_BLOCKS)
TreeNode h264BlockInfo(const mats::codec::H264PictureBlocks& pic, const QPoint& pos) {
  using namespace mats::codec;
  TreeNode root;
  const int py = pic.isField() ? pos.y() / 2 : pos.y();
  const H264MbInfo* mb = pic.mbAt(pos.x(), py);
  if (!mb) {
    root.add(QStringLiteral("location"), QStringLiteral("%1x%2 (no macroblock)").arg(pos.x()).arg(pos.y()));
    return root;
  }
  root.add(QStringLiteral("location / idx"), QStringLiteral("%1x%2 / %3").arg(mb->x).arg(mb->y).arg(mb->mbAddr));
  root.add(QStringLiteral("mb x / y"), QStringLiteral("%1 / %2").arg(mb->mbX).arg(mb->mbY));
  if (!mb->decoded) {
    root.add(QStringLiteral("decoded"), QStringLiteral("no"));
    return root;
  }
  root.add(QStringLiteral("slice idx"), QString::number(mb->sliceIndex));
  TreeNode& m = root.addSection(QStringLiteral("macroblock"));
  m.add(QStringLiteral("mb_type"), QLatin1String(mb->typeName()));
  m.add(QStringLiteral("category"), QLatin1String(blockCategoryName(mb->category)));
  if (mb->fieldMb) m.add(QStringLiteral("field macroblock"), QStringLiteral("yes"));
  m.add(QStringLiteral("transform_size_8x8_flag"), QString::number(mb->transform8x8 ? 1 : 0));
  m.add(QStringLiteral("qp (Y / Cb / Cr)"), QStringLiteral("%1 / %2 / %3").arg(mb->qpY).arg(mb->qpCb).arg(mb->qpCr));
  m.add(QStringLiteral("mb_qp_delta"), QString::number(mb->qpDelta));
  m.add(QStringLiteral("cbp (luma / chroma)"), QStringLiteral("%1 (%2 / %3)").arg(mb->cbp).arg(mb->cbp & 15).arg(mb->cbp >> 4));
  m.add(QStringLiteral("coefficients"), QString::number(mb->totalCoeffs));
  if (mb->isIntra() && !mb->isPcm()) {
    TreeNode& im = m.addSection(QStringLiteral("intra prediction"));
    if (mb->intra16x16Mode >= 0) im.add(QStringLiteral("Intra16x16PredMode"), QLatin1String(h264Intra16x16ModeName(mb->intra16x16Mode)));
    if (mb->intraModes[0] >= 0) {
      const int nModes = mb->transform8x8 ? 4 : 16;
      for (int i = 0; i < nModes; ++i) {
        const int idx = mb->transform8x8 ? ((i >> 1) * 8 + (i & 1) * 2) : i;
        im.add(QStringLiteral("%1[%2]").arg(mb->transform8x8 ? QStringLiteral("Intra8x8") : QStringLiteral("Intra4x4")).arg(i),
               QLatin1String(h264Intra4x4ModeName(mb->intraModes[idx])));
      }
    }
    if (mb->intraChromaMode >= 0) im.add(QStringLiteral("intra_chroma_pred_mode"), QLatin1String(h264IntraChromaModeName(mb->intraChromaMode)));
  }
  const bool isB = mb->mbType >= kH264MbBFirst;
  if (mb->subMbType[0] != 0xFF) {
    TreeNode& s = m.addSection(QStringLiteral("sub_mb_type"));
    for (int i = 0; i < 4; ++i) s.add(QStringLiteral("[%1]").arg(i), QLatin1String(h264SubMbTypeName(isB, mb->subMbType[i])));
  }
  if (mb->numPartitions > 0) {
    TreeNode& parts = root.addSection(QStringLiteral("partitions"));
    for (uint32_t i = 0; i < mb->numPartitions; ++i) {
      const size_t pi = size_t(mb->firstPartition + i);
      if (pi >= pic.partitions.size()) break;
      const H264Partition& p = pic.partitions[pi];
      const bool here = QRect(mb->x + p.x, mb->y + p.y, p.w, p.h).contains(pos.x(), py);
      TreeNode& pn = parts.addSection(QStringLiteral("[%1] %2x%3 @ %4,%5%6").arg(i).arg(p.w).arg(p.h).arg(p.x).arg(p.y).arg(here ? QStringLiteral("  <") : QString()),
                                      QLatin1String(blockCategoryName(p.category(mb->isSkip()))));
      if (p.subMbType != 0xFF) pn.add(QStringLiteral("sub_mb_type"), QLatin1String(h264SubMbTypeName(isB, p.subMbType)));
      if (p.direct) pn.add(QStringLiteral("direct"), QStringLiteral("yes"));
      for (int l = 0; l < 2; ++l) {
        if (p.refIdx[l] < 0) continue;
        pn.add(QStringLiteral("ref_idx_l%1 / poc").arg(l), QStringLiteral("%1 / %2%3").arg(p.refIdx[l]).arg(p.refPoc[l]).arg(p.refLongTerm[l] ? QStringLiteral(" (long term)") : QString()));
        pn.add(QStringLiteral("mv_l%1 / mvd").arg(l), QStringLiteral("%1 / %2").arg(mvText(p.mv[l][0], p.mv[l][1]), mvText(p.mvd[l][0], p.mvd[l][1])));
      }
    }
  }
  TreeNode& bits = root.addSection(QStringLiteral("size (bits)"));
  bits.add(QStringLiteral("total"), QString::number(mb->bits));
  bits.add(QStringLiteral("prediction"), QString::number(mb->bitsPred));
  bits.add(QStringLiteral("residual"), QString::number(mb->bitsResidual));
  return root;
}
#endif

bool RealSource::blockInfo(int picture, const PictureBlocks& blocks, const QPoint& pos, TreeNode* out) const {
  Q_UNUSED(blocks);
#if defined(MATS_SE_HEVC_BLOCKS)
  auto it = hevc.constFind(picture);
  if (it != hevc.constEnd() && it.value()) {
    *out = hevcBlockInfo(*it.value(), pos);
    return true;
  }
#endif
#if defined(MATS_SE_H264_BLOCKS)
  auto hit = h264.constFind(picture);
  if (hit != h264.constEnd() && hit.value()) {
    *out = h264BlockInfo(*hit.value(), pos);
    return true;
  }
#endif
  Q_UNUSED(picture);
  Q_UNUSED(pos);
  Q_UNUSED(out);
  return false;
}

// ------------------------------------------------------------------------------------------- block conversions

#if defined(MATS_SE_HEVC_BLOCKS)
std::shared_ptr<PictureBlocks> convertHevc(const mats::codec::HevcPictureBlocks& pic) {
  using namespace mats::codec;
  auto pb = std::make_shared<PictureBlocks>();
  pb->codec = QStringLiteral("HEVC");
  pb->source = QStringLiteral("mats_codec HevcBlockParser");
  pb->size = QSize(pic.width, pic.height);
  pb->ctuSize = 1 << pic.ctbLog2Size;
  pb->cus.reserve(int(pic.cus.size()));
  int qmin = 99, qmax = -99;
  for (size_t i = 0; i < pic.cus.size(); ++i) {
    const HevcCuInfo& cu = pic.cus[i];
    Block b;
    b.r = QRect(cu.x, cu.y, cu.size(), cu.size());
    if (cu.pcm) b.cat = BlockCat::Pcm;
    else if (cu.isSkip()) b.cat = BlockCat::Skip;
    else if (cu.isIntra()) b.cat = BlockCat::Intra;
    else {
      int dir = 0;
      for (int k = 0; k < cu.numPu; ++k) {
        const size_t pi = size_t(cu.firstPu + k);
        if (pi < pic.pus.size()) dir |= pic.pus[pi].interDir;
      }
      b.cat = dir == 3 ? BlockCat::InterBi : dir == 2 ? BlockCat::InterL1 : BlockCat::InterL0;
    }
    b.qp = cu.qpY;
    b.depth = cu.depth;
    b.intraMode = cu.isIntra() ? qint8(cu.intraLuma[0]) : qint8(-1);
    b.index = int(i);
    b.ctu = (cu.ctuIdx >= 0 && size_t(cu.ctuIdx) < pic.ctus.size()) ? pic.ctus[size_t(cu.ctuIdx)].addrRs : 0;
    b.bits = cu.bits;
    b.cbf = cu.rqtRootCbf;
    qmin = qMin(qmin, int(cu.qpY));
    qmax = qMax(qmax, int(cu.qpY));
    pb->cus.append(b);
    if (cu.isIntra() || cu.numPu == 0) {
      // intra CUs carry no PU records: add the prediction blocks (NxN: 4 quarters)
      const int n = cu.isIntra() ? cu.numIntraPu() : 1;
      const int s = n == 4 ? cu.size() / 2 : cu.size();
      for (int k = 0; k < n; ++k) {
        Block p = b;
        p.r = QRect(cu.x + (k & 1) * s, cu.y + (k >> 1) * s, s, s);
        p.intraMode = cu.isIntra() ? qint8(cu.intraLuma[k]) : qint8(-1);
        p.index = -1;
        pb->pus.append(p);
      }
    }
  }
  pb->qpMin = qmin <= qmax ? qmin : 0;
  pb->qpMax = qmin <= qmax ? qmax : 51;
  for (size_t i = 0; i < pic.pus.size(); ++i) {
    const HevcPuInfo& pu = pic.pus[i];
    const HevcCuInfo* cu = (pu.cuIdx >= 0 && size_t(pu.cuIdx) < pic.cus.size()) ? &pic.cus[size_t(pu.cuIdx)] : nullptr;
    Block b;
    b.r = QRect(pu.x, pu.y, pu.w, pu.h);
    if (cu && cu->isSkip()) b.cat = BlockCat::Skip;
    else if (cu && cu->isIntra()) b.cat = BlockCat::Intra;
    else b.cat = pu.interDir == 3 ? BlockCat::InterBi : pu.interDir == 2 ? BlockCat::InterL1 : BlockCat::InterL0;
    b.merge = pu.merge;
    b.qp = cu ? cu->qpY : 0;
    b.ref0 = pu.usesList(0) ? pu.refIdx[0] : qint8(-1);
    b.ref1 = pu.usesList(1) ? pu.refIdx[1] : qint8(-1);
    b.index = int(i);
    pb->pus.append(b);
    for (int l = 0; l < 2; ++l) {
      if (!pu.usesList(l)) continue;
      MotionVec v;
      v.origin = QPointF(pu.x + pu.w / 2.0, pu.y + pu.h / 2.0);
      v.delta = QPointF(pu.mv[l].x / 4.0, pu.mv[l].y / 4.0);
      v.list = quint8(l);
      v.refIdx = pu.refIdx[l];
      v.refPoc = pu.refPoc[l];
      v.blockSize = QSize(pu.w, pu.h);
      pb->mvs.append(v);
    }
  }
  pb->tus.reserve(int(pic.tus.size()));
  for (size_t i = 0; i < pic.tus.size(); ++i) {
    const HevcTuInfo& tu = pic.tus[i];
    Block b;
    b.r = QRect(tu.x, tu.y, tu.size(), tu.size());
    b.cbf = tu.hasResidual();
    b.qp = tu.qpY;
    b.depth = tu.depth;
    b.index = int(i);
    pb->tus.append(b);
  }
  // slices / tiles
  pb->ctuSlice.fill(-1, pic.picWidthInCtbs * pic.picHeightInCtbs);
  QVector<int> tileOf(pic.picWidthInCtbs * pic.picHeightInCtbs, -1);
  for (const HevcCtuInfo& c : pic.ctus) {
    if (c.addrRs >= 0 && c.addrRs < int(pb->ctuSlice.size())) {
      pb->ctuSlice[c.addrRs] = c.sliceIdx;
      tileOf[c.addrRs] = c.tileIdx;
    }
  }
  if (pic.numTileColumns > 1 || pic.numTileRows > 1) {
    for (int x = 1; x < pic.picWidthInCtbs; ++x)
      if (tileOf.value(x) != tileOf.value(x - 1)) pb->tileColumns.append(x * pb->ctuSize);
    for (int y = 1; y < pic.picHeightInCtbs; ++y)
      if (tileOf.value(y * pic.picWidthInCtbs) != tileOf.value((y - 1) * pic.picWidthInCtbs)) pb->tileRows.append(y * pb->ctuSize);
  }
  for (int e = 0; e < kHevcSyntaxElementCount; ++e) {
    const double bits = pic.syntax.bits[size_t(e)];
    if (bits > 0) pb->syntaxBits.append(qMakePair(QLatin1String(hevcSyntaxElementName(HevcSyntaxElement(e))), bits));
  }
  if (!pic.complete) pb->note = QStringLiteral("picture not completely parsed");
  if (!pic.errors.empty()) pb->note += (pb->note.isEmpty() ? QString() : QStringLiteral("; ")) + qs(pic.errors.front());
  return pb;
}
#endif

#if defined(MATS_SE_H264_BLOCKS)
BlockCat overlayCat(mats::codec::BlockCategory c) {
  using mats::codec::BlockCategory;
  switch (c) {
    case BlockCategory::Intra: return BlockCat::Intra;
    case BlockCategory::InterL0: return BlockCat::InterL0;
    case BlockCategory::InterL1: return BlockCat::InterL1;
    case BlockCategory::InterBi: return BlockCat::InterBi;
    case BlockCategory::Skip: return BlockCat::Skip;
    case BlockCategory::Direct: return BlockCat::Merge;
    case BlockCategory::Pcm: return BlockCat::Pcm;
    default: return BlockCat::Unknown;
  }
}

std::shared_ptr<PictureBlocks> convertH264(const mats::codec::H264PictureBlocks& pic) {
  using namespace mats::codec;
  BlockOverlay ov;
  pic.toOverlay(&ov, true);
  auto pb = std::make_shared<PictureBlocks>();
  pb->codec = QStringLiteral("H.264");
  pb->source = QStringLiteral("mats_codec H264BlockParser");
  pb->size = QSize(ov.width, ov.height);
  pb->ctuSize = 16;
  pb->macroblocks = true;
  pb->qpMin = ov.qpMin;
  pb->qpMax = ov.qpMax;
  for (const OverlayBlock& o : ov.codingBlocks) {
    Block b;
    b.r = QRect(o.x, o.y, o.w, o.h);
    b.cat = overlayCat(o.category);
    b.qp = o.qp;
    b.index = int(o.index);
    b.ctu = int(o.index);
    b.cbf = (o.flags & kOverlayHasResidual) != 0;
    if (o.index < pic.mbs.size()) {
      const H264MbInfo& mb = pic.mbs[o.index];
      b.bits = mb.bits;
      b.intraMode = mb.intra16x16Mode >= 0 ? mb.intra16x16Mode : mb.intraModes[0];
    }
    pb->cus.append(b);
  }
  for (size_t i = 0; i < ov.predictionBlocks.size(); ++i) {
    const OverlayBlock& o = ov.predictionBlocks[i];
    Block b;
    b.r = QRect(o.x, o.y, o.w, o.h);
    b.cat = overlayCat(o.category);
    b.qp = o.qp;
    b.depth = o.depth;
    b.index = int(o.index);
    b.merge = o.category == BlockCategory::Direct || o.category == BlockCategory::Skip;
    if (o.index < pic.mbs.size()) b.intraMode = pic.mbs[o.index].intraModes[0];
    pb->pus.append(b);
  }
  for (const OverlayVector& v : ov.vectors) {
    MotionVec m;
    m.origin = QPointF(double(v.x), double(v.y));
    m.delta = QPointF(double(v.dx), double(v.dy));
    m.list = v.list;
    m.refIdx = v.refIdx;
    m.refPoc = v.refPoc;
    m.blockSize = QSize(v.w, v.h);
    pb->mvs.append(m);
    if (v.blockIndex < uint32_t(pb->pus.size())) {
      Block& b = pb->pus[int(v.blockIndex)];
      if (v.list == 0) b.ref0 = v.refIdx;
      else b.ref1 = v.refIdx;
    }
  }
  for (const OverlayTransform& t : ov.transforms) {
    Block b;
    b.r = QRect(t.x, t.y, t.w, t.h);
    b.cbf = t.nonZero > 0;
    pb->tus.append(b);
  }
  const int cols = qMax(1, pic.widthMbs);
  pb->ctuSlice.fill(0, cols * qMax(1, ov.height / 16));
  for (const H264MbInfo& mb : pic.mbs) {
    const int addr = (mb.y / 16) * cols + mb.x / 16;
    if (addr >= 0 && addr < int(pb->ctuSlice.size())) pb->ctuSlice[addr] = mb.sliceIndex;
  }
  for (int c = 0; c < kH264SyntaxClassCount; ++c) {
    const double bits = pic.stats.classBits[size_t(c)];
    if (bits > 0) pb->syntaxBits.append(qMakePair(QLatin1String(h264SyntaxClassName(H264SyntaxClass(c))), bits));
  }
  if (pic.unsupported) pb->note = QStringLiteral("stream uses a feature the parser does not support");
  if (!pic.errors.empty()) pb->note += (pb->note.isEmpty() ? QString() : QStringLiteral("; ")) + qs(pic.errors.front());
  return pb;
}
#endif

#if defined(MATS_GUI_HAVE_MEDIA)
// libavcodec MV / QP export (MPEG-2, or H.264 without the native block parser): MB grid, category inferred from vectors.
std::shared_ptr<PictureBlocks> convertExport(const mats::FrameAnalysis& a, int width, int height, char picType, const QString& codec) {
  auto pb = std::make_shared<PictureBlocks>();
  pb->codec = codec;
  pb->source = QStringLiteral("libavcodec MV / QP export");
  pb->note = QStringLiteral("macroblock type inferred from the exported motion vectors (no syntax level data)");
  pb->size = QSize(width, height);
  pb->ctuSize = a.blockGridW > 0 ? a.blockGridW : 16;
  pb->macroblocks = true;
  const int cols = (width + 15) / 16, rows = (height + 15) / 16;
  QVector<int> dirs(cols * rows, 0);
  for (const mats::MotionVector& mv : a.motionVectors) {
    const int mx = mv.dstX / 16, my = mv.dstY / 16;
    if (mx < 0 || my < 0 || mx >= cols || my >= rows) continue;
    dirs[my * cols + mx] |= mv.source > 0 ? 2 : 1;
    MotionVec v;
    v.origin = QPointF(mv.dstX, mv.dstY);
    v.delta = QPointF(double(mv.srcX - mv.dstX), double(mv.srcY - mv.dstY));
    v.list = mv.source > 0 ? 1 : 0;
    v.blockSize = QSize(mv.w, mv.h);
    pb->mvs.append(v);
    Block p;
    p.r = QRect(mv.dstX - mv.w / 2, mv.dstY - mv.h / 2, mv.w, mv.h);
    p.cat = v.list ? BlockCat::InterL1 : BlockCat::InterL0;
    pb->pus.append(p);
  }
  QVector<int> qps(cols * rows, a.qpAvg >= 0 ? int(std::lround(a.qpAvg)) : 0);
  for (const mats::BlockParams& b : a.blocks) {
    for (int y = b.y / 16; y < (b.y + qMax(1, b.h)) / 16 + 1 && y < rows; ++y)
      for (int x = b.x / 16; x < (b.x + qMax(1, b.w)) / 16 + 1 && x < cols; ++x)
        if (x >= 0 && y >= 0 && x * 16 < b.x + qMax(1, b.w) && y * 16 < b.y + qMax(1, b.h)) qps[y * cols + x] = b.qp;
  }
  int qmin = 99, qmax = -99;
  for (int y = 0; y < rows; ++y)
    for (int x = 0; x < cols; ++x) {
      Block b;
      b.r = QRect(x * 16, y * 16, 16, 16);
      const int d = dirs[y * cols + x];
      b.cat = d == 3 ? BlockCat::InterBi : d == 2 ? BlockCat::InterL1 : d == 1 ? BlockCat::InterL0 : BlockCat::Intra;
      if (picType == 'I') b.cat = BlockCat::Intra;
      b.qp = qint16(qps[y * cols + x]);
      b.index = y * cols + x;
      b.ctu = b.index;
      qmin = qMin(qmin, int(b.qp));
      qmax = qMax(qmax, int(b.qp));
      pb->cus.append(b);
      if (d == 0) {
        Block p = b;
        pb->pus.append(p);
      }
    }
  pb->qpMin = qmin <= qmax ? qmin : 0;
  pb->qpMax = qmin <= qmax ? qmax : 51;
  return pb;
}
#endif

QString valueOf(const mats::codec::NameValueList& list, const char* name) {
  for (const auto& kv : list)
    if (kv.first == name) return qs(kv.second);
  return QString();
}

QString beforeParen(const QString& s) {
  const int i = int(s.indexOf(QStringLiteral(" (")));
  return i > 0 ? s.left(i) : s;
}

}  // namespace

// ================================================================================================= worker

void StreamEyeController::Impl::run(StreamEyeController* c, std::shared_ptr<Job> job) {
  using namespace mats::codec;
  const quint64 gen = job->generation;
  // Posts `fn` to the GUI thread; dropped when the controller started another job (or was destroyed).
  auto post = [c, gen](std::function<void()> fn) {
    QMetaObject::invokeMethod(
        c, [c, gen, fn]() {
          if (c->generation_ == gen) fn();
        },
        Qt::QueuedConnection);
  };
  QElapsedTimer progressTimer;
  progressTimer.start();
  auto setProgress = [&post, &progressTimer, c](const QString& stage, double f, bool force = false) {
    if (!force && progressTimer.elapsed() < 120) return;
    progressTimer.restart();
    post([c, stage, f]() {
      c->model_->setProgress(stage, f);
      Q_EMIT c->progress(stage, f);
    });
  };
  auto finish = [&post, c](bool ok, const QString& msg) {
    post([c, ok, msg]() {
      c->running_ = false;
      c->model_->setProgress(QString(), -1.0);
      Q_EMIT c->finished(ok, msg);
    });
  };
  auto cancelled = [&job]() { return job->cancel.load(); };

  const QString path = job->path;
  QVector<Message> messages;
  auto addMsg = [&messages](Message::Severity sev, int pic, qint64 off, const QString& cat, const QString& text) {
    Message m;
    m.severity = sev;
    m.picture = pic;
    m.offset = off;
    m.category = cat;
    m.text = text;
    messages.append(m);
  };

  // ------------------------------------------------------------------------------ 1. input
  setProgress(tr("Reading"), 0.0, true);
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    finish(false, tr("cannot open %1: %2").arg(path, file.errorString()));
    return;
  }
  const QByteArray head = file.read(256 * 1024);
  StreamFormat format = StreamFormat::Unknown;
  CodecId codec = detectVideoCodec(reinterpret_cast<const uint8_t*>(head.constData()), size_t(head.size()), &format);
  const bool containerSignature = (head.size() >= 8 && head.mid(4, 4) == "ftyp") ||
                                  (head.size() >= 4 && uchar(head[0]) == 0x1A && uchar(head[1]) == 0x45 && uchar(head[2]) == 0xDF && uchar(head[3]) == 0xA3) ||
                                  (head.size() >= 376 && head[0] == 0x47 && head[188] == 0x47) || head.startsWith("RIFF") ||
                                  (head.size() >= 4 && head[0] == 0 && head[1] == 0 && head[2] == 1 && uchar(head[3]) == 0xBA);
  const bool elementary = codec != CodecId::Unknown && !containerSignature;
  constexpr qint64 kMaxBytes = qint64(1) << 30;
  QByteArray es;
  QString containerName = QStringLiteral("elementary stream");
  QStringList streamNames;
  int currentStream = 0;
  double containerFps = 0.0, containerDuration = 0.0;
  qint64 containerBitrate = 0;
  struct Au {
    qint64 offset;
    qint64 size;
    qint64 pts, dts;
  };
  std::vector<Au> aus;

  if (elementary) {
    file.seek(0);
    const qint64 total = file.size();
    if (total > kMaxBytes) addMsg(Message::Severity::Warning, -1, -1, QStringLiteral("input"), tr("file larger than 1 GiB: only the first 1 GiB is analysed"));
    es.reserve(int(qMin(total, kMaxBytes)));
    while (!file.atEnd() && es.size() < kMaxBytes) {
      if (cancelled()) return;
      es.append(file.read(qint64(4) << 20));
      setProgress(tr("Reading"), 0.1 * double(es.size()) / double(qMax<qint64>(1, total)));
    }
    streamNames << QStringLiteral("#0 %1 (elementary stream)").arg(QLatin1String(codecIdName(codec)));
  } else {
#if defined(MATS_GUI_HAVE_MEDIA)
    file.close();
    mats::media::Demuxer demuxer;
    const mats::Status s = demuxer.open(QFile::encodeName(path).toStdString());
    if (!s.ok()) {
      finish(false, tr("cannot open %1: %2").arg(path, qs(s.message())));
      return;
    }
    const mats::MediaDescriptor& desc = demuxer.descriptor();
    containerName = qs(desc.container);
    containerDuration = desc.durationSec;
    const mats::StreamDescriptor* vs = nullptr;
    int streamPos = 0;
    for (const mats::StreamDescriptor& st : desc.streams) {
      if (!st.isVideo()) continue;
      streamNames << QStringLiteral("#%1 %2 %3x%4").arg(st.index).arg(qs(st.codec)).arg(st.width).arg(st.height);
      if ((job->streamIndex < 0 && !vs) || st.index == job->streamIndex) {
        vs = &st;
        currentStream = streamPos;
      }
      ++streamPos;
    }
    if (!vs) {
      finish(false, tr("no video stream in %1").arg(path));
      return;
    }
    const int index = vs->index;
    for (const mats::StreamDescriptor& st : desc.streams) demuxer.setStreamEnabled(st.index, st.index == index);
    codec = codecIdFromName(vs->codec);
    containerFps = vs->frameRate;
    containerBitrate = vs->bitrate;
    if (codec == CodecId::Unknown) {
      finish(false, tr("stream codec '%1' is not supported by the elementary stream analyser").arg(qs(vs->codec)));
      return;
    }
    NalConfig nalCfg;
    bool nalCfgLoaded = false, first = true;
    std::vector<uint8_t> conv;
    mats::media::MediaPacket pkt;
    while (demuxer.readPacket(&pkt)) {
      if (cancelled()) return;
      if (pkt.streamIndex != index || pkt.data.empty()) continue;
      const uint8_t* data = pkt.data.data();
      size_t size = pkt.data.size();
      conv.clear();
      if ((codec == CodecId::H264 || codec == CodecId::HEVC || codec == CodecId::VVC) && !looksAnnexB(data, size)) {
        if (!nalCfgLoaded) {
          nalCfgLoaded = true;
#if defined(MATS_SE_NAL_CONFIG)
          if (codec != CodecId::VVC && !findNalConfig(path, codec, &nalCfg)) nalCfg = NalConfig();
#endif
          if (nalCfg.lengthSize == 0) nalCfg.lengthSize = 4;
          if (nalCfg.parameterSets.empty())
            addMsg(Message::Severity::Warning, -1, -1, QStringLiteral("input"), tr("length-prefixed packets without a usable avcC/hvcC record"));
        }
        if (first) conv = nalCfg.parameterSets;
        if (!lengthPrefixedToAnnexB(data, size, nalCfg.lengthSize, &conv)) conv.assign(data, data + size);
        data = conv.data();
        size = conv.size();
      } else if (codec == CodecId::AV1 && size > 0 && ((data[0] >> 3) & 0x0F) != 2) {
        conv = {0x12, 0x00};   // temporal delimiter OBU per temporal unit
        conv.insert(conv.end(), data, data + size);
        data = conv.data();
        size = conv.size();
      }
      first = false;
      if (es.size() + qint64(size) > kMaxBytes) {
        addMsg(Message::Severity::Warning, -1, -1, QStringLiteral("input"), tr("stream larger than 1 GiB: analysis truncated"));
        break;
      }
      Au au;
      au.offset = es.size();
      au.size = qint64(size);
      au.pts = pkt.hasPts() ? demuxer.rescalePtsTo90k(index, pkt.pts) : INT64_MIN;
      au.dts = pkt.dts != INT64_MIN ? demuxer.rescalePtsTo90k(index, pkt.dts) : INT64_MIN;
      aus.push_back(au);
      es.append(reinterpret_cast<const char*>(data), int(size));
      const double pr = demuxer.progress();
      if (pr >= 0) setProgress(tr("Demuxing"), 0.1 * pr);
    }
#else
    finish(false, tr("%1 is not an elementary video stream and mats_media (FFmpeg demuxing) is not linked").arg(path));
    return;
#endif
  }
  if (es.isEmpty()) {
    finish(false, tr("no video data in %1").arg(path));
    return;
  }
  const uint8_t* esData = reinterpret_cast<const uint8_t*>(es.constData());
  const size_t esSize = size_t(es.size());

  // ------------------------------------------------------------------------------ 2. analysis
  VideoEsAnalyzer::Options opt;
  opt.collectSyntaxUnits = true;
  opt.collectDpb = true;
  opt.retainStreamBytes = false;
  auto analyzer = std::make_shared<VideoEsAnalyzer>(CodecId::Unknown, opt);
  EventCollector collector;
  analyzer->setEventSink(&collector, QFileInfo(path).fileName().toStdString());
  if (containerFps > 0) analyzer->setFrameRate(containerFps);
  if (aus.empty()) {
    const size_t chunk = size_t(1) << 20;
    for (size_t off = 0; off < esSize; off += chunk) {
      if (cancelled()) return;
      analyzer->feed(esData + off, std::min(chunk, esSize - off));
      setProgress(tr("Analysing"), 0.1 + 0.25 * double(off) / double(esSize));
    }
  } else {
    for (size_t i = 0; i < aus.size(); ++i) {
      if (cancelled()) return;
      const Au& au = aus[i];
      analyzer->feedAccessUnit(esData + au.offset, size_t(au.size), au.pts, au.dts, au.offset);
      setProgress(tr("Analysing"), 0.1 + 0.25 * double(i) / double(aus.size()));
    }
  }
  analyzer->flush();
  analyzer->setEventSink(nullptr);
  if (cancelled()) return;
  codec = analyzer->codec();
  const std::vector<PictureInfo>& infos = analyzer->pictures();
  if (infos.empty()) {
    finish(false, tr("no pictures found (codec %1)").arg(QLatin1String(codecIdName(codec))));
    return;
  }
  const StreamStats stats = analyzer->streamStats(true);
  const double fps = analyzer->frameRate() > 0 ? analyzer->frameRate() : (containerFps > 0 ? containerFps : 25.0);
  const int n = int(infos.size());

  // pictures
  QVector<PictureEntry> pics(n);
  qint64 minPts = LLONG_MAX;
  for (const PictureInfo& p : infos)
    if (p.pts != INT64_MIN) minPts = qMin(minPts, qint64(p.pts));
  QHash<qint64, double> instant;
  for (const PictureStatPoint& sp : stats.series) instant.insert(qint64(sp.decodeIndex), sp.instantBitrateBps);
  QVector<DpbView> dpbViews;
  const bool haveDpb = analyzer->dpbSupported();
  for (int i = 0; i < n; ++i) {
    const PictureInfo& p = infos[size_t(i)];
    PictureEntry& e = pics[i];
    e.decodeIndex = i;
    e.displayIndex = int(p.displayIndex);
    e.poc = p.poc;
    e.type = typeChar(p.type);
    e.flags = ((p.flags & kPicIdr) ? se::kPicIdr : 0u) | (p.isKeyFrame ? se::kPicKey : 0u) | (!p.isShown ? se::kPicHidden : 0u) |
              (p.isReference ? se::kPicReference : 0u) | (p.parseErrors > 0 ? se::kPicError : 0u) |
              (p.fieldStructure != FieldStructure::Frame ? se::kPicField : 0u);
    e.temporalId = p.temporalId;
    e.sizeBytes = p.sizeBytes;
    e.offset = p.byteOffset;
    e.qp = p.qp;
    e.qpMin = p.qpMin;
    e.qpMax = p.qpMax;
    e.pts = p.pts;
    e.dts = p.dts;
    e.timeSec = p.pts != INT64_MIN && minPts != LLONG_MAX ? double(p.pts - minPts) / 90000.0 : (p.displayIndex >= 0 ? double(p.displayIndex) / fps : double(i) / fps);
    e.instantBitrate = instant.value(i, 0.0);
    e.slices = p.sliceCount;
    e.nalCount = p.nalCount;
    e.codecType = qs(p.codecTypeName);
    if (p.parseErrors > 0) addMsg(Message::Severity::Error, i, e.offset, QStringLiteral("parser"), qs(p.lastError));
    if (haveDpb) {
      DpbSnapshot snap;
      if (analyzer->dpbSnapshot(p.decodeIndex, &snap)) {
        DpbView v;
        v.decodeIndex = i;
        v.capacity = snap.dpbCapacity;
        v.partial = snap.partial;
        v.note = qs(snap.note);
        for (const DpbEntry& de : snap.entries) {
          DpbEntryView ev;
          ev.decodeIndex = int(de.decodeIndex);
          ev.displayIndex = int(de.displayIndex);
          ev.poc = de.poc;
          ev.type = typeChar(de.type);
          ev.marking = qs(de.markingString());
          ev.longTerm = (de.marking & kDpbLongTerm) != 0;
          ev.usedByCurrent = (de.marking & kDpbUsedByCurrent) != 0;
          ev.neededForOutput = (de.marking & kDpbNeededForOutput) != 0;
          ev.nonExisting = (de.marking & kDpbNonExisting) != 0;
          ev.label = qs(de.label);
          v.entries.append(ev);
        }
        auto conv = [](const std::vector<RefListEntry>& in, QVector<RefEntryView>* out, QVector<int>* refs) {
          for (const RefListEntry& r : in) {
            RefEntryView rv;
            rv.decodeIndex = int(r.decodeIndex);
            rv.displayIndex = int(r.displayIndex);
            rv.poc = r.poc;
            rv.longTerm = r.longTerm;
            rv.missing = r.missing;
            rv.name = qs(r.name);
            out->append(rv);
            refs->append(r.missing ? -1 : int(r.decodeIndex));
          }
        };
        conv(snap.refList0, &v.list0, &e.refs0);
        conv(snap.refList1, &v.list1, &e.refs1);
        for (int64_t o : snap.outputDecodeIndices) v.outputs.append(int(o));
        dpbViews.append(v);
      }
    }
  }

  // summary
  StreamSummary s;
  const NameValueList ep = analyzer->encoderParameters();
  s.fileName = QFileInfo(path).fileName();
  s.container = containerName;
  s.streamType = codecDisplayName(codec);
  s.profile = beforeParen(valueOf(ep, "Profile"));
  const QString tierLevel = valueOf(ep, "Tier / Level");
  if (!tierLevel.isEmpty()) {
    const QStringList parts = tierLevel.split(QStringLiteral(" @ "));
    s.levelTier = parts.size() == 2 ? QString(parts[1]).remove(QLatin1Char('L')) + QStringLiteral(" / ") + parts[0] : tierLevel;
  } else {
    s.levelTier = valueOf(ep, "Level");
  }
  s.chromaFormat = valueOf(ep, "Chroma format");
  s.codingMode = valueOf(ep, "Entropy coding");
  if (codec == CodecId::HEVC) {
    const mats::Json h = analyzer->headersJson();
    const mats::Json& sps = h["sps"];
    if (sps.isArray() && sps.size() > 0) {
      const std::string flags = sps[size_t(0)]["profile_tier_level"].get("general_profile_compatibility_flags", std::string());
      static const char* names[] = {"", "Main", "Main 10", "Main Still Picture", "RExt", "High Throughput", "Multiview", "Scalable", "3D", "SCC"};
      QStringList compat;
      for (int b = 1; b < 10 && b < int(flags.size()); ++b)
        if (flags[size_t(b)] == '1') compat << QLatin1String(names[b]);
      s.compatibility = compat.join(QStringLiteral("; "));
    }
    const QString ctb = valueOf(ep, "CTB size");
    s.ctuSize = ctb.section(QLatin1Char('x'), 0, 0).toInt();
  }
  s.width = analyzer->width();
  s.height = analyzer->height();
  s.bitDepth = stats.bitDepth;
  s.frameRate = fps;
  const CpbConfig cpbCfg = analyzer->cpbConfig();
  s.declaredBitrateBps = cpbCfg.source != CpbTimingSource::Estimated ? cpbCfg.bitRateBps : double(containerBitrate);
  s.durationSec = stats.durationSec;
  s.muxDurationSec = containerDuration > 0 ? containerDuration : stats.durationSec;
  s.avgBitrateBps = stats.avgBitrateBps;
  s.totalBytes = stats.all.bytes;
  auto fillType = [](const FrameTypeStreamStats& in, TypeSummary* out) {
    out->count = in.count;
    out->countShare = in.countShare;
    out->bytes = in.bytes;
    out->sizeAvg = in.sizeAvg;
    out->encodeRatio = in.encodeRatio;
    out->bitsShare = in.bitsShare;
    out->avgBits = in.avgBitsPerFrame;
    out->qpAvg = in.qpAvg;
    out->qpMin = in.qpMin;
    out->qpMax = in.qpMax;
  };
  fillType(stats.all, &s.all);
  fillType(stats.i, &s.i);
  fillType(stats.p, &s.p);
  fillType(stats.b, &s.b);
  s.bitsMax = stats.bitsMax;
  s.bitsMaxIndex = stats.bitsMaxIndex;
  s.bitsMin = stats.bitsMin;
  s.bitsMinIndex = stats.bitsMinIndex;
  s.bitsAvg = stats.bitsAvg;
  s.instantMax = stats.instantBitrateMaxBps;
  s.instantMaxIndex = stats.instantBitrateMaxIndex;
  s.instantMin = stats.instantBitrateMinBps;
  s.instantMinIndex = stats.instantBitrateMinIndex;
  s.qpMin = stats.qpMin;
  s.qpMax = stats.qpMax;
  s.qpAvg = stats.qpAvg;
  const GopStats gs = analyzer->gopStats();
  s.gopStructure = QStringLiteral("%1, GOP %2 (min %3, max %4)%5")
                       .arg(gs.openGopCount > 0 ? tr("open GOP") : tr("closed GOP"))
                       .arg(gs.gopLengthAvg, 0, 'f', 1)
                       .arg(gs.gopLengthMin)
                       .arg(gs.gopLengthMax)
                       .arg(gs.bPyramid ? tr(", B-pyramid") : QString());
  const EncoderInfo& enc = analyzer->encoderInfo();
  if (enc.present) s.encoder = qs(enc.name + (enc.version.empty() ? std::string() : " " + enc.version));
  for (const auto& kv : ep)
    if (kv.first.rfind("option.", 0) != 0 && kv.first != "Encoder options") s.parameters.append(qMakePair(qs(kv.first), qs(kv.second)));

  // syntax units
  const std::vector<SyntaxUnit>& su = analyzer->syntaxUnits();
  QVector<SyntaxUnitEntry> units;
  units.reserve(int(su.size()));
  for (const SyntaxUnit& u : su) {
    SyntaxUnitEntry e;
    e.index = int(u.index);
    e.offset = u.offset;
    e.size = qint64(u.size);
    e.name = qs(syntaxUnitSyntaxName(codec, u));
    e.typeName = qs(syntaxUnitTypeName(codec, u));
    e.picture = int(analyzer->pictureIndexOfUnit(u.index));
    e.temporalId = u.temporalId;
    e.vcl = u.isVcl;
    e.header = u.isHeader;
    units.append(e);
  }

  // headers: traced trees of the first parameter set / sequence header units + the analyser's header summary
  TreeNode headers;
  {
    QHash<QString, int> seen;
    int traced = 0;
    for (const SyntaxUnitEntry& u : units) {
      if (!u.header || traced >= 24) continue;
      if (u.offset < 0 || u.offset + u.size > es.size()) continue;
      SyntaxElement root;
      const mats::Status st = analyzer->syntaxTree(u.index, esData + u.offset, size_t(u.size), &root);
      if (!st.ok() && root.children.empty()) continue;
      TreeNode t;
      syntaxToTree(root, &t);
      const int k = seen.value(u.name, 0);
      seen.insert(u.name, k + 1);
      if (k >= 2) continue;   // repeated parameter sets: keep the first two
      t.name = QStringLiteral("[%1] %2").arg(k).arg(u.name);
      headers.children.append(t);
      ++traced;
    }
    TreeNode& js = headers.addSection(tr("analyser summary (headers)"));
    jsonToTree(analyzer->headersJson(), &js);
  }

  // CPB / VBV
  BufferSeries buffer;
  {
    const CpbSimulation sim = analyzer->simulateCpb(false);
    buffer.description = qs(sim.config.description);
    buffer.source = QLatin1String(cpbTimingSourceName(sim.config.source));
    buffer.bufferSizeBits = sim.config.bufferSizeBits;
    buffer.bitRateBps = sim.config.bitRateBps;
    buffer.underflows = int(sim.underflowCount);
    buffer.overflows = int(sim.overflowCount);
    buffer.samples.reserve(int(sim.samples.size()));
    for (const CpbSample& cs : sim.samples) {
      BufferSample b;
      b.decodeIndex = int(cs.decodeIndex);
      b.type = typeChar(cs.type);
      b.bits = cs.bits;
      b.removalSec = cs.removalSec;
      b.before = cs.fullnessBeforeBits;
      b.after = cs.fullnessAfterBits;
      b.underflow = cs.underflow;
      b.overflow = cs.overflow;
      buffer.samples.append(b);
    }
    int shown = 0;
    for (const mats::Event& ev : sim.events) {
      if (++shown > 200) break;
      messages.append(toMessage(ev, int(ev.details.get("decode_index", int64_t(-1)))));
    }
  }
  for (const mats::Event& ev : collector.events) {
    if (ev.severity == mats::Severity::Info) continue;
    messages.append(toMessage(ev, -1));
  }
  if (!haveDpb) addMsg(Message::Severity::Info, -1, -1, QStringLiteral("dpb"), tr("DPB model not available for %1").arg(codecDisplayName(codec)));

  auto source = std::make_shared<RealSource>();
  source->analyzer = analyzer;
  source->bytes = es;
  source->units = units;
  source->codec = codec;

  post([c, pics, s, headers, units, es, dpbViews, buffer, messages, source, streamNames, currentStream, path]() {
    StreamEyeModel* m = c->model_;
    m->setSourceInfo(path, false);
    m->setStreams(streamNames, currentStream);
    m->setPictures(pics);
    m->setSummary(s);
    m->setHeaders(headers);
    m->setRawBytes(es);
    m->setUnits(units);
    m->setDpb(dpbViews);
    m->setBuffer(buffer);
    m->addMessages(messages);
    m->setLazySource(source);
    if (m->currentPicture() < 0) m->setCurrentPicture(0);
  });
  messages.clear();
  setProgress(tr("Block analysis"), 0.35, true);

  // ------------------------------------------------------------------------------ 3. blocks
  bool nativeBlocks = false;
  int blockPictures = 0;
  // Maps a block parser picture (decode counter + POC) to the analyser decode index.
  auto mapPicture = [&pics, n](int64_t idx, int32_t poc) -> int {
    if (idx >= 0 && idx < n && pics[int(idx)].poc == poc) return int(idx);
    for (int d = 1; d <= 16; ++d) {
      if (idx - d >= 0 && idx - d < n && pics[int(idx - d)].poc == poc) return int(idx - d);
      if (idx + d >= 0 && idx + d < n && pics[int(idx + d)].poc == poc) return int(idx + d);
    }
    return idx >= 0 && idx < n ? int(idx) : -1;
  };
  constexpr qint64 kBlockBudget = qint64(768) << 20;   // memory kept for native block structures (block info trees)
  qint64 blockBytes = 0;
  QElapsedTimer batchTimer;
  batchTimer.start();
#if defined(MATS_SE_HEVC_BLOCKS)
  if (codec == CodecId::HEVC && !cancelled()) {
    nativeBlocks = true;
    struct Item {
      int index;
      std::shared_ptr<PictureBlocks> blocks;
      std::shared_ptr<const HevcPictureBlocks> native;
    };
    auto batch = std::make_shared<std::vector<Item>>();
    auto flushBatch = [&]() {
      if (batch->empty()) return;
      auto b = batch;
      batch = std::make_shared<std::vector<Item>>();
      post([c, b, source]() {
        for (Item& it : *b) {
          if (it.native) source->hevc.insert(it.index, it.native);
          c->model_->setBlocks(it.index, it.blocks);
        }
      });
    };
    HevcBlockParser::Options bopt;
    bopt.keepCandidates = true;
    bopt.accumulateStats = false;
    HevcBlockParser parser(bopt);
    parser.setPictureCallback([&](HevcPictureBlocks& pic) {
      const int idx = mapPicture(pic.decodeIndex, pic.poc);
      if (idx < 0) return;
      Item it;
      it.index = idx;
      it.blocks = convertHevc(pic);
      const qint64 sz = qint64(pic.cus.size() * sizeof(HevcCuInfo) + pic.pus.size() * sizeof(HevcPuInfo) + pic.tus.size() * sizeof(HevcTuInfo) +
                               pic.candidates.size() * sizeof(HevcMvCandidate) + pic.ctus.size() * sizeof(HevcCtuInfo));
      blockBytes += sz;
      if (blockBytes < kBlockBudget) it.native = std::make_shared<const HevcPictureBlocks>(std::move(pic));
      batch->push_back(std::move(it));
      ++blockPictures;
      if (batch->size() >= 8 || batchTimer.elapsed() > 250) {
        flushBatch();
        batchTimer.restart();
      }
    });
    const size_t chunk = size_t(256) << 10;
    for (size_t off = 0; off < esSize && !cancelled(); off += chunk) {
      parser.feedAnnexB(esData + off, std::min(chunk, esSize - off));
      setProgress(tr("Block analysis (HEVC CTU/CU/PU/TU)"), 0.35 + 0.3 * double(off) / double(esSize));
    }
    if (cancelled()) return;
    parser.flush();
    flushBatch();
    const HevcBlockParser::Counters& cnt = parser.counters();
    addMsg(cnt.slicesFailed > 0 ? Message::Severity::Warning : Message::Severity::Info, -1, -1, QStringLiteral("blocks"),
           tr("HEVC block parser: %1 pictures, %2 slices, %3% in sync, %4 failed, %5 unsupported")
               .arg(cnt.pictures)
               .arg(cnt.slices)
               .arg(cnt.syncPercent(), 0, 'f', 1)
               .arg(cnt.slicesFailed)
               .arg(cnt.slicesUnsupported));
    if (blockBytes >= kBlockBudget)
      addMsg(Message::Severity::Info, -1, -1, QStringLiteral("blocks"), tr("block info detail kept for the first pictures only (memory budget)"));
  }
#endif
#if defined(MATS_SE_H264_BLOCKS)
  if (codec == CodecId::H264 && !cancelled()) {
    nativeBlocks = true;
    struct Item {
      int index;
      std::shared_ptr<PictureBlocks> blocks;
      std::shared_ptr<const H264PictureBlocks> native;
    };
    auto batch = std::make_shared<std::vector<Item>>();
    auto flushBatch = [&]() {
      if (batch->empty()) return;
      auto b = batch;
      batch = std::make_shared<std::vector<Item>>();
      post([c, b, source]() {
        for (Item& it : *b) {
          if (it.native) source->h264.insert(it.index, it.native);
          c->model_->setBlocks(it.index, it.blocks);
        }
      });
    };
    H264BlockParser parser;
    int lastIdx = -1;
    parser.setPictureCallback([&](const H264PictureBlocks& pic) {
      int idx = mapPicture(pic.decodeIndex, pic.poc);
      if (pic.isField() && idx <= lastIdx) idx = -1;   // second field of a pair: keep the first field only
      if (idx < 0) return;
      lastIdx = idx;
      Item it;
      it.index = idx;
      it.blocks = convertH264(pic);
      blockBytes += qint64(pic.mbs.size() * sizeof(H264MbInfo) + pic.partitions.size() * sizeof(H264Partition));
      if (blockBytes < kBlockBudget) it.native = std::make_shared<const H264PictureBlocks>(pic);
      batch->push_back(std::move(it));
      ++blockPictures;
      if (batch->size() >= 8 || batchTimer.elapsed() > 250) {
        flushBatch();
        batchTimer.restart();
      }
    });
    // feed complete NAL units: picture aligned ranges
    int64_t start = 0;
    const int step = 16;
    for (int i = step; i <= n + step - 1 && !cancelled(); i += step) {
      const int64_t end = i < n && infos[size_t(i)].byteOffset > start ? infos[size_t(i)].byteOffset : int64_t(esSize);
      if (end <= start) continue;
      parser.feedAnnexB(esData + start, size_t(end - start), start);
      start = end;
      setProgress(tr("Block analysis (H.264 macroblocks)"), 0.35 + 0.3 * double(start) / double(esSize));
      if (start >= int64_t(esSize)) break;
    }
    if (cancelled()) return;
    parser.flush();
    flushBatch();
    const H264BlockParser::Counters& cnt = parser.counters();
    addMsg(cnt.slicesParsed < cnt.slices ? Message::Severity::Warning : Message::Severity::Info, -1, -1, QStringLiteral("blocks"),
           tr("H.264 block parser: %1 pictures, %2 slices, %3 parsed, %4 in sync, %5 unsupported")
               .arg(cnt.pictures)
               .arg(cnt.slices)
               .arg(cnt.slicesParsed)
               .arg(cnt.slicesSynced)
               .arg(cnt.slicesUnsupported));
    int shownErr = 0;
    for (const H264BlockError& e : parser.errors()) {
      if (++shownErr > 100) break;
      addMsg(Message::Severity::Warning, mapPicture(e.pictureIndex, 0), e.streamOffset, QStringLiteral("blocks"), qs(e.message));
    }
  }
#endif
  // TODO(wiring): VVC / AV1 / VP9 block level parsers do not exist in mats_codec yet; plug them in here (via
  // mats::codec::BlockOverlay) when they do. Until then those codecs show bars, headers, units, DPB and pictures only.
  if (!nativeBlocks && codec != CodecId::MPEG2Video && codec != CodecId::MPEG1Video)
    addMsg(Message::Severity::Info, -1, -1, QStringLiteral("blocks"), tr("no block level parser for %1: overlays unavailable").arg(codecDisplayName(codec)));
  if (!messages.isEmpty()) {
    const QVector<Message> mm = messages;
    post([c, mm]() { c->model_->addMessages(mm); });
    messages.clear();
  }

  // ------------------------------------------------------------------------------ 4. decode
  int decoded = 0;
#if defined(MATS_GUI_HAVE_MEDIA)
  const char* decName = decoderName(codec);
  if (decName && !cancelled()) {
    setProgress(tr("Decoding pictures"), 0.65, true);
    mats::media::VideoDecoderOptions dopt;
    // libavcodec MV / QP export: MPEG-1/2, or H.264 when the native macroblock parser produced nothing
    const bool wantExport = (!nativeBlocks || blockPictures == 0) && (codec == CodecId::MPEG2Video || codec == CodecId::MPEG1Video || codec == CodecId::H264);
    dopt.exportMotionVectors = wantExport;
    dopt.exportQp = wantExport;
    mats::media::VideoDecoder decoder;
    mats::media::Demuxer demux;   // used for IVF elementary streams
    bool viaDemux = false;
    mats::Status ds;
    if (elementary && (format == StreamFormat::Ivf || codec == CodecId::VP9)) {
      ds = demux.open(QFile::encodeName(path).toStdString());
      int vi = -1;
      if (ds.ok())
        for (const mats::StreamDescriptor& st : demux.descriptor().streams)
          if (st.isVideo() && vi < 0) vi = st.index;
      if (ds.ok() && vi >= 0) {
        for (const mats::StreamDescriptor& st : demux.descriptor().streams) demux.setStreamEnabled(st.index, st.index == vi);
        ds = decoder.open(demux, vi, dopt);
        viaDemux = ds.ok();
      } else if (ds.ok()) {
        ds = mats::Status::Error("no video stream");
      }
    } else {
      ds = decoder.openRaw(decName, dopt);
    }
    if (!ds.ok()) {
      const QString msg = tr("decoder: %1").arg(qs(ds.message()));
      post([c, msg]() {
        Message m;
        m.severity = Message::Severity::Warning;
        m.category = QStringLiteral("decoder");
        m.text = msg;
        c->model_->addMessages({m});
      });
    } else {
      // memory budget for decoded pictures (RGB preview + luma plane)
      const int w0 = s.width > 0 ? s.width : 1920, h0 = s.height > 0 ? s.height : 1080;
      constexpr double kImageBudget = 1.2e9;
      const double perPicture = double(w0) * double(h0) * 5.0;
      double scale = 1.0;
      bool keepLuma = true;
      if (perPicture * n > kImageBudget) {
        keepLuma = false;
        scale = std::sqrt(kImageBudget / (double(w0) * double(h0) * 4.0 * n));
        scale = qBound(0.1, scale, 1.0);
      }
      // display rank -> decode index (fallback mapping of output frames)
      QVector<int> byDisplay;
      for (int i = 0; i < n; ++i)
        if (!(pics[i].flags & se::kPicHidden)) byDisplay.append(i);
      std::stable_sort(byDisplay.begin(), byDisplay.end(), [&pics](int a, int b) { return pics[a].displayIndex < pics[b].displayIndex; });
      QVector<bool> used(n, false);
      int outputRank = 0;
      mats::media::Scaler scaler;
      struct Item {
        int index;
        QImage image, luma, thumb;
        std::shared_ptr<PictureBlocks> blocks;
      };
      auto batch = std::make_shared<std::vector<Item>>();
      auto flushBatch = [&]() {
        if (batch->empty()) return;
        auto b = batch;
        batch = std::make_shared<std::vector<Item>>();
        post([c, b]() {
          for (Item& it : *b) {
            c->model_->setThumbnail(it.index, it.thumb);
            if (it.blocks) c->model_->setBlocks(it.index, it.blocks);
            c->model_->setImage(it.index, it.image, it.luma);
          }
        });
      };
      bool lumaDepthSet = false;
      auto drain = [&](bool final) -> bool {
        mats::VideoFrame f;
        while (!cancelled()) {
          const mats::media::DecodeResult r = decoder.receive(&f);
          if (r == mats::media::DecodeResult::NeedInput || r == mats::media::DecodeResult::Eof) return true;
          if (r == mats::media::DecodeResult::Error) {
            if (final) return true;
            continue;
          }
          int idx = -1;
          if (!viaDemux && f.pts != INT64_MIN && f.pts >= 0 && f.pts < n && !used[int(f.pts)]) idx = int(f.pts);
          while (idx < 0 && outputRank < byDisplay.size()) {
            const int cand = byDisplay[outputRank++];
            if (!used[cand]) idx = cand;
          }
          if (idx < 0) continue;
          used[idx] = true;
          Item it;
          it.index = idx;
          const int tw = qMax(16, int(std::lround(f.width * scale))), th = qMax(16, int(std::lround(f.height * scale)));
          std::vector<uint8_t> bgra;
          int stride = 0;
          if (scaler.toBgra8(f, tw, th, &bgra, &stride).ok() && stride > 0)
            it.image = QImage(bgra.data(), tw, th, stride, QImage::Format_RGB32).copy();
          if (keepLuma && !f.planes[0].empty()) {
            const int bd = f.bitDepth();
            if (!lumaDepthSet) {
              lumaDepthSet = true;
              post([c, bd]() { c->model_->setLumaBitDepth(bd); });
            }
            const bool wide = mats::pixelFormatInfo(f.format).bytesPerSample > 1;
            QImage l(f.width, f.height, wide ? QImage::Format_Grayscale16 : QImage::Format_Grayscale8);
            const int rowBytes = f.width * (wide ? 2 : 1);
            for (int y = 0; y < f.height; ++y) std::memcpy(l.scanLine(y), f.row(0, y), size_t(rowBytes));
            it.luma = l;
          }
          if (!it.image.isNull()) it.thumb = it.image.scaled(128, 72, Qt::KeepAspectRatio, Qt::SmoothTransformation);
          if (wantExport && f.analysis) it.blocks = convertExport(*f.analysis, f.width, f.height, pics[idx].type, codecDisplayName(codec));
          if (it.blocks) ++blockPictures;
          batch->push_back(std::move(it));
          ++decoded;
          if (batch->size() >= 4 || batchTimer.elapsed() > 200) {
            flushBatch();
            batchTimer.restart();
          }
          setProgress(tr("Decoding pictures"), 0.65 + 0.35 * double(decoded) / double(qMax(1, n)));
        }
        return false;
      };
      if (viaDemux) {
        mats::media::MediaPacket pkt;
        while (!cancelled() && demux.readPacket(&pkt)) {
          if (pkt.streamIndex != decoder.streamIndex()) continue;
          decoder.send(pkt);
          if (!drain(false)) break;
        }
      } else {
        for (int i = 0; i < n && !cancelled(); ++i) {
          const int64_t start = i == 0 ? 0 : infos[size_t(i)].byteOffset;
          int64_t end = int64_t(esSize);
          for (int j = i + 1; j < n; ++j)
            if (infos[size_t(j)].byteOffset > start) {
              end = infos[size_t(j)].byteOffset;
              break;
            }
          if (start < 0 || end <= start) continue;
          decoder.sendRaw(esData + start, size_t(end - start), i, start);
          if (!drain(false)) break;
        }
        if (!cancelled()) decoder.sendRaw(nullptr, 0);
      }
      if (cancelled()) return;
      decoder.flush();
      drain(true);
      flushBatch();
      if (scale < 1.0) {
        const int pct = int(std::lround(scale * 100.0));
        post([c, pct]() {
          Message m;
          m.category = QStringLiteral("decoder");
          m.text = tr("pictures stored at %1% resolution (memory budget); luma values unavailable").arg(pct);
          c->model_->addMessages({m});
        });
      }
      const qint64 errs = decoder.decodeErrors();
      if (errs > 0) {
        post([c, errs]() {
          Message m;
          m.severity = Message::Severity::Warning;
          m.category = QStringLiteral("decoder");
          m.text = tr("%1 decode errors / corrupt pictures reported by libavcodec").arg(errs);
          c->model_->addMessages({m});
        });
      }
    }
  }
#endif
  if (cancelled()) return;
  const QString summary = tr("%1: %2 pictures, block data for %3, %4 decoded")
                              .arg(codecDisplayName(codec))
                              .arg(n)
                              .arg(blockPictures)
                              .arg(decoded);
  finish(true, summary);
}

#endif  // MATS_GUI_HAVE_CODEC

}  // namespace mats::gui::se
