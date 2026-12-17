#include "modules/stream_compare/model/ScDemoData.h"

#include <cmath>

#include "app/DummyData.h"
#include "mats/quality/ContentFeatures.h"
#include "modules/vq_estimator/model/VqDemoData.h"

namespace mats::gui::sc {

std::vector<StreamData> ScDemoData::streams() {
  struct Cfg {
    const char* name;
    const char* codec;
    const char* profile;
    double scale;
    int gop;
    double qpBase;
  };
  const Cfg cfgs[] = {
      {"demo/bbb_264.264 (synthetic)", "h264", "High", 1.0, 25, 26},
      {"demo/bbb_265.265 (synthetic)", "hevc", "Main", 0.7, 32, 30},
      {"demo/bbb_av1.ivf (synthetic)", "av1", "Main", 0.55, 48, 120},
  };
  const int frames = 100;
  std::vector<StreamData> out;
  int id = 1;
  for (const Cfg& c : cfgs) {
    StreamData s;
    s.id = id++;
    s.demo = true;
    s.path = QString::fromLatin1(c.name);
    s.probeDone = true;
    s.probe = vq::VqDemoData::probe(0, frames, 1280, 720);
    s.probe.path = s.path;
    s.probe.codec = QString::fromLatin1(c.codec);
    s.probe.codecDisplay = vq::codecDisplayName(s.probe.codec);
    s.probe.profile = QString::fromLatin1(c.profile);
    dummy::Rng rng(uint32_t(1000 + id));
    for (int i = 0; i < frames; ++i) {
      vq::EsPicture& p = s.probe.pictures[size_t(i)];
      p.type = i % c.gop == 0 ? 'I' : (i % 3 == 0 ? 'P' : 'B');
      const double scene = i > 55 && i < 60 ? 2.5 : 1.0;  // scene change around 2.2 s
      const double base = p.type == 'I' ? 60000 : p.type == 'P' ? 14000 : 4000;
      p.bytes = int64_t(base * c.scale * scene * rng.uniform(0.85, 1.15));
      p.qp = c.qpBase + (p.type == 'I' ? 0 : p.type == 'P' ? 2 : 4) + rng.uniform(-1, 1);
      s.content.luma.push_back(110 + 25 * std::sin(i * 0.05) + (i > 57 ? 30 : 0));
      s.content.movement.push_back(i == 0 ? 0.0 : (i == 58 ? 40.0 : 3 + 2 * std::sin(i * 0.3) + rng.uniform(0, 1)));
    }
    vq::VqDemoData::computeStats(&s.probe);
    s.probe.ePsnr = mats::quality::estimatePsnrFromQp(c.codec, s.probe.stats.qpAvg, 8);
    s.probe.headers = mats::Json::object()
                          .set("demo", "synthetic stream - real streams show the parsed parameter sets here")
                          .set("seq_parameter_set", mats::Json::object().set("profile_idc", 100).set("level_idc", 31).set("pic_width_in_mbs_minus1", 79));
    s.content.lumaAvg = 120;
    s.content.movementAvg = 4;
    s.contentDone = true;
    out.push_back(s);
  }
  return out;
}

}  // namespace mats::gui::sc
