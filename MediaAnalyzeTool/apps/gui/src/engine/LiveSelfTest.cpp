#include "engine/LiveSelfTest.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUdpSocket>
#include <cstdio>

#include "app/Application.h"
#include "app/MainWindow.h"
#include "modules/live_monitor/LiveMonitorModule.h"
#include "modules/monitor/MonitorModule.h"
#include "modules/monitor/MonitorRuntime.h"
#include "modules/monitor/model/MonitorModel.h"
#include "modules/mosaic/MosaicModule.h"
#include "modules/qc/QcModule.h"

namespace mats::gui::engine {

namespace {

void wait(int ms) {
  QElapsedTimer t;
  t.start();
  while (t.elapsed() < ms) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QEventLoop loop;
    QTimer::singleShot(10, &loop, &QEventLoop::quit);
    loop.exec();
  }
}

void out(const QString& line) {
  std::fprintf(stdout, "%s\n", line.toUtf8().constData());
  std::fflush(stdout);
}

QJsonObject exportJson(ModuleWidget* m) {
  const QString path = QDir::temp().filePath(QStringLiteral("mats_live_%1.json").arg(m->moduleId()));
  QString err;
  if (!m->exportReport(path, &err)) return QJsonObject();
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return QJsonObject();
  const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
  f.close();
  QFile::remove(path);
  return o;
}

QByteArray httpGet(const QString& url, int* status) {
  QNetworkAccessManager nam;
  QNetworkReply* r = nam.get(QNetworkRequest(QUrl(url)));
  QEventLoop loop;
  QObject::connect(r, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  QTimer::singleShot(5000, &loop, &QEventLoop::quit);
  loop.exec();
  *status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  const QByteArray body = r->readAll();
  r->deleteLater();
  return body;
}

}  // namespace

int runLiveSelfTest(MainWindow& w, const QStringList& urls, const QString& shots, int seconds) {
  int failures = 0;
  auto check = [&failures](bool ok, const QString& what) {
    out(QStringLiteral("  [%1] %2").arg(ok ? QStringLiteral(" OK ") : QStringLiteral("FAIL"), what));
    if (!ok) ++failures;
  };
  auto shot = [&w, &shots](const QString& name) {
    if (!shots.isEmpty()) w.saveScreenshot(QDir(shots).filePath(name + QStringLiteral(".png")));
  };
  if (!shots.isEmpty()) QDir().mkpath(shots);
  // MATS_LIVE_STAGES=qc,mosaic,monitor,live (default all), MATS_LIVE_LAYOUT=<mosaic preset> (default 3x3)
  const QStringList stages = qEnvironmentVariableIsSet("MATS_LIVE_STAGES")
                                 ? QString::fromLocal8Bit(qgetenv("MATS_LIVE_STAGES")).split(QLatin1Char(','))
                                 : QStringList{QStringLiteral("qc"), QStringLiteral("mosaic"), QStringLiteral("monitor"), QStringLiteral("live")};
  const QString layout = qEnvironmentVariableIsSet("MATS_LIVE_LAYOUT") ? QString::fromLocal8Bit(qgetenv("MATS_LIVE_LAYOUT")) : QStringLiteral("3x3");
  out(QStringLiteral("MediaAnalyzeTool live selftest: %1 (%2 s per module)").arg(urls.join(QStringLiteral(", "))).arg(seconds));
  w.resize(1600, 1000);
  w.show();
  wait(200);

  // ---------------------------------------------------------------- QC (same as mats-qc)
  const QString qcFile = QDir(QStringLiteral(MATS_SOURCE_DIR)).filePath(QStringLiteral("testdata/qc_black_freeze.mp4"));
  if (stages.contains(QLatin1String("qc")) && QFileInfo::exists(qcFile) && w.activateModule(QStringLiteral("qc"))) {
    auto* qc = qobject_cast<QcModule*>(w.currentModule());
    qc->clearJobs();
    qc->loadProfiles(Application::profilesDirectory());
    qc->openSource(qcFile);  // queues + selects the job
    qc->runQueue();
    QElapsedTimer t;
    t.start();
    while (qc->isRunning() && t.elapsed() < 60000) wait(50);
    const QJsonObject rep = exportJson(qc);
    const QJsonObject job = rep.value(QStringLiteral("jobs")).toArray().first().toObject();
    out(QStringLiteral("QC %1: %2 (profile %3)").arg(QFileInfo(qcFile).fileName(), job.value(QStringLiteral("result")).toString(),
                                                     job.value(QStringLiteral("profile")).toString()));
    QHash<QString, QString> seg;
    for (const QJsonValue& v : job.value(QStringLiteral("checks")).toArray()) {
      const QJsonObject c = v.toObject();
      if (c.value(QStringLiteral("section")).toString() != QLatin1String("Detections")) continue;
      const QString name = c.value(QStringLiteral("check")).toString();
      seg.insert(name, c.value(QStringLiteral("message")).toString());
      out(QStringLiteral("    %1: %2 (%3)").arg(name, c.value(QStringLiteral("message")).toString(), c.value(QStringLiteral("measured")).toString()));
    }
    check(seg.value(QStringLiteral("black")).startsWith(QLatin1String("00:00:02.000 - 00:00:04.000")), QStringLiteral("QC black 2-4 s"));
    check(seg.value(QStringLiteral("freeze")).startsWith(QLatin1String("00:00:04.000 - 00:00:06")), QStringLiteral("QC freeze 4-6 s"));
    check(seg.value(QStringLiteral("silence")).startsWith(QLatin1String("00:00:02.100 - 00:00:04.000")), QStringLiteral("QC silence 2.1-4 s"));
    check(job.contains(QStringLiteral("qc_report")), QStringLiteral("QC library report attached"));
    shot(QStringLiteral("live_qc"));
  }
  if (urls.isEmpty()) return failures == 0 ? 0 : 1;

  // ---------------------------------------------------------------- Mosaic
  QStringList alarmLog;
  QList<QMetaObject::Connection> conns;
  QElapsedTimer clock;  // outlives the alarm lambdas below (they are disconnected before returning)
  clock.start();
  if (stages.contains(QLatin1String("mosaic")) && w.activateModule(QStringLiteral("mosaic"))) {
    auto* mo = qobject_cast<MosaicModule*>(w.currentModule());
    mo->applyLayout(layout);
    mosaic::DetectionSettings d = mo->detectionSettings(-1);
    for (int r : {int(mosaic::DetectionSettings::Black), int(mosaic::DetectionSettings::Freeze), int(mosaic::DetectionSettings::Silence)})
      d.rules[r].durationSec = 1.0;  // the test clip has 2 s segments
    mo->setGlobalDetectionSettings(d);
    conns << QObject::connect(mo->model(), &mosaic::MosaicModel::alarmRaised, mo, [&alarmLog, &clock, mo](const QString& id, mosaic::AlarmType a) {
      const mosaic::ChannelState* c = mo->model()->channel(id);
      alarmLog << QStringLiteral("%1 s  %2: %3 raised").arg(double(clock.elapsed()) / 1000.0, 0, 'f', 1).arg(c ? c->name : id, mosaic::alarmText(a));
    });
    conns << QObject::connect(mo->model(), &mosaic::MosaicModel::alarmCleared, mo, [&alarmLog, &clock, mo](const QString& id, mosaic::AlarmType a) {
      const mosaic::ChannelState* c = mo->model()->channel(id);
      alarmLog << QStringLiteral("%1 s  %2: %3 cleared").arg(double(clock.elapsed()) / 1000.0, 0, 'f', 1).arg(c ? c->name : id, mosaic::alarmText(a));
    });
    for (const QString& u : urls) mo->addInput(u);
    wait(seconds * 1000);
    shot(QStringLiteral("live_mosaic"));
    const QJsonObject rep = exportJson(mo);
    int withPicture = 0, withLevels = 0, withEit = 0, total = 0;
    for (const QJsonValue& v : rep.value(QStringLiteral("channels")).toArray()) {
      const QJsonObject c = v.toObject();
      ++total;
      const bool pic = c.value(QStringLiteral("has_picture")).toBool();
      double maxLevel = -200;
      for (const QJsonValue& l : c.value(QStringLiteral("levels_db")).toArray()) maxLevel = qMax(maxLevel, l.toDouble());
      withPicture += pic ? 1 : 0;
      withLevels += maxLevel > -80 ? 1 : 0;
      withEit += c.value(QStringLiteral("now")).toString().isEmpty() ? 0 : 1;
      QStringList alarms;
      for (const QJsonValue& a : c.value(QStringLiteral("alarms")).toArray()) alarms << a.toString();
      out(QStringLiteral("  mosaic %1 [%2]: picture %3, level %4 dBFS, now '%5', next '%6', alarms [%7]")
              .arg(c.value(QStringLiteral("name")).toString(), c.value(QStringLiteral("id")).toString())
              .arg(pic ? QStringLiteral("yes") : QStringLiteral("no"))
              .arg(maxLevel, 0, 'f', 1)
              .arg(c.value(QStringLiteral("now")).toString(), c.value(QStringLiteral("next")).toString(), alarms.join(QLatin1Char(','))));
    }
    check(total > 0 && withPicture == total, QStringLiteral("mosaic: %1/%2 services with pictures").arg(withPicture).arg(total));
    check(withLevels > 0, QStringLiteral("mosaic: %1 services with audio levels").arg(withLevels));
    out(QStringLiteral("  mosaic: %1 services with EIT now/next").arg(withEit));
  }

  // ---------------------------------------------------------------- DVB Monitor
  if (stages.contains(QLatin1String("monitor")) && w.activateModule(QStringLiteral("monitor"))) {
    auto* mon = qobject_cast<MonitorModule*>(w.currentModule());
    // SNMP: a local trap receiver on 127.0.0.1:1162 gets the alarm traps and the test trap
    QUdpSocket trapRx;
    int traps = 0;
    const bool rxOk = trapRx.bind(QHostAddress::LocalHost, 1162);
    QObject::connect(&trapRx, &QUdpSocket::readyRead, &trapRx, [&trapRx, &traps]() {
      while (trapRx.hasPendingDatagrams()) {
        QByteArray d(int(trapRx.pendingDatagramSize()), 0);
        trapRx.readDatagram(d.data(), d.size());
        if (!d.isEmpty() && uchar(d.at(0)) == 0x30) ++traps;  // BER SEQUENCE = SNMP message
      }
    });
    monitor::MonitorSettings ms = mon->settings();
    ms.snmpEnabled = rxOk;
    ms.targets = {{QStringLiteral("127.0.0.1"), 1162, QStringLiteral("public")}};
    mon->setSettings(ms);
    for (const QString& u : urls) mon->addInput(QString(), u);
    mon->startMonitoring();
    wait(seconds * 1000);
    shot(QStringLiteral("live_monitor_dashboard"));
    mon->showPage(MonitorModule::ThumbsTab);
    wait(300);
    shot(QStringLiteral("live_monitor_thumbs"));
    if (!mon->model()->inputs().isEmpty() && !mon->model()->inputs().first().programs.isEmpty())
      mon->showProgram(mon->model()->inputs().first().id, mon->model()->inputs().first().programs.first().programNumber);
    wait(300);
    shot(QStringLiteral("live_monitor_vq"));
    mon->showPage(MonitorModule::LoudnessTab);
    wait(300);
    shot(QStringLiteral("live_monitor_loudness"));
    mon->showPage(MonitorModule::DashboardTab);
    const QJsonObject rep = exportJson(mon);
    for (const QJsonValue& v : rep.value(QStringLiteral("inputs")).toArray()) {
      const QJsonObject in = v.toObject();
      out(QStringLiteral("  monitor input %1 (%2): state %3, %4 programs, %5 active alarms")
              .arg(in.value(QStringLiteral("name")).toString(), in.value(QStringLiteral("url")).toString(), in.value(QStringLiteral("state")).toString())
              .arg(in.value(QStringLiteral("programs")).toArray().size())
              .arg(in.value(QStringLiteral("active_alarms")).toInt()));
      for (const QJsonValue& p : in.value(QStringLiteral("programs")).toArray()) {
        const QJsonObject po = p.toObject();
        out(QStringLiteral("    program %1 %2: %3 %4, %5 kbit/s").arg(po.value(QStringLiteral("program")).toInt()).arg(po.value(QStringLiteral("name")).toString(),
                                                                         po.value(QStringLiteral("state")).toString(), po.value(QStringLiteral("resolution")).toString())
                .arg(po.value(QStringLiteral("bitrate_bps")).toDouble() / 1000.0, 0, 'f', 0));
      }
      check(in.value(QStringLiteral("programs")).toArray().size() > 0, QStringLiteral("monitor: programs of %1").arg(in.value(QStringLiteral("name")).toString()));
    }
    QHash<QString, int> alarmCounts;
    for (const QJsonValue& v : rep.value(QStringLiteral("alarms")).toArray()) {
      const QJsonObject a = v.toObject();
      alarmCounts[QStringLiteral("%1/%2%3").arg(a.value(QStringLiteral("category")).toString(), a.value(QStringLiteral("alarm")).toString(),
                                                a.value(QStringLiteral("end")).toString().isEmpty() ? QStringLiteral(" (active)") : QString())]++;
    }
    for (auto it = alarmCounts.begin(); it != alarmCounts.end(); ++it) out(QStringLiteral("    alarm %1 x%2").arg(it.key()).arg(it.value()));
    out(QStringLiteral("  monitor: %1 loudness rows, %2 alarms in the log")
            .arg(rep.value(QStringLiteral("loudness")).toArray().size())
            .arg(rep.value(QStringLiteral("alarms")).toArray().size()));
    QString trapResult;
    mon->runtime()->sendTestTrap(mon->settings(), &trapResult);
    wait(500);
    out(QStringLiteral("  SNMP: %1; %2 trap(s) received on 127.0.0.1:1162 (alarm traps + test trap)").arg(trapResult).arg(traps));
    check(!rxOk || traps > 0, QStringLiteral("SNMP traps received"));
    const int port = mon->settings().webPort;
    int status = 0;
    const QByteArray api = httpGet(QStringLiteral("http://127.0.0.1:%1/api/status").arg(port), &status);
    out(QStringLiteral("  GET /api/status -> %1, %2 bytes: %3").arg(status).arg(api.size()).arg(QString::fromUtf8(api.left(400))));
    check(status == 200 && QJsonDocument::fromJson(api).isObject(), QStringLiteral("web dashboard /api/status returns JSON"));
    const QByteArray index = httpGet(QStringLiteral("http://127.0.0.1:%1/").arg(port), &status);
    check(status == 200 && index.contains("<html"), QStringLiteral("web dashboard / returns HTML (%1 bytes)").arg(index.size()));
    const QByteArray inputs = httpGet(QStringLiteral("http://127.0.0.1:%1/api/inputs").arg(port), &status);
    out(QStringLiteral("  GET /api/inputs -> %1: %2").arg(status).arg(QString::fromUtf8(inputs.left(600))));
  }

  // ---------------------------------------------------------------- Live Monitor
  if (stages.contains(QLatin1String("live")) && w.activateModule(QStringLiteral("live_monitor"))) {
    auto* lm = qobject_cast<LiveMonitorModule*>(w.currentModule());
    lm->clearInputs();
    for (const QString& u : urls) lm->openSource(u);  // selects the row: plots + KPIs show that input
    lm->startInputs();
    wait(qMax(4, seconds / 2) * 1000);
    shot(QStringLiteral("live_live_monitor"));
    const QJsonObject rep = exportJson(lm);
    for (const QJsonValue& v : rep.value(QStringLiteral("inputs")).toArray()) {
      const QJsonObject in = v.toObject();
      const QJsonObject q = in.value(QStringLiteral("qos")).toObject();
      out(QStringLiteral("  live %1: state %2, %3 Mbit/s, jitter %4 ms, loss %5 %, MDI %6:%7")
              .arg(in.value(QStringLiteral("url")).toString(), in.value(QStringLiteral("state")).toString())
              .arg(q.value(QStringLiteral("bitrate_bps")).toDouble() / 1e6, 0, 'f', 2)
              .arg(q.value(QStringLiteral("jitter_ms")).toDouble(), 0, 'f', 2)
              .arg(q.value(QStringLiteral("loss_percent")).toDouble(), 0, 'f', 3)
              .arg(q.value(QStringLiteral("mdi_df_ms")).toDouble(), 0, 'f', 1)
              .arg(q.value(QStringLiteral("mdi_mlr")).toDouble(), 0, 'f', 1));
      check(q.value(QStringLiteral("bitrate_bps")).toDouble() > 0, QStringLiteral("live monitor QoS for %1").arg(in.value(QStringLiteral("url")).toString()));
    }
  }
  for (const QMetaObject::Connection& c : conns) QObject::disconnect(c);
  if (!alarmLog.isEmpty()) {
    out(QStringLiteral("Mosaic alarm log:"));
    for (const QString& l : alarmLog) out(QStringLiteral("    ") + l);
  }
  out(failures == 0 ? QStringLiteral("LIVE SELFTEST PASSED") : QStringLiteral("LIVE SELFTEST FAILED (%1)").arg(failures));
  w.close();
  return failures == 0 ? 0 : 1;
}

}  // namespace mats::gui::engine
