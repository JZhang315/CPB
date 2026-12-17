// Preferences (QSettings backed): General, Analysis (ETR 290 thresholds), Network, Monitoring, Paths.
#pragma once
#include <QDialog>
#include <QString>
#include <QVector>

class QListWidget;
class QStackedWidget;
class QComboBox;
class QSpinBox;
class QCheckBox;
class QTableWidget;
class QLineEdit;

namespace mats::gui {

// ETR 290 threshold definitions with defaults (the analyser in mats_ts reads these through Etr290Thresholds::value()).
struct Etr290Threshold {
  const char* key;      // settings key suffix, e.g. "pat_max_interval"
  const char* label;    // human readable
  double defaultValue;
  const char* unit;     // "ms", "ns", "s"
};

class Etr290Thresholds {
 public:
  static const QVector<Etr290Threshold>& definitions();
  static double value(const QString& key);          // current setting or default
  static void setValue(const QString& key, double v);
  static void restoreDefaults();
};

class PreferencesDialog : public QDialog {
  Q_OBJECT
 public:
  explicit PreferencesDialog(QWidget* parent = nullptr);
  void showPage(const QString& name);  // "General", "Analysis", "Network", "Monitoring", "Paths"

 signals:
  void themeChanged(const QString& theme);
  void settingsChanged();

 private:
  QWidget* buildGeneralPage();
  QWidget* buildAnalysisPage();
  QWidget* buildNetworkPage();
  QWidget* buildMonitoringPage();
  QWidget* buildPathsPage();
  void load();
  void save();

  QListWidget* list_ = nullptr;
  QStackedWidget* pages_ = nullptr;
  // general
  QComboBox* theme_ = nullptr;
  QComboBox* language_ = nullptr;
  QSpinBox* recentCount_ = nullptr;
  QCheckBox* restoreSession_ = nullptr;
  // analysis
  QTableWidget* thresholds_ = nullptr;
  // network
  QSpinBox* bufferKb_ = nullptr;
  QComboBox* interface_ = nullptr;
  QSpinBox* srtLatency_ = nullptr;
  // monitoring
  QTableWidget* snmpTargets_ = nullptr;
  QSpinBox* statusPort_ = nullptr;
  QLineEdit* reportDir_ = nullptr;
  // paths
  QLineEdit* ffmpegPath_ = nullptr;
  QLineEdit* vmafModelPath_ = nullptr;
  QLineEdit* profilesDir_ = nullptr;
};

}  // namespace mats::gui
