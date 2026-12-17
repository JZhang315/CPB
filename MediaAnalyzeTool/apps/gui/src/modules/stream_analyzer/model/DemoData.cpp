#include "modules/stream_analyzer/model/DemoData.h"

#include <QFont>
#include <QLinearGradient>
#include <QPainter>
#include <cmath>

#include "app/DummyData.h"
#include "mats/core/Crc32.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"

namespace mats::gui::sa {

namespace {

constexpr int kTsId = 1010;
constexpr int kOnid = 1;
constexpr int kNid = 12290;

// ------------------------------------------------------------------------------------------- byte helpers

void put8(QByteArray& b, int v) { b.append(char(v & 0xFF)); }
void put16(QByteArray& b, int v) {
  put8(b, v >> 8);
  put8(b, v);
}
void putText(QByteArray& b, const QString& s) {
  const QByteArray l = s.toLatin1();
  put8(b, l.size());
  b.append(l);
}

QByteArray descriptor(int tag, const QByteArray& payload) {
  QByteArray d;
  put8(d, tag);
  put8(d, payload.size());
  d.append(payload);
  return d;
}

// Long-form section with CRC_32 (ISO/IEC 13818-1 2.4.4.10).
QByteArray section(int tableId, int extension, int version, const QByteArray& body, int sectionNumber = 0, int lastSection = 0) {
  QByteArray s;
  const int length = 5 + int(body.size()) + 4;
  put8(s, tableId);
  put8(s, 0xB0 | ((length >> 8) & 0x0F));
  put8(s, length & 0xFF);
  put16(s, extension);
  put8(s, 0xC1 | ((version & 0x1F) << 1));
  put8(s, sectionNumber);
  put8(s, lastSection);
  s.append(body);
  const uint32_t crc = mats::crc32Mpeg2(reinterpret_cast<const uint8_t*>(s.constData()), size_t(s.size()));
  put8(s, int(crc >> 24));
  put8(s, int(crc >> 16));
  put8(s, int(crc >> 8));
  put8(s, int(crc));
  return s;
}

QByteArray mjdUtc(const QDateTime& t) {
  const QDate d = t.date();
  const int mjd = int(d.toJulianDay() - 2400001);
  const QTime tm = t.time();
  auto bcd = [](int v) { return ((v / 10) << 4) | (v % 10); };
  QByteArray b;
  put16(b, mjd);
  put8(b, bcd(tm.hour()));
  put8(b, bcd(tm.minute()));
  put8(b, bcd(tm.second()));
  return b;
}

QByteArray bcdDuration(int sec) {
  auto bcd = [](int v) { return ((v / 10) << 4) | (v % 10); };
  QByteArray b;
  put8(b, bcd(sec / 3600));
  put8(b, bcd((sec / 60) % 60));
  put8(b, bcd(sec % 60));
  return b;
}

QString hex(int v, int digits = 4) { return QStringLiteral("0x%1").arg(v, digits, 16, QLatin1Char('0')).toUpper().replace(QLatin1String("0X"), QLatin1String("0x")); }

SiNode node(const QString& label, const QString& value = QString(), const QVector<SiNode>& children = {}) {
  SiNode n;
  n.label = label;
  n.value = value;
  n.children = children;
  return n;
}

// Gives every node below `n` the same section data (so any field selects its section in the hex view).
void setSection(SiNode& n, const QByteArray& data) {
  n.sectionData = data;
  for (SiNode& c : n.children) setSection(c, data);
}

SiNode descriptorNode(const Descriptor& d) {
  SiNode n = node(QStringLiteral("%1 (0x%2)").arg(d.name).arg(d.tag, 2, 16, QLatin1Char('0')));
  for (const Field& f : d.fields) n.children.append(node(f.name, f.value));
  return n;
}

// ------------------------------------------------------------------------------------------- multiplex definition

struct EsDef {
  int pid;
  int streamType;
  PidKind kind;
  const char* typeName;
  const char* language;  // ISO 639 code
  double kbps;
};

struct ServiceDef {
  int program;
  const char* name;
  int pmtPid;
  const char* resolution;
  double fps;
  bool interlaced;
  QVector<EsDef> streams;
};

QString languageName(const QString& iso) {
  if (iso == QLatin1String("deu") || iso == QLatin1String("ger")) return QStringLiteral("German");
  if (iso == QLatin1String("mul")) return QStringLiteral("Multiple languages");
  if (iso == QLatin1String("eng")) return QStringLiteral("English");
  return iso;
}

const QVector<ServiceDef>& services() {
  static const QVector<ServiceDef> defs = [] {
    QVector<ServiceDef> v;
    const int bases[3] = {6500, 6600, 6700};
    const int programs[3] = {11150, 11160, 11170};
    const char* names[3] = {"Kultur HD", "Kinderkanal HD", "Doku HD"};
    const double video[3] = {14000, 9400, 10500};
    const char* res[3] = {"1280x720p", "1280x720p", "1920x1080i"};
    for (int i = 0; i < 3; ++i) {
      const int b = bases[i];
      ServiceDef s;
      s.program = programs[i];
      s.name = names[i];
      s.pmtPid = b;
      s.resolution = res[i];
      s.fps = i == 2 ? 25.0 : 50.0;
      s.interlaced = i == 2;
      s.streams = {
          {b + 10, 0x1B, PidKind::Video, "AVC Video stream", "", video[i]},
          {b + 20, 0x03, PidKind::Audio, "Audio MPEG-1", "deu", 263.2},
          {b + 21, 0x03, PidKind::Audio, "Audio MPEG-1", "deu", 199.3},
          {b + 22, 0x06, PidKind::Audio, "Private PES, Audio AC3", "deu", 460.9},
          {b + 23, 0x03, PidKind::Audio, "Audio MPEG-1", "mul", 200.8},
          {b + 30, 0x06, PidKind::Teletext, "Private PES, Teletext", "deu", 301.2},
          {b + 31, 0x06, PidKind::Subtitle, "Private PES, Subtitle", "deu", 7.6},
          {b + 70, 0x05, PidKind::Data, "Private Sections (AIT)", "deu", 10.6},
          {b + 71, 0x0B, PidKind::Data, "DSM-CC U-N", "", 3.0},
          {b + 72, 0x0C, PidKind::Data, "DSM-CC Stream Descriptors", "", 3.0},
      };
      v.append(s);
    }
    return v;
  }();
  return defs;
}

QVector<Descriptor> esDescriptors(const EsDef& es) {
  QVector<Descriptor> out;
  auto add = [&out](int tag, const char* name, const QVector<Field>& fields, const QByteArray& payload) {
    Descriptor d;
    d.tag = tag;
    d.name = QLatin1String(name);
    d.fields = fields;
    d.raw = descriptor(tag, payload);
    out.append(d);
  };
  QByteArray tagPayload;
  put8(tagPayload, es.pid & 0xFF);
  add(0x52, "stream_identifier_descriptor", {{QStringLiteral("component_tag"), hex(es.pid & 0xFF, 2)}}, tagPayload);
  const QString lang = QLatin1String(es.language);
  if (es.kind == PidKind::Audio) {
    QByteArray p = lang.toLatin1();
    put8(p, 0);
    add(0x0A, "ISO_639_language_descriptor", {{QStringLiteral("ISO_639_language_code"), lang}, {QStringLiteral("audio_type"), QStringLiteral("0 (undefined)")}}, p);
    if (es.streamType == 0x06) add(0x6A, "AC-3_descriptor", {{QStringLiteral("component_type"), QStringLiteral("5.1 surround")}}, QByteArray(1, char(0)));
  } else if (es.kind == PidKind::Teletext) {
    QByteArray p = lang.toLatin1();
    put8(p, 0x09);
    put8(p, 0x00);
    add(0x56, "teletext_descriptor",
        {{QStringLiteral("ISO_639_language_code"), lang}, {QStringLiteral("teletext_type"), QStringLiteral("1 (initial page)")},
         {QStringLiteral("page"), QStringLiteral("100")}},
        p);
  } else if (es.kind == PidKind::Subtitle) {
    QByteArray p = lang.toLatin1();
    put8(p, 0x10);
    put16(p, 1);
    put16(p, 1);
    add(0x59, "subtitling_descriptor",
        {{QStringLiteral("ISO_639_language_code"), lang}, {QStringLiteral("subtitling_type"), QStringLiteral("0x10 (DVB, normal)")},
         {QStringLiteral("composition_page_id"), QStringLiteral("1")}, {QStringLiteral("ancillary_page_id"), QStringLiteral("1")}},
        p);
  } else if (es.kind == PidKind::Data && es.streamType == 0x05) {
    add(0x6F, "application_signalling_descriptor", {{QStringLiteral("application_type"), QStringLiteral("0x0010 (HbbTV)")}}, QByteArray(3, char(0)));
  } else if (es.kind == PidKind::Video) {
    QByteArray p;
    put8(p, 0x64);
    put8(p, 0);
    put8(p, 40);
    put8(p, 0x3F);
    add(0x28, "AVC_video_descriptor", {{QStringLiteral("profile_idc"), QStringLiteral("100 (High)")}, {QStringLiteral("level_idc"), QStringLiteral("40")}}, p);
  }
  return out;
}

// ------------------------------------------------------------------------------------------- EPG

struct Show {
  const char* title;
  const char* text;
  int minutes;
  const char* genre;
};

const QVector<Show>& schedule(int serviceIndex) {
  static const QVector<Show> kultur = {
      {"Wildes Europa (1/6)", "Die Alpen - Leben am Limit", 44, "Documentary"},
      {"Wildes Europa (2/6)", "Ostsee und Bodden", 44, "Documentary"},
      {"Kulturzeit", "Das Magazin fuer Kunst, Literatur und Gesellschaft", 40, "Arts"},
      {"Nachrichten", "Aktuelles aus Deutschland und der Welt", 15, "News"},
      {"Sternstunden der Musik", "Konzert aus der Philharmonie", 90, "Music"},
      {"Wildes Europa (3/6)", "Die grossen Fluesse", 44, "Documentary"},
  };
  static const QVector<Show> kinder = {
      {"Meeresabenteuer", "Die kleine Meerjungfrau entdeckt das Riff", 25, "Children"},
      {"Das Wissensquiz", "Kinder raten um die Wette", 25, "Children"},
      {"Trickfilmzeit", "Zeichentrick-Klassiker", 30, "Children"},
      {"Nachrichten fuer Kinder", "Die Welt einfach erklaert", 10, "News"},
      {"Abenteuer Wald", "Tiere der Nacht", 25, "Children"},
      {"Sandmaennchen-Zeit", "Gute-Nacht-Geschichte", 10, "Children"},
  };
  static const QVector<Show> doku = {
      {"Hoehenfluege - Ueber den Wolken", "Die Geschichte der Luftfahrt", 45, "Documentary"},
      {"Hoehenfluege - Panik ueber den Wolken", "Wenn Technik versagt", 45, "Documentary"},
      {"Megastaedte", "Singapur - Stadt der Zukunft", 45, "Documentary"},
      {"Nachrichten", "Kompakt", 10, "News"},
      {"Maschinen der Superlative", "Die groessten Bagger der Welt", 45, "Technology"},
      {"Geheimnisse des Meeres", "Tiefsee-Expedition", 45, "Documentary"},
  };
  return serviceIndex == 0 ? kultur : (serviceIndex == 1 ? kinder : doku);
}

// ------------------------------------------------------------------------------------------- teletext

QString ttRow(const QString& s) {
  QString r = s.left(40);
  while (r.size() < 40) r += QLatin1Char(' ');
  return r;
}

QString c(int code) { return QString(QChar(ushort(code))); }

TeletextPage teletextPage(int pid, const QString& service, int page, int sub, int subCount, const QDateTime& now) {
  TeletextPage p;
  p.pid = pid;
  p.magazinePage = page;
  p.subpage = sub;
  p.subpageCount = subCount;
  const QString pg = QString::number(page, 16);
  // Row 0: page header (white), clock
  p.rows.append(ttRow(QStringLiteral(" P%1 ").arg(pg) + c(3) + service.left(12) + c(7) + QStringLiteral("  ") +
                      now.toLocalTime().toString(QStringLiteral("ddd dd.MM. HH:mm:ss"))));
  // Rows 1-3: double height logo bar with red background
  p.rows.append(ttRow(c(1) + c(0x1D) + c(7) + c(0x0D) + QStringLiteral(" ") + service.toUpper() + QStringLiteral("  TEXT")));
  p.rows.append(ttRow(c(1) + c(0x1D) + QString()));
  p.rows.append(ttRow(QString()));
  if (page == 0x100) {
    p.rows.append(ttRow(c(6) + QStringLiteral(" 502 ") + c(7) + QStringLiteral("Festival der Musik eroeffnet")));
    p.rows.append(ttRow(QString()));
    p.rows.append(ttRow(c(3) + QStringLiteral(" 111 ") + c(7) + QStringLiteral("Letzte Meldungen")));
    p.rows.append(ttRow(c(3) + QStringLiteral(" 555 ") + c(7) + QStringLiteral("Literatur: Buchtipps")));
    p.rows.append(ttRow(c(3) + QStringLiteral(" 777 ") + c(7) + QStringLiteral("Untertitel")));
    p.rows.append(ttRow(QString()));
    p.rows.append(ttRow(c(1) + c(0x1D) + c(3) + QStringLiteral(" Jetzt im Programm")));
    p.rows.append(ttRow(c(1) + c(0x1D) + c(7) + QStringLiteral(" ") + now.toLocalTime().toString(QStringLiteral("HH:mm")) +
                        QStringLiteral(" Wildes Europa (2/6)   328")));
    p.rows.append(ttRow(c(1) + c(0x1D) + c(7) + QStringLiteral(" ") + now.addSecs(44 * 60).toLocalTime().toString(QStringLiteral("HH:mm")) +
                        QStringLiteral(" Kulturzeit            329")));
    p.rows.append(ttRow(QString()));
    p.rows.append(ttRow(c(6) + QStringLiteral(" Nachrichten") + c(7) + QStringLiteral("     Sport ......... 200")));
    p.rows.append(ttRow(c(7) + QStringLiteral(" Deutschland . 112  Programm ...... 300")));
    p.rows.append(ttRow(c(7) + QStringLiteral(" Oesterreich . 150  Wetter ........ 400")));
    p.rows.append(ttRow(c(7) + QStringLiteral(" Schweiz ..... 151  Kultur ........ 500")));
    p.rows.append(ttRow(QString()));
    p.rows.append(ttRow(c(4) + c(0x1D) + c(7) + QStringLiteral(" Seite %1/%2").arg(sub + 1).arg(subCount)));
  } else {
    p.rows.append(ttRow(c(3) + QStringLiteral(" Programm heute")));
    p.rows.append(ttRow(QString()));
    const QVector<Show>& shows = schedule(0);
    QDateTime t = now.addSecs(-20 * 60);
    for (const Show& s : shows) {
      p.rows.append(ttRow(c(6) + QStringLiteral(" ") + t.toLocalTime().toString(QStringLiteral("HH:mm")) + c(7) + QLatin1String(s.title)));
      t = t.addSecs(s.minutes * 60);
    }
    p.rows.append(ttRow(QString()));
    p.rows.append(ttRow(c(2) + QStringLiteral(" Vorschau ............... 301")));
  }
  while (p.rows.size() < 24) p.rows.append(ttRow(QString()));
  p.rows.append(ttRow(c(1) + QStringLiteral("Nachr.") + c(2) + QStringLiteral(" Sport") + c(3) + QStringLiteral(" Programm") + c(6) +
                      QStringLiteral(" Index")));
  return p;
}

// ------------------------------------------------------------------------------------------- thumbnails / GOP

QImage serviceThumbnail(int serviceIndex, int frame, const QString& name) {
  QImage img = dummy::testImage(320, 180, frame + serviceIndex * 40);
  QPainter p(&img);
  static const QColor tints[3] = {QColor(40, 90, 200, 90), QColor(230, 140, 30, 90), QColor(30, 160, 110, 90)};
  p.fillRect(img.rect(), tints[serviceIndex % 3]);
  p.setPen(Qt::white);
  QFont f(QStringLiteral("Sans"));
  f.setPixelSize(18);
  f.setBold(true);
  p.setFont(f);
  p.drawText(QRect(0, 120, 316, 50), Qt::AlignRight | Qt::AlignBottom, name);
  return img;
}

GopPicture makePicture(qint64 index, int serviceIndex, bool interlaced, double fps, const QDateTime& base, dummy::Rng& rng) {
  const int gopLen = interlaced ? 12 : 33;
  const int pos = int(index % gopLen);
  GopPicture g;
  g.decodeIndex = index;
  g.presentationIndex = index;
  if (pos == 0) {
    g.type = 'I';
    g.randomAccess = true;
    g.sizeBytes = 200000 + rng.range(0, 90000) + serviceIndex * 10000;
  } else if (pos % 3 == 0) {
    g.type = 'P';
    g.sizeBytes = 35000 + rng.range(0, 30000);
  } else {
    g.type = 'B';
    g.sizeBytes = 6000 + rng.range(0, 14000);
    g.presentationIndex = index - 1;
  }
  if (pos == 1) g.sizeBytes = qMax(215, g.sizeBytes / 30);
  g.structure = interlaced ? (index % 2 == 0 ? 1 : 2) : 0;
  g.ptsSec = double(index) / fps;
  g.wallTime = base.addMSecs(qint64(g.ptsSec * 1000.0));
  return g;
}

}  // namespace

// ============================================================================================ populate

void DemoData::populate(AnalyzerModel* m, const QDateTime& nowIn) {
  const QDateTime now = nowIn.toUTC();
  m->clear();
  m->setTransport(kTsId, kOnid, QStringLiteral("MATS Demo DVB-T2"));
  dummy::Rng rng(2026);
  const double tsBitrate = 42.58e6;

  // ---------------------------------------------------------------- PIDs + services
  QVector<PidInfo> pids;
  auto sectionPid = [&pids](int pid, const QString& desc, double kbps, const QVector<int>& programs = {}) {
    PidInfo p;
    p.pid = pid;
    p.kind = PidKind::Section;
    p.description = desc;
    p.bitrateBps = kbps * 1000.0;
    p.sections = qint64(kbps * 2);
    p.programs = programs;
    pids.append(p);
  };
  sectionPid(0x0000, QStringLiteral("PAT"), 15.0);
  sectionPid(0x0001, QStringLiteral("CAT"), 1.5);
  sectionPid(0x0010, QStringLiteral("NIT Actual"), 3.0);
  sectionPid(0x0011, QStringLiteral("SDT Actual, SDT Other, BAT"), 12.0);
  sectionPid(0x0012, QStringLiteral("EIT Other, EIT Schedule Actual, EIT Actual"), 310.0);
  sectionPid(0x0014, QStringLiteral("TDT, TOT"), 0.8);

  QVector<ServiceInfo> svcs;
  const QVector<ServiceDef>& defs = services();
  for (int si = 0; si < defs.size(); ++si) {
    const ServiceDef& d = defs[si];
    ServiceInfo s;
    s.programNumber = d.program;
    s.name = QLatin1String(d.name);
    s.provider = QStringLiteral("MATS Demo");
    s.serviceType = 0x19;
    s.pmtPid = d.pmtPid;
    s.pcrPid = d.pmtPid + 10;
    s.codec = QStringLiteral("H.264");
    s.resolution = QLatin1String(d.resolution);
    s.profileLevel = QStringLiteral("High@4.0");
    s.chroma = QStringLiteral("4:2:0 8 bit");
    s.frameRate = d.fps;
    s.videoPid = d.pmtPid + 10;
    sectionPid(d.pmtPid, QStringLiteral("PMT"), 3.2, {d.program});
    double total = 3200.0;
    for (const EsDef& e : d.streams) {
      PidInfo p;
      p.pid = e.pid;
      p.kind = e.kind;
      p.pes = e.streamType != 0x05 && e.streamType != 0x0B && e.streamType != 0x0C;
      p.description = QLatin1String(e.typeName);
      p.language = languageName(QLatin1String(e.language));
      p.streamType = e.streamType;
      p.bitrateBps = e.kbps * 1000.0;
      p.pcr = e.kind == PidKind::Video;
      p.programs = {d.program};
      if (!p.pes) p.description = e.streamType == 0x05 ? QStringLiteral("AIT") : QStringLiteral("DSMCC");
      if (!p.pes) p.kind = e.streamType == 0x05 ? PidKind::Data : PidKind::Section;
      pids.append(p);
      ElementaryStream es;
      es.pid = e.pid;
      es.streamType = e.streamType;
      es.typeName = QLatin1String(e.typeName);
      es.language = languageName(QLatin1String(e.language));
      es.bitrateBps = e.kbps * 1000.0;
      es.percent = 100.0 * es.bitrateBps / tsBitrate;
      es.descriptors = esDescriptors(e);
      s.streams.append(es);
      total += e.kbps * 1000.0;
    }
    s.bitrateBps = total;
    s.percent = 100.0 * total / tsBitrate;
    s.videoBitrateBps = d.streams.first().kbps * 1000.0;
    svcs.append(s);
  }
  // Unreferenced PID + null packets
  {
    PidInfo p;
    p.pid = 0x1FF0;
    p.kind = PidKind::Data;
    p.pes = false;
    p.description = QStringLiteral("Unreferenced data");
    p.bitrateBps = 2000;
    p.referenced = false;
    pids.append(p);
    PidInfo n;
    n.pid = 0x1FFF;
    n.kind = PidKind::Null;
    n.description = QStringLiteral("Null (fill)");
    n.bitrateBps = 1.67e6;
    pids.append(n);
  }
  for (PidInfo& p : pids) {
    p.percent = 100.0 * p.bitrateBps / tsBitrate;
    p.packets = qint64(p.bitrateBps / (188 * 8) * 600.0);
    if (p.pes) p.pesPackets = p.packets / (p.kind == PidKind::Video ? 90 : 4);
  }
  // A few error conditions so that colouring is visible
  for (PidInfo& p : pids) {
    if (p.pid == 6621) p.ccErrors = 3;
    if (p.pid == 6731) p.scrambled = true;
  }
  m->setPids(pids);
  m->setServices(svcs);

  // ---------------------------------------------------------------- SI/PSI tables with raw sections
  QVector<SiNode> tables;
  {
    QByteArray body;
    put16(body, 0);
    put16(body, 0xE000 | 0x0010);
    for (const ServiceDef& d : defs) {
      put16(body, d.program);
      put16(body, 0xE000 | d.pmtPid);
    }
    const QByteArray sec = section(0x00, kTsId, 3, body);
    SiNode pat = node(QStringLiteral("PAT"), QStringLiteral("PID 0x0000"));
    SiNode s0 = node(QStringLiteral("Section 0"), QStringLiteral("table_id 0x00, version 3"),
                     {node(QStringLiteral("transport_stream_id"), QString::number(kTsId)), node(QStringLiteral("network_PID"), hex(0x10))});
    for (const ServiceDef& d : defs)
      s0.children.append(node(QStringLiteral("program %1").arg(d.program), QStringLiteral("PMT PID %1 (%2)").arg(hex(d.pmtPid)).arg(d.pmtPid)));
    pat.children.append(s0);
    setSection(pat, sec);
    tables.append(pat);
  }
  {
    SiNode cat = node(QStringLiteral("CAT"), QStringLiteral("PID 0x0001"), {node(QStringLiteral("Section 0"), QStringLiteral("no CA descriptors (free-to-air)"))});
    setSection(cat, section(0x01, 0xFFFF, 0, QByteArray()));
    tables.append(cat);
  }
  {
    SiNode pmts = node(QStringLiteral("PMT"), QStringLiteral("%1 programs").arg(defs.size()));
    for (const ServiceInfo& s : svcs) {
      QByteArray body;
      put16(body, 0xE000 | s.pcrPid);
      put16(body, 0xF000);
      for (const ElementaryStream& es : s.streams) {
        QByteArray dl;
        for (const Descriptor& d : es.descriptors) dl.append(d.raw);
        put8(body, es.streamType);
        put16(body, 0xE000 | es.pid);
        put16(body, 0xF000 | dl.size());
        body.append(dl);
      }
      const QByteArray sec = section(0x02, s.programNumber, 5, body);
      SiNode p = node(QStringLiteral("Program %1 - %2").arg(s.programNumber).arg(s.name), QStringLiteral("PID %1").arg(hex(s.pmtPid)),
                      {node(QStringLiteral("PCR_PID"), hex(s.pcrPid)), node(QStringLiteral("program_info"), QStringLiteral("no descriptors"))});
      for (const ElementaryStream& es : s.streams) {
        SiNode e = node(QStringLiteral("ES PID %1").arg(hex(es.pid)), QStringLiteral("stream_type 0x%1 %2").arg(es.streamType, 2, 16, QLatin1Char('0')).arg(es.typeName));
        for (const Descriptor& d : es.descriptors) e.children.append(descriptorNode(d));
        p.children.append(e);
      }
      setSection(p, sec);
      pmts.children.append(p);
    }
    tables.append(pmts);
  }
  {
    SiNode dsm = node(QStringLiteral("DSMCC"), QStringLiteral("object carousels"));
    for (const ServiceInfo& s : svcs)
      dsm.children.append(node(QStringLiteral("PID %1").arg(hex(s.pmtPid + 71)), QStringLiteral("DSI/DII, carousel_id %1").arg(s.programNumber % 100)));
    setSection(dsm, section(0x3B, 1, 0, QByteArray(24, char(0x11))));
    tables.append(dsm);
  }
  {
    QByteArray nd;
    putText(nd, QStringLiteral("MATS Demo DVB-T2"));
    QByteArray body;
    QByteArray netDesc = descriptor(0x40, nd.mid(1));
    put16(body, 0xF000 | netDesc.size());
    body.append(netDesc);
    QByteArray loop;
    put16(loop, kTsId);
    put16(loop, kOnid);
    QByteArray sl;
    for (const ServiceDef& d : defs) {
      put16(sl, d.program);
      put8(sl, 0x19);
    }
    const QByteArray sld = descriptor(0x41, sl);
    put16(loop, 0xF000 | sld.size());
    loop.append(sld);
    put16(body, 0xF000 | loop.size());
    body.append(loop);
    const QByteArray sec = section(0x40, kNid, 8, body);
    SiNode nit = node(QStringLiteral("NIT-actual"), QStringLiteral("network_id %1").arg(kNid),
                      {node(QStringLiteral("network_name_descriptor (0x40)"), QStringLiteral("MATS Demo DVB-T2")),
                       node(QStringLiteral("TS %1 / ONID %2").arg(kTsId).arg(kOnid), QString(),
                            {node(QStringLiteral("service_list_descriptor (0x41)"), QStringLiteral("%1 services, type 0x19").arg(defs.size())),
                             node(QStringLiteral("T2_delivery_system_descriptor (0x7F/0x04)"), QStringLiteral("PLP 0, 8 MHz, 32k, GI 1/128"))})});
    setSection(nit, sec);
    tables.append(nit);
  }
  {
    QByteArray body;
    put16(body, kOnid);
    put8(body, 0xFF);
    SiNode sdt = node(QStringLiteral("SDT-actual"), QStringLiteral("TS %1").arg(kTsId));
    for (const ServiceInfo& s : svcs) {
      QByteArray sd;
      put8(sd, 0x19);
      putText(sd, s.provider);
      putText(sd, s.name);
      const QByteArray desc = descriptor(0x48, sd);
      put16(body, s.programNumber);
      put8(body, 0xFD);
      put16(body, (4 << 13) | desc.size());
      body.append(desc);
      sdt.children.append(node(QStringLiteral("service %1").arg(s.programNumber), s.name,
                               {node(QStringLiteral("running_status"), QStringLiteral("4 (running)")),
                                node(QStringLiteral("free_CA_mode"), QStringLiteral("0")),
                                node(QStringLiteral("service_descriptor (0x48)"), QStringLiteral("type 0x19 HD AVC, provider '%1'").arg(s.provider))}));
    }
    setSection(sdt, section(0x42, kTsId, 14, body));
    tables.append(sdt);
    SiNode other = node(QStringLiteral("SDT-other"), QStringLiteral("TS 1020"),
                        {node(QStringLiteral("service 11110"), QStringLiteral("Regional HD")), node(QStringLiteral("service 11120"), QStringLiteral("Sport HD"))});
    QByteArray ob;
    put16(ob, kOnid);
    put8(ob, 0xFF);
    setSection(other, section(0x46, 1020, 2, ob));
    tables.append(other);
  }
  {
    SiNode bat = node(QStringLiteral("BAT"), QStringLiteral("2 bouquets"),
                      {node(QStringLiteral("bouquet_id 0x1040"), QStringLiteral("Bouquet A (1 - 64)")),
                       node(QStringLiteral("bouquet_id 0x1080"), QStringLiteral("Bouquet B (1 - 32)"))});
    QByteArray bb;
    put16(bb, 0xF000);
    put16(bb, 0xF000);
    setSection(bat, section(0x4A, 0x1040, 1, bb));
    tables.append(bat);
  }
  // EPG + EIT tables
  QVector<EpgEvent> epg;
  {
    SiNode pf = node(QStringLiteral("EIT-p/f actual"), QStringLiteral("table_id 0x4E"));
    SiNode sched = node(QStringLiteral("EIT-schedule actual"), QStringLiteral("table_id 0x50"));
    for (int si = 0; si < svcs.size(); ++si) {
      const ServiceInfo& s = svcs[si];
      const QVector<Show>& shows = schedule(si);
      QDateTime t = now.addSecs(-(10 + si * 7) * 60);
      t = t.addSecs(-t.time().second());
      int eventId = 1000 + si * 100;
      SiNode sn = node(QStringLiteral("service %1 - %2").arg(s.programNumber).arg(s.name));
      for (int k = 0; k < shows.size(); ++k) {
        EpgEvent e;
        e.serviceId = s.programNumber;
        e.eventId = eventId++;
        e.tsId = kTsId;
        e.start = t;
        e.durationSec = shows[k].minutes * 60;
        e.title = QLatin1String(shows[k].title);
        e.shortText = QLatin1String(shows[k].text);
        e.description = QStringLiteral("%1. %2. Eine Sendung im Demoprogramm des MATS Multiplex; Beschreibung aus dem "
                                       "extended_event_descriptor (Sprache: deu).")
                            .arg(e.title, e.shortText);
        e.language = QStringLiteral("deu");
        e.genre = QLatin1String(shows[k].genre);
        e.presentFollowing = k < 2;
        e.following = k == 1;
        e.tableId = k < 2 ? 0x4E : 0x50;
        e.runningStatus = k == 0 ? 4 : 1;
        // Schedule copy of the p/f events too (as broadcasters do)
        if (k < 2) {
          EpgEvent sc = e;
          sc.presentFollowing = false;
          sc.tableId = 0x50;
          epg.append(sc);
        }
        epg.append(e);
        QByteArray ev;
        put16(ev, e.eventId);
        ev.append(mjdUtc(e.start));
        ev.append(bcdDuration(e.durationSec));
        QByteArray sed = QByteArrayLiteral("deu");
        putText(sed, e.title);
        putText(sed, e.shortText);
        const QByteArray sedD = descriptor(0x4D, sed);
        put16(ev, (e.runningStatus << 13) | sedD.size());
        ev.append(sedD);
        QByteArray body;
        put16(body, kTsId);
        put16(body, kOnid);
        put8(body, 1);
        put8(body, e.tableId);
        body.append(ev);
        SiNode en = node(QStringLiteral("event %1").arg(e.eventId), QStringLiteral("%1 %2 (%3 min)")
                                                                        .arg(e.start.toLocalTime().toString(QStringLiteral("HH:mm")), e.title)
                                                                        .arg(e.durationSec / 60),
                         {node(QStringLiteral("start_time"), e.start.toString(Qt::ISODate)), node(QStringLiteral("duration"), QStringLiteral("%1 s").arg(e.durationSec)),
                          node(QStringLiteral("running_status"), QString::number(e.runningStatus)),
                          node(QStringLiteral("short_event_descriptor (0x4D)"), QStringLiteral("deu: %1").arg(e.shortText)),
                          node(QStringLiteral("content_descriptor (0x54)"), e.genre)});
        setSection(en, section(e.tableId, s.programNumber, 7, body, k < 2 ? k : 0, k < 2 ? 1 : 0));
        if (k < 2)
          pf.children.append(en);
        else
          sn.children.append(en);
        t = t.addSecs(e.durationSec);
      }
      sched.children.append(sn);
    }
    tables.append(pf);
    SiNode pfo = node(QStringLiteral("EIT-p/f other"), QStringLiteral("table_id 0x4F"),
                      {node(QStringLiteral("service 11110 (TS 1020)"), QStringLiteral("Regionalmagazin / Wetter"))});
    setSection(pfo, section(0x4F, 11110, 3, QByteArray(6, char(0))));
    tables.append(pfo);
    tables.append(sched);
  }
  m->setEpg(epg);
  {
    QByteArray tdtSec;
    put8(tdtSec, 0x70);
    put8(tdtSec, 0x70);
    put8(tdtSec, 0x05);
    tdtSec.append(mjdUtc(now));
    SiNode tdt = node(QStringLiteral("TDT"), now.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss 'UTC'")), {node(QStringLiteral("UTC_time"), now.toString(Qt::ISODate))});
    setSection(tdt, tdtSec);
    tables.append(tdt);
    QByteArray tot;
    put8(tot, 0x73);
    put8(tot, 0x70);
    put8(tot, 0x1A);
    tot.append(mjdUtc(now));
    tot.append(QByteArray(17, char(0x5A)));
    SiNode totN = node(QStringLiteral("TOT"), QStringLiteral("local_time_offset +01:00 (DEU)"),
                       {node(QStringLiteral("local_time_offset_descriptor (0x58)"), QStringLiteral("country DEU, region 0, offset +01:00, next change 2027-03-28"))});
    setSection(totN, tot);
    tables.append(totN);
  }
  {
    SiNode ait = node(QStringLiteral("AIT"), QStringLiteral("HbbTV application_type 0x0010"));
    for (const ServiceInfo& s : svcs)
      ait.children.append(node(QStringLiteral("PID %1").arg(hex(s.pmtPid + 70)), QStringLiteral("app 'Mediathek' (org 0x00000019, app_id 1) AUTOSTART"),
                               {node(QStringLiteral("transport_protocol_descriptor (0x02)"), QStringLiteral("HTTP: http://hbbtv.example.org/%1/").arg(s.programNumber))}));
    setSection(ait, section(0x74, 0x0010, 1, QByteArray(12, char(0x20))));
    tables.append(ait);
  }
  {
    SiNode scte = node(QStringLiteral("SCTE-35"), QStringLiteral("not present on this multiplex"));
    tables.append(scte);
  }
  m->setSiTables(tables);

  // ---------------------------------------------------------------- teletext
  QVector<TeletextPage> tt;
  for (const ServiceInfo& s : svcs) {
    const int pid = s.pmtPid + 30;
    tt.append(teletextPage(pid, s.name, 0x100, 0, 2, now));
    tt.append(teletextPage(pid, s.name, 0x100, 1, 2, now));
    tt.append(teletextPage(pid, s.name, 0x300, 0, 1, now));
  }
  m->setTeletextPages(tt);

  // ---------------------------------------------------------------- audio
  QVector<AudioInfo> audio;
  for (const ServiceInfo& s : svcs) {
    for (const ElementaryStream& es : s.streams) {
      const PidInfo* p = m->pid(es.pid);
      if (!p || p->kind != PidKind::Audio) continue;
      AudioInfo a;
      a.serviceId = s.programNumber;
      a.pid = es.pid;
      a.codec = es.streamType == 0x06 ? QStringLiteral("AC-3") : QStringLiteral("MPEG-1 Layer II");
      a.language = es.language;
      a.sampleRate = 48000;
      a.bitrateBps = es.bitrateBps;
      const QStringList labels = es.streamType == 0x06 ? QStringList{QStringLiteral("L"), QStringLiteral("R"), QStringLiteral("C"), QStringLiteral("LFE"),
                                                                     QStringLiteral("Ls"), QStringLiteral("Rs")}
                                                       : QStringList{QStringLiteral("L"), QStringLiteral("R")};
      for (const QString& l : labels) {
        AudioChannel ch;
        ch.label = l;
        a.channels.append(ch);
      }
      audio.append(a);
    }
  }
  m->setAudio(audio);

  // ---------------------------------------------------------------- GOP, thumbnails, bitrate history, PCR, ETR 290
  for (int si = 0; si < defs.size(); ++si) {
    dummy::Rng grng(uint32_t(77 + si));
    QVector<GopPicture> pics;
    const QDateTime base = now.addSecs(-4);
    for (qint64 i = 0; i < 160; ++i) pics.append(makePicture(i, si, defs[si].interlaced, defs[si].fps, base, grng));
    m->setGop(defs[si].program, pics);
    m->setThumbnail(defs[si].program, serviceThumbnail(si, 0, QLatin1String(defs[si].name)));
  }
  for (int i = 0; i < 600; ++i) {
    BitrateSample b;
    b.timeSec = i * 1.0;
    const double ramp = i < 300 ? 0.0 : 1.0;  // the analysis was (re)started half way like in a live session
    b.tsBps = ramp * (tsBitrate + rng.gaussian(0, 0.15e6)) + (1 - ramp) * 2.0e5;
    b.stuffingBps = ramp * (1.67e6 + rng.gaussian(0, 0.08e6));
    b.payloadBps = qMax(0.0, b.tsBps - b.stuffingBps - ramp * 0.02e6);
    m->addBitrateSample(b);
  }
  for (int i = 0; i < 3000; ++i) {
    const double t = i * 0.02;
    m->addPcrSample(t, 20.0 + rng.gaussian(0, 1.2) + ((i % 1200) == 600 ? 28.0 : 0.0), rng.gaussian(0, 110.0) + (i > 2100 && i < 2140 ? 620.0 : 0.0));
  }
  auto etr = [m](const char* code, int count, const QString& last, bool active, bool implemented = true) {
    Etr290State s;
    s.code = QLatin1String(code);
    s.count = count;
    s.last = last;
    s.active = active;
    s.implemented = implemented;
    m->setEtr290(s);
  };
  const QString ts = now.toLocalTime().toString(QStringLiteral("HH:mm:ss"));
  etr("Continuity_count_error", 3, ts + QStringLiteral(" PID 0x19DD"), false);
  etr("PCR_accuracy_error", 12, ts + QStringLiteral(" PID 0x1A36"), true);
  etr("Unreferenced_PID", 1, ts + QStringLiteral(" PID 0x1FF0"), true);
  etr("Buffer_error", 0, QString(), false, false);
  etr("Empty_buffer_error", 0, QString(), false, false);
  etr("Data_delay_error", 0, QString(), false, false);

  AnalyzerStatus st;
  st.inputAddress = QStringLiteral("udp://239.120.121.1:1234");
  st.inputType = QStringLiteral("UDP multicast");
  st.packetsPerSecond = tsBitrate / (188 * 8);
  st.tsBitrateBps = tsBitrate;
  st.channelCapacityBps = 44.35e6;
  st.pcrOk = true;
  st.running = false;
  st.mode = QStringLiteral("DVB-T2 (T2-MI)");
  m->setStatus(st);

  mats::Event e;
  e.wallTimeNs = now.toMSecsSinceEpoch() * 1000000;
  e.source = st.inputAddress.toStdString();
  e.category = "ETR290.P1";
  e.code = "Continuity_count_error";
  e.severity = mats::Severity::Error;
  e.pid = 6621;
  e.message = "CC error on PID 0x19DD: expected 7 got 9 (2 packets lost)";
  m->addEvent(e);
  e.category = "ETR290.P2";
  e.code = "PCR_accuracy_error";
  e.severity = mats::Severity::Warning;
  e.pid = 6710;
  e.message = "PCR accuracy 620 ns > 500 ns on PID 0x1A36";
  m->addEvent(e);
  e.category = "PSI";
  e.code = "PMT_changed";
  e.severity = mats::Severity::Info;
  e.pid = 6500;
  e.message = "PMT program 11150 version 4 -> 5";
  m->addEvent(e);
}

// ============================================================================================ tick

void DemoData::tick(AnalyzerModel* m, int tick, double sliceSec) {
  dummy::Rng rng(uint32_t(9000 + tick));
  const double t = tick * sliceSec;
  const QVector<ServiceDef>& defs = services();

  // audio levels + loudness
  QVector<AudioInfo> audio = m->audio();
  for (AudioInfo& a : audio) {
    a.running = true;
    for (int c = 0; c < a.channels.size(); ++c) {
      AudioChannel& ch = a.channels[c];
      const bool lfe = ch.label == QLatin1String("LFE");
      const double base = lfe ? -60.0 : (c >= 3 ? -36.0 : -18.0);
      double v = base + 8.0 * std::sin(t * (1.3 + c * 0.17) + a.pid) + rng.gaussian(0, 2.5);
      v = qBound(-90.0, v, 0.0);
      ch.levelDb = float(v);
      ch.peakDb = qMax(ch.peakDb - float(12.0 * sliceSec), ch.levelDb);
    }
    a.momentary = -23.0 + 4.0 * std::sin(t * 0.8 + a.pid) + rng.gaussian(0, 0.8);
    a.shortTerm = -23.0 + 1.5 * std::sin(t * 0.2 + a.pid) + rng.gaussian(0, 0.2);
    a.integrated = -23.0 + 0.3 * std::sin(a.pid * 1.0);
  }
  m->setAudio(audio);

  // GOP: new pictures for every service
  for (int si = 0; si < defs.size(); ++si) {
    const QVector<GopPicture> cur = m->gop(defs[si].program);
    const qint64 next = cur.isEmpty() ? 0 : cur.last().decodeIndex + 1;
    const int count = qMax(1, int(defs[si].fps * sliceSec));
    QVector<GopPicture> add;
    const QDateTime base = cur.isEmpty() ? QDateTime::currentDateTimeUtc() : cur.first().wallTime.addMSecs(-qint64(cur.first().ptsSec * 1000.0));
    for (int k = 0; k < count; ++k) add.append(makePicture(next + k, si, defs[si].interlaced, defs[si].fps, base, rng));
    m->appendGopPictures(defs[si].program, add, 2000);
    if (tick % qMax(1, int(0.5 / sliceSec)) == 0) m->setThumbnail(defs[si].program, serviceThumbnail(si, tick, QLatin1String(defs[si].name)));
  }

  // bitrate + PCR + status
  const double tsBitrate = 42.58e6 + 0.2e6 * std::sin(t * 0.1) + rng.gaussian(0, 0.08e6);
  BitrateSample b;
  b.timeSec = (m->bitrateHistory().isEmpty() ? 0.0 : m->bitrateHistory().last().timeSec) + sliceSec;
  b.tsBps = tsBitrate;
  b.stuffingBps = 1.67e6 + rng.gaussian(0, 0.06e6);
  b.payloadBps = tsBitrate - b.stuffingBps - 0.02e6;
  m->addBitrateSample(b);
  const double pcrT = m->pcrHistory().isEmpty() ? 0.0 : m->pcrHistory().last().first;
  for (int k = 1; k <= 5; ++k) m->addPcrSample(pcrT + k * 0.02, 20.0 + rng.gaussian(0, 1.2), rng.gaussian(0, 110.0));
  AnalyzerStatus st = m->status();
  st.tsBitrateBps = tsBitrate;
  st.packetsPerSecond = tsBitrate / (188 * 8);
  st.pcrOk = !rng.chance(0.01);
  m->setStatus(st);
}

}  // namespace mats::gui::sa
