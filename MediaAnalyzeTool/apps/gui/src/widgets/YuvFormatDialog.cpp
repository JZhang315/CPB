#include "widgets/YuvFormatDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace mats::gui {

namespace {
struct SizePreset {
  const char* name;
  int w, h;
};
const SizePreset kPresets[] = {
    {"QCIF 176x144", 176, 144},      {"QVGA 320x240", 320, 240},    {"CIF 352x288", 352, 288},     {"640x360", 640, 360},
    {"VGA 640x480", 640, 480},       {"SD 720x576", 720, 576},      {"SD 720x480", 720, 480},      {"HD 1280x720", 1280, 720},
    {"Full HD 1920x1080", 1920, 1080}, {"2K 2048x1080", 2048, 1080}, {"UHD 3840x2160", 3840, 2160}, {"4K 4096x2160", 4096, 2160},
};
}  // namespace

QString YuvFormatDialog::pixelFormatName(mats::PixelFormat f) { return QString::fromLatin1(mats::pixelFormatInfo(f).name); }

void YuvFormatDialog::fillPixelFormats(QComboBox* combo) {
  for (mats::PixelFormat f : mats::allPixelFormats()) {
    if (f == mats::PixelFormat::Unknown) continue;
    const mats::PixelFormatInfo& info = mats::pixelFormatInfo(f);
    QString label = QString::fromLatin1(info.name);
    if (info.bitDepth > 8) label += QStringLiteral("  (%1 bit)").arg(info.bitDepth);
    combo->addItem(label, int(f));
  }
}

bool YuvFormatDialog::guess(const QString& path, mats::yuv::YuvFormat* out) {
  return mats::yuv::guessFormatFromFileName(QFileInfo(path).fileName().toStdString(), out) ||
         mats::yuv::guessFormatFromFileName(path.toStdString(), out);
}

YuvFormatDialog::YuvFormatDialog(const QString& path, const mats::yuv::YuvFormat& initial, int frameOffset, QWidget* parent)
    : QDialog(parent), path_(path) {
  setWindowTitle(tr("Raw video format"));
  auto* layout = new QVBoxLayout(this);
  auto* fileLabel = new QLabel(path.isEmpty() ? tr("(no file)") : QFileInfo(path).fileName(), this);
  fileLabel->setToolTip(path);
  fileLabel->setObjectName(QStringLiteral("statusLabel"));
  layout->addWidget(fileLabel);

  auto* form = new QFormLayout();
  preset_ = new QComboBox(this);
  preset_->addItem(tr("Custom"), QSize());
  for (const SizePreset& p : kPresets) preset_->addItem(QString::fromLatin1(p.name), QSize(p.w, p.h));
  form->addRow(tr("Preset:"), preset_);
  auto* sizeRow = new QHBoxLayout();
  width_ = new QSpinBox(this);
  height_ = new QSpinBox(this);
  for (QSpinBox* s : {width_, height_}) {
    s->setRange(1, 16384);
    s->setAccelerated(true);
  }
  sizeRow->addWidget(width_);
  sizeRow->addWidget(new QLabel(QStringLiteral("x"), this));
  sizeRow->addWidget(height_);
  sizeRow->addStretch(1);
  form->addRow(tr("Size:"), sizeRow);
  pixfmt_ = new QComboBox(this);
  fillPixelFormats(pixfmt_);
  form->addRow(tr("Pixel format:"), pixfmt_);
  fps_ = new QDoubleSpinBox(this);
  fps_->setRange(0.1, 1000.0);
  fps_->setDecimals(3);
  form->addRow(tr("Frame rate:"), fps_);
  offset_ = new QSpinBox(this);
  offset_->setRange(0, 10000000);
  offset_->setValue(frameOffset);
  offset_->setToolTip(tr("Frames skipped at the start of the file (alignment between inputs)"));
  offsetLabel_ = new QLabel(tr("Start frame offset:"), this);
  form->addRow(offsetLabel_, offset_);
  layout->addLayout(form);

  auto* guessButton = new QPushButton(tr("Guess from file name"), this);
  guessButton->setEnabled(!path.isEmpty());
  layout->addWidget(guessButton);
  info_ = new QLabel(this);
  info_->setWordWrap(true);
  layout->addWidget(info_);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  applyFormat(initial);
  connect(preset_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
    const QSize s = preset_->itemData(i).toSize();
    if (s.isValid()) {
      width_->setValue(s.width());
      height_->setValue(s.height());
    }
  });
  connect(width_, QOverload<int>::of(&QSpinBox::valueChanged), this, &YuvFormatDialog::updateInfo);
  connect(height_, QOverload<int>::of(&QSpinBox::valueChanged), this, &YuvFormatDialog::updateInfo);
  connect(pixfmt_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &YuvFormatDialog::updateInfo);
  connect(fps_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &YuvFormatDialog::updateInfo);
  connect(guessButton, &QPushButton::clicked, this, [this]() {
    mats::yuv::YuvFormat f = format();
    if (guess(path_, &f))
      applyFormat(f);
    else
      info_->setText(tr("Nothing recognised in the file name (expected e.g. \"name_1920x1080_yuv420p10le_50fps.yuv\")."));
  });
  updateInfo();
}

void YuvFormatDialog::applyFormat(const mats::yuv::YuvFormat& f) {
  y4m_ = f.y4m;
  width_->setValue(f.width > 0 ? f.width : 1920);
  height_->setValue(f.height > 0 ? f.height : 1080);
  const int idx = pixfmt_->findData(int(f.format == mats::PixelFormat::Unknown ? mats::PixelFormat::YUV420P : f.format));
  pixfmt_->setCurrentIndex(idx >= 0 ? idx : 0);
  fps_->setValue(f.fps > 0 ? f.fps : 25.0);
  int preset = 0;
  for (int i = 1; i < preset_->count(); ++i)
    if (preset_->itemData(i).toSize() == QSize(width_->value(), height_->value())) preset = i;
  const bool blocked = preset_->blockSignals(true);
  preset_->setCurrentIndex(preset);
  preset_->blockSignals(blocked);
  updateInfo();
}

mats::yuv::YuvFormat YuvFormatDialog::format() const {
  mats::yuv::YuvFormat f;
  f.width = width_->value();
  f.height = height_->value();
  f.format = mats::PixelFormat(pixfmt_->currentData().toInt());
  f.fps = fps_->value();
  f.y4m = y4m_;
  return f;
}

int YuvFormatDialog::frameOffset() const { return offset_->value(); }

void YuvFormatDialog::setOffsetVisible(bool visible) {
  offset_->setVisible(visible);
  offsetLabel_->setVisible(visible);
}

void YuvFormatDialog::updateInfo() {
  const mats::yuv::YuvFormat f = format();
  const qint64 frameBytes = qint64(f.frameSize());
  QString text = tr("Frame size: %1 bytes").arg(frameBytes);
  const QFileInfo fi(path_);
  if (fi.exists() && frameBytes > 0) {
    const qint64 frames = fi.size() / frameBytes;
    text += tr("  -  %1 frames in the file (%2 s)").arg(frames).arg(f.fps > 0 ? double(frames) / f.fps : 0.0, 0, 'f', 2);
    if (fi.size() % frameBytes != 0) text += tr("\nWarning: the file size is not a multiple of the frame size (%1 trailing bytes).").arg(fi.size() % frameBytes);
  }
  if (y4m_) text += tr("\nY4M file: the stream header overrides these settings.");
  info_->setText(text);
}

}  // namespace mats::gui
