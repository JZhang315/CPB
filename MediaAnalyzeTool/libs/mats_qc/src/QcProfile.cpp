#include "mats/qc/QcProfile.h"

#include <cmath>
#include <set>

#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"

namespace mats {
namespace qc {

namespace {

struct Ctx {
  std::string err;
  void fail(const std::string& m) {
    if (err.empty()) err = m;
  }
  bool ok() const { return err.empty(); }
};

void checkKeys(Ctx& c, const Json& obj, const std::string& path, const std::set<std::string>& allowed) {
  if (!obj.isObject()) {
    c.fail(path + " must be an object");
    return;
  }
  for (const auto& kv : obj.asObject())
    if (!allowed.count(kv.first)) c.fail("unknown key '" + path + "." + kv.first + "'");
}

bool getNumber(Ctx& c, const Json& obj, const std::string& path, const char* key, std::optional<double>* out, double lo = -1e300,
               double hi = 1e300) {
  const Json* v = obj.find(key);
  if (!v || v->isNull()) return true;
  if (!v->isNumber()) {
    c.fail(path + "." + key + " must be a number");
    return false;
  }
  if (v->asDouble() < lo || v->asDouble() > hi) {
    c.fail(strf("%s.%s out of range", path.c_str(), key));
    return false;
  }
  *out = v->asDouble();
  return true;
}

bool getInt(Ctx& c, const Json& obj, const std::string& path, const char* key, std::optional<int>* out, int lo = -2000000000, int hi = 2000000000) {
  std::optional<double> d;
  if (!getNumber(c, obj, path, key, &d, lo, hi)) return false;
  if (d) *out = int(std::lround(*d));
  return true;
}

void getString(Ctx& c, const Json& obj, const std::string& path, const char* key, std::string* out) {
  const Json* v = obj.find(key);
  if (!v || v->isNull()) return;
  if (!v->isString()) {
    c.fail(path + "." + key + " must be a string");
    return;
  }
  *out = v->asString();
}

void getBool(Ctx& c, const Json& obj, const std::string& path, const char* key, bool* out) {
  const Json* v = obj.find(key);
  if (!v || v->isNull()) return;
  if (!v->isBool()) {
    c.fail(path + "." + key + " must be a boolean");
    return;
  }
  *out = v->asBool();
}

void getStringArray(Ctx& c, const Json& obj, const std::string& path, const char* key, std::vector<std::string>* out) {
  const Json* v = obj.find(key);
  if (!v || v->isNull()) return;
  if (!v->isArray()) {
    c.fail(path + "." + key + " must be an array of strings");
    return;
  }
  out->clear();
  for (const auto& e : v->asArray()) {
    if (!e.isString()) {
      c.fail(path + "." + key + " must contain strings only");
      return;
    }
    out->push_back(e.asString());
  }
}

void getIntArray(Ctx& c, const Json& obj, const std::string& path, const char* key, std::vector<int>* out) {
  const Json* v = obj.find(key);
  if (!v || v->isNull()) return;
  if (!v->isArray()) {
    c.fail(path + "." + key + " must be an array of integers");
    return;
  }
  out->clear();
  for (const auto& e : v->asArray()) {
    if (!e.isNumber()) {
      c.fail(path + "." + key + " must contain numbers only");
      return;
    }
    out->push_back(e.asInt());
  }
}

void getDoubleArray(Ctx& c, const Json& obj, const std::string& path, const char* key, std::vector<double>* out) {
  const Json* v = obj.find(key);
  if (!v || v->isNull()) return;
  if (!v->isArray()) {
    c.fail(path + "." + key + " must be an array of numbers");
    return;
  }
  out->clear();
  for (const auto& e : v->asArray()) {
    if (!e.isNumber()) {
      c.fail(path + "." + key + " must contain numbers only");
      return;
    }
    out->push_back(e.asDouble());
  }
}

template <typename T>
Json optJson(const std::optional<T>& v) {
  return v ? Json(*v) : Json();
}
template <typename T>
void setOpt(Json& o, const char* key, const std::optional<T>& v) {
  if (v) o[key] = Json(*v);
}
Json strArr(const std::vector<std::string>& v) {
  Json a = Json::array();
  for (const auto& s : v) a.push_back(s);
  return a;
}
Json intArr(const std::vector<int>& v) {
  Json a = Json::array();
  for (int s : v) a.push_back(s);
  return a;
}
Json dblArr(const std::vector<double>& v) {
  Json a = Json::array();
  for (double s : v) a.push_back(s);
  return a;
}

void parseVideo(Ctx& c, const Json& v, QcProfile::Video* out) {
  const std::string p = "video";
  checkKeys(c, v, p,
            {"required", "codecs", "profiles", "maxLevel", "resolutions", "frameRates", "frameRateTolerance", "scanType", "bitDepths",
             "chromaFormats", "bitrateMin", "bitrateMax", "maxGop", "colorPrimaries", "colorTransfer", "colorMatrix", "durationMin",
             "durationMax"});
  if (!c.ok()) return;
  getBool(c, v, p, "required", &out->required);
  getStringArray(c, v, p, "codecs", &out->codecs);
  getStringArray(c, v, p, "profiles", &out->profiles);
  getNumber(c, v, p, "maxLevel", &out->maxLevel, 0, 100);
  if (const Json* r = v.find("resolutions")) {
    if (!r->isArray()) c.fail("video.resolutions must be an array");
    else
      for (const auto& e : r->asArray()) {
        if (!e.isObject()) {
          c.fail("video.resolutions entries must be objects");
          break;
        }
        checkKeys(c, e, "video.resolutions[]", {"width", "height", "minWidth", "maxWidth", "minHeight", "maxHeight"});
        if (e.contains("width") || e.contains("height")) {
          QcProfile::Resolution res;
          res.width = e.get("width", 0);
          res.height = e.get("height", 0);
          if (res.width <= 0 || res.height <= 0) c.fail("video.resolutions entries need positive width and height");
          out->resolutions.push_back(res);
        } else {
          QcProfile::ResolutionRange rr;
          rr.minWidth = e.get("minWidth", 0);
          rr.maxWidth = e.get("maxWidth", 0);
          rr.minHeight = e.get("minHeight", 0);
          rr.maxHeight = e.get("maxHeight", 0);
          if (rr.minWidth < 0 || rr.maxWidth < 0 || rr.minHeight < 0 || rr.maxHeight < 0) c.fail("video.resolutions range values must be >= 0");
          out->resolutionRanges.push_back(rr);
        }
      }
  }
  getDoubleArray(c, v, p, "frameRates", &out->frameRates);
  std::optional<double> tol;
  getNumber(c, v, p, "frameRateTolerance", &tol, 0, 10);
  if (tol) out->frameRateTolerance = *tol;
  getString(c, v, p, "scanType", &out->scanType);
  out->scanType = toLower(out->scanType);
  if (out->scanType != "any" && out->scanType != "progressive" && out->scanType != "interlaced")
    c.fail("video.scanType must be progressive, interlaced or any");
  getIntArray(c, v, p, "bitDepths", &out->bitDepths);
  getStringArray(c, v, p, "chromaFormats", &out->chromaFormats);
  getNumber(c, v, p, "bitrateMin", &out->bitrateMinKbps, 0);
  getNumber(c, v, p, "bitrateMax", &out->bitrateMaxKbps, 0);
  getInt(c, v, p, "maxGop", &out->maxGop, 1);
  getIntArray(c, v, p, "colorPrimaries", &out->colorPrimaries);
  getIntArray(c, v, p, "colorTransfer", &out->colorTransfer);
  getIntArray(c, v, p, "colorMatrix", &out->colorMatrix);
  getNumber(c, v, p, "durationMin", &out->durationMinSec, 0);
  getNumber(c, v, p, "durationMax", &out->durationMaxSec, 0);
}

void parseAudio(Ctx& c, const Json& a, QcProfile::Audio* out) {
  const std::string p = "audio";
  checkKeys(c, a, p, {"required", "codecs", "channels", "sampleRates", "bitDepths", "bitrateMin", "bitrateMax", "loudness", "silence", "clipping"});
  if (!c.ok()) return;
  getBool(c, a, p, "required", &out->required);
  getStringArray(c, a, p, "codecs", &out->codecs);
  getIntArray(c, a, p, "channels", &out->channels);
  getIntArray(c, a, p, "sampleRates", &out->sampleRates);
  getIntArray(c, a, p, "bitDepths", &out->bitDepths);
  getNumber(c, a, p, "bitrateMin", &out->bitrateMinKbps, 0);
  getNumber(c, a, p, "bitrateMax", &out->bitrateMaxKbps, 0);
  if (const Json* l = a.find("loudness")) {
    checkKeys(c, *l, "audio.loudness", {"targetLufs", "toleranceLu", "maxTruePeakDbtp", "maxLra", "maxShortTermLufs", "maxMomentaryLufs"});
    getNumber(c, *l, "audio.loudness", "targetLufs", &out->loudness.targetLufs, -70, 0);
    getNumber(c, *l, "audio.loudness", "toleranceLu", &out->loudness.toleranceLu, 0, 30);
    getNumber(c, *l, "audio.loudness", "maxTruePeakDbtp", &out->loudness.maxTruePeakDbtp, -60, 10);
    getNumber(c, *l, "audio.loudness", "maxLra", &out->loudness.maxLra, 0, 100);
    getNumber(c, *l, "audio.loudness", "maxShortTermLufs", &out->loudness.maxShortTermLufs, -70, 10);
    getNumber(c, *l, "audio.loudness", "maxMomentaryLufs", &out->loudness.maxMomentaryLufs, -70, 10);
  }
  if (const Json* s = a.find("silence")) {
    checkKeys(c, *s, "audio.silence", {"maxDurationSec", "startMaxSec", "endMaxSec"});
    getNumber(c, *s, "audio.silence", "maxDurationSec", &out->silence.maxDurationSec, 0);
    getNumber(c, *s, "audio.silence", "startMaxSec", &out->silence.startMaxSec, 0);
    getNumber(c, *s, "audio.silence", "endMaxSec", &out->silence.endMaxSec, 0);
  }
  if (const Json* cl = a.find("clipping")) {
    checkKeys(c, *cl, "audio.clipping", {"maxCount"});
    getInt(c, *cl, "audio.clipping", "maxCount", &out->clipping.maxCount, 0);
  }
}

void parseDetectors(Ctx& c, const Json& d, QcProfile::Detectors* out) {
  checkKeys(c, d, "detectors", {"black", "freeze", "levels", "letterbox", "aspect"});
  if (!c.ok()) return;
  if (const Json* b = d.find("black")) {
    checkKeys(c, *b, "detectors.black", {"maxDurationSec", "startMaxSec", "endMaxSec", "lumaThreshold"});
    getNumber(c, *b, "detectors.black", "maxDurationSec", &out->black.maxDurationSec, 0);
    getNumber(c, *b, "detectors.black", "startMaxSec", &out->black.startMaxSec, 0);
    getNumber(c, *b, "detectors.black", "endMaxSec", &out->black.endMaxSec, 0);
    getNumber(c, *b, "detectors.black", "lumaThreshold", &out->black.lumaThreshold, 0, 1);
  }
  if (const Json* f = d.find("freeze")) {
    checkKeys(c, *f, "detectors.freeze", {"maxDurationSec"});
    getNumber(c, *f, "detectors.freeze", "maxDurationSec", &out->freeze.maxDurationSec, 0);
  }
  if (const Json* l = d.find("levels")) {
    checkKeys(c, *l, "detectors.levels", {"maxIllegalFraction"});
    getNumber(c, *l, "detectors.levels", "maxIllegalFraction", &out->levels.maxIllegalFraction, 0, 1);
  }
  if (const Json* lb = d.find("letterbox")) {
    checkKeys(c, *lb, "detectors.letterbox", {"allowed"});
    getBool(c, *lb, "detectors.letterbox", "allowed", &out->letterbox.allowed);
  }
  if (const Json* as = d.find("aspect")) {
    checkKeys(c, *as, "detectors.aspect", {"enabled", "minDurationSec", "allowLetterbox", "allowPillarbox"});
    getBool(c, *as, "detectors.aspect", "enabled", &out->aspect.enabled);
    getNumber(c, *as, "detectors.aspect", "minDurationSec", &out->aspect.minDurationSec, 0, 86400);
    getBool(c, *as, "detectors.aspect", "allowLetterbox", &out->aspect.allowLetterbox);
    getBool(c, *as, "detectors.aspect", "allowPillarbox", &out->aspect.allowPillarbox);
  }
}

}  // namespace

Status QcProfile::validateSchema(const Json& j) {
  QcProfile tmp;
  return tmp.fromJson(j);
}

Status QcProfile::fromJson(const Json& j) {
  Ctx c;
  if (!j.isObject()) return Status::Error("profile must be a JSON object");
  checkKeys(c, j, "profile", {"name", "description", "version", "container", "video", "audio", "detectors", "timing", "$schema"});
  if (!c.ok()) return Status::Error(c.err);
  QcProfile p;
  p.sourcePath = sourcePath;
  getString(c, j, "profile", "name", &p.name);
  if (p.name.empty()) c.fail("profile.name is required");
  getString(c, j, "profile", "description", &p.description);
  // version may be a string ("1.2") or a number (2)
  if (const Json* v = j.find("version"); v && v->isNumber()) {
    p.version = strf("%g", v->asDouble());
  } else {
    getString(c, j, "profile", "version", &p.version);
  }
  if (const Json* ct = j.find("container")) {
    checkKeys(c, *ct, "container", {"allowed"});
    getStringArray(c, *ct, "container", "allowed", &p.container.allowed);
  }
  if (const Json* v = j.find("video")) {
    p.hasVideoSection = true;
    parseVideo(c, *v, &p.video);
  }
  if (const Json* a = j.find("audio")) {
    p.hasAudioSection = true;
    parseAudio(c, *a, &p.audio);
  }
  if (const Json* d = j.find("detectors")) parseDetectors(c, *d, &p.detectors);
  if (const Json* t = j.find("timing")) {
    checkKeys(c, *t, "timing", {"avSyncMaxMs", "durationMatchMs"});
    getNumber(c, *t, "timing", "avSyncMaxMs", &p.timing.avSyncMaxMs, 0);
    getNumber(c, *t, "timing", "durationMatchMs", &p.timing.durationMatchMs, 0);
  }
  if (!c.ok()) return Status::Error(c.err);
  Status st = p.validate();
  if (!st.ok()) return st;
  *this = std::move(p);
  return Status::Ok();
}

Status QcProfile::validate() const {
  if (name.empty()) return Status::Error("profile.name is required");
  if (video.bitrateMinKbps && video.bitrateMaxKbps && *video.bitrateMinKbps > *video.bitrateMaxKbps) return Status::Error("video.bitrateMin > bitrateMax");
  if (audio.bitrateMinKbps && audio.bitrateMaxKbps && *audio.bitrateMinKbps > *audio.bitrateMaxKbps) return Status::Error("audio.bitrateMin > bitrateMax");
  if (video.durationMinSec && video.durationMaxSec && *video.durationMinSec > *video.durationMaxSec) return Status::Error("video.durationMin > durationMax");
  for (double f : video.frameRates)
    if (f <= 0) return Status::Error("video.frameRates must be positive");
  for (int b : video.bitDepths)
    if (b < 8 || b > 16) return Status::Error("video.bitDepths must be within 8..16");
  for (int ch : audio.channels)
    if (ch <= 0 || ch > 64) return Status::Error("audio.channels must be within 1..64");
  for (int sr : audio.sampleRates)
    if (sr < 8000 || sr > 384000) return Status::Error("audio.sampleRates must be within 8000..384000");
  for (const auto& r : video.resolutionRanges) {
    if (r.minWidth && r.maxWidth && r.minWidth > r.maxWidth) return Status::Error("video.resolutions range minWidth > maxWidth");
    if (r.minHeight && r.maxHeight && r.minHeight > r.maxHeight) return Status::Error("video.resolutions range minHeight > maxHeight");
  }
  if (audio.loudness.toleranceLu && !audio.loudness.targetLufs) return Status::Error("audio.loudness.toleranceLu requires targetLufs");
  return Status::Ok();
}

Status QcProfile::load(const std::string& path) {
  Json j;
  std::string err;
  if (!Json::parseFile(path, &j, &err)) return Status::Error("cannot parse profile " + path + ": " + err);
  sourcePath = path;
  Status st = fromJson(j);
  if (!st.ok()) return Status::Error(path + ": " + st.message());
  sourcePath = path;
  return Status::Ok();
}

Status QcProfile::save(const std::string& path) const {
  return toJson().writeFile(path, 2) ? Status::Ok() : Status::Error("cannot write " + path);
}

Json QcProfile::toJson() const {
  Json j = Json::object();
  j["name"] = name;
  if (!description.empty()) j["description"] = description;
  if (!version.empty()) j["version"] = version;
  Json ct = Json::object();
  ct["allowed"] = strArr(container.allowed);
  j["container"] = ct;
  if (hasVideoSection || !video.codecs.empty() || !video.resolutions.empty()) {
    Json v = Json::object();
    v["required"] = video.required;
    v["codecs"] = strArr(video.codecs);
    if (!video.profiles.empty()) v["profiles"] = strArr(video.profiles);
    setOpt(v, "maxLevel", video.maxLevel);
    Json res = Json::array();
    for (const auto& r : video.resolutions) res.push_back(Json::object().set("width", r.width).set("height", r.height));
    for (const auto& r : video.resolutionRanges) {
      Json o = Json::object();
      if (r.minWidth) o["minWidth"] = r.minWidth;
      if (r.maxWidth) o["maxWidth"] = r.maxWidth;
      if (r.minHeight) o["minHeight"] = r.minHeight;
      if (r.maxHeight) o["maxHeight"] = r.maxHeight;
      res.push_back(o);
    }
    v["resolutions"] = res;
    v["frameRates"] = dblArr(video.frameRates);
    v["frameRateTolerance"] = video.frameRateTolerance;
    v["scanType"] = video.scanType;
    v["bitDepths"] = intArr(video.bitDepths);
    v["chromaFormats"] = strArr(video.chromaFormats);
    setOpt(v, "bitrateMin", video.bitrateMinKbps);
    setOpt(v, "bitrateMax", video.bitrateMaxKbps);
    setOpt(v, "maxGop", video.maxGop);
    if (!video.colorPrimaries.empty()) v["colorPrimaries"] = intArr(video.colorPrimaries);
    if (!video.colorTransfer.empty()) v["colorTransfer"] = intArr(video.colorTransfer);
    if (!video.colorMatrix.empty()) v["colorMatrix"] = intArr(video.colorMatrix);
    setOpt(v, "durationMin", video.durationMinSec);
    setOpt(v, "durationMax", video.durationMaxSec);
    j["video"] = v;
  }
  if (hasAudioSection || !audio.codecs.empty()) {
    Json a = Json::object();
    a["required"] = audio.required;
    a["codecs"] = strArr(audio.codecs);
    a["channels"] = intArr(audio.channels);
    a["sampleRates"] = intArr(audio.sampleRates);
    if (!audio.bitDepths.empty()) a["bitDepths"] = intArr(audio.bitDepths);
    setOpt(a, "bitrateMin", audio.bitrateMinKbps);
    setOpt(a, "bitrateMax", audio.bitrateMaxKbps);
    Json l = Json::object();
    setOpt(l, "targetLufs", audio.loudness.targetLufs);
    setOpt(l, "toleranceLu", audio.loudness.toleranceLu);
    setOpt(l, "maxTruePeakDbtp", audio.loudness.maxTruePeakDbtp);
    setOpt(l, "maxLra", audio.loudness.maxLra);
    setOpt(l, "maxShortTermLufs", audio.loudness.maxShortTermLufs);
    setOpt(l, "maxMomentaryLufs", audio.loudness.maxMomentaryLufs);
    a["loudness"] = l;
    Json s = Json::object();
    setOpt(s, "maxDurationSec", audio.silence.maxDurationSec);
    setOpt(s, "startMaxSec", audio.silence.startMaxSec);
    setOpt(s, "endMaxSec", audio.silence.endMaxSec);
    a["silence"] = s;
    Json cl = Json::object();
    setOpt(cl, "maxCount", audio.clipping.maxCount);
    a["clipping"] = cl;
    j["audio"] = a;
  }
  Json d = Json::object();
  Json b = Json::object();
  setOpt(b, "maxDurationSec", detectors.black.maxDurationSec);
  setOpt(b, "startMaxSec", detectors.black.startMaxSec);
  setOpt(b, "endMaxSec", detectors.black.endMaxSec);
  setOpt(b, "lumaThreshold", detectors.black.lumaThreshold);
  d["black"] = b;
  Json f = Json::object();
  setOpt(f, "maxDurationSec", detectors.freeze.maxDurationSec);
  d["freeze"] = f;
  Json lv = Json::object();
  setOpt(lv, "maxIllegalFraction", detectors.levels.maxIllegalFraction);
  d["levels"] = lv;
  d["letterbox"] = Json::object().set("allowed", detectors.letterbox.allowed);
  if (!detectors.aspect.isDefault()) {  // omitted when unused so existing profiles serialise unchanged
    Json as = Json::object();
    as["enabled"] = detectors.aspect.enabled;
    setOpt(as, "minDurationSec", detectors.aspect.minDurationSec);
    as["allowLetterbox"] = detectors.aspect.allowLetterbox;
    as["allowPillarbox"] = detectors.aspect.allowPillarbox;
    d["aspect"] = as;
  }
  j["detectors"] = d;
  Json t = Json::object();
  setOpt(t, "avSyncMaxMs", timing.avSyncMaxMs);
  setOpt(t, "durationMatchMs", timing.durationMatchMs);
  j["timing"] = t;
  return j;
}

}  // namespace qc
}  // namespace mats
