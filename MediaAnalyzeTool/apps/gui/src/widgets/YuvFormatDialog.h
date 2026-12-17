// Raw video format dialog (YUV Viewer, Video Quality Estimator): size (with presets), pixel format (every mats_yuv
// format: 8/10/12/16-bit planar, NV12/NV21/P010, YUYV/UYVY, gray, RGB), frame rate, start frame offset and
// "Guess from file name" (mats::yuv::guessFormatFromFileName, e.g. "foreman_352x288_30fps.yuv").
// Shows the resulting frame size and the number of frames in the file.
#pragma once
#include <QDialog>

#include "mats/yuv/YuvFormat.h"

class QComboBox;
class QSpinBox;
class QDoubleSpinBox;
class QLabel;

namespace mats::gui {

class YuvFormatDialog : public QDialog {
  Q_OBJECT
 public:
  explicit YuvFormatDialog(const QString& path, const mats::yuv::YuvFormat& format, int frameOffset = 0, QWidget* parent = nullptr);

  mats::yuv::YuvFormat format() const;
  int frameOffset() const;
  void setOffsetVisible(bool visible);

  // Combo helpers shared with toolbars: fills `combo` with every pixel format (data = int(PixelFormat)).
  static void fillPixelFormats(QComboBox* combo);
  static QString pixelFormatName(mats::PixelFormat f);
  // Format guess: Y4M header / file name; returns false when nothing was recognised (out keeps defaults).
  static bool guess(const QString& path, mats::yuv::YuvFormat* out);

 private:
  void applyFormat(const mats::yuv::YuvFormat& f);
  void updateInfo();

  QString path_;
  QComboBox* preset_ = nullptr;
  QSpinBox* width_ = nullptr;
  QSpinBox* height_ = nullptr;
  QComboBox* pixfmt_ = nullptr;
  QDoubleSpinBox* fps_ = nullptr;
  QSpinBox* offset_ = nullptr;
  QLabel* offsetLabel_ = nullptr;
  QLabel* info_ = nullptr;
  bool y4m_ = false;
};

}  // namespace mats::gui
