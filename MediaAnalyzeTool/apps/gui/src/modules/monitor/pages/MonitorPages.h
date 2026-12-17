// DVB Monitor pages besides the dashboard: Thumbs, Video quality (NR blocking / blurring / ringing + bitrate, gauges,
// thumbnail), Loudness table, ETR 290 per input and Settings (SNMP, thresholds, web dashboard).
#pragma once
#include <QHash>
#include <QJsonObject>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QTableWidget;

namespace mats::gui {
class Etr290GridWidget;
class GaugeWidget;
class PlotWidget;
class TableWidgetBase;
class VideoView;
}  // namespace mats::gui

namespace mats::gui::monitor {

class MonitorModel;
struct VqSample;
class ThumbCanvas;

class ThumbsPage : public QWidget {
  Q_OBJECT
 public:
  ThumbsPage(MonitorModel* model, QWidget* parent = nullptr);
  void setColumns(int columns);
  int visibleCount() const;

 signals:
  void programActivated(const QString& inputId, int program);

 private:
  MonitorModel* model_;
  QSlider* grid_ = nullptr;
  QLabel* gridLabel_ = nullptr;
  QLineEdit* search_ = nullptr;
  ThumbCanvas* canvas_ = nullptr;
};

class VideoQualityPage : public QWidget {
  Q_OBJECT
 public:
  VideoQualityPage(MonitorModel* model, QWidget* parent = nullptr);
  void selectProgram(const QString& inputId, int program);

 private:
  void refreshPrograms();
  void reload();
  void addSample(const QString& inputId, int program, const VqSample& s);
  QString currentInput() const;
  int currentProgram() const;

  MonitorModel* model_;
  QComboBox* program_ = nullptr;
  QLabel* title_ = nullptr;
  PlotWidget* vqPlot_ = nullptr;
  PlotWidget* bitratePlot_ = nullptr;
  int sBlocking_ = -1, sBlurring_ = -1, sRinging_ = -1, sBitrate_ = -1;
  GaugeWidget* blurring_ = nullptr;
  GaugeWidget* ringing_ = nullptr;
  GaugeWidget* blocking_ = nullptr;
  VideoView* thumb_ = nullptr;
  QLabel* thumbInfo_ = nullptr;
};

class LoudnessPage : public QWidget {
  Q_OBJECT
 public:
  LoudnessPage(MonitorModel* model, QWidget* parent = nullptr);
  void setTarget(double lufs, double toleranceLu, double maxTruePeak);
  int rowCount() const;
  int outOfToleranceCount() const { return outOfTolerance_; }
  TableWidgetBase* table() const { return table_; }

 private:
  void reload();
  MonitorModel* model_;
  QDoubleSpinBox* target_ = nullptr;
  QDoubleSpinBox* tolerance_ = nullptr;
  QDoubleSpinBox* truePeak_ = nullptr;
  QLabel* summary_ = nullptr;
  TableWidgetBase* table_ = nullptr;
  int outOfTolerance_ = 0;
};

class Etr290Page : public QWidget {
  Q_OBJECT
 public:
  Etr290Page(MonitorModel* model, QWidget* parent = nullptr);
  void selectInput(const QString& inputId);
  Etr290GridWidget* grid(const QString& inputId);

 private:
  void refreshInputs();
  void apply(const QString& inputId, const QString& code);
  MonitorModel* model_;
  QComboBox* input_ = nullptr;
  QStackedWidget* stack_ = nullptr;
  QHash<QString, Etr290GridWidget*> grids_;
};

struct MonitorSettings {
  struct SnmpTarget {
    QString host;
    int port = 162;
    QString community = QStringLiteral("public");
  };
  bool snmpEnabled = false;
  QVector<SnmpTarget> targets;
  int heartbeatSec = 60;
  double blurringThreshold = 40, ringingThreshold = 50, blockingThreshold = 30;  // %
  double loudnessTarget = -23, loudnessTolerance = 1, maxTruePeak = -1;
  double silenceSec = 3, freezeSec = 2, blackSec = 2;
  bool webEnabled = true;
  int webPort = 1570;
  QString webBind = QStringLiteral("0.0.0.0");
  QJsonObject toJson() const;
  static MonitorSettings fromJson(const QJsonObject& o);
};

class SettingsPage : public QWidget {
  Q_OBJECT
 public:
  explicit SettingsPage(QWidget* parent = nullptr);
  MonitorSettings settings() const;
  void setSettings(const MonitorSettings& s);
  QString dashboardUrl() const;

 signals:
  void settingsChanged();
  void testTrapRequested();

 private:
  void changed();
  bool loading_ = false;
  QCheckBox* snmpEnabled_ = nullptr;
  QTableWidget* targets_ = nullptr;
  QSpinBox* heartbeat_ = nullptr;
  QDoubleSpinBox* blurring_ = nullptr;
  QDoubleSpinBox* ringing_ = nullptr;
  QDoubleSpinBox* blocking_ = nullptr;
  QDoubleSpinBox* loudTarget_ = nullptr;
  QDoubleSpinBox* loudTol_ = nullptr;
  QDoubleSpinBox* truePeak_ = nullptr;
  QDoubleSpinBox* silence_ = nullptr;
  QDoubleSpinBox* freeze_ = nullptr;
  QDoubleSpinBox* black_ = nullptr;
  QCheckBox* webEnabled_ = nullptr;
  QSpinBox* webPort_ = nullptr;
  QLineEdit* webBind_ = nullptr;
  QLabel* webUrl_ = nullptr;
};

}  // namespace mats::gui::monitor
