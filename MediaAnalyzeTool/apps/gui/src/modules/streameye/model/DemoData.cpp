#include "modules/streameye/model/DemoData.h"

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <algorithm>
#include <cmath>

#include "modules/streameye/model/StreamEyeModel.h"

namespace mats::gui::se {

namespace {

constexpr int kWidth = 3840;
constexpr int kHeight = 2160;
constexpr int kCtu = 64;
constexpr int kCtuCols = (kWidth + kCtu - 1) / kCtu;   // 60
constexpr int kCtuRows = (kHeight + kCtu - 1) / kCtu;  // 34
constexpr int kPictures = 300;
constexpr double kFps = 30.0;
constexpr int kIntraPeriod = 80;                       // display distance of I pictures (multiple of the mini-GOP)
constexpr int kSlicesPerPicture = 4;

quint32 hash3(quint32 a, quint32 b, quint32 c) {
  quint32 h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
  h ^= h >> 15;
  h *= 0x2C1B3C6Du;
  h ^= h >> 12;
  h *= 0x297A2D39u;
  h ^= h >> 15;
  return h;
}
double unit(quint32 h) { return double(h & 0xFFFFFF) / double(0x1000000); }

// --------------------------------------------------------------------------------------------- scene

struct SceneObject {
  QPointF centre;
  QPointF radius;
  QPointF velocity;   // px per display frame
  QColor body;
  QColor belly;
};

QVector<SceneObject> sceneObjects(int display) {
  const double t = double(display);
  QVector<SceneObject> objs;
  objs.append({QPointF(1250 + 2.6 * t, 1330 + 40 * std::sin(t * 0.21)), QPointF(250, 470), QPointF(2.6, 40 * 0.21 * std::cos(t * 0.21)),
               QColor(0xc8, 0x6a, 0x3a), QColor(0xf0, 0xd8, 0xb0)});
  objs.append({QPointF(2350 - 1.4 * t, 1250), QPointF(430, 640), QPointF(-1.4, 0.0), QColor(0x8a, 0x70, 0x5a), QColor(0xd8, 0xc8, 0xb0)});
  objs.append({QPointF(3150 + 30 * std::sin(t * 0.05), 1480), QPointF(300, 380), QPointF(30 * 0.05 * std::cos(t * 0.05), 0.0),
               QColor(0x6a, 0x64, 0x9a), QColor(0xb8, 0xb0, 0xd8)});
  return objs;
}

// 0 outside, 1 inside; edge = |d - 1| small near the outline.
double ellipseDistance(const SceneObject& o, const QPointF& p) {
  const double dx = (p.x() - o.centre.x()) / o.radius.x();
  const double dy = (p.y() - o.centre.y()) / o.radius.y();
  return std::sqrt(dx * dx + dy * dy);
}

void paintScene(QPainter& p, int display, double scale) {
  p.save();
  p.scale(scale, scale);
  p.setRenderHint(QPainter::Antialiasing, true);
  // sky
  QLinearGradient sky(0, 0, 0, 1000);
  sky.setColorAt(0, QColor(0x6f, 0x9c, 0xd8));
  sky.setColorAt(1, QColor(0xc8, 0xdc, 0xf0));
  p.fillRect(QRectF(0, 0, kWidth, 1000), sky);
  // distant hills / tree
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(0x7a, 0x9a, 0x6a));
  QPainterPath hills;
  hills.moveTo(0, 1000);
  for (int x = 0; x <= kWidth; x += 160) hills.lineTo(x, 860 + 60 * std::sin(x * 0.0021) + 30 * std::sin(x * 0.007));
  hills.lineTo(kWidth, 1000);
  hills.closeSubpath();
  p.drawPath(hills);
  p.setBrush(QColor(0x3a, 0x5a, 0x7a, 160));
  p.drawEllipse(QPointF(3550, 560), 260, 330);
  // ground + grass
  QLinearGradient ground(0, 1000, 0, kHeight);
  ground.setColorAt(0, QColor(0x5e, 0x8c, 0x3a));
  ground.setColorAt(0.55, QColor(0x8a, 0x74, 0x50));
  ground.setColorAt(1, QColor(0x6a, 0x58, 0x3c));
  p.fillRect(QRectF(0, 1000, kWidth, kHeight - 1000), ground);
  p.setPen(QPen(QColor(0x4c, 0x80, 0x2c), 10));
  for (int i = 0; i < 260; ++i) {
    const quint32 h = hash3(quint32(i), 7, 11);
    const double x = unit(h) * kWidth + std::sin(display * 0.08 + i) * 6.0;
    const double y = 1000 + unit(h >> 3) * 380;
    p.drawLine(QPointF(x, y + 160), QPointF(x + (unit(h >> 7) - 0.5) * 60, y));
  }
  // tree trunk at the left
  QLinearGradient trunk(0, 0, 700, 0);
  trunk.setColorAt(0, QColor(0x8a, 0x78, 0x5c));
  trunk.setColorAt(1, QColor(0xc8, 0xb8, 0x98));
  p.setPen(Qt::NoPen);
  p.setBrush(trunk);
  QPainterPath tp;
  tp.moveTo(0, 0);
  tp.cubicTo(500, 600, 300, 1500, 620, kHeight);
  tp.lineTo(0, kHeight);
  tp.closeSubpath();
  p.drawPath(tp);
  // characters
  for (const SceneObject& o : sceneObjects(display)) {
    QRadialGradient g(o.centre - QPointF(o.radius.x() * 0.3, o.radius.y() * 0.3), o.radius.y() * 1.2);
    g.setColorAt(0, o.body.lighter(130));
    g.setColorAt(1, o.body.darker(130));
    p.setBrush(g);
    p.drawEllipse(o.centre, o.radius.x(), o.radius.y());
    p.setBrush(o.belly);
    p.drawEllipse(o.centre + QPointF(0, o.radius.y() * 0.25), o.radius.x() * 0.55, o.radius.y() * 0.5);
    const QPointF head = o.centre - QPointF(0, o.radius.y() * 0.62);
    p.setBrush(o.body);
    p.drawEllipse(head, o.radius.x() * 0.62, o.radius.x() * 0.55);
    p.setBrush(Qt::white);
    p.drawEllipse(head + QPointF(-o.radius.x() * 0.22, -10), 42, 48);
    p.drawEllipse(head + QPointF(o.radius.x() * 0.22, -10), 42, 48);
    p.setBrush(QColor(0x20, 0x20, 0x30));
    p.drawEllipse(head + QPointF(-o.radius.x() * 0.18, -4), 18, 22);
    p.drawEllipse(head + QPointF(o.radius.x() * 0.26, -4), 18, 22);
  }
  p.restore();
}

// --------------------------------------------------------------------------------------------- GOP

struct GopPicture {
  int display = 0;
  char type = 'P';
  int tid = 0;
  bool reference = true;
};

QVector<GopPicture> buildGop() {
  QVector<GopPicture> out;
  out.append({0, 'I', 0, true});
  for (int d = 0; d + 4 < kPictures; d += 4) {
    const int anchor = d + 4;
    out.append({anchor, anchor % kIntraPeriod == 0 ? 'I' : 'P', 0, true});
    out.append({d + 2, 'B', 1, true});
    out.append({d + 1, 'B', 2, false});
    out.append({d + 3, 'B', 2, false});
  }
  // tail (display positions beyond the last complete mini-GOP)
  int maxDisp = 0;
  for (const GopPicture& g : out) maxDisp = qMax(maxDisp, g.display);
  for (int d = maxDisp + 1; d < kPictures; ++d) out.append({d, 'P', 0, true});
  return out;
}

// --------------------------------------------------------------------------------------------- syntax trees

class TreeBuilder {
 public:
  explicit TreeBuilder(TreeNode* root, qint64 startBit) : pos_(startBit) { stack_.append(root); }
  void u(const QString& name, int bits, qint64 value, const QString& text = QString()) {
    TreeNode n(name, text.isEmpty() ? QString::number(value) : QStringLiteral("%1 (%2)").arg(value).arg(text));
    n.bitOffset = pos_;
    n.bitLength = bits;
    pos_ += bits;
    stack_.last()->children.append(n);
  }
  void ue(const QString& name, qint64 value, const QString& text = QString()) {
    int len = 1;
    qint64 v = value + 1;
    while (v > 1) {
      v >>= 1;
      len += 2;
    }
    u(name, len, value, text);
  }
  void se(const QString& name, qint64 value) {
    ue(name, value <= 0 ? -2 * value : 2 * value - 1);
    stack_.last()->children.last().value = QString::number(value);
  }
  void begin(const QString& name) {
    TreeNode n(name, QString(), true);
    n.bitOffset = pos_;
    stack_.last()->children.append(n);
    stack_.append(&stack_.last()->children.last());
  }
  void end() {
    TreeNode* n = stack_.takeLast();
    n->bitLength = pos_ - n->bitOffset;
  }
  qint64 pos() const { return pos_; }

 private:
  qint64 pos_ = 0;
  QVector<TreeNode*> stack_;
};

const char* nalName(int type) {
  switch (type) {
    case 0: return "TRAIL_N";
    case 1: return "TRAIL_R";
    case 19: return "IDR_W_RADL";
    case 21: return "CRA_NUT";
    case 32: return "VPS_NUT";
    case 33: return "SPS_NUT";
    case 34: return "PPS_NUT";
    case 39: return "PREFIX_SEI_NUT";
    default: return "?";
  }
}

struct DemoUnit {
  SyntaxUnitEntry entry;
  int nalType = 0;
  int picture = -1;
};

// --------------------------------------------------------------------------------------------- lazy source

class DemoSource : public LazySource {
 public:
  QVector<PictureEntry> pictures;
  QVector<DemoUnit> units;
  QVector<int> decodeOfDisplay;

  bool syntaxTree(int unitIndex, TreeNode* out, QString* error) const override;
  bool blockInfo(int picture, const PictureBlocks& blocks, const QPoint& pos, TreeNode* out) const override;
  std::shared_ptr<const PictureBlocks> blocks(int picture) const override;
  QImage image(int picture) const override;
  QImage thumbnail(int picture) const override;

 private:
  void splitCu(PictureBlocks& pb, const PictureEntry& pic, const QVector<SceneObject>& objs, int x, int y, int size, int depth, int ctuAddr,
               double& weightSum) const;
};

bool DemoSource::syntaxTree(int unitIndex, TreeNode* out, QString* error) const {
  if (unitIndex < 0 || unitIndex >= int(units.size())) {
    if (error) *error = QStringLiteral("no such unit");
    return false;
  }
  const DemoUnit& du = units[unitIndex];
  TreeNode root(du.entry.name, QString(), true);
  root.bitOffset = 0;
  root.bitLength = du.entry.size * 8;
  TreeBuilder b(&root, 0);
  b.u(QStringLiteral("zero_byte"), 8, 0);
  b.u(QStringLiteral("start_code_prefix_one_3bytes"), 24, 1);
  b.begin(QStringLiteral("nal_unit_header()"));
  b.u(QStringLiteral("forbidden_zero_bit"), 1, 0);
  b.u(QStringLiteral("nal_unit_type"), 6, du.nalType, QLatin1String(nalName(du.nalType)));
  b.u(QStringLiteral("nuh_layer_id"), 6, 0);
  b.u(QStringLiteral("nuh_temporal_id_plus1"), 3, du.entry.temporalId + 1);
  b.end();
  auto ptl = [&b]() {
    b.begin(QStringLiteral("profile_tier_level( 1, 0 )"));
    b.u(QStringLiteral("general_profile_space"), 2, 0);
    b.u(QStringLiteral("general_tier_flag"), 1, 0, QStringLiteral("Main"));
    b.u(QStringLiteral("general_profile_idc"), 5, 1, QStringLiteral("Main"));
    b.u(QStringLiteral("general_profile_compatibility_flags"), 32, 0x60000000, QStringLiteral("Main; Main 10"));
    b.u(QStringLiteral("general_progressive_source_flag"), 1, 1);
    b.u(QStringLiteral("general_interlaced_source_flag"), 1, 0);
    b.u(QStringLiteral("general_non_packed_constraint_flag"), 1, 0);
    b.u(QStringLiteral("general_frame_only_constraint_flag"), 1, 1);
    b.u(QStringLiteral("general_reserved_zero_43bits"), 43, 0);
    b.u(QStringLiteral("general_inbld_flag"), 1, 0);
    b.u(QStringLiteral("general_level_idc"), 8, 150, QStringLiteral("level 5.0"));
    b.end();
  };
  switch (du.nalType) {
    case 32:
      b.u(QStringLiteral("vps_video_parameter_set_id"), 4, 0);
      b.u(QStringLiteral("vps_base_layer_internal_flag"), 1, 1);
      b.u(QStringLiteral("vps_base_layer_available_flag"), 1, 1);
      b.u(QStringLiteral("vps_max_layers_minus1"), 6, 0);
      b.u(QStringLiteral("vps_max_sub_layers_minus1"), 3, 2);
      b.u(QStringLiteral("vps_temporal_id_nesting_flag"), 1, 0);
      b.u(QStringLiteral("vps_reserved_0xffff_16bits"), 16, 0xFFFF);
      ptl();
      b.u(QStringLiteral("vps_sub_layer_ordering_info_present_flag"), 1, 0);
      b.ue(QStringLiteral("vps_max_dec_pic_buffering_minus1[ 2 ]"), 5);
      b.ue(QStringLiteral("vps_max_num_reorder_pics[ 2 ]"), 2);
      b.ue(QStringLiteral("vps_max_latency_increase_plus1[ 2 ]"), 0);
      b.u(QStringLiteral("vps_max_layer_id"), 6, 0);
      b.ue(QStringLiteral("vps_num_layer_sets_minus1"), 0);
      b.u(QStringLiteral("vps_timing_info_present_flag"), 1, 0);
      b.u(QStringLiteral("vps_extension_flag"), 1, 0);
      break;
    case 33:
      b.u(QStringLiteral("sps_video_parameter_set_id"), 4, 0);
      b.u(QStringLiteral("sps_max_sub_layers_minus1"), 3, 2);
      b.u(QStringLiteral("sps_temporal_id_nesting_flag"), 1, 0);
      ptl();
      b.ue(QStringLiteral("sps_seq_parameter_set_id"), 0);
      b.ue(QStringLiteral("chroma_format_idc"), 1, QStringLiteral("4:2:0"));
      b.ue(QStringLiteral("pic_width_in_luma_samples"), kWidth);
      b.ue(QStringLiteral("pic_height_in_luma_samples"), kHeight);
      b.u(QStringLiteral("conformance_window_flag"), 1, 0);
      b.ue(QStringLiteral("bit_depth_luma_minus8"), 0);
      b.ue(QStringLiteral("bit_depth_chroma_minus8"), 0);
      b.ue(QStringLiteral("log2_max_pic_order_cnt_lsb_minus4"), 4);
      b.u(QStringLiteral("sps_sub_layer_ordering_info_present_flag"), 1, 0);
      b.ue(QStringLiteral("sps_max_dec_pic_buffering_minus1[ 2 ]"), 5);
      b.ue(QStringLiteral("sps_max_num_reorder_pics[ 2 ]"), 2);
      b.ue(QStringLiteral("sps_max_latency_increase_plus1[ 2 ]"), 0);
      b.ue(QStringLiteral("log2_min_luma_coding_block_size_minus3"), 0);
      b.ue(QStringLiteral("log2_diff_max_min_luma_coding_block_size"), 3, QStringLiteral("CTB 64x64"));
      b.ue(QStringLiteral("log2_min_luma_transform_block_size_minus2"), 0);
      b.ue(QStringLiteral("log2_diff_max_min_luma_transform_block_size"), 3);
      b.ue(QStringLiteral("max_transform_hierarchy_depth_inter"), 1);
      b.ue(QStringLiteral("max_transform_hierarchy_depth_intra"), 1);
      b.u(QStringLiteral("scaling_list_enabled_flag"), 1, 0);
      b.u(QStringLiteral("amp_enabled_flag"), 1, 1);
      b.u(QStringLiteral("sample_adaptive_offset_enabled_flag"), 1, 1);
      b.u(QStringLiteral("pcm_enabled_flag"), 1, 0);
      b.ue(QStringLiteral("num_short_term_ref_pic_sets"), 0);
      b.u(QStringLiteral("long_term_ref_pics_present_flag"), 1, 0);
      b.u(QStringLiteral("sps_temporal_mvp_enabled_flag"), 1, 1);
      b.u(QStringLiteral("strong_intra_smoothing_enabled_flag"), 1, 1);
      b.u(QStringLiteral("vui_parameters_present_flag"), 1, 1);
      b.begin(QStringLiteral("vui_parameters()"));
      b.u(QStringLiteral("aspect_ratio_info_present_flag"), 1, 1);
      b.u(QStringLiteral("aspect_ratio_idc"), 8, 1, QStringLiteral("1:1"));
      b.u(QStringLiteral("overscan_info_present_flag"), 1, 0);
      b.u(QStringLiteral("video_signal_type_present_flag"), 1, 0);
      b.u(QStringLiteral("chroma_loc_info_present_flag"), 1, 0);
      b.u(QStringLiteral("vui_timing_info_present_flag"), 1, 1);
      b.u(QStringLiteral("vui_num_units_in_tick"), 32, 1);
      b.u(QStringLiteral("vui_time_scale"), 32, 30, QStringLiteral("30 fps"));
      b.u(QStringLiteral("vui_hrd_parameters_present_flag"), 1, 0);
      b.end();
      b.u(QStringLiteral("sps_extension_present_flag"), 1, 0);
      break;
    case 34:
      b.ue(QStringLiteral("pps_pic_parameter_set_id"), 0);
      b.ue(QStringLiteral("pps_seq_parameter_set_id"), 0);
      b.u(QStringLiteral("dependent_slice_segments_enabled_flag"), 1, 0);
      b.u(QStringLiteral("output_flag_present_flag"), 1, 0);
      b.u(QStringLiteral("num_extra_slice_header_bits"), 3, 0);
      b.u(QStringLiteral("sign_data_hiding_enabled_flag"), 1, 1);
      b.u(QStringLiteral("cabac_init_present_flag"), 1, 0);
      b.ue(QStringLiteral("num_ref_idx_l0_default_active_minus1"), 1);
      b.ue(QStringLiteral("num_ref_idx_l1_default_active_minus1"), 1);
      b.se(QStringLiteral("init_qp_minus26"), 0);
      b.u(QStringLiteral("constrained_intra_pred_flag"), 1, 0);
      b.u(QStringLiteral("transform_skip_enabled_flag"), 1, 0);
      b.u(QStringLiteral("cu_qp_delta_enabled_flag"), 1, 1);
      b.ue(QStringLiteral("diff_cu_qp_delta_depth"), 1);
      b.se(QStringLiteral("pps_cb_qp_offset"), 0);
      b.se(QStringLiteral("pps_cr_qp_offset"), 0);
      b.u(QStringLiteral("pps_slice_chroma_qp_offsets_present_flag"), 1, 0);
      b.u(QStringLiteral("weighted_pred_flag"), 1, 0);
      b.u(QStringLiteral("weighted_bipred_flag"), 1, 0);
      b.u(QStringLiteral("transquant_bypass_enabled_flag"), 1, 0);
      b.u(QStringLiteral("tiles_enabled_flag"), 1, 0);
      b.u(QStringLiteral("entropy_coding_sync_enabled_flag"), 1, 1);
      b.u(QStringLiteral("pps_loop_filter_across_slices_enabled_flag"), 1, 1);
      b.u(QStringLiteral("deblocking_filter_control_present_flag"), 1, 0);
      b.u(QStringLiteral("pps_scaling_list_data_present_flag"), 1, 0);
      b.u(QStringLiteral("lists_modification_present_flag"), 1, 0);
      b.ue(QStringLiteral("log2_parallel_merge_level_minus2"), 0);
      b.u(QStringLiteral("slice_segment_header_extension_present_flag"), 1, 0);
      b.u(QStringLiteral("pps_extension_present_flag"), 1, 0);
      break;
    case 39:
      b.begin(QStringLiteral("sei_message() { user_data_unregistered }"));
      b.u(QStringLiteral("last_payload_type_byte"), 8, 5);
      b.u(QStringLiteral("last_payload_size_byte"), 8, 255);
      b.u(QStringLiteral("uuid_iso_iec_11578"), 128, 0, QStringLiteral("2c a2 de 09 b5 17 47 db"));
      b.u(QStringLiteral("user_data_payload_byte[ ]"), 8 * 160, 0, QStringLiteral("x265 (demo) - H.265/HEVC codec - options: ctu=64 bframes=3 b-pyramid"));
      b.end();
      break;
    default: {
      const PictureEntry& pic = pictures[du.picture];
      b.begin(QStringLiteral("slice_segment_header()"));
      b.u(QStringLiteral("first_slice_segment_in_pic_flag"), 1, du.entry.offset == pic.offset || du.nalType == 19 || du.nalType == 21 ? 1 : 0, QStringLiteral("true"));
      if (du.nalType >= 16) b.u(QStringLiteral("no_output_of_prior_pics_flag"), 1, 0);
      b.ue(QStringLiteral("slice_pic_parameter_set_id"), 0);
      const int sliceType = pic.type == 'I' ? 2 : pic.type == 'P' ? 1 : 0;
      static const char* st[] = {"B slice", "P slice", "I slice"};
      b.ue(QStringLiteral("slice_type"), sliceType, QLatin1String(st[sliceType]));
      if (du.nalType != 19) {
        b.u(QStringLiteral("slice_pic_order_cnt_lsb"), 8, pic.poc & 0xFF);
        b.u(QStringLiteral("short_term_ref_pic_set_sps_flag"), 1, 0, QStringLiteral("false"));
        b.begin(QStringLiteral("short_term_ref_pic_set( 0 )"));
        b.begin(QStringLiteral("if( !inter_ref_pic_set_prediction_flag )"));
        int neg = 0, posv = 0;
        for (int r : pic.refs0)
          if (r >= 0 && pictures[r].poc < pic.poc) ++neg;
        for (int r : pic.refs1)
          if (r >= 0 && pictures[r].poc > pic.poc) ++posv;
        b.ue(QStringLiteral("num_negative_pics"), neg);
        b.ue(QStringLiteral("num_positive_pics"), posv);
        for (int i = 0; i < neg; ++i) {
          b.ue(QStringLiteral("delta_poc_s0_minus1[ %1 ]").arg(i), i);
          b.u(QStringLiteral("used_by_curr_pic_s0_flag[ %1 ]").arg(i), 1, 1);
        }
        for (int i = 0; i < posv; ++i) {
          b.ue(QStringLiteral("delta_poc_s1_minus1[ %1 ]").arg(i), i);
          b.u(QStringLiteral("used_by_curr_pic_s1_flag[ %1 ]").arg(i), 1, 1);
        }
        b.end();
        b.end();
        b.u(QStringLiteral("slice_temporal_mvp_enabled_flag"), 1, 1, QStringLiteral("true"));
      }
      b.u(QStringLiteral("slice_sao_luma_flag"), 1, 1, QStringLiteral("enabled"));
      b.u(QStringLiteral("slice_sao_chroma_flag"), 1, 1, QStringLiteral("enabled"));
      if (sliceType != 2) {
        b.u(QStringLiteral("num_ref_idx_active_override_flag"), 1, 1, QStringLiteral("true"));
        b.ue(QStringLiteral("num_ref_idx_l0_active_minus1"), qMax(0, int(pic.refs0.size()) - 1), QString::number(pic.refs0.size()));
        if (sliceType == 0) {
          b.ue(QStringLiteral("num_ref_idx_l1_active_minus1"), qMax(0, int(pic.refs1.size()) - 1), QString::number(pic.refs1.size()));
          b.u(QStringLiteral("mvd_l1_zero_flag"), 1, 0, QStringLiteral("false"));
          b.u(QStringLiteral("collocated_from_l0_flag"), 1, 0, QStringLiteral("false"));
        }
        b.ue(QStringLiteral("collocated_ref_idx"), 0);
        b.ue(QStringLiteral("five_minus_max_num_merge_cand"), 3, QStringLiteral("2"));
      }
      b.se(QStringLiteral("slice_qp_delta"), qint64(std::llround(pic.qp)) - 26);
      b.u(QStringLiteral("slice_loop_filter_across_slices_enabled_flag"), 1, 1);
      b.ue(QStringLiteral("num_entry_point_offsets"), 7);
      b.ue(QStringLiteral("offset_len_minus1"), 15);
      b.u(QStringLiteral("byte_alignment()"), 8 - int(b.pos() % 8 == 0 ? 8 : b.pos() % 8), 1);
      b.end();
      TreeNode data(QStringLiteral("slice_segment_data()"), QStringLiteral("not traced (demo; see Block Info)"), true);
      data.bitOffset = b.pos();
      data.bitLength = du.entry.size * 8 - b.pos();
      data.derived = true;
      root.children.append(data);
      break;
    }
  }
  *out = root;
  return true;
}

void DemoSource::splitCu(PictureBlocks& pb, const PictureEntry& pic, const QVector<SceneObject>& objs, int x, int y, int size, int depth,
                         int ctuAddr, double& weightSum) const {
  if (x >= kWidth || y >= kHeight) return;
  const QPointF c(x + size / 2.0, y + size / 2.0);
  double edge = 1e9;
  int inside = -1;
  for (int i = 0; i < int(objs.size()); ++i) {
    const double d = ellipseDistance(objs[i], c);
    edge = qMin(edge, std::abs(d - 1.0) * qMin(objs[i].radius.x(), objs[i].radius.y()));
    if (d < 1.0 && inside < 0) inside = i;
  }
  const bool sky = c.y() < 950;
  double complexity = sky ? 0.05 : 0.35;
  if (inside >= 0) complexity = 0.75;
  if (edge < size * 0.9) complexity = 0.97;
  if (pic.type == 'I') complexity = qMin(1.0, complexity + 0.25);
  if (pic.type == 'B' && !pic.isReference()) complexity *= 0.8;
  const quint32 h = hash3(quint32(pic.decodeIndex), quint32(x * 7 + y), quint32(size));
  const bool partial = x + size > kWidth || y + size > kHeight;
  if (size > 8 && (partial || unit(h) < complexity * (size == 64 ? 1.0 : size == 32 ? 0.8 : 0.55))) {
    const int hs = size / 2;
    splitCu(pb, pic, objs, x, y, hs, depth + 1, ctuAddr, weightSum);
    splitCu(pb, pic, objs, x + hs, y, hs, depth + 1, ctuAddr, weightSum);
    splitCu(pb, pic, objs, x, y + hs, hs, depth + 1, ctuAddr, weightSum);
    splitCu(pb, pic, objs, x + hs, y + hs, hs, depth + 1, ctuAddr, weightSum);
    return;
  }
  Block cu;
  cu.r = QRect(x, y, size, size);
  cu.depth = quint8(depth);
  cu.ctu = ctuAddr;
  cu.index = int(pb.cus.size());
  // category
  const double r = unit(h >> 5);
  if (pic.type == 'I') {
    cu.cat = BlockCat::Intra;
  } else if (inside < 0 && edge > size) {
    cu.cat = r < 0.86 ? BlockCat::Skip : (pic.type == 'P' || r < 0.93 ? BlockCat::InterL0 : BlockCat::InterBi);
  } else if (edge < size && r < 0.10) {
    cu.cat = BlockCat::Intra;
  } else if (pic.type == 'P') {
    cu.cat = r < 0.25 ? BlockCat::Skip : BlockCat::InterL0;
  } else {
    cu.cat = r < 0.22 ? BlockCat::Skip : r < 0.45 ? BlockCat::InterL0 : r < 0.68 ? BlockCat::InterL1 : BlockCat::InterBi;
  }
  const int qpOffset = inside >= 0 ? -2 : (sky ? 2 : 0);
  cu.qp = qint16(qBound(0, int(std::llround(pic.qp)) + qpOffset + int(h % 3) - 1, 51));
  cu.intraMode = cu.cat == BlockCat::Intra ? qint8(h % 35) : qint8(-1);
  const double w = double(size * size) * (cu.cat == BlockCat::Skip ? 0.02 : cu.cat == BlockCat::Intra ? 1.6 : 0.5) * (0.5 + complexity);
  cu.bits = quint32(std::llround(w * 1000.0));   // normalised below
  weightSum += w;
  pb.cus.append(cu);

  // prediction units
  QVector<QRect> parts;
  if (cu.cat != BlockCat::Skip && cu.cat != BlockCat::Intra && size >= 16 && (h >> 9) % 5 == 0)
    parts = {QRect(x, y, size, size / 2), QRect(x, y + size / 2, size, size / 2)};
  else if (cu.cat != BlockCat::Skip && cu.cat != BlockCat::Intra && size >= 16 && (h >> 9) % 5 == 1)
    parts = {QRect(x, y, size / 2, size), QRect(x + size / 2, y, size / 2, size)};
  else if (cu.cat == BlockCat::Intra && size == 8 && (h >> 9) % 3 == 0)
    parts = {QRect(x, y, 4, 4), QRect(x + 4, y, 4, 4), QRect(x, y + 4, 4, 4), QRect(x + 4, y + 4, 4, 4)};
  else
    parts = {cu.r};
  const QPointF vel = inside >= 0 ? objs[inside].velocity : QPointF(0.35, 0.0);
  const int disp = pic.displayIndex;
  for (int pi = 0; pi < int(parts.size()); ++pi) {
    Block pu;
    pu.r = parts[pi];
    pu.cat = cu.cat;
    pu.qp = cu.qp;
    pu.ctu = ctuAddr;
    pu.index = int(pb.pus.size());
    pu.intraMode = cu.intraMode;
    pu.merge = cu.cat == BlockCat::Skip || ((h >> (12 + pi)) & 3) == 0;
    const bool useL0 = cu.cat == BlockCat::InterL0 || cu.cat == BlockCat::InterBi || (cu.cat == BlockCat::Skip && !pic.refs0.isEmpty());
    const bool useL1 = cu.cat == BlockCat::InterL1 || cu.cat == BlockCat::InterBi || (cu.cat == BlockCat::Skip && pic.type == 'B' && (h & 1));
    const QPointF centre = QRectF(pu.r).center();
    if (useL0 && !pic.refs0.isEmpty()) {
      pu.ref0 = qint8(((h >> 14) % 4 == 0 && pic.refs0.size() > 1) ? 1 : 0);
      const int ref = pic.refs0.value(pu.ref0, -1);
      const int d0 = ref >= 0 ? disp - pictures[ref].displayIndex : 1;
      MotionVec mv;
      mv.origin = centre;
      mv.delta = cu.cat == BlockCat::Skip && inside < 0 ? QPointF(0, 0) : -vel * d0 + QPointF((unit(h >> 3) - 0.5) * 2.0, (unit(h >> 6) - 0.5) * 2.0);
      mv.list = 0;
      mv.refIdx = pu.ref0;
      mv.refPoc = ref >= 0 ? pictures[ref].poc : 0;
      mv.blockSize = pu.r.size();
      pb.mvs.append(mv);
    }
    if (useL1 && !pic.refs1.isEmpty()) {
      pu.ref1 = 0;
      const int ref = pic.refs1.value(0, -1);
      const int d1 = ref >= 0 ? pictures[ref].displayIndex - disp : 1;
      MotionVec mv;
      mv.origin = centre;
      mv.delta = cu.cat == BlockCat::Skip && inside < 0 ? QPointF(0, 0) : vel * d1 + QPointF((unit(h >> 8) - 0.5) * 2.0, (unit(h >> 10) - 0.5) * 2.0);
      mv.list = 1;
      mv.refIdx = 0;
      mv.refPoc = ref >= 0 ? pictures[ref].poc : 0;
      mv.blockSize = pu.r.size();
      pb.mvs.append(mv);
    }
    pb.pus.append(pu);
  }
  // transform units
  if (cu.cat != BlockCat::Skip) {
    const int ts = qMin(size, 32);
    const bool split = size > 8 && ((h >> 17) & 1);
    const int s = split ? ts / 2 : ts;
    for (int ty = y; ty < y + size; ty += s)
      for (int tx = x; tx < x + size; tx += s) {
        Block tu;
        tu.r = QRect(tx, ty, s, s);
        tu.cat = cu.cat;
        tu.qp = cu.qp;
        tu.depth = quint8(split ? 1 : 0);
        tu.cbf = unit(hash3(quint32(tx), quint32(ty), quint32(pic.decodeIndex))) < (cu.cat == BlockCat::Intra ? 0.9 : 0.55);
        tu.index = int(pb.tus.size());
        tu.ctu = ctuAddr;
        pb.tus.append(tu);
      }
  }
}

std::shared_ptr<const PictureBlocks> DemoSource::blocks(int picture) const {
  if (picture < 0 || picture >= int(pictures.size())) return nullptr;
  const PictureEntry& pic = pictures[picture];
  auto pb = std::make_shared<PictureBlocks>();
  pb->codec = QStringLiteral("HEVC (demo)");
  pb->source = QStringLiteral("demo data");
  pb->size = QSize(kWidth, kHeight);
  pb->ctuSize = kCtu;
  pb->cus.reserve(16000);
  pb->pus.reserve(18000);
  const QVector<SceneObject> objs = sceneObjects(pic.displayIndex);
  double weightSum = 0;
  pb->ctuSlice.resize(kCtuCols * kCtuRows);
  for (int cy = 0; cy < kCtuRows; ++cy)
    for (int cx = 0; cx < kCtuCols; ++cx) {
      const int addr = cy * kCtuCols + cx;
      pb->ctuSlice[addr] = qMin(kSlicesPerPicture - 1, cy * kSlicesPerPicture / kCtuRows);
      splitCu(*pb, pic, objs, cx * kCtu, cy * kCtu, kCtu, 0, addr, weightSum);
    }
  // normalise CU bits to the picture size
  const double scale = weightSum > 0 ? double(pic.bits()) * 0.93 / (weightSum * 1000.0) : 0.0;
  int qmin = 99, qmax = -1;
  for (Block& cu : pb->cus) {
    cu.bits = quint32(std::llround(double(cu.bits) * scale));
    qmin = qMin(qmin, int(cu.qp));
    qmax = qMax(qmax, int(cu.qp));
  }
  pb->qpMin = qmin;
  pb->qpMax = qmax;
  // syntax element bits (estimated split of the picture bits)
  struct W {
    const char* name;
    double i, p, b;
  };
  static const W weights[] = {
      {"sao_offset_abs", 1.2, 0.8, 0.6},        {"sao_type_idx", 0.3, 0.2, 0.2},          {"sao_merge_flag", 0.2, 0.3, 0.3},
      {"split_cu_flag", 2.5, 2.2, 2.0},         {"cu_skip_flag", 0.0, 2.6, 3.4},          {"pred_mode_flag", 0.0, 0.9, 0.8},
      {"part_mode", 0.6, 1.1, 0.9},             {"prev_intra_luma_pred_flag", 1.8, 0.2, 0.1}, {"mpm_idx", 1.2, 0.1, 0.1},
      {"rem_intra_luma_pred_mode", 3.2, 0.3, 0.2}, {"intra_chroma_pred_mode", 0.9, 0.1, 0.1}, {"merge_flag", 0.0, 1.4, 1.8},
      {"merge_idx", 0.0, 0.8, 1.4},             {"inter_pred_idc", 0.0, 0.0, 1.6},        {"ref_idx_l0", 0.0, 0.8, 0.7},
      {"ref_idx_l1", 0.0, 0.0, 0.6},            {"abs_mvd_greater0_flag", 0.0, 1.5, 1.5}, {"abs_mvd_minus2", 0.0, 4.5, 3.6},
      {"mvd_sign_flag", 0.0, 1.2, 1.0},         {"mvp_l0_flag", 0.0, 0.6, 0.5},           {"mvp_l1_flag", 0.0, 0.0, 0.4},
      {"rqt_root_cbf", 0.0, 0.6, 0.6},          {"split_transform_flag", 1.0, 0.8, 0.6},  {"cbf_luma", 1.1, 0.9, 0.8},
      {"cbf_cb", 0.6, 0.5, 0.4},                {"cbf_cr", 0.6, 0.5, 0.4},                {"cu_qp_delta_abs", 0.5, 0.4, 0.3},
      {"last_sig_coeff_x_prefix", 3.0, 2.2, 1.8}, {"last_sig_coeff_y_prefix", 3.0, 2.2, 1.8}, {"coded_sub_block_flag", 3.5, 2.4, 1.9},
      {"sig_coeff_flag", 22.0, 16.0, 13.0},     {"coeff_abs_level_greater1_flag", 9.0, 6.5, 5.0}, {"coeff_abs_level_greater2_flag", 2.0, 1.4, 1.1},
      {"coeff_abs_level_remaining", 18.0, 10.0, 7.0}, {"coeff_sign_flag", 12.0, 8.0, 6.0},  {"end_of_slice_segment_flag", 0.05, 0.05, 0.05},
  };
  double wsum = 0;
  for (const W& w : weights) wsum += pic.type == 'I' ? w.i : pic.type == 'P' ? w.p : w.b;
  const double total = double(pic.bits()) * 0.93;
  for (const W& w : weights) {
    const double v = pic.type == 'I' ? w.i : pic.type == 'P' ? w.p : w.b;
    if (v > 0) pb->syntaxBits.append(qMakePair(QLatin1String(w.name), total * v / wsum));
  }
  return pb;
}

bool DemoSource::blockInfo(int picture, const PictureBlocks& pb, const QPoint& pos, TreeNode* out) const {
  if (picture < 0 || picture >= int(pictures.size())) return false;
  const int cuIdx = pb.cuIndexAt(pos);
  if (cuIdx < 0) return false;
  const Block& cu = pb.cus[cuIdx];
  const int puIdx = pb.puIndexAt(pos);
  const int tuIdx = pb.tuIndexAt(pos);
  const QRect ctu = pb.ctuRect(pos);
  quint32 ctuBits = 0, predBits = 0;
  for (const Block& c : pb.cus)
    if (c.ctu == cu.ctu) {
      ctuBits += c.bits;
      predBits += c.cat == BlockCat::Skip ? c.bits : c.bits / 5;
    }
  TreeNode root;
  root.add(QStringLiteral("location / idx"), QStringLiteral("%1x%2 / %3").arg(ctu.x()).arg(ctu.y()).arg(cu.ctu));
  root.add(QStringLiteral("slice idx"), QString::number(pb.ctuSlice.value(cu.ctu)));
  root.add(QStringLiteral("tile idx"), QStringLiteral("0"));
  TreeNode& size = root.addSection(QStringLiteral("size"));
  size.add(QStringLiteral("ctu"), QString::number(ctuBits));
  size.add(QStringLiteral("prediction"), QString::number(predBits));
  size.add(QStringLiteral("transform"), QString::number(ctuBits - predBits));
  TreeNode& cun = root.addSection(QStringLiteral("coding unit"));
  cun.add(QStringLiteral("location"), QStringLiteral("%1x%2 / %3x%4").arg(cu.r.width()).arg(cu.r.height()).arg(cu.r.x()).arg(cu.r.y()));
  int nparts = 0;
  for (const Block& p : pb.pus)
    if (cu.r.contains(p.r.topLeft())) ++nparts;
  QString partMode = QStringLiteral("PART_2Nx2N");
  if (nparts == 4) partMode = QStringLiteral("PART_NxN");
  if (nparts == 2 && puIdx >= 0) partMode = pb.pus[puIdx].r.width() == cu.r.width() ? QStringLiteral("PART_2NxN") : QStringLiteral("PART_Nx2N");
  cun.add(QStringLiteral("type"), cu.cat == BlockCat::Intra ? QStringLiteral("MODE_INTRA, ") + partMode
                                  : cu.cat == BlockCat::Skip ? QStringLiteral("MODE_SKIP")
                                                            : partMode);
  cun.add(QStringLiteral("dimensions"), QStringLiteral("%1x%2").arg(cu.r.width()).arg(cu.r.height()));
  cun.add(QStringLiteral("depth"), QString::number(cu.depth));
  TreeNode& cs = cun.addSection(QStringLiteral("size"));
  cs.add(QStringLiteral("total"), QString::number(cu.bits));
  cs.add(QStringLiteral("prediction"), QString::number(cu.cat == BlockCat::Skip ? cu.bits : cu.bits / 5));
  cs.add(QStringLiteral("transform"), QString::number(cu.cat == BlockCat::Skip ? 0u : cu.bits - cu.bits / 5));
  if (tuIdx >= 0) {
    const Block& tu = pb.tus[tuIdx];
    TreeNode& t = root.addSection(QStringLiteral("transform unit"));
    t.add(QStringLiteral("dimensions"), QStringLiteral("%1x%2").arg(tu.r.width()).arg(tu.r.height()));
    t.add(QStringLiteral("qp"), QString::number(tu.qp));
    t.add(QStringLiteral("cbf_luma"), tu.cbf ? QStringLiteral("1") : QStringLiteral("0"));
  } else {
    TreeNode& t = root.addSection(QStringLiteral("transform unit"));
    t.add(QStringLiteral("dimensions"), QStringLiteral("-"));
    t.add(QStringLiteral("qp"), QString::number(cu.qp));
  }
  if (puIdx >= 0) {
    const Block& pu = pb.pus[puIdx];
    TreeNode& p = root.addSection(QStringLiteral("prediction unit"));
    p.add(QStringLiteral("dimensions"), QStringLiteral("%1x%2").arg(pu.r.width()).arg(pu.r.height()));
    if (pu.cat == BlockCat::Intra) {
      static const char* names[] = {"PLANAR", "DC"};
      p.add(QStringLiteral("intra luma mode"), pu.intraMode < 2 ? QLatin1String(names[qMax(0, int(pu.intraMode))]) : QStringLiteral("ANG_%1").arg(pu.intraMode));
      p.add(QStringLiteral("intra chroma mode"), QStringLiteral("4 (DM)"));
    } else {
      const quint32 h = hash3(quint32(picture), quint32(pu.r.x()), quint32(pu.r.y()));
      p.add(QStringLiteral("merge_flag"), pu.merge ? QStringLiteral("1") : QStringLiteral("0"));
      if (pu.merge) p.add(QStringLiteral("merge_idx"), QString::number(h % 2));
      p.add(QStringLiteral("mvp_l0_flag"), pu.merge || pu.ref0 < 0 ? QStringLiteral("-1") : QString::number((h >> 3) & 1));
      p.add(QStringLiteral("mvp_l1_flag"), pu.merge || pu.ref1 < 0 ? QStringLiteral("-1") : QString::number((h >> 4) & 1));
      const int dir = (pu.ref0 >= 0 ? 1 : 0) | (pu.ref1 >= 0 ? 2 : 0);
      static const char* dirs[] = {"-", "Pred_L0", "Pred_L1", "Pred_BI"};
      p.add(QStringLiteral("inter type"), QStringLiteral("%1 (%2)").arg(dir).arg(QLatin1String(dirs[dir])));
      TreeNode& cand = p.addSection(QStringLiteral("candidates"));
      int ci = 0;
      for (const MotionVec& mv : pb.mvs) {
        if (!pu.r.contains(mv.origin.toPoint())) continue;
        const int qx = int(std::llround(mv.delta.x() * 4)), qy = int(std::llround(mv.delta.y() * 4));
        const int dx = pu.merge ? 0 : int(qx % 7), dy = pu.merge ? 0 : int(qy % 5);
        p.add(mv.list == 0 ? QStringLiteral("L0 mv/mvd") : QStringLiteral("L1 mv/mvd"),
              QStringLiteral("%1, %2 / %3, %4").arg(qx).arg(qy).arg(dx).arg(dy));
        p.add(mv.list == 0 ? QStringLiteral("ref_idx_l0") : QStringLiteral("ref_idx_l1"),
              QStringLiteral("%1 (poc %2)").arg(mv.refIdx).arg(mv.refPoc));
        static const char* ctype[] = {"A1", "B1", "B0", "A0", "COL", "ZERO_MV"};
        TreeNode& c = cand.addSection(QStringLiteral("[%1] %2").arg(ci).arg(QLatin1String(ctype[(h >> (ci * 3)) % 6])));
        c.add(mv.list == 0 ? QStringLiteral("mvL0") : QStringLiteral("mvL1"), QStringLiteral("%1,%2").arg(qx - dx).arg(qy - dy));
        ++ci;
      }
      if (ci == 0) cand.add(QStringLiteral("[0] ZERO_MV"), QStringLiteral("0,0"));
    }
  }
  TreeNode& sao = root.addSection(QStringLiteral("sao"));
  const quint32 hs = hash3(quint32(picture), quint32(cu.ctu), 99);
  static const char* eo[] = {"D0 Edge", "D90 Edge", "D135 Edge", "D45 Edge"};
  sao.add(QStringLiteral("luma"), (hs & 3) == 3 ? QStringLiteral("Band") : QLatin1String(eo[hs & 3]));
  sao.add(QStringLiteral("offset"), QStringLiteral("1;1;0;-1"));
  sao.add(QStringLiteral("chroma"), QLatin1String(eo[(hs >> 2) & 3]));
  sao.add(QStringLiteral("offset"), QStringLiteral("1;0;-1;-1"));
  sao.add(QStringLiteral("offset"), QStringLiteral("1;0;-1;-1"));
  *out = root;
  return true;
}

QImage DemoSource::image(int picture) const {
  if (picture < 0 || picture >= int(pictures.size())) return QImage();
  QImage img(960, 540, QImage::Format_RGB32);
  img.fill(Qt::black);
  QPainter p(&img);
  paintScene(p, pictures[picture].displayIndex, 960.0 / kWidth);
  return img;
}

QImage DemoSource::thumbnail(int picture) const {
  if (picture < 0 || picture >= int(pictures.size())) return QImage();
  QImage img(128, 72, QImage::Format_RGB32);
  img.fill(Qt::black);
  QPainter p(&img);
  paintScene(p, pictures[picture].displayIndex, 128.0 / kWidth);
  return img;
}

}  // namespace

// ================================================================================================= populate

void DemoData::populate(StreamEyeModel* model) {
  model->clear();
  model->setSourceInfo(QStringLiteral("demo_hevc_3840x2160.265"), true);
  model->setStreams({QStringLiteral("#0 HEVC 3840x2160 (demo)")}, 0);

  auto src = std::make_shared<DemoSource>();
  const QVector<GopPicture> gop = buildGop();
  const int n = int(gop.size());
  QVector<int> decodeOfDisplay(n, -1);
  for (int i = 0; i < n; ++i) decodeOfDisplay[gop[i].display] = i;
  src->decodeOfDisplay = decodeOfDisplay;

  // pictures
  QVector<PictureEntry> pics(n);
  QVector<DemoUnit> units;
  qint64 offset = 0;
  auto addUnit = [&units, &offset](int nalType, qint64 size, int picture, int tid, const QString& name, const QString& typeName) {
    DemoUnit u;
    u.nalType = nalType;
    u.picture = picture;
    u.entry.index = int(units.size());
    u.entry.offset = offset;
    u.entry.size = size;
    u.entry.name = name;
    u.entry.typeName = typeName;
    u.entry.picture = picture;
    u.entry.temporalId = tid;
    u.entry.vcl = nalType < 32;
    u.entry.header = nalType >= 32 && nalType <= 34;
    units.append(u);
    offset += size;
  };
  for (int i = 0; i < n; ++i) {
    const GopPicture& g = gop[i];
    PictureEntry& p = pics[i];
    p.decodeIndex = i;
    p.displayIndex = g.display;
    p.poc = g.display;
    p.type = g.type;
    p.temporalId = g.tid;
    p.flags = (g.reference ? kPicReference : 0u) | (g.type == 'I' ? kPicKey : 0u) | (g.display == 0 ? kPicIdr : 0u);
    const quint32 h = hash3(quint32(i), 1, 2);
    const double scene = 0.8 + 0.4 * std::sin(g.display * 0.03) + 0.2 * unit(h);
    double size = 0;
    if (g.type == 'I') size = 330000 + 40000 * unit(h);
    else if (g.type == 'P') size = 105000 * scene;
    else if (g.reference) size = 42000 * scene;
    else size = 17000 * scene;
    p.sizeBytes = qint64(size);
    p.qp = g.type == 'I' ? 22 + (h % 3) : g.type == 'P' ? 27 + (h % 3) : g.reference ? 31 + (h % 2) : 34 + (h % 4);
    p.qpMin = p.qp - 3;
    p.qpMax = p.qp + 4;
    p.timeSec = g.display / kFps;
    p.pts = qint64(std::llround(p.timeSec * 90000.0)) + 3003;
    p.dts = qint64(std::llround((i - 2) / kFps * 90000.0)) + 3003;
    p.slices = kSlicesPerPicture;
    p.codecType = g.display == 0 ? QStringLiteral("IDR_W_RADL") : g.type == 'I' ? QStringLiteral("CRA_NUT") : g.reference ? QStringLiteral("TRAIL_R")
                                                                                                                         : QStringLiteral("TRAIL_N");
    // references
    auto anchorBefore = [&decodeOfDisplay, &gop](int disp, int k) {
      int found = 0;
      for (int d = disp - 1; d >= 0; --d) {
        const int di = decodeOfDisplay[d];
        if (di >= 0 && gop[di].tid == 0) {
          if (found == k) return di;
          ++found;
        }
      }
      return -1;
    };
    if (g.type == 'P') {
      p.refs0 = {anchorBefore(g.display, 0)};
      if (anchorBefore(g.display, 1) >= 0) p.refs0.append(anchorBefore(g.display, 1));
    } else if (g.type == 'B') {
      const int base = (g.display / 4) * 4;
      const int fwd = decodeOfDisplay.value(base, -1), bwd = decodeOfDisplay.value(base + 4, -1), mid = decodeOfDisplay.value(base + 2, -1);
      if (g.tid == 1) {
        p.refs0 = {fwd};
        p.refs1 = {bwd};
      } else if (g.display % 4 == 1) {
        p.refs0 = {fwd};
        p.refs1 = {mid, bwd};
      } else {
        p.refs0 = {mid, fwd};
        p.refs1 = {bwd};
      }
    }
    p.offset = offset;
    const int tid = g.tid;
    qint64 remaining = p.sizeBytes;
    if (g.type == 'I') {
      addUnit(32, 28, i, 0, QStringLiteral("video_parameter_set_rbsp()"), QStringLiteral("VPS_NUT"));
      addUnit(33, 64, i, 0, QStringLiteral("seq_parameter_set_rbsp()"), QStringLiteral("SPS_NUT"));
      addUnit(34, 12, i, 0, QStringLiteral("pic_parameter_set_rbsp()"), QStringLiteral("PPS_NUT"));
      addUnit(39, 214, i, 0, QStringLiteral("sei_rbsp() { PREFIX_SEI_NUT }"), QStringLiteral("PREFIX_SEI_NUT"));
      remaining -= 28 + 64 + 12 + 214;
      p.nalCount = 4;
    }
    const int nalType = g.display == 0 ? 19 : g.type == 'I' ? 21 : g.reference ? 1 : 0;
    for (int s = 0; s < kSlicesPerPicture; ++s) {
      const qint64 sz = s + 1 < kSlicesPerPicture ? remaining / kSlicesPerPicture : remaining - (remaining / kSlicesPerPicture) * (kSlicesPerPicture - 1);
      addUnit(nalType, sz, i, tid, QStringLiteral("slice_segment_layer_rbsp() { %1 }").arg(QLatin1String(nalName(nalType))), QLatin1String(nalName(nalType)));
    }
    p.nalCount += kSlicesPerPicture;
  }
  // instant bitrate (1 s window in display time)
  for (int i = 0; i < n; ++i) {
    double bits = 0;
    for (int j = 0; j < n; ++j)
      if (pics[j].timeSec <= pics[i].timeSec && pics[j].timeSec > pics[i].timeSec - 1.0) bits += double(pics[j].bits());
    pics[i].instantBitrate = bits;
  }
  src->pictures = pics;
  src->units = units;

  // raw bytes
  QByteArray raw(int(offset), '\0');
  quint32 x = 0x12345678u;
  char* d = raw.data();
  for (qint64 k = 0; k < offset; ++k) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    d[k] = char(x & 0xFF);
  }
  for (const DemoUnit& u : units) {
    char* q = d + u.entry.offset;
    q[0] = 0;
    q[1] = 0;
    q[2] = 0;
    q[3] = 1;
    q[4] = char((u.nalType << 1) & 0x7E);
    q[5] = char(u.entry.temporalId + 1);
  }

  // summary
  StreamSummary s;
  s.fileName = QStringLiteral("demo_hevc_3840x2160.265");
  s.container = QStringLiteral("elementary stream (demo)");
  s.streamType = QStringLiteral("HEVC/H.265");
  s.profile = QStringLiteral("Main");
  s.compatibility = QStringLiteral("Main; Main 10");
  s.levelTier = QStringLiteral("5.0 / Main");
  s.chromaFormat = QStringLiteral("4:2:0");
  s.codingMode = QStringLiteral("CABAC, WPP");
  s.width = kWidth;
  s.height = kHeight;
  s.frameRate = kFps;
  s.durationSec = n / kFps;
  s.muxDurationSec = s.durationSec;
  s.ctuSize = kCtu;
  s.encoder = QStringLiteral("x265 (demo)");
  s.gopStructure = QStringLiteral("open GOP, intra period %1, hierarchical B (B-pyramid), 3 temporal layers").arg(kIntraPeriod);
  const double raw420 = double(kWidth) * kHeight * 1.5;
  auto fillType = [&pics, raw420, n](char t, TypeSummary* ts) {
    double qsum = 0;
    ts->qpMin = 1e9;
    ts->qpMax = -1;
    for (const PictureEntry& p : pics) {
      if (t != 0 && p.type != t) continue;
      ++ts->count;
      ts->bytes += p.sizeBytes;
      qsum += p.qp;
      ts->qpMin = qMin(ts->qpMin, p.qp);
      ts->qpMax = qMax(ts->qpMax, p.qp);
    }
    ts->countShare = double(ts->count) / n;
    ts->sizeAvg = ts->count ? double(ts->bytes) / double(ts->count) : 0.0;
    ts->avgBits = ts->sizeAvg * 8;
    ts->encodeRatio = ts->sizeAvg > 0 ? raw420 / ts->sizeAvg : 0.0;
    ts->qpAvg = ts->count ? qsum / double(ts->count) : -1;
  };
  fillType(0, &s.all);
  fillType('I', &s.i);
  fillType('P', &s.p);
  fillType('B', &s.b);
  for (TypeSummary* ts : {&s.i, &s.p, &s.b}) ts->bitsShare = double(ts->bytes) / double(qMax<qint64>(1, s.all.bytes));
  s.totalBytes = s.all.bytes;
  s.avgBitrateBps = double(s.totalBytes) * 8.0 / s.durationSec;
  s.bitsMin = LLONG_MAX;
  for (const PictureEntry& p : pics) {
    if (p.bits() > s.bitsMax) {
      s.bitsMax = p.bits();
      s.bitsMaxIndex = p.decodeIndex;
    }
    if (p.bits() < s.bitsMin) {
      s.bitsMin = p.bits();
      s.bitsMinIndex = p.decodeIndex;
    }
    if (p.timeSec >= 1.0) {
      if (s.instantMaxIndex < 0 || p.instantBitrate > s.instantMax) {
        s.instantMax = p.instantBitrate;
        s.instantMaxIndex = p.decodeIndex;
      }
      if (s.instantMinIndex < 0 || p.instantBitrate < s.instantMin) {
        s.instantMin = p.instantBitrate;
        s.instantMinIndex = p.decodeIndex;
      }
    }
  }
  s.bitsAvg = s.all.avgBits;
  s.qpMin = s.all.qpMin;
  s.qpMax = s.all.qpMax;
  s.qpAvg = s.all.qpAvg;
  s.parameters = {{QStringLiteral("Codec"), QStringLiteral("H.265 / HEVC (demo)")},
                  {QStringLiteral("CTB size"), QStringLiteral("64x64 (min CB 8)")},
                  {QStringLiteral("AMP"), QStringLiteral("enabled")},
                  {QStringLiteral("SAO"), QStringLiteral("enabled")},
                  {QStringLiteral("Wavefront parallel processing (WPP)"), QStringLiteral("enabled")},
                  {QStringLiteral("Temporal MVP"), QStringLiteral("enabled")},
                  {QStringLiteral("Slices per picture"), QString::number(kSlicesPerPicture)}};

  // DPB snapshots: references kept by a sliding window of the last 5 reference pictures
  QVector<int> maxDecodeUpTo(n, 0);
  {
    int m = 0;
    for (int disp = 0; disp < n; ++disp) {
      m = qMax(m, decodeOfDisplay[disp]);
      maxDecodeUpTo[disp] = m;
    }
  }
  QVector<DpbView> dpb;
  dpb.reserve(n);
  QVector<int> refsKept;
  for (int i = 0; i < n; ++i) {
    const PictureEntry& p = pics[i];
    DpbView v;
    v.decodeIndex = i;
    v.capacity = 6;
    QVector<int> entries = refsKept;
    // non-reference pictures still waiting for output
    for (int j = qMax(0, i - 6); j < i; ++j)
      if (!pics[j].isReference() && maxDecodeUpTo[pics[j].displayIndex] >= i && !entries.contains(j)) entries.append(j);
    for (int e : entries) {
      const PictureEntry& q = pics[e];
      DpbEntryView ev;
      ev.decodeIndex = e;
      ev.displayIndex = q.displayIndex;
      ev.poc = q.poc;
      ev.type = q.type;
      ev.usedByCurrent = p.refs0.contains(e) || p.refs1.contains(e);
      ev.neededForOutput = maxDecodeUpTo[q.displayIndex] >= i;
      QStringList mk;
      if (refsKept.contains(e)) mk << QStringLiteral("short term reference");
      if (ev.neededForOutput) mk << QStringLiteral("needed for output");
      if (ev.usedByCurrent) mk << QStringLiteral("used by current");
      ev.marking = mk.isEmpty() ? QStringLiteral("not used for reference") : mk.join(QStringLiteral(", "));
      v.entries.append(ev);
    }
    for (int r : p.refs0) {
      RefEntryView re;
      re.decodeIndex = r;
      re.displayIndex = r >= 0 ? pics[r].displayIndex : -1;
      re.poc = r >= 0 ? pics[r].poc : 0;
      re.missing = r < 0;
      v.list0.append(re);
    }
    for (int r : p.refs1) {
      RefEntryView re;
      re.decodeIndex = r;
      re.displayIndex = r >= 0 ? pics[r].displayIndex : -1;
      re.poc = r >= 0 ? pics[r].poc : 0;
      re.missing = r < 0;
      v.list1.append(re);
    }
    v.note = QStringLiteral("demo");
    dpb.append(v);
    if (p.isReference()) {
      refsKept.append(i);
      while (refsKept.size() > 5) refsKept.removeFirst();
    }
  }

  // CPB (CBR leaky bucket)
  BufferSeries buf;
  buf.source = QStringLiteral("estimated");
  buf.bitRateBps = s.avgBitrateBps;
  buf.bufferSizeBits = s.avgBitrateBps * 0.8;
  buf.description = QStringLiteral("estimated, CBR, %1 kbit/s, buffer %2 kbit (demo)")
                        .arg(buf.bitRateBps / 1000.0, 0, 'f', 0)
                        .arg(buf.bufferSizeBits / 1000.0, 0, 'f', 0);
  double fullness = buf.bitRateBps * 0.7;
  for (int i = 0; i < n; ++i) {
    BufferSample bs;
    bs.decodeIndex = i;
    bs.type = pics[i].type;
    bs.bits = pics[i].bits();
    bs.removalSec = 0.7 + i / kFps;
    if (fullness > buf.bufferSizeBits) {
      bs.overflow = true;
      ++buf.overflows;
      fullness = buf.bufferSizeBits;
    }
    bs.before = fullness;
    fullness -= double(bs.bits);
    if (fullness < 0) {
      bs.underflow = true;
      ++buf.underflows;
    }
    bs.after = fullness;
    if (fullness < 0) fullness = 0;
    fullness += buf.bitRateBps / kFps;
    buf.samples.append(bs);
  }

  // headers: trees of the parameter set units
  TreeNode headers;
  for (int k = 0; k < 3; ++k) {
    TreeNode t;
    if (src->syntaxTree(k, &t, nullptr)) {
      t.name = QStringLiteral("[0] ") + t.name;
      headers.children.append(t);
    }
  }

  QVector<Message> msgs;
  auto msg = [&msgs](Message::Severity sev, int picIdx, qint64 off, const QString& cat, const QString& text) {
    Message m;
    m.severity = sev;
    m.picture = picIdx;
    m.offset = off;
    m.category = cat;
    m.text = text;
    msgs.append(m);
  };
  msg(Message::Severity::Info, -1, -1, QStringLiteral("demo"), QStringLiteral("Demo data: synthetic HEVC 3840x2160 stream (no file open)"));
  msg(Message::Severity::Warning, 5, pics[5].offset, QStringLiteral("parser"), QStringLiteral("[demo] SEI decoded_picture_hash missing"));
  for (const BufferSample& bs : buf.samples)
    if (bs.underflow)
      msg(Message::Severity::Error, bs.decodeIndex, pics[bs.decodeIndex].offset, QStringLiteral("cpb"),
          QStringLiteral("[demo] CPB underflow at picture %1 (%2 bits)").arg(bs.decodeIndex).arg(bs.bits));

  QVector<SyntaxUnitEntry> unitEntries;
  unitEntries.reserve(units.size());
  for (const DemoUnit& u : units) unitEntries.append(u.entry);

  model->setPictures(pics);
  model->setSummary(s);
  model->setHeaders(headers);
  model->setRawBytes(raw);
  model->setUnits(unitEntries);
  model->setDpb(dpb);
  model->setBuffer(buf);
  model->addMessages(msgs);
  model->setLazySource(src);
  QMap<int, QString> comments;
  comments.insert(26, QStringLiteral("Demo note: fast motion of the left character starts here"));
  model->setComments(comments);
  model->setCurrentPicture(26);
  model->setSelectedBlock(QPoint(1090, 1150));
}

}  // namespace mats::gui::se
