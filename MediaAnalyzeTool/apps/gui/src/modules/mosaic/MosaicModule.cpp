#include "modules/mosaic/MosaicModule.h"

#include <QAction>
#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMetaMethod>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QPushButton>
#include <QHBoxLayout>
#include <QSplitter>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <functional>

#include "app/Icons.h"
#include "modules/mosaic/MosaicRuntime.h"
#include "modules/mosaic/MosaicSidePanel.h"
#include "modules/mosaic/MosaicWall.h"
#include "modules/mosaic/model/MosaicDemo.h"
#include "widgets/EventLogWidget.h"

namespace mats::gui {

using namespace mosaic;

namespace {
const char* kUserLayoutGroup = "mosaic/layouts";
constexpr int kSimIntervalMs = 80;  // 12.5 fps for the whole wall

QString settingsKey(const QString& name) { return QString::fromLatin1(name.toUtf8().toPercentEncoding()); }
}  // namespace

MosaicModule::MosaicModule(QWidget* parent) : ModuleWidget(parent) {
  model_ = new MosaicModel(this);
  demo_ = new MosaicDemo(model_);
  simTimer_ = new QTimer(this);
  simTimer_->setInterval(kSimIntervalMs);
  connect(simTimer_, &QTimer::timeout, this, &MosaicModule::simulateTick);
  runtime_ = new MosaicRuntime(this, model_);
  buildUi();
  connect(runtime_, &MosaicRuntime::statusMessage, this, &MosaicModule::statusMessage);
  connect(runtime_, &MosaicRuntime::inputsChanged, this, &MosaicModule::updateInfo);
  connect(wall_, &MosaicWall::layoutEdited, runtime_, &MosaicRuntime::applyRequirements);
  connect(this, &MosaicModule::detectionSettingsChanged, runtime_, &MosaicRuntime::applyRequirements);
  connect(model_, &MosaicModel::alarmRaised, this, [this](const QString& id, AlarmType a) { onAlarm(id, a, true); });
  connect(model_, &MosaicModel::alarmCleared, this, [this](const QString& id, AlarmType a) { onAlarm(id, a, false); });
  connect(model_, &MosaicModel::channelsChanged, this, [this]() {
    side_->tilePanel()->setChannels(model_);
    onSelectionChanged(wall_->selectedTile());
    updateInfo();
  });
  applyLayout(MosaicDemo::broadcastWallName());
}

MosaicModule::~MosaicModule() {
  setWallMode(false);
  delete demo_;
}

QString MosaicModule::description() const {
  return tr("Multiviewer wall with free-form layouts, thumbnails, audio meters, EIT, alarms and detection thresholds.");
}

// ------------------------------------------------------------------------------------------------ UI

void MosaicModule::buildUi() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(2, 2, 2, 2);
  layout->setSpacing(2);

  startAction_ = makeAction(QStringLiteral("run"), tr("Start"), tr("Start decoding / monitoring all sources of the wall"));
  stopAction_ = makeAction(QStringLiteral("stop"), tr("Stop"));
  editAction_ = makeAction(QStringLiteral("grid"), tr("Edit layout"), tr("Layout editor: move / resize / add / remove tiles"));
  editAction_->setCheckable(true);
  addAction_ = makeAction(QStringLiteral("add"), tr("Add tile"));
  removeAction_ = makeAction(QStringLiteral("remove"), tr("Remove tile"));
  wallModeAction_ = makeAction(QStringLiteral("fullscreen"), tr("Wall mode"), tr("Full-screen wall without chrome (F11 / Esc to leave)"));
  blinkAction_ = makeAction(QStringLiteral("alarm"), tr("Blink alarms"));
  blinkAction_->setCheckable(true);
  blinkAction_->setChecked(true);
  sidePanelAction_ = makeAction(QStringLiteral("settings"), tr("Side panel"));
  sidePanelAction_->setCheckable(true);
  sidePanelAction_->setChecked(true);
  loadAction_ = makeAction(QStringLiteral("import"), tr("Load layout file..."));
  saveFileAction_ = makeAction(QStringLiteral("export"), tr("Save layout file..."));
  savePresetAction_ = makeAction(QStringLiteral("save"), tr("Save as named layout..."));
  deletePresetAction_ = makeAction(QStringLiteral("clear"), tr("Delete named layout"));
  addInputAction_ = makeAction(QStringLiteral("url"), tr("Add input..."),
                               tr("Add a live input (udp://, rtp://, srt://, http(s) HLS/DASH, ...) or a media file (played in real time and looped)"));
  addFileAction_ = makeAction(QStringLiteral("file"), tr("Add file input..."), tr("Add a TS / MP4 / MKV file, played in real time and looped (demo)"));
  removeInputAction_ = makeAction(QStringLiteral("remove"), tr("Remove input..."));

  toolbar_ = new QToolBar(this);
  toolbar_->setIconSize(QSize(18, 18));
  toolbar_->addWidget(new QLabel(tr(" Layout: "), toolbar_));
  presetCombo_ = new QComboBox(toolbar_);
  presetCombo_->setMinimumWidth(150);
  toolbar_->addWidget(presetCombo_);
  toolbar_->addAction(loadAction_);
  toolbar_->addAction(saveFileAction_);
  toolbar_->addAction(savePresetAction_);
  toolbar_->addAction(deletePresetAction_);
  toolbar_->addSeparator();
  toolbar_->addAction(addInputAction_);
  toolbar_->addAction(addFileAction_);
  toolbar_->addAction(removeInputAction_);
  toolbar_->addSeparator();
  toolbar_->addAction(editAction_);
  auto* addButton = new QToolButton(toolbar_);
  addButton->setDefaultAction(addAction_);
  addButton->setPopupMode(QToolButton::InstantPopup);
  auto* addMenu = new QMenu(addButton);
  for (int i = 0; i < int(TileType::Count); ++i) {
    QAction* a = addMenu->addAction(tileTypeName(TileType(i)));
    connect(a, &QAction::triggered, this, [this, i]() {
      if (wall_->addTile(TileType(i)) < 0) Q_EMIT statusMessage(tr("Mosaic: no free cell - resize or remove a tile first"));
    });
  }
  addButton->setMenu(addMenu);
  toolbar_->addWidget(addButton);
  toolbar_->addAction(removeAction_);
  toolbar_->addSeparator();
  toolbar_->addAction(blinkAction_);
  toolbar_->addAction(wallModeAction_);
  toolbar_->addAction(sidePanelAction_);
  auto* spacer = new QWidget(toolbar_);
  spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  toolbar_->addWidget(spacer);
  info_ = new QLabel(toolbar_);
  info_->setObjectName(QStringLiteral("statusLabel"));
  toolbar_->addWidget(info_);
  layout->addWidget(toolbar_);

  splitter_ = new QSplitter(Qt::Horizontal, this);
  wall_ = new MosaicWall(model_, splitter_);
  side_ = new MosaicSidePanel(splitter_);
  side_->setMinimumWidth(240);
  splitter_->addWidget(wall_);
  splitter_->addWidget(side_);
  splitter_->setStretchFactor(0, 5);
  splitter_->setStretchFactor(1, 1);
  splitter_->setCollapsible(0, false);
  splitter_->setSizes({1200, 280});
  layout->addWidget(splitter_, 1);

  connect(startAction_, &QAction::triggered, this, &MosaicModule::startMonitoring);
  connect(stopAction_, &QAction::triggered, this, &MosaicModule::stopMonitoring);
  connect(addInputAction_, &QAction::triggered, this, [this]() { promptAddInput(-1); });
  connect(addFileAction_, &QAction::triggered, this, [this]() {
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Add file inputs"), QString(),
                                                            tr("Media files (*.ts *.m2ts *.mts *.trp *.mp4 *.mov *.mkv *.mxf *.mpg);;All files (*)"));
    for (const QString& f : files) addInput(f);
  });
  connect(removeInputAction_, &QAction::triggered, this, [this]() {
    const QStringList in = runtime_->inputs();
    if (in.isEmpty()) return;
    bool ok = false;
    const QString pick = QInputDialog::getItem(this, tr("Remove input"), tr("Input:"), in, 0, false, &ok);
    if (ok) runtime_->removeInput(pick);
  });
  connect(editAction_, &QAction::toggled, this, [this](bool on) {
    wall_->setEditMode(on);
    addAction_->setEnabled(on);
    removeAction_->setEnabled(on);
    if (on) side_->tabs()->setCurrentIndex(0);
  });
  addAction_->setEnabled(false);
  removeAction_->setEnabled(false);
  connect(addAction_, &QAction::triggered, this, [this]() { wall_->addTile(TileType::Video); });
  connect(removeAction_, &QAction::triggered, this, [this]() { wall_->removeTile(wall_->selectedTile()); });
  connect(blinkAction_, &QAction::toggled, wall_, &MosaicWall::setBlinkEnabled);
  connect(wallModeAction_, &QAction::triggered, this, [this]() { setWallMode(!isWallMode()); });
  connect(sidePanelAction_, &QAction::toggled, side_, &QWidget::setVisible);
  connect(presetCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int) { applyLayout(presetCombo_->currentText()); });
  connect(loadAction_, &QAction::triggered, this, [this]() {
    const QString path = QFileDialog::getOpenFileName(this, tr("Load mosaic layout"), QString(), tr("Mosaic layout (*.json)"));
    if (path.isEmpty()) return;
    QString err;
    if (!loadLayoutFile(path, &err)) QMessageBox::warning(this, tr("Load layout"), err);
  });
  connect(saveFileAction_, &QAction::triggered, this, [this]() {
    const QString path = QFileDialog::getSaveFileName(this, tr("Save mosaic layout"), currentLayoutName() + QStringLiteral(".json"), tr("Mosaic layout (*.json)"));
    if (path.isEmpty()) return;
    QString err;
    if (!saveLayoutFile(path, &err)) QMessageBox::warning(this, tr("Save layout"), err);
  });
  connect(savePresetAction_, &QAction::triggered, this, [this]() {
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save layout"), tr("Layout name:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (ok && !name.isEmpty() && !saveUserLayout(name)) QMessageBox::warning(this, tr("Save layout"), tr("'%1' is a built-in preset name.").arg(name));
  });
  connect(deletePresetAction_, &QAction::triggered, this, [this]() { deleteUserLayout(presetCombo_->currentText()); });

  connect(wall_, &MosaicWall::selectionChanged, this, &MosaicModule::onSelectionChanged);
  connect(wall_, &MosaicWall::tileActivated, this, [this](int id) {
    soloTile(id);
    listenTile(wall_->soloTile() >= 0 ? id : wall_->listeningTile());
    runtime_->applyRequirements();
  });
  connect(wall_, &MosaicWall::contextMenuRequested, this, &MosaicModule::showContextMenu);
  connect(wall_, &MosaicWall::layoutEdited, this, [this]() {
    onSelectionChanged(wall_->selectedTile());
    updateInfo();
  });
  connect(side_->tilePanel(), &TilePropertiesPanel::tileEdited, this, [this](const TileConfig& t) {
    if (!wall_->updateTile(t)) Q_EMIT statusMessage(tr("Mosaic: tile overlaps another tile or leaves the grid"));
  });
  connect(side_->detectionPanel(), &DetectionPanel::scopeChanged, this, [this](DetectionPanel::Scope) { refreshDetectionPanel(); });
  connect(side_->detectionPanel(), &DetectionPanel::settingsEdited, this, [this]() {
    DetectionPanel* dp = side_->detectionPanel();
    if (dp->scope() == DetectionPanel::Scope::Global) {
      global_ = dp->settings();
    } else if (const TileConfig* cur = wall_->wallLayout().tile(wall_->selectedTile())) {
      TileConfig t = *cur;
      t.overrideDetection = dp->overrideEnabled();
      t.detection = t.overrideDetection ? dp->settings() : global_;
      wall_->updateTile(t);
    }
    refreshDetectionPanel();
    Q_EMIT detectionSettingsChanged();
  });
  connect(side_, &MosaicSidePanel::acknowledgeAllRequested, this, [this]() { model_->acknowledge(QString()); });
  updateInfo();
  stopAction_->setEnabled(false);
}

QList<QAction*> MosaicModule::toolbarActions() const { return {startAction_, stopAction_, editAction_, wallModeAction_}; }

// ------------------------------------------------------------------------------------------------ layouts

QStringList MosaicModule::presetNames() { return MosaicDemo::presetNames(); }

QStringList MosaicModule::userLayoutNames() const {
  QSettings s;
  s.beginGroup(QLatin1String(kUserLayoutGroup));
  QStringList names;
  for (const QString& k : s.childKeys()) names << QString::fromUtf8(QByteArray::fromPercentEncoding(k.toUtf8()));
  s.endGroup();
  names.sort(Qt::CaseInsensitive);
  return names;
}

void MosaicModule::refreshPresetCombo() {
  presetCombo_->blockSignals(true);
  presetCombo_->clear();
  for (const QString& n : presetNames()) presetCombo_->addItem(Icons::icon(QStringLiteral("mosaic")), n);
  const QStringList user = userLayoutNames();
  if (!user.isEmpty()) presetCombo_->insertSeparator(presetCombo_->count());
  for (const QString& n : user) presetCombo_->addItem(Icons::icon(QStringLiteral("save")), n);
  if (presetCombo_->findText(layoutName_) < 0 && !layoutName_.isEmpty()) presetCombo_->addItem(Icons::icon(QStringLiteral("file")), layoutName_);
  presetCombo_->setCurrentIndex(qMax(0, presetCombo_->findText(layoutName_)));
  presetCombo_->blockSignals(false);
  deletePresetAction_->setEnabled(userLayoutNames().contains(layoutName_));
}

QString MosaicModule::currentLayoutName() const { return layoutName_; }

bool MosaicModule::applyLayout(const QString& name) {
  WallLayout l;
  if (presetNames().contains(name)) {
    l = MosaicDemo::preset(name);
  } else {
    QSettings s;
    s.beginGroup(QLatin1String(kUserLayoutGroup));
    const QString text = s.value(settingsKey(name)).toString();
    s.endGroup();
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
    if (!doc.isObject()) return false;
    l = WallLayout::fromJson(doc.object());
  }
  l.name = name;
  wall_->setWallLayout(l);
  layoutName_ = name;
  refreshPresetCombo();
  updateInfo();
  return true;
}

bool MosaicModule::saveUserLayout(const QString& name) {
  if (name.isEmpty() || presetNames().contains(name)) return false;
  WallLayout l = wall_->wallLayout();
  l.name = name;
  QSettings s;
  s.beginGroup(QLatin1String(kUserLayoutGroup));
  s.setValue(settingsKey(name), QString::fromUtf8(QJsonDocument(l.toJson()).toJson(QJsonDocument::Compact)));
  s.endGroup();
  layoutName_ = name;
  refreshPresetCombo();
  Q_EMIT statusMessage(tr("Mosaic: layout '%1' saved").arg(name));
  return true;
}

bool MosaicModule::deleteUserLayout(const QString& name) {
  if (presetNames().contains(name)) return false;
  QSettings s;
  s.beginGroup(QLatin1String(kUserLayoutGroup));
  const bool existed = s.contains(settingsKey(name));
  s.remove(settingsKey(name));
  s.endGroup();
  refreshPresetCombo();
  return existed;
}

bool MosaicModule::loadLayoutFile(const QString& path, QString* error) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    if (error) *error = tr("Cannot read %1: %2").arg(path, f.errorString());
    return false;
  }
  QJsonParseError pe;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
  if (!doc.isObject()) {
    if (error) *error = tr("%1 is not a mosaic layout: %2").arg(path, pe.errorString());
    return false;
  }
  QString warn;
  WallLayout l = WallLayout::fromJson(doc.object(), &warn);
  if (l.name.isEmpty()) l.name = QFileInfo(path).completeBaseName();
  wall_->setWallLayout(l);
  layoutName_ = l.name;
  refreshPresetCombo();
  updateInfo();
  if (!warn.isEmpty()) Q_EMIT statusMessage(tr("Mosaic: %1").arg(warn));
  return true;
}

bool MosaicModule::saveLayoutFile(const QString& path, QString* error) const {
  WallLayout l = wall_->wallLayout();
  l.name = layoutName_;
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = tr("Cannot write %1: %2").arg(path, f.errorString());
    return false;
  }
  f.write(QJsonDocument(l.toJson()).toJson(QJsonDocument::Indented));
  return true;
}

// ------------------------------------------------------------------------------------------------ selection / detection

void MosaicModule::onSelectionChanged(int tileId) {
  const TileConfig* t = wall_->wallLayout().tile(tileId);
  side_->tilePanel()->setTile(t, wall_->wallLayout().columns, wall_->wallLayout().rows);
  refreshDetectionPanel();
  if (!t) return;
  const ChannelState* c = model_->channel(t->channelId);
  mats::Json j = mats::Json::object();
  j.set("tile", t->id);
  j.set("type", tileTypeId(t->type).toStdString());
  j.set("cells", QStringLiteral("%1,%2 %3x%4").arg(t->cells.x()).arg(t->cells.y()).arg(t->cells.width()).arg(t->cells.height()).toStdString());
  if (c) {
    j.set("service", c->name.toStdString());
    j.set("source", c->source.toStdString());
    j.set("service_id", c->serviceId);
    j.set("now", c->nowText.toStdString());
    j.set("next", c->nextText.toStdString());
    j.set("alarm", c->alarmBanner().toStdString());
  }
  showSelection(j);
}

void MosaicModule::refreshDetectionPanel() {
  DetectionPanel* dp = side_->detectionPanel();
  const TileConfig* t = wall_->wallLayout().tile(wall_->selectedTile());
  if (dp->scope() == DetectionPanel::Scope::SelectedTile && t)
    dp->setSettings(t->overrideDetection ? t->detection : global_, DetectionPanel::Scope::SelectedTile, true, t->overrideDetection);
  else
    dp->setSettings(global_, DetectionPanel::Scope::Global, t != nullptr, false);
}

DetectionSettings MosaicModule::detectionSettings(int tileId) const {
  const TileConfig* t = wall_->wallLayout().tile(tileId);
  return t && t->overrideDetection ? t->detection : global_;
}

void MosaicModule::setGlobalDetectionSettings(const DetectionSettings& settings) {
  global_ = settings;
  refreshDetectionPanel();
  Q_EMIT detectionSettingsChanged();
}

// ------------------------------------------------------------------------------------------------ context menu / solo

void MosaicModule::soloTile(int tileId) { wall_->setSolo(wall_->soloTile() == tileId ? -1 : tileId); }

void MosaicModule::listenTile(int tileId) {
  wall_->setListening(tileId);
  const TileConfig* t = wall_->wallLayout().tile(wall_->listeningTile());
  const QString ch = t ? t->channelId : QString();
  Q_EMIT listenRequested(ch);
  // No audio output: the GUI is built without QtMultimedia, the tile keeps its level meters (see MosaicRuntime.h).
  if (const ChannelState* c = model_->channel(ch))
    Q_EMIT statusMessage(tr("Mosaic: audio of %1 - level meters only (audio playback needs QtMultimedia, not part of this build)").arg(c->name));
}

void MosaicModule::showContextMenu(int tileId, const QPoint& globalPos) {
  QMenu menu(this);
  // QMenu::addAction(text, receiver, functor) is deprecated in recent Qt 6: connect explicitly.
  auto add = [this](QMenu* m, const QIcon& icon, const QString& text, std::function<void()> fn) {
    QAction* a = m->addAction(icon, text);
    connect(a, &QAction::triggered, this, std::move(fn));
    return a;
  };
  const TileConfig* t = wall_->wallLayout().tile(tileId);
  if (t) {
    const ChannelState* c = model_->channel(t->channelId);
    menu.addSection(c ? c->name : tileTypeName(t->type));
    add(&menu, QIcon(), wall_->soloTile() == tileId ? tr("Leave solo") : tr("Solo (enlarge)"), [this, tileId]() {
      soloTile(tileId);
      runtime_->applyRequirements();
    });
    QAction* listen = add(&menu, QIcon(), tr("Listen to audio"), [this, tileId]() { listenTile(wall_->listeningTile() == tileId ? -1 : tileId); });
    listen->setCheckable(true);
    listen->setChecked(wall_->listeningTile() == tileId);
    QMenu* assign = menu.addMenu(tr("Assign source"));
    for (const ChannelState& ch : model_->channels()) {
      QAction* a = add(assign, QIcon(), ch.name, [this, tileId, id = ch.id]() {
        if (const TileConfig* cur = wall_->wallLayout().tile(tileId)) {
          TileConfig copy = *cur;
          copy.channelId = id;
          wall_->updateTile(copy);
        }
      });
      a->setCheckable(true);
      a->setChecked(ch.id == t->channelId);
    }
    assign->addSeparator();
    add(assign, Icons::icon(QStringLiteral("url")), tr("Input URL / service..."), [this, tileId]() { promptAddInput(tileId); });
    QMenu* type = menu.addMenu(tr("Tile type"));
    for (int i = 0; i < int(TileType::Count); ++i) {
      QAction* a = add(type, QIcon(), tileTypeName(TileType(i)), [this, tileId, i]() {
        if (const TileConfig* cur = wall_->wallLayout().tile(tileId)) {
          TileConfig copy = *cur;
          copy.type = TileType(i);
          wall_->updateTile(copy);
        }
      });
      a->setCheckable(true);
      a->setChecked(int(t->type) == i);
    }
    QAction* ack = add(&menu, Icons::icon(QStringLiteral("alarm")), tr("Acknowledge alarm"), [this, id = t->channelId]() { model_->acknowledge(id); });
    ack->setEnabled(c && c->hasAlarm() && !c->acknowledged);
    QAction* open = add(&menu, Icons::icon(QStringLiteral("stream_analyzer")), tr("Open in Stream Analyzer"),
                        [this, src = c ? c->source : QString()]() { Q_EMIT openSourceRequested(QStringLiteral("stream_analyzer"), src); });
    open->setEnabled(c && !c->source.isEmpty());
    if (wall_->editMode()) {
      menu.addSeparator();
      add(&menu, Icons::icon(QStringLiteral("remove")), tr("Remove tile"), [this, tileId]() { wall_->removeTile(tileId); });
    }
    menu.addSeparator();
  }
  menu.addAction(editAction_);
  menu.addAction(wallModeAction_);
  menu.exec(globalPos);
}

// ------------------------------------------------------------------------------------------------ wall mode

bool MosaicModule::handleFullScreenRequest() {
  setWallMode(!isWallMode());
  return true;
}

void MosaicModule::setWallMode(bool on) {
  if (on == isWallMode()) return;
  if (on) {
    wallWindow_ = new QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint);
    wallWindow_->setAttribute(Qt::WA_DeleteOnClose, false);
    wallWindow_->setWindowTitle(tr("MATS Mosaic - %1").arg(layoutName_));
    auto* l = new QVBoxLayout(wallWindow_);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(wall_);
    for (const QKeySequence& k : {QKeySequence(Qt::Key_F11), QKeySequence(Qt::Key_Escape)}) {
      auto* sc = new QShortcut(k, wallWindow_);
      connect(sc, &QShortcut::activated, this, [this]() {
        if (wall_->soloTile() >= 0)
          wall_->setSolo(-1);
        else
          setWallMode(false);
      });
    }
    wallWindow_->showFullScreen();
    wall_->setFocus();
    Q_EMIT statusMessage(tr("Mosaic: wall mode - press F11 or Esc to return"));
  } else {
    splitter_->insertWidget(0, wall_);
    wall_->show();
    wallWindow_->hide();
    wallWindow_->deleteLater();
    wallWindow_ = nullptr;
  }
}

// ------------------------------------------------------------------------------------------------ run / alarms

void MosaicModule::startMonitoring() {
  if (running_) return;
  running_ = true;
  QStringList sources;
  for (const TileConfig& t : wall_->wallLayout().tiles)
    if (const ChannelState* c = model_->channel(t.channelId))
      if (!c->source.isEmpty() && !sources.contains(c->source)) sources << c->source;
  if (runtime_->hasInputs()) {
    simulating_ = false;
    if (demoPopulated_) {  // drop the synthetic services of an earlier simulation
      model_->clear();
      demoPopulated_ = false;
    }
    for (const QString& url : runtime_->inputs()) sources << url;
    runtime_->start();
    Q_EMIT startRequested(sources);
    Q_EMIT statusMessage(tr("Mosaic: monitoring %1 input(s)").arg(runtime_->inputs().size()));
  } else if (isSignalConnected(QMetaMethod::fromSignal(&MosaicModule::startRequested))) {
    simulating_ = false;
    Q_EMIT startRequested(sources);
  } else {
    // No real input configured: labelled simulation.
    simulating_ = true;
    if (model_->channels().isEmpty()) {
      demo_->populate();
      demoPopulated_ = true;
    }
    simTimer_->start();
    Q_EMIT statusMessage(tr("Mosaic: no inputs - running a SIMULATION with ~40 synthetic services (use Add input for real streams)"));
  }
  startAction_->setEnabled(false);
  stopAction_->setEnabled(true);
  updateInfo();
}

void MosaicModule::stopMonitoring() {
  if (!running_) return;
  running_ = false;
  simTimer_->stop();
  runtime_->stop();
  if (!simulating_) Q_EMIT stopRequested();
  simulating_ = false;
  startAction_->setEnabled(true);
  stopAction_->setEnabled(false);
  updateInfo();
}

void MosaicModule::activated() {
  ModuleWidget::activated();
  if (running_ && simulating_) simTimer_->start();
}

void MosaicModule::deactivated() {
  ModuleWidget::deactivated();
  if (!isWallMode()) simTimer_->stop();  // keep CPU low while the wall is not visible
}

void MosaicModule::simulateTick() {
  demo_->tick(simFrame_++);
  if (simFrame_ % 12 == 0) updateInfo();
}

void MosaicModule::onAlarm(const QString& channelId, AlarmType alarm, bool raised) {
  const ChannelState* c = model_->channel(channelId);
  mats::Event e;
  e.wallTimeNs = QDateTime::currentMSecsSinceEpoch() * 1000000;
  e.source = c ? c->name.toStdString() : channelId.toStdString();
  const bool audio = alarm == AlarmType::Silence;
  const bool video = alarm == AlarmType::Black || alarm == AlarmType::Freeze || alarm == AlarmType::FreezeSilence || alarm == AlarmType::AspectError;
  e.category = audio ? "Audio" : (video ? "Video" : "QoS");
  e.code = alarmCode(alarm).toStdString();
  e.serviceId = c ? c->serviceId : -1;
  e.severity = raised ? (alarmSeverity(alarm) >= 2 ? mats::Severity::Error : mats::Severity::Warning) : mats::Severity::Info;
  e.message = (raised ? tr("%1 raised").arg(alarmText(alarm)) : tr("%1 cleared").arg(alarmText(alarm))).toStdString();
  e.details = mats::Json::object().set("simulation", simulating_);
  side_->alarmLog()->addEvent(e);
  Q_EMIT eventEmitted(e);
  updateInfo();
}

void MosaicModule::updateInfo() {
  int video = 0;
  for (const TileConfig& t : wall_->wallLayout().tiles)
    if (t.type == TileType::Video) ++video;
  info_->setText(tr("%1 tiles (%2 video) on %3x%4, %5 services, %6 inputs, %7 alarms%8")
                     .arg(wall_->wallLayout().tiles.size())
                     .arg(video)
                     .arg(wall_->wallLayout().columns)
                     .arg(wall_->wallLayout().rows)
                     .arg(model_->channels().size())
                     .arg(runtime_ ? runtime_->inputs().size() : 0)
                     .arg(model_->activeAlarmCount())
                     .arg(running_ ? (simulating_ ? tr("  -  SIMULATION") : tr("  -  running")) : tr("  -  stopped")));
}

// ------------------------------------------------------------------------------------------------ ModuleWidget

bool MosaicModule::openSource(const QString& pathOrUrl, QString* error) {
  if (!ModuleWidget::openSource(pathOrUrl, error)) return false;
  addInput(currentSource());
  return true;
}

QString MosaicModule::addInput(const QString& url) {
  const QString key = runtime_->addInput(url);
  if (key.isEmpty()) return key;
  if (running_ && simulating_) stopMonitoring();
  if (!running_) startMonitoring();
  updateInfo();
  return key;
}

bool MosaicModule::assignInput(int tileId, const QString& url, int serviceId) {
  const QString id = runtime_->ensureChannel(url, qMax(0, serviceId));
  bool ok = false;
  if (const TileConfig* cur = wall_->wallLayout().tile(tileId)) {
    TileConfig copy = *cur;
    copy.channelId = id;
    if (copy.type != TileType::Video && copy.type != TileType::Teletext && copy.type != TileType::Subtitle) copy.type = TileType::Video;
    ok = wall_->updateTile(copy);
  }
  addInput(url);
  runtime_->applyRequirements();
  return ok;
}

void MosaicModule::promptAddInput(int tileId) {
  QDialog dlg(this);
  dlg.setWindowTitle(tileId >= 0 ? tr("Assign input to tile") : tr("Add input"));
  auto* form = new QFormLayout(&dlg);
  auto* url = new QLineEdit(&dlg);
  url->setPlaceholderText(QStringLiteral("udp://239.1.1.1:1234, srt://host:9000, https://.../index.m3u8, /path/file.ts"));
  url->setMinimumWidth(420);
  auto* browse = new QPushButton(tr("File..."), &dlg);
  auto* row = new QHBoxLayout();
  row->addWidget(url, 1);
  row->addWidget(browse);
  form->addRow(tr("URL / file:"), row);
  auto* sid = new QSpinBox(&dlg);
  sid->setRange(0, 65535);
  sid->setSpecialValueText(tr("first service"));
  if (tileId >= 0) form->addRow(tr("Service id:"), sid);
  form->addRow(new QLabel(tr("Files are played in real time and looped. All services of the input become channels."), &dlg));
  auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
  form->addRow(box);
  connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  connect(browse, &QPushButton::clicked, &dlg, [&dlg, url]() {
    const QString f = QFileDialog::getOpenFileName(&dlg, tr("Media file"), QString(), tr("Media files (*.ts *.m2ts *.mp4 *.mov *.mkv *.mpg);;All files (*)"));
    if (!f.isEmpty()) url->setText(f);
  });
  if (dlg.exec() != QDialog::Accepted || url->text().trimmed().isEmpty()) return;
  if (tileId >= 0)
    assignInput(tileId, url->text().trimmed(), sid->value());
  else
    addInput(url->text().trimmed());
}

QJsonObject MosaicModule::saveState() const {
  QJsonObject o;
  WallLayout l = wall_->wallLayout();
  l.name = layoutName_;
  o.insert(QStringLiteral("layout"), l.toJson());
  o.insert(QStringLiteral("detection"), global_.toJson());
  o.insert(QStringLiteral("blink"), blinkAction_->isChecked());
  o.insert(QStringLiteral("sidePanel"), sidePanelAction_->isChecked());
  o.insert(QStringLiteral("splitter"), QString::fromLatin1(splitter_->saveState().toBase64()));
  o.insert(QStringLiteral("inputs"), QJsonArray::fromStringList(runtime_->inputs()));
  return o;
}

void MosaicModule::restoreState(const QJsonObject& o) {
  if (o.contains(QStringLiteral("layout"))) {
    WallLayout l = WallLayout::fromJson(o.value(QStringLiteral("layout")).toObject());
    if (!l.tiles.isEmpty()) {
      wall_->setWallLayout(l);
      layoutName_ = l.name;
      refreshPresetCombo();
    }
  }
  if (o.contains(QStringLiteral("detection"))) global_ = DetectionSettings::fromJson(o.value(QStringLiteral("detection")).toObject());
  blinkAction_->setChecked(o.value(QStringLiteral("blink")).toBool(true));
  sidePanelAction_->setChecked(o.value(QStringLiteral("sidePanel")).toBool(true));
  splitter_->restoreState(QByteArray::fromBase64(o.value(QStringLiteral("splitter")).toString().toLatin1()));
  for (const QJsonValue& v : o.value(QStringLiteral("inputs")).toArray())
    if (!v.toString().isEmpty()) runtime_->addInput(v.toString());  // started with Start (not automatically)
  refreshDetectionPanel();
  updateInfo();
}

QString MosaicModule::reportFileFilter() const { return tr("JSON wall status (*.json);;Alarm log CSV (*.csv)"); }

bool MosaicModule::exportReport(const QString& path, QString* error) {
  if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) return side_->alarmLog()->exportCsv(path, error);
  mats::Json root = mats::Json::object();
  root.set("module", moduleId().toStdString());
  root.set("generated", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString());
  root.set("layout", layoutName_.toStdString());
  root.set("simulation", simulating_);
  mats::Json ins = mats::Json::array();
  for (const QString& u : runtime_->inputs()) ins.push_back(u.toStdString());
  root.set("inputs", ins);
  mats::Json chans = mats::Json::array();
  for (const ChannelState& c : model_->channels()) {
    mats::Json alarms = mats::Json::array();
    for (AlarmType a : c.alarms) alarms.push_back(alarmCode(a).toStdString());
    chans.push_back(mats::Json::object()
                        .set("id", c.id.toStdString())
                        .set("name", c.name.toStdString())
                        .set("source", c.source.toStdString())
                        .set("service_id", c.serviceId)
                        .set("radio", c.radio)
                        .set("now", c.nowText.toStdString())
                        .set("next", c.nextText.toStdString())
                        .set("has_picture", !c.picture.isNull())
                        .set("levels_db", [&c]() {
                          mats::Json a = mats::Json::array();
                          for (float l : c.levels) a.push_back(double(l));
                          return a;
                        }())
                        .set("alarms", alarms)
                        .set("acknowledged", c.acknowledged));
  }
  root.set("channels", chans);
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  f.write(QByteArray::fromStdString(root.dump(2)));
  return true;
}

void MosaicModule::selfTest() {
  stopMonitoring();
  applyLayout(MosaicDemo::broadcastWallName());
  demo_->populate();
  demoPopulated_ = true;
  for (int i = 0; i < 4; ++i) demo_->tick(i);
  simFrame_ = 4;
  // exercise editor / solo / listening paths without leaving them active
  wall_->setEditMode(true);
  wall_->setSelectedTile(1);
  wall_->grab();
  wall_->setEditMode(false);
  soloTile(1);
  wall_->grab();
  soloTile(1);
  listenTile(1);
  startMonitoring();
  Q_EMIT statusMessage(tr("Mosaic: selftest - broadcast wall preset with simulated services"));
}

}  // namespace mats::gui
