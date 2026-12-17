#include <gtest/gtest.h>

#include <functional>
#include <map>

#include "mats/codec/Av1Parser.h"
#include "mats/codec/H264Parser.h"
#include "mats/codec/HevcParser.h"
#include "mats/codec/Mpeg2VideoParser.h"
#include "mats/codec/Nal.h"
#include "mats/codec/SyntaxTrace.h"
#include "mats/core/BitReader.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) { return readFile(testFile(name), out).ok() && !out->empty(); }

size_t countNodes(const SyntaxElement& e, const std::string& name) {
  size_t n = e.name == name ? 1 : 0;
  for (const auto& c : e.children) n += countNodes(c, name);
  return n;
}

// Checks that leaves are in increasing bit order and inside the unit.
void checkLayout(const SyntaxElement& e, int64_t unitBits, int64_t* lastEnd, std::string* problem) {
  for (const auto& c : e.children) {
    if (!c.isStructure && !c.derived) {
      if (c.bitOffset < *lastEnd && problem->empty()) *problem = "overlap at " + c.name;
      if (c.bitOffset + c.bitLength > unitBits && problem->empty()) *problem = "beyond unit end at " + c.name;
      *lastEnd = c.bitOffset + c.bitLength;
    }
    checkLayout(c, unitBits, lastEnd, problem);
  }
}

struct TraceRun {
  std::vector<SyntaxUnit> units;
  std::vector<SyntaxElement> trees;
  size_t errorUnits = 0;
  std::string firstError;
};

TraceRun traceAll(CodecId codec, StreamFormat format, const std::vector<uint8_t>& es,
                  const std::function<const Av1FrameHeader*(int64_t)>& oracle = nullptr) {
  TraceRun run;
  run.units = scanSyntaxUnits(codec, format, es.data(), es.size());
  SyntaxTracer tracer(codec);
  for (const auto& u : run.units) {
    SyntaxElement root;
    const Av1FrameHeader* fh = oracle ? oracle(u.payloadOffset()) : nullptr;
    Status st = tracer.trace(u, es.data() + u.offset, u.size, &root, fh);
    EXPECT_TRUE(st.ok()) << st.message();
    if (countNodes(root, "error") > 0) {
      if (run.errorUnits == 0) {
        const SyntaxElement* err = root.find("error");
        run.firstError = syntaxUnitSyntaxName(codec, u) + ": " + (err ? err->value : "");
      }
      ++run.errorUnits;
    }
    int64_t lastEnd = 0;
    std::string problem;
    checkLayout(root, int64_t(u.size) * 8, &lastEnd, &problem);
    EXPECT_TRUE(problem.empty()) << syntaxUnitSyntaxName(codec, u) << " unit " << u.index << ": " << problem;
    run.trees.push_back(std::move(root));
  }
  return run;
}

// Last leaf end (bits) of a tree.
int64_t lastLeafEnd(const SyntaxElement& e) {
  int64_t end = 0;
  for (const auto& c : e.children) {
    if (!c.isStructure && !c.derived) end = std::max(end, c.bitOffset + c.bitLength);
    end = std::max(end, lastLeafEnd(c));
  }
  return end;
}

}  // namespace

TEST(SyntaxUnits, H264ScanMatchesFile) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  std::vector<SyntaxUnit> units = scanSyntaxUnits(CodecId::H264, StreamFormat::AnnexB, es.data(), es.size());
  ASSERT_GT(units.size(), 100u);
  // compare with the reference Annex B scanner
  std::vector<NalUnitRef> refs;
  findNalUnits(es.data(), es.size(), &refs);
  ASSERT_EQ(units.size(), refs.size());
  for (size_t i = 0; i < units.size(); ++i) {
    EXPECT_EQ(units[i].payloadOffset(), int64_t(refs[i].offset)) << i;
    EXPECT_EQ(int64_t(units[i].size) - units[i].headerOffset, int64_t(refs[i].size)) << i;
    if (i > 0) {
      EXPECT_LE(units[i - 1].endOffset(), units[i].offset);
    }
  }
  // x264 stream with aud=1: AUD, SPS, PPS, SEI, IDR
  EXPECT_EQ(units[0].type, kH264NalAud);
  EXPECT_EQ(units[1].type, kH264NalSps);
  EXPECT_EQ(units[2].type, kH264NalPps);
  EXPECT_EQ(syntaxUnitSyntaxName(CodecId::H264, units[1]), "seq_parameter_set_rbsp()");
  bool sawIdr = false;
  for (const auto& u : units) {
    if (u.type == kH264NalSliceIdr) {
      sawIdr = true;
      EXPECT_TRUE(u.isVcl);
      EXPECT_EQ(syntaxUnitSyntaxName(CodecId::H264, u), "slice_layer_without_partitioning_rbsp() { IDR }");
      break;
    }
  }
  EXPECT_TRUE(sawIdr);
  // chunked feeding gives identical units
  SyntaxUnitScanner sc(CodecId::H264);
  std::vector<SyntaxUnitScanner::Output> out;
  for (size_t pos = 0; pos < es.size(); pos += 777) sc.feed(es.data() + pos, std::min<size_t>(777, es.size() - pos), &out);
  sc.flush(&out);
  ASSERT_EQ(out.size(), units.size());
  for (size_t i = 0; i < units.size(); ++i) {
    EXPECT_EQ(out[i].unit.offset, units[i].offset);
    EXPECT_EQ(out[i].unit.size, units[i].size);
    EXPECT_EQ(out[i].unit.type, units[i].type);
    if (isSyntaxContextUnit(CodecId::H264, units[i])) {
      ASSERT_EQ(out[i].bytes.size(), size_t(units[i].size));
      EXPECT_TRUE(std::equal(out[i].bytes.begin(), out[i].bytes.end(), es.begin() + std::ptrdiff_t(units[i].offset)));
    }
  }
}

TEST(SyntaxTrace, H264AllUnitsTraceCleanly) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  TraceRun run = traceAll(CodecId::H264, StreamFormat::AnnexB, es);
  EXPECT_EQ(run.errorUnits, 0u) << run.firstError;
  // SPS: values and coverage of the whole unit (rbsp_trailing_bits included)
  const SyntaxElement& sps = run.trees[1];
  ASSERT_NE(sps.find("profile_idc"), nullptr);
  EXPECT_EQ(sps.find("profile_idc")->numeric, 100);
  EXPECT_EQ(sps.find("level_idc")->numeric, 30);
  EXPECT_EQ(sps.find("pic_width_in_mbs_minus1")->numeric, 39);
  ASSERT_NE(sps.find("vui_parameters()"), nullptr);
  EXPECT_EQ(lastLeafEnd(sps), int64_t(run.units[1].size) * 8);
  EXPECT_EQ(sps.find("forbidden_zero_bit")->bitOffset, int64_t(run.units[1].headerOffset) * 8);
  // slice QPs agree with the parser
  H264Parser parser;
  std::vector<int> parsedQp;
  for (const auto& u : run.units) {
    NalUnit nal;
    parseNalUnit(NalCodec::AVC, es.data() + u.payloadOffset(), u.size - u.headerOffset, &nal);
    nal.streamOffset = u.payloadOffset();
    nal.startCodeLen = u.headerOffset;
    parser.feedNal(nal);
  }
  parser.flush();
  H264Picture pic;
  while (parser.popPicture(&pic))
    for (const auto& s : pic.slices) parsedQp.push_back(s.sliceQp);
  std::vector<int> tracedQp;
  for (size_t i = 0; i < run.units.size(); ++i) {
    if (!run.units[i].isVcl) continue;
    const SyntaxElement* q = run.trees[i].find("SliceQPY");
    ASSERT_NE(q, nullptr);
    tracedQp.push_back(int(q->numeric));
    // the slice header ends before the slice data element
    const SyntaxElement* sh = run.trees[i].find("slice_header()");
    ASSERT_NE(sh, nullptr);
    EXPECT_GT(sh->bitLength, 0);
  }
  EXPECT_EQ(tracedQp, parsedQp);
  // SEI: x264 user data unregistered
  bool sawUserData = false;
  for (size_t i = 0; i < run.units.size(); ++i) {
    if (run.units[i].type != kH264NalSei) continue;
    const SyntaxElement* p = run.trees[i].find("user_data_payload_byte");
    if (p && p->value.find("x264") != std::string::npos) sawUserData = true;
  }
  EXPECT_TRUE(sawUserData);
}

TEST(SyntaxTrace, HevcAllUnitsTraceCleanly) {
  std::vector<uint8_t> es;
  if (!loadFile("es_hevc.265", &es)) GTEST_SKIP() << "es_hevc.265 missing";
  TraceRun run = traceAll(CodecId::HEVC, StreamFormat::AnnexB, es);
  EXPECT_EQ(run.errorUnits, 0u) << run.firstError;
  size_t vps = 0, sps = 0, pps = 0, slices = 0;
  HevcParser parser;
  for (const auto& u : run.units) {
    NalUnit nal;
    parseNalUnit(NalCodec::HEVC, es.data() + u.payloadOffset(), u.size - u.headerOffset, &nal);
    nal.streamOffset = u.payloadOffset();
    nal.startCodeLen = u.headerOffset;
    parser.feedNal(nal);
  }
  parser.flush();
  std::vector<int> parsedQp;
  HevcPicture pic;
  while (parser.popPicture(&pic))
    for (const auto& s : pic.slices) parsedQp.push_back(s.sliceQpY);
  std::vector<int> tracedQp;
  for (size_t i = 0; i < run.units.size(); ++i) {
    const SyntaxUnit& u = run.units[i];
    const SyntaxElement& t = run.trees[i];
    if (u.type == kHevcNalVps || u.type == kHevcNalSps || u.type == kHevcNalPps) {
      // parameter sets are traced to the end of the RBSP
      EXPECT_EQ(lastLeafEnd(t), int64_t(u.size) * 8) << syntaxUnitSyntaxName(CodecId::HEVC, u);
      ASSERT_NE(t.find("rbsp_trailing_bits()"), nullptr);
    }
    if (u.type == kHevcNalVps) ++vps;
    if (u.type == kHevcNalSps) {
      ++sps;
      EXPECT_EQ(t.find("pic_width_in_luma_samples")->numeric, 640);
      if (t.find("num_short_term_ref_pic_sets")->numeric > 0) {
        EXPECT_NE(t.find("st_ref_pic_set( 0 )"), nullptr);
      }
      EXPECT_NE(t.find("profile_tier_level( 1, 0 )"), nullptr);
    }
    if (u.type == kHevcNalPps) ++pps;
    if (u.isVcl) {
      ++slices;
      const SyntaxElement* q = t.find("SliceQpY");
      ASSERT_NE(q, nullptr);
      tracedQp.push_back(int(q->numeric));
      const SyntaxElement* ba = t.find("byte_alignment()");
      ASSERT_NE(ba, nullptr);
      // slice data begins byte aligned
      EXPECT_EQ((ba->bitOffset + ba->bitLength) % 8, 0);
      EXPECT_EQ(syntaxUnitSyntaxName(CodecId::HEVC, u).find("slice_segment_layer_rbsp() { "), 0u);
    }
  }
  EXPECT_GE(vps, 1u);
  EXPECT_GE(sps, 1u);
  EXPECT_GE(pps, 1u);
  EXPECT_GT(slices, 50u);
  EXPECT_EQ(tracedQp, parsedQp);
}

TEST(SyntaxTrace, Mpeg2AllUnitsTraceCleanly) {
  std::vector<uint8_t> es;
  if (!loadFile("es_mpeg2.m2v", &es)) GTEST_SKIP() << "es_mpeg2.m2v missing";
  TraceRun run = traceAll(CodecId::MPEG2Video, StreamFormat::MpegVideoEs, es);
  EXPECT_EQ(run.errorUnits, 0u) << run.firstError;
  ASSERT_GT(run.units.size(), 10u);
  EXPECT_EQ(run.units[0].type, 0xB3);
  EXPECT_EQ(run.trees[0].find("horizontal_size_value")->numeric, 640);
  EXPECT_EQ(run.trees[0].find("vertical_size_value")->numeric, 360);
  bool sawPce = false, sawSlice = false, sawGop = false;
  for (size_t i = 0; i < run.units.size(); ++i) {
    const SyntaxUnit& u = run.units[i];
    if (u.type == 0xB5 && u.subType == kMpeg2ExtPictureCoding) {
      sawPce = true;
      EXPECT_EQ(syntaxUnitSyntaxName(CodecId::MPEG2Video, u), "picture_coding_extension()");
      EXPECT_NE(run.trees[i].find("picture_structure"), nullptr);
    }
    if (u.type == 0xB8) {
      sawGop = true;
      EXPECT_NE(run.trees[i].find("closed_gop"), nullptr);
    }
    if (u.isVcl) {
      sawSlice = true;
      const SyntaxElement* q = run.trees[i].find("quantiser_scale_code");
      ASSERT_NE(q, nullptr);
      EXPECT_GE(q->numeric, 1);
    }
  }
  EXPECT_TRUE(sawPce && sawSlice && sawGop);
}

namespace {
void av1Run(const char* file, StreamFormat fmt) {
  std::vector<uint8_t> es;
  if (!loadFile(file, &es)) GTEST_SKIP() << file << " missing";
  Av1Parser parser;
  parser.feed(es.data(), es.size());
  parser.flush();
  std::map<int64_t, Av1FrameHeader> headers;
  Av1Picture pic;
  while (parser.popPicture(&pic)) headers[pic.frameHeaderOffset] = pic.frameHeader;
  ASSERT_GT(headers.size(), 10u);
  auto oracle = [&](int64_t off) -> const Av1FrameHeader* {
    auto it = headers.find(off);
    return it != headers.end() ? &it->second : nullptr;
  };
  TraceRun run = traceAll(CodecId::AV1, fmt, es, oracle);
  EXPECT_EQ(run.errorUnits, 0u) << run.firstError;
  size_t frames = 0, seq = 0, td = 0;
  for (size_t i = 0; i < run.units.size(); ++i) {
    const SyntaxUnit& u = run.units[i];
    if (u.kind != SyntaxUnitKind::Av1Obu) continue;
    if (u.type == kAv1ObuSequenceHeader) {
      ++seq;
      EXPECT_NE(run.trees[i].find("color_config()"), nullptr);
      EXPECT_NE(run.trees[i].find("trailing_one_bit"), nullptr);
    }
    if (u.type == kAv1ObuTemporalDelimiter) ++td;
    if (u.type == kAv1ObuFrame || u.type == kAv1ObuFrameHeader) {
      ++frames;
      const Av1FrameHeader* fh = oracle(u.payloadOffset());
      ASSERT_NE(fh, nullptr) << "no parsed frame header at " << u.payloadOffset();
      if (!fh->showExistingFrame) {
        const SyntaxElement* q = run.trees[i].find("base_q_idx");
        ASSERT_NE(q, nullptr);
        EXPECT_EQ(q->numeric, fh->quantization.baseQIdx);
        const SyntaxElement* tg = run.trees[i].find("tile_group_obu()");
        if (u.type == kAv1ObuFrame) {
          EXPECT_NE(tg, nullptr);
        }
      }
    }
  }
  EXPECT_GE(seq, 1u);
  EXPECT_GT(td, 10u);
  EXPECT_EQ(frames, headers.size());
}
}  // namespace

TEST(SyntaxTrace, Av1ObuTraceCleanly) { av1Run("es_av1.obu", StreamFormat::Av1LowOverhead); }
TEST(SyntaxTrace, Av1IvfTraceCleanly) { av1Run("es_av1.ivf", StreamFormat::Ivf); }

TEST(SyntaxTrace, EmulationPreventionBitOffsets) {
  // H.264 SPS-like unit whose payload contains 00 00 03: offsets after the EP byte are shifted by 8 bits.
  // nal header 0x67, then u(8)=0, u(8)=0, [EP 03], u(8)=1 ...
  std::vector<uint8_t> unit = {0x00, 0x00, 0x00, 0x01, 0x67, 0x00, 0x00, 0x03, 0x01, 0x80};
  SyntaxUnit u;
  u.kind = SyntaxUnitKind::NalUnit;
  u.offset = 0;
  u.size = uint32_t(unit.size());
  u.headerOffset = 4;
  u.type = kH264NalSps;
  SyntaxTracer t(CodecId::H264);
  SyntaxElement root;
  ASSERT_TRUE(t.trace(u, unit.data(), unit.size(), &root).ok());
  const SyntaxElement* profile = root.find("profile_idc");
  ASSERT_NE(profile, nullptr);
  EXPECT_EQ(profile->bitOffset, 40);  // after 4 byte start code + 1 byte NAL header
  EXPECT_EQ(profile->bitLength, 8);
  const SyntaxElement* level = root.find("level_idc");
  ASSERT_NE(level, nullptr);
  EXPECT_EQ(level->numeric, 1);
  EXPECT_EQ(level->bitOffset, 64);  // byte 8 (EP byte at 7 skipped)
  // JSON export carries offsets
  Json j = root.toJson();
  EXPECT_EQ(j["name"].asString(), "seq_parameter_set_rbsp()");
  EXPECT_TRUE(j["children"].isArray());
}

TEST(SyntaxUnits, Av1AnnexBSynthetic) {
  // temporal_unit( 7 ) { frame_unit( 6 ) { obu_length 4 { TD OBU without size field, 3 padding bytes ... } } }
  // TD OBU header: type 2 -> 0x10; obu_length=1. Padding OBU type 15 -> 0x78 + 2 bytes.
  std::vector<uint8_t> es = {0x07, 0x06, 0x01, 0x10, 0x03, 0x78, 0xAA, 0xBB};
  std::vector<SyntaxUnit> units = scanSyntaxUnits(CodecId::AV1, StreamFormat::Av1AnnexB, es.data(), es.size());
  ASSERT_EQ(units.size(), 4u);
  EXPECT_EQ(units[0].kind, SyntaxUnitKind::Av1TemporalUnitSize);
  EXPECT_EQ(units[1].kind, SyntaxUnitKind::Av1FrameUnitSize);
  EXPECT_EQ(units[2].kind, SyntaxUnitKind::Av1Obu);
  EXPECT_EQ(units[2].type, kAv1ObuTemporalDelimiter);
  EXPECT_EQ(units[2].offset, 2);
  EXPECT_EQ(units[2].size, 2u);
  EXPECT_EQ(units[2].headerOffset, 1);
  EXPECT_EQ(units[3].type, kAv1ObuPadding);
  EXPECT_EQ(units[3].size, 4u);
  SyntaxTracer t(CodecId::AV1);
  SyntaxElement root;
  ASSERT_TRUE(t.trace(units[3], es.data() + units[3].offset, units[3].size, &root).ok());
  EXPECT_EQ(root.find("obu_length")->numeric, 3);
  EXPECT_EQ(root.find("obu_type")->numeric, kAv1ObuPadding);
}
