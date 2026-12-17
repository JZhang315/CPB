#include "modules/stream_analyzer/engine/SaController.h"

#include <QDateTime>
#include <QFileInfo>
#include <QUrl>

#include "mats/net/FileSource.h"
#include "mats/net/InputSource.h"
#include "mats/ts/TsAnalyzer.h"
#include "modules/stream_analyzer/engine/SaWorker.h"
#include "modules/stream_analyzer/model/DemoData.h"

namespace mats::gui::sa {

StreamAnalyzerController::StreamAnalyzerController(AnalyzerModel* model, QObject* parent) : QObject(parent), model_(model) {}

StreamAnalyzerController::~StreamAnalyzerController() { stopAndWait(); }

std::shared_ptr<mats::ts::StreamIndex> StreamAnalyzerController::index() const { return analyzer_ ? analyzer_->index() : nullptr; }

bool StreamAnalyzerController::hasTeletextDecoder() const { return worker_ ? worker_->hasTeletextDecoder() : false; }

bool StreamAnalyzerController::hasEpgModel() const { return worker_ ? worker_->hasEpgModel() : false; }

bool StreamAnalyzerController::start(const ControllerConfig& config, QString* error) {
  stopAndWait();
  config_ = config;
  const std::string url = config.source.toStdString();
  const std::string scheme = mats::net::SourceFactory::schemeOf(url);
  live_ = !(scheme == "file" || scheme.empty());
  filePath_.clear();
  int64_t fileSize = 0;
  if (!live_) {
    filePath_ = config.source.startsWith(QLatin1String("file://")) ? QUrl(config.source).toLocalFile() : config.source;
    fileSize = QFileInfo(filePath_).size();
  }
  mats::net::SourceOptions so;
  so.sourceName = url;
  so.chunkSize = 128 * 1024;
  so.paceFromPcr = !live_ && config.realtimeFile;
  so.hint = mats::net::ContentHint::TS;
  mats::Status st;
  std::unique_ptr<mats::net::InputSource> src = mats::net::SourceFactory::create(live_ ? url : filePath_.toStdString(), so, &st);
  if (!src) {
    if (error) *error = QString::fromStdString(st.message().empty() ? std::string("unsupported input") : st.message());
    return false;
  }
  if (live_) live_ = src->isLive();

  mats::ts::TsAnalyzerOptions o;
  o.liveMode = live_;
  o.source = live_ ? url : QFileInfo(filePath_).fileName().toStdString();
  o.seriesMaxSamples = 20000;
  o.buildTableTrees = true;
  o.buildIndex = config.buildIndex;
  if (live_) {
    o.index.maxItems = 2000000;       // bounded (~80 MB) for endless inputs
    o.offsetSeriesMaxSamples = 200000;
    o.maxEtr290Occurrences = 200000;
  }
  o.t2mi.analyzeInnerTs = false;      // T2-MI mode: the worker runs its own inner analyzer (all callbacks)
  if (config.mode != 1) o.t2mi.pid = -1;
  o.bitrateBucketSec = 1.0;
#if MATS_SA_HAVE_TELETEXT
  o.decodeTeletext = true;   // TsAnalyzer owned decoders, queried by the worker (thread-safe)
#endif
#if MATS_SA_HAVE_EPG
  o.buildEpg = true;
#endif
  analyzer_ = std::make_shared<mats::ts::TsAnalyzer>(o);

  worker_.reset(new SaWorker(this, config, std::move(src), analyzer_, live_, fileSize, ++generation_));
  worker_->setSelectedService(-1);
  running_ = true;
  paused_ = false;
  demoTeletextApplied_ = demoEpgApplied_ = false;
  worker_->start();
  Q_EMIT started();
  return true;
}

void StreamAnalyzerController::stop() {
  if (worker_) worker_->requestStop();
}

void StreamAnalyzerController::stopAndWait() {
  if (!worker_) return;
  worker_->requestStop();
  worker_->join();
  worker_.reset();
  ++generation_;  // drop updates still queued from the stopped run
  running_ = false;
}

void StreamAnalyzerController::setPaused(bool paused) {
  paused_ = paused;
  if (worker_) worker_->setPaused(paused);
}

void StreamAnalyzerController::setSelectedService(int programNumber) {
  if (worker_) worker_->setSelectedService(programNumber);
}

void StreamAnalyzerController::setRecording(const QString& path) {
  if (worker_) worker_->setRecording(path);
}

void StreamAnalyzerController::onWorkerFinished(bool ok, const QString& message, quint64 generation) {
  if (generation != generation_) return;
  if (worker_) {
    worker_->join();
    worker_.reset();
  }
  running_ = false;
  Q_EMIT finished(ok, message);
}

void StreamAnalyzerController::applyUpdate(std::shared_ptr<SaUpdate> u, quint64 generation) {
  if (!u || generation != generation_) return;
  AnalyzerModel* m = model_;
  if (u->hasTransport && (u->tsId != m->tsId() || u->onid != m->originalNetworkId() || u->networkName != m->networkName()))
    m->setTransport(u->tsId, u->onid, u->networkName);
  if (u->hasPids) m->setPids(u->pids);
  if (u->hasServices) m->setServices(u->services);
  if (u->hasSi) m->setSiTables(u->si);
  if (u->hasEpg) m->setEpg(u->epg);
  if (u->hasTeletext) m->setTeletextPages(u->teletext);
  if (u->hasAudio) m->setAudio(u->audio);
  for (const BitrateSample& b : u->bitrate) m->addBitrateSample(b);
  for (const PcrSample& p : u->pcr) m->addPcrSample(p.timeSec, p.intervalMs, p.accuracyNs);
  for (const Etr290State& e : u->etr290) m->setEtr290(e);
  for (auto it = u->gop.begin(); it != u->gop.end(); ++it) m->appendGopPictures(it.key(), it.value(), 2000);
  for (auto it = u->thumbnails.begin(); it != u->thumbnails.end(); ++it) m->setThumbnail(it.key(), it.value());
  for (const mats::Event& e : u->events) m->addEvent(e);
  if (u->demoTeletext && !demoTeletextApplied_) {
    // Teletext decoder not part of this mats_ts build: keep the panel populated with clearly labelled demo pages.
    demoTeletextApplied_ = true;
    AnalyzerModel demo;
    DemoData::populate(&demo, QDateTime::currentDateTimeUtc());
    m->setTeletextPages(demo.teletextPages());
  }
  if (u->demoEpg && !demoEpgApplied_) {
    demoEpgApplied_ = true;
    AnalyzerModel demo;
    DemoData::populate(&demo, QDateTime::currentDateTimeUtc());
    m->setEpg(demo.epg());
  }
  if (u->hasStatus) {
    AnalyzerStatus st = u->status;
    st.paused = paused_;
    if (!u->finished) st.running = running_;
    m->setStatus(st);
  }
  if (u->progress >= 0) Q_EMIT progressChanged(u->progress);
  if (u->streamTimeSec >= 0) Q_EMIT streamTimeChanged(u->streamTimeSec);
  Q_EMIT updateApplied();
}

}  // namespace mats::gui::sa
