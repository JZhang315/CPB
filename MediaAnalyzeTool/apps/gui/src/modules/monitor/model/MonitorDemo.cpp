#include "modules/monitor/model/MonitorDemo.h"

#include <QPainter>
#include <cmath>

#include "app/DummyData.h"
#include "modules/monitor/model/MonitorModel.h"

namespace mats::gui::monitor {

namespace {

struct InputDef {
  const char* id;
  const char* name;
  const char* tuning;
  const char* url;
  QVector<const char*> programs;  // names; "R:" prefix = radio
};

const QVector<InputDef>& defs() {
  static const QVector<InputDef> d = {
      {"in1", "CITY-DVBC", "306MHz", "dvb://adapter0?delsys=dvbc&freq=306000000&sr=6900&mod=qam256",
       {"R:Radio Eins", "R:Jazz FM", "Metro 1", "Nordwelle TV", "Regional Ost", "Shop TV", "R:Klassik 1", "Kids Planet", "Doku Welt",
        "R:Info Radio", "Musik Kanal", "Comedy Box"}},
      {"in2", "CITY-HD", "370MHz", "dvb://adapter1?delsys=dvbc&freq=370000000&sr=6900&mod=qam256",
       {"Kino Plus HD", "Sport Arena HD", "Kultur HD", "Doku HD", "Wissen Plus HD", "Abenteuer HD"}},
      {"in3", "World (DVB-S)", "11.494 GHz H", "dvb://adapter2?delsys=dvbs2&freq=11494000&sr=22000&pol=h",
       {"Euro Info", "News 24/7", "Business News", "World Report", "Parlament TV", "R:Weltmusik Radio", "Bildung TV", "Reise TV"}},
      {"in4", "IPTV Headend", "239.10.0.1:1234", "udp://239.10.0.1:1234",
       {"R:Pop Antenne", "R:Rock Welle", "Serien Eins", "Classic Movies", "Tier & Natur", "Auto Motor TV", "Koch Studio",
        "Geschichte TV", "R:Schlager Welle", "Alpen TV"}},
  };
  return d;
}

QImage thumb(int seed, const QString& name, int frame) {
  QImage img = dummy::testImage(160, 90, frame + seed * 17);
  QPainter p(&img);
  p.fillRect(img.rect(), QColor::fromHsv((seed * 47) % 360, 170, 150, 110));
  p.setPen(Qt::white);
  QFont f(QStringLiteral("Sans"));
  f.setPixelSize(12);
  f.setBold(true);
  p.setFont(f);
  p.drawText(img.rect().adjusted(4, 4, -4, -4), Qt::AlignRight | Qt::AlignBottom, name);
  return img;
}

}  // namespace

void MonitorDemo::populate(MonitorModel* m) {
  m->clear();
  dummy::Rng rng(1570);
  QVector<InputStatus> inputs;
  QVector<LoudnessEntry> loud;
  int seed = 0;
  for (const InputDef& d : defs()) {
    InputStatus in;
    in.id = QLatin1String(d.id);
    in.name = QLatin1String(d.name);
    in.tuning = QLatin1String(d.tuning);
    in.url = QLatin1String(d.url);
    in.state = State::Ok;
    in.bitrateBps = 38e6 + rng.gaussian(0, 1e6);
    int prog = 8100 + seed * 3;
    for (const char* n : d.programs) {
      ProgramStatus p;
      QString name = QLatin1String(n);
      p.radio = name.startsWith(QLatin1String("R:"));
      p.name = p.radio ? name.mid(2) : name;
      p.programNumber = prog++;
      p.state = State::Ok;
      p.resolution = p.radio ? QString() : (p.name.endsWith(QLatin1String("HD")) ? QStringLiteral("1920x1080") : QStringLiteral("720x576"));
      p.bitrateBps = p.radio ? 0.0 : (p.name.endsWith(QLatin1String("HD")) ? 11.9e6 : 3.8e6) + rng.gaussian(0, 3e5);
      p.videoPid = p.radio ? -1 : 900 + p.programNumber % 100;
      if (!p.radio) p.thumbnail = thumb(seed, p.name, 0);
      LoudnessEntry le;
      le.inputId = in.id;
      le.program = p.programNumber;
      le.service = p.name;
      le.pid = (p.radio ? 700 : 910) + p.programNumber % 100;
      le.language = QStringLiteral("deu");
      le.integrated = -23.0 + rng.gaussian(0, 1.4);
      le.shortTerm = le.integrated + rng.gaussian(0, 1.5);
      le.momentary = le.shortTerm + rng.gaussian(0, 2.0);
      le.range = 4.0 + rng.uniform(0, 9);
      le.truePeak = -3.0 + rng.gaussian(0, 1.2);
      loud.append(le);
      in.programs.append(p);
      ++seed;
    }
    inputs.append(in);
  }
  // a few program states like a real head-end
  inputs[1].programs[0].state = State::Warning;
  inputs[1].state = State::Warning;
  inputs[2].programs[1].state = State::Error;
  inputs[2].state = State::Error;
  m->setInputs(inputs);
  m->setLoudness(loud);

  // alarm history
  const QDateTime now = QDateTime::currentDateTime();
  struct A {
    int input, program;
    AlarmCategory cat;
    mats::Severity sev;
    const char* alarm;
    const char* details;
    const char* pidType;
    int ageMin, durMin;
  };
  const A hist[] = {
      {1, 0, AlarmCategory::QoS, mats::Severity::Warning, "Blurring", "VQ_Blurring threshold 40 %", "Video MPEG-2", 3, -1},
      {0, 3, AlarmCategory::Video, mats::Severity::Error, "Freeze", "freeze > 2.0 s", "Video MPEG-2", 5, 1},
      {2, 1, AlarmCategory::Etr290, mats::Severity::Error, "Continuity_count_error", "37 errors / min", "Video H.264", 7, -1},
      {3, 5, AlarmCategory::Audio, mats::Severity::Warning, "Silence", "below -60 dBFS for 3 s", "Audio MPEG-1", 9, 2},
      {2, 0, AlarmCategory::Si, mats::Severity::Info, "SDT version change", "version 12 -> 13", "SDT", 12, 0},
      {1, 2, AlarmCategory::QoS, mats::Severity::Warning, "Blocking", "VQ_Blocking threshold 30 %", "Video H.264", 15, 2},
      {0, 6, AlarmCategory::Audio, mats::Severity::Warning, "Loudness", "integrated -19.8 LUFS (target -23)", "Audio AC-3", 22, 6},
      {3, 2, AlarmCategory::Etr290, mats::Severity::Error, "PCR_accuracy_error", "640 ns > 500 ns", "PCR", 31, 1},
      {2, 4, AlarmCategory::Video, mats::Severity::Error, "Black", "luma < 10 % for 2 s", "Video MPEG-2", 47, 3},
      {1, 1, AlarmCategory::QoS, mats::Severity::Warning, "Ringing", "VQ_Ringing threshold 20 %", "Video H.264", 58, 4},
      {0, 0, AlarmCategory::Etr290, mats::Severity::Error, "PAT_error_2", "PAT interval 620 ms", "PAT", 75, 1},
      {3, 7, AlarmCategory::Si, mats::Severity::Warning, "EIT_PF_error", "EIT p/f missing 4 s", "EIT", 90, 2},
  };
  for (const A& h : hist) {
    const InputStatus& in = inputs[h.input];
    AlarmRecord a;
    a.inputId = in.id;
    a.service = in.programs.value(h.program).name;
    a.pid = in.programs.value(h.program).videoPid;
    a.pidType = QLatin1String(h.pidType);
    a.category = h.cat;
    a.severity = h.sev;
    a.alarm = QLatin1String(h.alarm);
    a.details = QLatin1String(h.details);
    a.start = now.addSecs(-h.ageMin * 60);
    const qint64 id = m->addAlarm(a);
    if (h.durMin >= 0) m->endAlarm(id, a.start.addSecs(h.durMin * 60 + 17));
  }

  // NR video quality history (10 min) for every TV program
  for (const InputStatus& in : inputs)
    for (const ProgramStatus& p : in.programs) {
      if (p.radio) continue;
      dummy::Rng r(uint32_t(p.programNumber));
      for (int k = 0; k < 120; ++k) {
        VqSample s;
        s.timeSec = k * 5.0;
        s.blurring = qBound(0.0, 30.0 + 15.0 * std::sin(k * 0.11 + p.programNumber) + r.gaussian(0, 5), 100.0);
        s.blocking = qBound(0.0, 8.0 + r.gaussian(0, 2.5), 100.0);
        s.ringing = qBound(0.0, 5.0 + r.gaussian(0, 1.5), 100.0);
        s.bitrateMbps = p.bitrateBps / 1e6 * (1.0 + 0.15 * std::sin(k * 0.07)) + r.gaussian(0, 0.2);
        m->addVqSample(in.id, p.programNumber, s);
      }
    }

  // ETR 290 counters
  for (const InputStatus& in : inputs) {
    for (const char* code : {"Buffer_error", "Empty_buffer_error", "Data_delay_error"}) {
      Etr290Counter c;
      c.implemented = false;
      m->setEtr290(in.id, QLatin1String(code), c);
    }
  }
  m->setEtr290(QStringLiteral("in3"), QStringLiteral("Continuity_count_error"), {37, now.toString(QStringLiteral("HH:mm:ss")) + QStringLiteral(" PID 0x03A5"), true, true});
  m->setEtr290(QStringLiteral("in4"), QStringLiteral("PCR_accuracy_error"), {5, now.addSecs(-1860).toString(QStringLiteral("HH:mm:ss")) + QStringLiteral(" PID 0x0384"), false, true});
  m->setEtr290(QStringLiteral("in1"), QStringLiteral("PAT_error_2"), {1, now.addSecs(-4500).toString(QStringLiteral("HH:mm:ss")), false, true});
}

void MonitorDemo::tick(MonitorModel* m, int tick) {
  dummy::Rng rng(uint32_t(7000 + tick));
  int seed = 0;
  for (const InputStatus& in : m->inputs()) {
    State st = State::Ok;
    for (const AlarmRecord& a : m->alarms())
      if (a.active() && a.inputId == in.id) st = a.severity >= mats::Severity::Error ? State::Error : (st == State::Error ? st : State::Warning);
    m->setInputState(in.id, st,
                     38e6 + 1e6 * std::sin(tick * 0.05 + seed) + rng.gaussian(0, 2e5));
    for (const ProgramStatus& p : in.programs) {
      if (!p.radio) {
        const QVector<VqSample> hist = m->vqHistory(in.id, p.programNumber);
        VqSample s;
        s.timeSec = hist.isEmpty() ? 0.0 : hist.last().timeSec + 1.0;
        s.blurring = qBound(0.0, 30.0 + 15.0 * std::sin(s.timeSec * 0.022 + p.programNumber) + rng.gaussian(0, 5), 100.0);
        s.blocking = qBound(0.0, 8.0 + rng.gaussian(0, 2.5), 100.0);
        s.ringing = qBound(0.0, 5.0 + rng.gaussian(0, 1.5), 100.0);
        s.bitrateMbps = p.bitrateBps / 1e6 + rng.gaussian(0, 0.2);
        m->addVqSample(in.id, p.programNumber, s);
        if ((tick + seed) % 5 == 0) m->setProgramThumbnail(in.id, p.programNumber, thumb(seed, p.name, tick));
      }
      ++seed;
    }
  }
  QVector<LoudnessEntry> loud = m->loudness();
  for (LoudnessEntry& l : loud) {
    l.momentary = l.integrated + 3.0 * std::sin(tick * 0.4 + l.pid) + rng.gaussian(0, 1.0);
    l.shortTerm = l.integrated + 1.2 * std::sin(tick * 0.1 + l.pid) + rng.gaussian(0, 0.3);
  }
  m->setLoudness(loud);
  // alarms: end the oldest active one now and then, raise a new one every ~8 s
  if (tick % 8 == 4 && !m->inputs().isEmpty()) {
    const InputStatus& in = m->inputs()[rng.range(0, int(m->inputs().size()) - 1)];
    const ProgramStatus& p = in.programs[rng.range(0, int(in.programs.size()) - 1)];
    AlarmRecord a;
    a.inputId = in.id;
    a.service = p.name;
    a.pid = p.videoPid;
    a.pidType = p.radio ? QStringLiteral("Audio MPEG-1") : QStringLiteral("Video MPEG-2");
    const bool vq = !p.radio && rng.chance(0.5);
    a.category = vq ? AlarmCategory::QoS : (p.radio ? AlarmCategory::Audio : AlarmCategory::Etr290);
    a.alarm = vq ? QStringLiteral("Blurring") : (p.radio ? QStringLiteral("Silence") : QStringLiteral("Continuity_count_error"));
    a.details = vq ? QStringLiteral("VQ_Blurring threshold 40 % (SIMULATION)") : QStringLiteral("SIMULATION");
    a.severity = vq ? mats::Severity::Warning : mats::Severity::Error;
    m->addAlarm(a);
    m->setProgramState(in.id, p.programNumber, vq ? State::Warning : State::Error);
  }
  if (tick % 8 == 0) {
    for (const AlarmRecord& a : m->alarms())
      if (a.active() && a.details.contains(QLatin1String("SIMULATION"))) {
        m->endAlarm(a.id);
        for (const InputStatus& in : m->inputs())
          if (in.id == a.inputId)
            for (const ProgramStatus& p : in.programs)
              if (p.name == a.service) m->setProgramState(in.id, p.programNumber, State::Ok);
        break;
      }
  }
}

}  // namespace mats::gui::monitor
