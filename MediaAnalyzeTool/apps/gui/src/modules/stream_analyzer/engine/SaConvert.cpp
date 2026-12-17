#include "modules/stream_analyzer/engine/SaConvert.h"

#include <QDateTime>

#include <algorithm>

#include "mats/ts/Model.h"
#include "mats/ts/StreamTypes.h"
#include "mats/ts/Tables.h"

namespace mats::gui::sa {

namespace {
constexpr int kMaxTreeDepth = 24;
constexpr int kMaxArrayChildren = 2000;

QString hex4(int v) { return QStringLiteral("0x%1").arg(v, 4, 16, QLatin1Char('0')).toUpper().replace(QLatin1String("0X"), QLatin1String("0x")); }

QString scalarText(const mats::Json& j) {
  switch (j.type()) {
    case mats::Json::Type::Null: return QStringLiteral("null");
    case mats::Json::Type::Bool: return j.asBool() ? QStringLiteral("1") : QStringLiteral("0");
    case mats::Json::Type::Number: {
      const double d = j.asDouble();
      if (d == double(int64_t(d)) && d < 9.0e15 && d > -9.0e15) return QString::number(qint64(d));
      return QString::number(d, 'g', 10);
    }
    case mats::Json::Type::String: return QString::fromStdString(j.asString());
    case mats::Json::Type::Array: return QStringLiteral("[%1]").arg(j.size());
    case mats::Json::Type::Object: return QStringLiteral("{%1}").arg(j.size());
  }
  return QString();
}

QString elementLabel(const mats::Json& e) {
  if (!e.isObject()) return QString();
  for (const char* key : {"name", "service_name", "title", "event_name", "short_name", "summary"}) {
    const mats::Json* v = e.find(key);
    if (v && v->isString() && !v->asString().empty()) return QString::fromStdString(v->asString());
  }
  return QString();
}
}  // namespace

QString qs(const std::string& s) { return QString::fromStdString(s); }

PidKind toSaKind(mats::ts::PidKind k) {
  using K = mats::ts::PidKind;
  switch (k) {
    case K::Video: return PidKind::Video;
    case K::Audio: return PidKind::Audio;
    case K::Subtitle: return PidKind::Subtitle;
    case K::Teletext: return PidKind::Teletext;
    case K::Null: return PidKind::Null;
    case K::Unknown: return PidKind::Unknown;
    case K::Data:
    case K::PCR:
    case K::Private:
    case K::T2MI:
    case K::SCTE35: return mats::ts::pidKindIsSection(k) ? PidKind::Section : PidKind::Data;
    default: break;
  }
  return mats::ts::pidKindIsSection(k) ? PidKind::Section : PidKind::Data;
}

QVector<PidInfo> convertPids(const mats::ts::TsSnapshot& snap) {
  QVector<PidInfo> out;
  out.reserve(int(snap.pids.size()));
  const double mux = snap.muxRateBps > 0 ? snap.muxRateBps : 0.0;
  for (const mats::ts::PidInfo& p : snap.pids) {
    PidInfo o;
    o.pid = p.pid;
    o.kind = toSaKind(p.kind);
    o.pes = !mats::ts::pidKindIsSection(p.kind) && p.kind != mats::ts::PidKind::Null && p.kind != mats::ts::PidKind::Unknown &&
            p.kind != mats::ts::PidKind::PCR;
    if (p.kind == mats::ts::PidKind::Null)
      o.description = QStringLiteral("Null (fill)");
    else
      o.description = qs(p.description.empty() ? std::string(mats::ts::pidKindName(p.kind)) : p.description);
    o.language = qs(p.language);
    o.streamType = p.streamType != 0 ? int(p.streamType) : -1;
    o.bitrateBps = p.bitrate.currentBps > 0 ? p.bitrate.currentBps : p.bitrate.avgBps;
    o.percent = mux > 0 ? o.bitrateBps * 100.0 / mux : p.bitrate.sharePercent;
    o.packets = qint64(p.packets);
    o.ccErrors = qint64(p.ccErrors);
    o.transportErrors = qint64(p.teiPackets);
    o.pcr = p.hasPcr;
    o.scrambled = p.scrambled;
    o.referenced = p.referenced || p.kind == mats::ts::PidKind::Null;
    o.pesPackets = qint64(p.pesCount);
    o.sections = qint64(p.sectionCount);
    for (uint16_t sid : p.serviceIds) o.programs.append(int(sid));
    out.append(o);
  }
  return out;
}

QVector<Descriptor> convertDescriptors(const mats::Json& array) {
  QVector<Descriptor> out;
  if (!array.isArray()) return out;
  for (const mats::Json& d : array.asArray()) {
    Descriptor o;
    o.tag = d.get("tag", 0);
    o.name = qs(d.get("name", std::string("descriptor")));
    const std::string summary = d.get("summary", std::string());
    if (!summary.empty()) o.fields.append({QStringLiteral("summary"), qs(summary)});
    const mats::Json* fields = d.find("fields");
    if (fields && fields->isObject()) {
      for (const auto& kv : fields->asObject()) {
        if (kv.second.isArray() || kv.second.isObject()) {
          QStringList parts;
          if (kv.second.isArray()) {
            for (const mats::Json& e : kv.second.asArray()) {
              const QString l = elementLabel(e);
              parts << (l.isEmpty() ? scalarText(e) : l);
              if (parts.size() >= 8) break;
            }
            o.fields.append({qs(kv.first), QStringLiteral("[%1] %2").arg(kv.second.size()).arg(parts.join(QStringLiteral(", ")))});
          } else {
            o.fields.append({qs(kv.first), QString::fromStdString(kv.second.dump())});
          }
        } else {
          o.fields.append({qs(kv.first), scalarText(kv.second)});
        }
      }
    }
    out.append(o);
  }
  return out;
}

QVector<ServiceInfo> convertServices(const mats::ts::TsSnapshot& snap, const QHash<int, VideoSummary>& videoByPid) {
  QVector<ServiceInfo> out;
  const double mux = snap.muxRateBps > 0 ? snap.muxRateBps : 0.0;
  for (const mats::ts::ServiceInfo& s : snap.services) {
    ServiceInfo o;
    o.programNumber = s.programNumber;
    o.name = s.name.empty() ? QStringLiteral("Program %1").arg(s.programNumber) : qs(s.name);
    o.provider = qs(s.provider);
    o.serviceType = s.serviceType != 0 ? int(s.serviceType) : 0x01;
    o.pmtPid = s.pmtPid;
    o.pcrPid = s.pcrPid;
    o.scrambled = s.scrambled;
    o.bitrateBps = s.bitrateBps;
    o.percent = mux > 0 ? s.bitrateBps * 100.0 / mux : 0.0;
    bool hasVideo = false;
    for (const mats::ts::ServiceComponent& c : s.components) {
      ElementaryStream es;
      es.pid = c.pid;
      es.streamType = c.streamType;
      es.typeName = qs(c.description.empty() ? mats::ts::streamTypeName(c.streamType) : c.description);
      es.language = qs(c.language);
      if (const mats::ts::PidInfo* p = snap.findPid(c.pid)) {
        es.bitrateBps = p->bitrate.currentBps > 0 ? p->bitrate.currentBps : p->bitrate.avgBps;
        es.percent = mux > 0 ? es.bitrateBps * 100.0 / mux : 0.0;
      }
      es.descriptors = convertDescriptors(c.descriptors);
      if (c.kind == mats::ts::PidKind::Video && !hasVideo) {
        hasVideo = true;
        o.videoPid = c.pid;
        o.videoBitrateBps = es.bitrateBps;
        const auto it = videoByPid.find(int(c.pid));
        if (it != videoByPid.end()) {
          o.codec = it->codec;
          o.resolution = it->resolution;
          o.profileLevel = it->profileLevel;
          o.chroma = it->chroma;
          o.frameRate = it->frameRate;
        } else {
          o.codec = qs(mats::ts::codecDisplayName(c.codec));
        }
      }
      o.streams.append(es);
    }
    if (!hasVideo && s.serviceType == 0) o.serviceType = 0x02;  // audio only program without SDT -> radio icon
    o.programDescriptors = convertDescriptors(s.programDescriptors);
    o.nowTitle = qs(s.presentEventName);
    o.nextTitle = qs(s.followingEventName);
    out.append(o);
  }
  std::sort(out.begin(), out.end(), [](const ServiceInfo& a, const ServiceInfo& b) { return a.programNumber < b.programNumber; });
  return out;
}

Etr290State convertEtr290(const mats::ts::Etr290Status& st) {
  Etr290State o;
  o.code = qs(st.id);
  o.count = int(std::min<uint64_t>(st.count, uint64_t(0x7FFFFFFF)));
  if (st.count > 0) {
    const QString when = st.lastWallNs > 0 ? wallTimeString(st.lastWallNs) : QString();
    o.last = when.isEmpty() ? qs(st.lastMessage) : when + QLatin1Char(' ') + qs(st.lastMessage);
  }
  o.active = st.active;
  o.implemented = st.implemented && st.enabled;
  return o;
}

QString wallTimeString(int64_t wallNs) {
  if (wallNs <= 0) return QString();
  return QDateTime::fromMSecsSinceEpoch(qint64(wallNs / 1000000)).toString(QStringLiteral("HH:mm:ss"));
}

QString tableGroupLabel(uint8_t tid, uint16_t pid, const std::string& fallbackName) {
  using namespace mats::ts;
  switch (tid) {
    case kTidPat: return QStringLiteral("PAT");
    case kTidCat: return QStringLiteral("CAT");
    case kTidPmt: return QStringLiteral("PMT");
    case kTidTsdt: return QStringLiteral("TSDT");
    case kTidNitActual: return QStringLiteral("NIT-actual");
    case kTidNitOther: return QStringLiteral("NIT-other");
    case kTidSdtActual: return QStringLiteral("SDT-actual");
    case kTidSdtOther: return QStringLiteral("SDT-other");
    case kTidBat: return QStringLiteral("BAT");
    case kTidEitPfActual: return QStringLiteral("EIT-p/f actual");
    case kTidEitPfOther: return QStringLiteral("EIT-p/f other");
    case kTidTdt: return QStringLiteral("TDT");
    case kTidRst: return QStringLiteral("RST");
    case kTidSt: return QStringLiteral("ST");
    case kTidTot: return QStringLiteral("TOT");
    case kTidAit: return QStringLiteral("AIT");
    case kTidDit: return QStringLiteral("DIT");
    case kTidSit: return QStringLiteral("SIT");
    case kTidScte35: return QStringLiteral("SCTE-35");
    case kTidAtscMgt: return QStringLiteral("MGT");
    case kTidAtscTvct: return QStringLiteral("TVCT");
    case kTidAtscCvct: return QStringLiteral("CVCT");
    case kTidAtscRrt: return QStringLiteral("RRT");
    case kTidAtscEit: return QStringLiteral("EIT (ATSC)");
    case kTidAtscEtt: return QStringLiteral("ETT");
    case kTidAtscStt: return QStringLiteral("STT");
    case kTidAtscDcct: return QStringLiteral("DCCT");
    case kTidAtscDccsct: return QStringLiteral("DCCSCT");
    default: break;
  }
  if (tid >= kTidEitSchedActualFirst && tid <= kTidEitSchedActualLast) return QStringLiteral("EIT-schedule actual");
  if (tid >= kTidEitSchedOtherFirst && tid <= kTidEitSchedOtherLast) return QStringLiteral("EIT-schedule other");
  if (tid >= 0x3A && tid <= 0x3F) return QStringLiteral("DSMCC");
  const std::string n = fallbackName.empty() ? tableIdName(tid, pid) : fallbackName;
  return QString::fromStdString(n);
}

int tableGroupOrder(uint8_t tid) {
  using namespace mats::ts;
  static const uint8_t order[] = {kTidPat, kTidCat, kTidPmt, kTidTsdt, 0x3A, kTidNitActual, kTidNitOther, kTidSdtActual, kTidSdtOther, kTidBat,
                                  kTidEitPfActual, kTidEitPfOther, kTidEitSchedActualFirst, kTidEitSchedOtherFirst, kTidTdt, kTidTot, kTidRst,
                                  kTidAit, kTidScte35, kTidAtscMgt, kTidAtscTvct, kTidAtscCvct, kTidAtscStt, kTidAtscRrt, kTidAtscEit, kTidAtscEtt};
  uint8_t key = tid;
  if (tid >= kTidEitSchedActualFirst && tid <= kTidEitSchedActualLast) key = kTidEitSchedActualFirst;
  if (tid >= kTidEitSchedOtherFirst && tid <= kTidEitSchedOtherLast) key = kTidEitSchedOtherFirst;
  if (tid >= 0x3A && tid <= 0x3F) key = 0x3A;
  for (size_t i = 0; i < sizeof(order); ++i)
    if (order[i] == key) return int(i);
  return 100 + tid;
}

SiNode jsonToSiNode(const QString& label, const mats::Json& j, const QByteArray& section, int depth) {
  SiNode n;
  n.label = label;
  n.sectionData = section;
  if (depth > kMaxTreeDepth) {
    n.value = QStringLiteral("...");
    return n;
  }
  if (j.isObject()) {
    for (const auto& kv : j.asObject()) n.children.append(jsonToSiNode(qs(kv.first), kv.second, section, depth + 1));
  } else if (j.isArray()) {
    n.value = QStringLiteral("[%1]").arg(j.size());
    const int count = int(std::min<size_t>(j.size(), size_t(kMaxArrayChildren)));
    for (int i = 0; i < count; ++i) {
      const mats::Json& e = j.asArray()[size_t(i)];
      const QString el = elementLabel(e);
      QString l = QStringLiteral("[%1]").arg(i);
      if (!el.isEmpty()) l += QLatin1Char(' ') + el;
      if (e.isObject() || e.isArray())
        n.children.append(jsonToSiNode(l, e, section, depth + 1));
      else {
        SiNode leaf;
        leaf.label = l;
        leaf.value = scalarText(e);
        leaf.sectionData = section;
        n.children.append(leaf);
      }
    }
    if (int(j.size()) > count) {
      SiNode more;
      more.label = QStringLiteral("... %1 more").arg(int(j.size()) - count);
      n.children.append(more);
    }
  } else {
    n.value = scalarText(j);
  }
  return n;
}

SiNode tableNode(const mats::ts::TableInfo& t, const mats::Json& tree, const QByteArray& section) {
  using namespace mats::ts;
  QString label;
  const uint8_t tid = t.tableId;
  if (tid == kTidPat)
    label = QStringLiteral("PAT (TS id %1)").arg(t.tableIdExtension);
  else if (tid == kTidPmt)
    label = QStringLiteral("Program %1 (PMT PID %2)").arg(t.tableIdExtension).arg(hex4(t.pid));
  else if (tid == kTidNitActual || tid == kTidNitOther)
    label = QStringLiteral("network_id %1").arg(t.tableIdExtension);
  else if (tid == kTidSdtActual || tid == kTidSdtOther)
    label = QStringLiteral("TS id %1").arg(t.tableIdExtension);
  else if (tid == kTidBat)
    label = QStringLiteral("bouquet_id 0x%1").arg(t.tableIdExtension, 4, 16, QLatin1Char('0'));
  else if (isEitTableId(tid))
    label = QStringLiteral("service %1 (table_id 0x%2)").arg(t.tableIdExtension).arg(tid, 2, 16, QLatin1Char('0'));
  else
    label = QStringLiteral("PID %1 table_id 0x%2 ext 0x%3").arg(hex4(t.pid)).arg(tid, 2, 16, QLatin1Char('0')).arg(t.tableIdExtension, 4, 16, QLatin1Char('0'));
  SiNode n;
  if (tree.isObject() && !tree.empty()) {
    n = jsonToSiNode(label, tree, section);
  } else {
    n.label = label;
    n.sectionData = section;
  }
  n.label = label;
  n.value = QStringLiteral("version %1, %2/%3 sections, %4 bytes%5")
                .arg(t.version)
                .arg(t.sectionsReceived)
                .arg(t.lastSectionNumber + 1)
                .arg(qulonglong(t.sizeBytes))
                .arg(t.crcErrors ? QStringLiteral(", %1 CRC errors").arg(qulonglong(t.crcErrors)) : QString());
  // Repetition statistics first: the most useful number for a monitoring engineer.
  SiNode rep;
  rep.label = QStringLiteral("repetition");
  rep.value = t.repetition.count > 0 ? QStringLiteral("min %1 / avg %2 / max %3 ms").arg(t.repetition.minMs, 0, 'f', 0).arg(t.repetition.avgMs, 0, 'f', 0).arg(t.repetition.maxMs, 0, 'f', 0)
                                     : QStringLiteral("n/a");
  rep.sectionData = section;
  n.children.prepend(rep);
  return n;
}

}  // namespace mats::gui::sa
