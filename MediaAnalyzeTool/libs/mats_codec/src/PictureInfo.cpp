#include "mats/codec/PictureInfo.h"

#include "mats/core/StringUtil.h"

namespace mats {
namespace codec {

const char* fieldStructureName(FieldStructure f) {
  switch (f) {
    case FieldStructure::Frame: return "frame";
    case FieldStructure::TopField: return "top field";
    case FieldStructure::BottomField: return "bottom field";
    case FieldStructure::FieldPair: return "field pair";
  }
  return "unknown";
}

std::string PictureInfo::typeString() const {
  std::string s(1, typeChar());
  if (type == mats::PictureType::Unknown) s = "?";
  std::string deco;
  if (flags & kPicShowExisting) deco = "show-existing";
  else if (flags & kPicKeyFrame) deco = "KEY";
  else if (flags & kPicIntraOnly) deco = "INTRA_ONLY";
  else if (flags & kPicSwitch) deco = "SWITCH";
  else if (flags & kPicIdr) deco = "IDR";
  else if (flags & kPicBla) deco = "BLA";
  else if (flags & kPicCra) deco = "CRA";
  else if (flags & kPicGdr) deco = "GDR";
  else if (flags & kPicRasl) deco = "RASL";
  else if (flags & kPicRadl) deco = "RADL";
  if (!isReference && type != mats::PictureType::I) deco += deco.empty() ? "non-ref" : ", non-ref";
  if (flags & kPicHidden) deco += deco.empty() ? "hidden" : ", hidden";
  if (fieldStructure == FieldStructure::TopField) deco += deco.empty() ? "top" : ", top";
  if (fieldStructure == FieldStructure::BottomField) deco += deco.empty() ? "bottom" : ", bottom";
  if (fieldStructure == FieldStructure::FieldPair) deco += deco.empty() ? "pair" : ", pair";
  if (!deco.empty()) s += " (" + deco + ")";
  return s;
}

Json PictureInfo::toJson() const {
  Json j = Json::object();
  j.set("decode_index", Json(double(decodeIndex)));
  j.set("display_index", Json(double(displayIndex)));
  j.set("poc", pocValid ? Json(poc) : Json());
  j.set("type", std::string(1, typeChar()));
  j.set("type_string", typeString());
  j.set("codec_type", codecTypeName);
  j.set("key_frame", isKeyFrame);
  j.set("irap", isIrap);
  j.set("reference", isReference);
  j.set("shown", isShown);
  j.set("temporal_id", temporalId);
  j.set("field_structure", fieldStructureName(fieldStructure));
  j.set("offset", Json(double(byteOffset)));
  j.set("size", Json(double(sizeBytes)));
  j.set("nal_count", nalCount);
  j.set("slice_count", sliceCount);
  j.set("tile_count", tileCount);
  j.set("width", width);
  j.set("height", height);
  j.set("qp_min", qpMin);
  j.set("qp_max", qpMax);
  j.set("qp_avg", qpAvg);
  j.set("qp", qp);
  if (pts != INT64_MIN) j.set("pts", Json(double(pts)));
  if (dts != INT64_MIN) j.set("dts", Json(double(dts)));
  j.set("has_sei", hasSei);
  j.set("has_pic_timing", hasPicTiming);
  j.set("has_cc_data", hasCcData);
  j.set("cc_pairs", ccPairCount);
  j.set("has_hdr_metadata", hasHdrMetadata);
  j.set("has_recovery_point", hasRecoveryPointSei);
  j.set("parse_errors", parseErrors);
  if (!lastError.empty()) j.set("last_error", lastError);
  j.set("flags", Json(double(flags)));
  return j;
}

}  // namespace codec
}  // namespace mats
