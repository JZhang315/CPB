#include "modules/mosaic/MosaicSidePanel.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "app/Icons.h"
#include "widgets/EventLogWidget.h"

namespace mats::gui::mosaic {

// ------------------------------------------------------------------------------------------- tile properties

TilePropertiesPanel::TilePropertiesPanel(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  header_ = new QLabel(tr("No tile selected"), this);
  header_->setObjectName(QStringLiteral("sectionTitle"));
  v->addWidget(header_);
  auto* form = new QFormLayout();
  type_ = new QComboBox(this);
  for (int i = 0; i < int(TileType::Count); ++i) type_->addItem(tileTypeName(TileType(i)), i);
  source_ = new QComboBox(this);
  source_->setEditable(false);
  text_ = new QLineEdit(this);
  text_->setPlaceholderText(tr("caption / text (\\n = new line)"));
  auto* imgRow = new QHBoxLayout();
  image_ = new QLineEdit(this);
  image_->setPlaceholderText(tr("logo image (optional)"));
  auto* browse = new QToolButton(this);
  browse->setIcon(Icons::icon(QStringLiteral("folder")));
  imgRow->addWidget(image_, 1);
  imgRow->addWidget(browse);
  auto spin = [this](int max) {
    auto* s = new QSpinBox(this);
    s->setRange(0, max);
    return s;
  };
  x_ = spin(63);
  y_ = spin(63);
  w_ = spin(64);
  h_ = spin(64);
  w_->setMinimum(1);
  h_->setMinimum(1);
  auto* geo = new QHBoxLayout();
  for (auto pair : {qMakePair(QStringLiteral("x"), x_), qMakePair(QStringLiteral("y"), y_), qMakePair(QStringLiteral("w"), w_), qMakePair(QStringLiteral("h"), h_)}) {
    geo->addWidget(new QLabel(pair.first, this));
    geo->addWidget(pair.second);
  }
  form->addRow(tr("Type:"), type_);
  form->addRow(tr("Source:"), source_);
  form->addRow(tr("Text:"), text_);
  form->addRow(tr("Image:"), imgRow);
  form->addRow(tr("Cells:"), geo);
  v->addLayout(form);
  applyButton_ = new QPushButton(tr("Apply"), this);
  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("placeholderNote"));
  status_->setWordWrap(true);
  v->addWidget(applyButton_);
  v->addWidget(status_);
  v->addWidget(new QLabel(tr("Edit mode: drag tiles to move them, drag the corner handle to resize (cell steps), Del removes."), this));
  v->addStretch(1);
  connect(applyButton_, &QPushButton::clicked, this, &TilePropertiesPanel::apply);
  connect(browse, &QToolButton::clicked, this, [this]() {
    const QString p = QFileDialog::getOpenFileName(this, tr("Logo image"), image_->text(), tr("Images (*.png *.jpg *.jpeg *.svg *.bmp)"));
    if (!p.isEmpty()) image_->setText(p);
  });
  setTile(nullptr, 10, 8);
}

void TilePropertiesPanel::setChannels(const MosaicModel* model) {
  const QString cur = source_->currentData().toString();
  source_->clear();
  source_->addItem(tr("(none)"), QString());
  for (const ChannelState& c : model->channels())
    source_->addItem(QStringLiteral("%1%2").arg(c.name, c.radio ? tr(" (radio)") : QString()), c.id);
  const int idx = source_->findData(cur);
  source_->setCurrentIndex(idx >= 0 ? idx : 0);
}

void TilePropertiesPanel::setTile(const TileConfig* tile, int gridColumns, int gridRows) {
  hasTile_ = tile != nullptr;
  for (QWidget* w : std::initializer_list<QWidget*>{type_, source_, text_, image_, x_, y_, w_, h_, applyButton_}) w->setEnabled(hasTile_);
  status_->clear();
  if (!tile) {
    header_->setText(tr("No tile selected"));
    return;
  }
  tile_ = *tile;
  header_->setText(tr("Tile #%1").arg(tile->id));
  type_->setCurrentIndex(int(tile->type));
  const int idx = source_->findData(tile->channelId);
  source_->setCurrentIndex(idx >= 0 ? idx : 0);
  text_->setText(QString(tile->text).replace(QLatin1Char('\n'), QStringLiteral("\\n")));
  image_->setText(tile->imagePath);
  x_->setMaximum(gridColumns - 1);
  y_->setMaximum(gridRows - 1);
  w_->setMaximum(gridColumns);
  h_->setMaximum(gridRows);
  x_->setValue(tile->cells.x());
  y_->setValue(tile->cells.y());
  w_->setValue(tile->cells.width());
  h_->setValue(tile->cells.height());
}

void TilePropertiesPanel::apply() {
  if (!hasTile_) return;
  TileConfig t = tile_;
  t.type = TileType(type_->currentData().toInt());
  t.channelId = source_->currentData().toString();
  t.text = text_->text().replace(QStringLiteral("\\n"), QStringLiteral("\n"));
  t.imagePath = image_->text().trimmed();
  t.cells = QRect(x_->value(), y_->value(), w_->value(), h_->value());
  status_->setText(tr("applied"));
  Q_EMIT tileEdited(t);
}

// ------------------------------------------------------------------------------------------- detection

DetectionPanel::DetectionPanel(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  auto* top = new QFormLayout();
  scope_ = new QComboBox(this);
  scope_->addItems({tr("Global (all tiles)"), tr("Selected tile")});
  override_ = new QCheckBox(tr("Override global settings for this tile"), this);
  top->addRow(tr("Scope:"), scope_);
  top->addRow(QString(), override_);
  v->addLayout(top);
  auto* box = new QGroupBox(tr("Detectors"), this);
  auto* g = new QGridLayout(box);
  g->addWidget(new QLabel(tr("Rule"), box), 0, 0);
  g->addWidget(new QLabel(tr("Duration"), box), 0, 1);
  g->addWidget(new QLabel(tr("Threshold"), box), 0, 2);
  for (int i = 0; i < DetectionSettings::RuleCount; ++i) {
    enabled_[i] = new QCheckBox(DetectionSettings::ruleName(i), box);
    duration_[i] = new QDoubleSpinBox(box);
    duration_[i]->setRange(0.1, 600.0);
    duration_[i]->setDecimals(1);
    duration_[i]->setSuffix(tr(" s"));
    threshold_[i] = new QDoubleSpinBox(box);
    threshold_[i]->setRange(i == DetectionSettings::Silence ? -120.0 : 0.0, i == DetectionSettings::Silence ? 0.0 : 100.0);
    threshold_[i]->setDecimals(1);
    const QString unit = DetectionSettings::thresholdUnit(i);
    if (unit.isEmpty())
      threshold_[i]->setEnabled(false);
    else
      threshold_[i]->setSuffix(QLatin1Char(' ') + unit);
    g->addWidget(enabled_[i], i + 1, 0);
    g->addWidget(duration_[i], i + 1, 1);
    g->addWidget(threshold_[i], i + 1, 2);
    auto edited = [this]() {
      if (!loading_) Q_EMIT settingsEdited();
    };
    connect(enabled_[i], &QCheckBox::toggled, this, edited);
    connect(duration_[i], QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, edited);
    connect(threshold_[i], QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, edited);
  }
  v->addWidget(box);
  auto* note = new QLabel(tr("Thresholds are applied by the mats_qc black / freeze / silence detectors and the TS analyser "
                             "(service / PID loss) once they are attached. Alarms appear in the Alarms tab."),
                          this);
  note->setObjectName(QStringLiteral("placeholderNote"));
  note->setWordWrap(true);
  v->addWidget(note);
  v->addStretch(1);
  connect(scope_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
    if (!loading_) Q_EMIT scopeChanged(Scope(i));
  });
  connect(override_, &QCheckBox::toggled, this, [this]() {
    if (!loading_) Q_EMIT settingsEdited();
  });
}

void DetectionPanel::setSettings(const DetectionSettings& s, Scope scope, bool tileAvailable, bool overrideOn) {
  loading_ = true;
  scope_->setCurrentIndex(int(scope));
  scope_->setItemData(1, tileAvailable ? QVariant() : QVariant(0), Qt::UserRole - 1);  // disable item when no tile
  override_->setVisible(scope == Scope::SelectedTile);
  override_->setChecked(overrideOn);
  const bool editable = scope == Scope::Global || overrideOn;
  for (int i = 0; i < DetectionSettings::RuleCount; ++i) {
    enabled_[i]->setChecked(s.rules[i].enabled);
    duration_[i]->setValue(s.rules[i].durationSec);
    threshold_[i]->setValue(s.rules[i].threshold);
    enabled_[i]->setEnabled(editable);
    duration_[i]->setEnabled(editable);
    threshold_[i]->setEnabled(editable && !DetectionSettings::thresholdUnit(i).isEmpty());
  }
  loading_ = false;
}

DetectionSettings DetectionPanel::settings() const {
  DetectionSettings s;
  for (int i = 0; i < DetectionSettings::RuleCount; ++i) {
    s.rules[i].enabled = enabled_[i]->isChecked();
    s.rules[i].durationSec = duration_[i]->value();
    s.rules[i].threshold = threshold_[i]->value();
  }
  return s;
}

DetectionPanel::Scope DetectionPanel::scope() const { return Scope(qMax(0, scope_->currentIndex())); }

bool DetectionPanel::overrideEnabled() const { return override_->isChecked(); }

// ------------------------------------------------------------------------------------------- side panel

MosaicSidePanel::MosaicSidePanel(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(0, 0, 0, 0);
  tabs_ = new QTabWidget(this);
  tile_ = new TilePropertiesPanel(tabs_);
  detection_ = new DetectionPanel(tabs_);
  auto* alarms = new QWidget(tabs_);
  auto* av = new QVBoxLayout(alarms);
  av->setContentsMargins(2, 2, 2, 2);
  auto* ack = new QPushButton(Icons::icon(QStringLiteral("alarm")), tr("Acknowledge all alarms"), alarms);
  log_ = new EventLogWidget(alarms);
  av->addWidget(ack);
  av->addWidget(log_, 1);
  tabs_->addTab(tile_, tr("Tile"));
  tabs_->addTab(detection_, tr("Detection"));
  tabs_->addTab(alarms, Icons::icon(QStringLiteral("alarm")), tr("Alarms"));
  v->addWidget(tabs_);
  connect(ack, &QPushButton::clicked, this, &MosaicSidePanel::acknowledgeAllRequested);
}

}  // namespace mats::gui::mosaic
