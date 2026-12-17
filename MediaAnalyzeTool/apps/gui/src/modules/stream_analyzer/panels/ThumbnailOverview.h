// Thumbnail overview: one card per service with thumbnail, name, badges (codec, resolution, bitrate, fps, profile/level,
// chroma), EIT now/next and audio meters. Display types: large grid, small grid, list. Painted with QPainter.
#pragma once
#include <QWidget>

class QScrollArea;
class QToolButton;
class QLabel;

namespace mats::gui::sa {

class AnalyzerModel;
class ThumbnailCanvas;

class ThumbnailOverview : public QWidget {
  Q_OBJECT
 public:
  enum class DisplayType { LargeGrid = 0, SmallGrid, List };
  ThumbnailOverview(AnalyzerModel* model, QWidget* parent = nullptr);
  void setDisplayType(DisplayType type);
  DisplayType displayType() const;

 signals:
  void serviceActivated(int programNumber);  // double click
  void serviceSelected(int programNumber);

 private:
  AnalyzerModel* model_;
  ThumbnailCanvas* canvas_ = nullptr;
  QScrollArea* scroll_ = nullptr;
  QToolButton* typeButtons_[3] = {nullptr, nullptr, nullptr};
  QLabel* info_ = nullptr;
};

}  // namespace mats::gui::sa
