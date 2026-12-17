#include "app/DummyData.h"

#include <QPainter>
#include <cmath>

namespace mats::gui::dummy {

uint32_t Rng::next() {
  state_ = state_ * 1664525u + 1013904223u;
  return state_;
}

int Rng::range(int lo, int hi) {
  if (hi <= lo) return lo;
  return lo + int(next() % uint32_t(hi - lo + 1));
}

double Rng::uniform(double lo, double hi) { return lo + (hi - lo) * (double(next() >> 8) / double(1u << 24)); }

double Rng::gaussian(double mean, double stddev) {
  // Box-Muller
  double u1 = uniform(1e-9, 1.0), u2 = uniform(0.0, 1.0);
  return mean + stddev * std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
}

bool Rng::chance(double p) { return uniform() < p; }

QVector<QPointF> series(Rng& rng, int count, double durationSec, double base, double noise, double drift) {
  QVector<QPointF> pts;
  pts.reserve(count);
  double v = base;
  for (int i = 0; i < count; ++i) {
    const double x = count > 1 ? durationSec * double(i) / double(count - 1) : 0.0;
    v += rng.gaussian(0.0, noise * 0.2) + drift / double(count);
    v = 0.98 * v + 0.02 * base;  // mean reverting
    const double y = v + rng.gaussian(0.0, noise) + noise * 0.5 * std::sin(x * 0.7);
    pts.append(QPointF(x, y));
  }
  return pts;
}

QImage testImage(int width, int height, int frameIndex) {
  QImage img(width, height, QImage::Format_ARGB32);
  img.fill(QColor(16, 16, 16));
  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing, true);
  static const QColor bars[] = {QColor(192, 192, 192), QColor(192, 192, 0), QColor(0, 192, 192), QColor(0, 192, 0),
                                QColor(192, 0, 192),   QColor(192, 0, 0),   QColor(0, 0, 192)};
  const int n = 7;
  const int barH = height * 2 / 3;
  for (int i = 0; i < n; ++i) {
    const int x0 = width * i / n, x1 = width * (i + 1) / n;
    p.fillRect(QRect(x0, 0, x1 - x0, barH), bars[i]);
  }
  // gray ramp
  for (int x = 0; x < width; ++x) {
    const int g = 255 * x / qMax(1, width - 1);
    p.fillRect(QRect(x, barH, 1, height - barH), QColor(g, g, g));
  }
  // moving circle
  const double t = double(frameIndex) * 0.08;
  const QPointF c(width * (0.5 + 0.35 * std::cos(t)), barH * (0.5 + 0.35 * std::sin(t)));
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(255, 255, 255, 220));
  p.drawEllipse(c, width / 24.0, width / 24.0);
  p.setPen(QPen(Qt::white, 2));
  p.setFont(QFont(QStringLiteral("Sans"), qMax(8, height / 18)));
  p.drawText(QRect(8, 8, width - 16, height / 8), Qt::AlignLeft | Qt::AlignTop,
             QStringLiteral("MATS test picture  frame %1  %2x%3").arg(frameIndex).arg(width).arg(height));
  return img;
}

mats::Event event(Rng& rng, int index, const QString& source) {
  struct Tmpl {
    const char* category;
    const char* code;
    mats::Severity sev;
    const char* msg;
  };
  static const Tmpl tmpl[] = {
      {"ETR290.P1", "Continuity_count_error", mats::Severity::Error, "CC error: expected %1 got %2"},
      {"ETR290.P1", "PAT_error_2", mats::Severity::Error, "PAT repetition interval %1 ms exceeds 500 ms"},
      {"ETR290.P2", "PCR_repetition_error", mats::Severity::Warning, "PCR interval %1 ms > 40 ms"},
      {"ETR290.P2", "PCR_accuracy_error", mats::Severity::Warning, "PCR accuracy %1 ns > 500 ns"},
      {"ETR290.P3", "SDT_error", mats::Severity::Warning, "SDT repetition interval %1 ms > 2000 ms"},
      {"PSI", "PMT_changed", mats::Severity::Info, "PMT version changed to %1"},
      {"SCTE35", "splice_insert", mats::Severity::Info, "splice_insert event_id=%1 out_of_network=1"},
      {"QoS", "rtp_loss", mats::Severity::Error, "RTP sequence gap of %1 packets"},
      {"Video", "black_frame", mats::Severity::Warning, "Black picture for %1 frames"},
      {"Audio", "silence", mats::Severity::Warning, "Silence on channel %1"},
      {"Loudness", "integrated_over", mats::Severity::Warning, "Integrated loudness -%1 LUFS above target"},
      {"System", "input_connected", mats::Severity::Info, "Input connected after %1 ms"},
      {"QoS", "service_loss", mats::Severity::Critical, "No packets for %1 s"},
  };
  const int n = int(sizeof(tmpl) / sizeof(tmpl[0]));
  const Tmpl& t = tmpl[rng.range(0, n - 1)];
  mats::Event e;
  e.wallTimeNs = int64_t(1765000000000000000LL) + int64_t(index) * 137000000LL;
  e.streamTimeNs = int64_t(index) * 40000000LL;
  e.byteOffset = int64_t(index) * 188 * 7;
  e.source = source.toStdString();
  e.category = t.category;
  e.code = t.code;
  e.severity = t.sev;
  e.pid = rng.chance(0.7) ? rng.range(0, 8191) : -1;
  e.serviceId = rng.chance(0.5) ? rng.range(1, 4) : -1;
  const int v1 = rng.range(1, 999);
  const int v2 = rng.range(0, 15);
  QString msg = QString::fromLatin1(t.msg).arg(v1);
  if (msg.contains(QLatin1String("%2"))) msg = msg.arg(v2);
  e.message = msg.toStdString();
  e.details = mats::Json::object();
  e.details.set("index", index);
  e.details.set("threshold", rng.range(10, 500));
  return e;
}

mats::Json sampleJson() {
  mats::Json root = mats::Json::object();
  root.set("name", "MATS selftest document");
  root.set("version", 1);
  root.set("ratio", 1.777);
  root.set("enabled", true);
  root.set("nothing", mats::Json());
  mats::Json streams = mats::Json::array();
  for (int i = 0; i < 3; ++i) {
    mats::Json s = mats::Json::object();
    s.set("index", i);
    s.set("codec", i == 0 ? "h264" : (i == 1 ? "aac" : "dvb_subtitle"));
    s.set("pid", 0x100 + i);
    mats::Json tags = mats::Json::object();
    tags.set("language", i == 1 ? "eng" : "und");
    s.set("tags", tags);
    streams.push_back(s);
  }
  root.set("streams", streams);
  mats::Json nested = mats::Json::object();
  nested.set("level1", mats::Json::object().set("level2", mats::Json::object().set("level3", "deep")));
  root.set("nested", nested);
  return root;
}

QByteArray tsPackets(Rng& rng, int packets) {
  QByteArray out;
  out.resize(packets * 188);
  uint8_t cc = 0;
  for (int i = 0; i < packets; ++i) {
    uint8_t* p = reinterpret_cast<uint8_t*>(out.data()) + i * 188;
    for (int k = 0; k < 188; ++k) p[k] = uint8_t(rng.next() >> 24);
    p[0] = 0x47;
    const uint16_t pid = (i == 0) ? 0 : uint16_t(0x100 + (i % 3));
    p[1] = uint8_t(((i == 0) ? 0x40 : 0x00) | ((pid >> 8) & 0x1f));
    p[2] = uint8_t(pid & 0xff);
    p[3] = uint8_t(0x10 | (cc++ & 0x0f));
    if (i == 0) {
      // synthetic PAT: pointer, table_id 0, section_length 13, tsid 1, program 1 -> PMT PID 0x100
      static const uint8_t pat[] = {0x00, 0x00, 0xb0, 0x0d, 0x00, 0x01, 0xc1, 0x00, 0x00, 0x00, 0x01, 0xe1, 0x00,
                                    0x00, 0x00, 0x00, 0x00};
      for (size_t k = 0; k < sizeof(pat); ++k) p[4 + k] = pat[k];
      for (int k = 4 + int(sizeof(pat)); k < 188; ++k) p[k] = 0xff;
    }
  }
  return out;
}

}  // namespace mats::gui::dummy
