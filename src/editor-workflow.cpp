/** @fileoverview Child-widget workflow panels and asynchronous editor output. */
#include "editor.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QCheckBox>
#include <QDir>
#include <QEnterEvent>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

CaptureDocument CaptureEditor::currentDocument() const {
  CaptureDocument document{capture_, selection_, annotations_, backgroundStyle_, recentId_};
  if (screen())
    document.capture.monitor.name = screen()->name();
  return document;
}

void CaptureEditor::restoreDocument(const CaptureDocument &document) {
  if (busy_ || closed_)
    return;
  snapshotDirty_ = false;
  waitForSnapshot();
  textEditor_->hide();
  textEditor_->clear();
  capture_ = document.capture;
  selection_ = document.selection;
  annotations_ = document.annotations;
  backgroundStyle_ = document.background;
  recentId_ = document.recentId;
  quickOutputMode_ = QuickOutputMode::None;
  capturePending_ = false;
  windowMode_ = false;
  hoveredWindow_ = -1;
  dragging_ = false;
  interaction_ = Interaction::None;
  marqueeSelecting_ = false;
  marqueeRect_ = {};
  freehandPoints_.clear();
  selectedAnnotation_ = editingAnnotation_ = -1;
  selectedAnnotations_.clear();
  originalSelectedAnnotations_.clear();
  dragStartStateValid_ = dragChanged_ = false;
  dragStartState_ = {};
  originalAnnotation_ = {};
  originalSelection_ = {};
  colorPaletteOpen_ = customColorPickerOpen_ = false;
  creationConstraintActive_ = false;
  nextMarker_ = 1;
  for (const Annotation &annotation : annotations_)
    if (annotation.kind == Annotation::Kind::Marker)
      nextMarker_ = std::max(nextMarker_, annotation.number + 1);
  redactionLayerCache_ = {};
  redactionBase_ = {};
  cachedCommittedRedactions_.clear();
  redactionBaseStale_ = true;
  backdrop_ = dimmedBackdrop_ = {};
  enterEdit(QStringLiteral("Recent capture · new undo session"));
  update();
}

void CaptureEditor::startOutput(OutputAction action, const QString &path) {
  if (busy_ || closed_ || phase_ != Phase::Edit || dragging_ || selection_.isEmpty())
    return;
  acceptText();
  const CaptureDocument document = currentDocument();
  const OutputFeedback feedback = quickOutputMode_ != QuickOutputMode::None &&
          outputFeedback_ != OutputFeedback::Notification
      ? OutputFeedback::None : outputFeedback_;
  busy_ = true;
  outputPending_ = true;
  if (recentPanel_)
    recentPanel_->hide();
  if (saveAsChooser_)
    saveAsChooser_->hide();
  setStatus(QStringLiteral("Preparing screenshot…"));
  outputWatcher_.setFuture(QtConcurrent::run([document, action, path, feedback] {
    return completeCapture(document, action, path, feedback);
  }));
}

void CaptureEditor::retireWorkingSnapshot() {
  if (snapshotBusy_ || snapshotPath_.isEmpty())
    return;
  const QString runtime = secureRuntimeDirectory();
  if (!runtime.isEmpty() && QFileInfo(snapshotPath_).absolutePath() == runtime &&
      (!QFile::exists(snapshotPath_) || QFile::remove(snapshotPath_)))
    snapshotPath_.clear();
}

void CaptureEditor::closeEvent(QCloseEvent *event) {
  closed_ = true;
  snapshotDirty_ = false;
  retireWorkingSnapshot();
  QWidget::closeEvent(event);
}

void CaptureEditor::enterEvent(QEnterEvent *event) {
  if (!dragging_ && !busy_) {
    cursor_ = event->position();
    if (phase_ == Phase::Select && windowMode_)
      hoveredWindow_ = windowAt(cursor_);
    updatePointerCursor();
    update();
  }
  QWidget::enterEvent(event);
}

void CaptureEditor::positionWorkflowPanel(QWidget *panel) {
  const QSize desired = panel->sizeHint().expandedTo(QSize(280, 180));
  panel->resize(desired.boundedTo(QSize(std::max(1, width() - 24),
                                      std::max(1, height() - 24))));
  panel->move((width() - panel->width()) / 2, (height() - panel->height()) / 2);
  panel->raise();
}

void CaptureEditor::initializeWorkflow() {
  qApp->installEventFilter(this);
  connect(&outputWatcher_, &QFutureWatcher<OutputResult>::finished, this, [this] {
    busy_ = false;
    outputPending_ = false;
    if (closed_)
      return;
    const OutputResult result = outputWatcher_.result();
    if (!result.recentId.isEmpty())
      recentId_ = result.recentId;
    if (!result.completed || !result.warning.isEmpty()) {
      QString status = result.completed ? result.warning : result.error;
      if (!result.exportPath.isEmpty())
        status += QStringLiteral(" · PNG saved: %1").arg(result.exportPath);
      setStatus(status);
      return;
    }
    close();
  });
  QSettings settings(captureSettingsPath(), QSettings::IniFormat);
  showShortcuts_ = settings.value(QStringLiteral("editor/showShortcuts"), true).toBool();
  // Initialize after construction, once the overlay has its final geometry.
  QTimer::singleShot(0, this, [this] {
    if (showShortcuts_ && !closed_) {
      showShortcuts_ = false;
      toggleShortcuts();
    }
  });
}

void CaptureEditor::showSaveAs() {
  if (busy_ || closed_ || dragging_ || phase_ != Phase::Edit)
    return;
  if (!saveAsChooser_) {
    saveAsChooser_ = new QFileDialog(this, QStringLiteral("Save capture as PNG"));
    saveAsChooser_->setObjectName(QStringLiteral("captureSaveAs"));
    saveAsChooser_->setOption(QFileDialog::DontUseNativeDialog);
    saveAsChooser_->setOption(QFileDialog::DontConfirmOverwrite);
    saveAsChooser_->setWindowFlags(Qt::Widget);
    saveAsChooser_->setAcceptMode(QFileDialog::AcceptSave);
    saveAsChooser_->setFileMode(QFileDialog::AnyFile);
    saveAsChooser_->setNameFilter(QStringLiteral("PNG image (*.png)"));
    saveAsChooser_->setDefaultSuffix(QStringLiteral("png"));
    saveAsChooser_->setAccessibleName(QStringLiteral("Save capture as PNG"));
    connect(saveAsChooser_, &QFileDialog::accepted, this, [this] {
      const QStringList paths = saveAsChooser_->selectedFiles();
      if (paths.size() != 1 || !QFileInfo(paths.first()).isAbsolute() ||
          QFileInfo(paths.first()).suffix().compare(QStringLiteral("png"), Qt::CaseInsensitive)) {
        setStatus(QStringLiteral("Choose an absolute PNG destination · draft unchanged"));
        return;
      }
      const QString path = paths.first();
      if (QFileInfo::exists(path)) {
        saveAsChooser_->hide();
        // QFileDialog's overwrite prompt is a top-level window under layer-shell.
        auto *confirm = new QWidget(this);
        confirm->setObjectName(QStringLiteral("captureOverwrite"));
        confirm->setAutoFillBackground(true);
        auto *layout = new QVBoxLayout(confirm);
        auto *label = new QLabel(QStringLiteral("Replace existing PNG?\n%1").arg(path), confirm);
        label->setWordWrap(true);
        layout->addWidget(label);
        auto *replace = new QPushButton(QStringLiteral("Replace PNG"), confirm);
        auto *cancel = new QPushButton(QStringLiteral("Cancel"), confirm);
        layout->addWidget(replace);
        layout->addWidget(cancel);
        connect(replace, &QPushButton::clicked, this, [this, confirm, path] {
          confirm->deleteLater();
          startOutput(OutputAction::Save, path);
        });
        connect(cancel, &QPushButton::clicked, confirm, &QWidget::deleteLater);
        positionWorkflowPanel(confirm);
        confirm->show();
        cancel->setFocus();
        return;
      }
      startOutput(OutputAction::Save, path);
    });
    connect(saveAsChooser_, &QFileDialog::rejected, this, [this] { setFocus(); });
  }
  if (recentPanel_)
    recentPanel_->hide();
  positionWorkflowPanel(saveAsChooser_);
  saveAsChooser_->show();
  saveAsChooser_->setFocus();
}

void CaptureEditor::positionShortcuts() {
  const auto buttons = phase_ == Phase::Edit ? toolbarButtons()
                                            : QVector<ToolbarButton>{};
  const int top = buttons.isEmpty() ? 68 : qCeil(buttons.first().rect.bottom()) + 12;
  shortcutsCard_->resize(std::min(300, std::max(1, width() - 24)),
                          std::min(420, std::max(1, height() - top - 42)));
  shortcutsCard_->move(std::max(0, width() - shortcutsCard_->width() - 12), top);
}

void CaptureEditor::toggleShortcuts() {
  if (!shortcutsCard_) {
    shortcutsCard_ = new QWidget(this);
    shortcutsCard_->setObjectName(QStringLiteral("captureShortcuts"));
    shortcutsCard_->setAutoFillBackground(true);
    auto *layout = new QVBoxLayout(shortcutsCard_);
    auto *close = new QPushButton(QStringLiteral("Hide shortcuts (?)"), shortcutsCard_);
    close->setAccessibleName(QStringLiteral("Hide shortcuts"));
    layout->addWidget(close);
    connect(close, &QPushButton::clicked, this, &CaptureEditor::toggleShortcuts);
    auto *scroll = new QScrollArea(shortcutsCard_);
    scroll->setWidgetResizable(true);
    auto *text = new QLabel(QStringLiteral(
        "V  Select / move layer\nA / L  Arrow / Line\nF / H  Freehand / Highlighter\n"
        "C  Marker    R / D  Rectangle / Redact\nT / X  Text / Cutout\n"
        "Double click  Edit text\n1–6  Color    Wheel  Size / zoom\nO  OCR\n"
        "B / P  Backdrop / Pin\nCtrl+Z  Undo    Ctrl+Shift+Z  Redo\n"
        "Enter  Copy + save\nCtrl+C  Copy (autosave if enabled)\nCtrl+S  Save\n"
        "Ctrl+Shift+S  Save as PNG\nCtrl+H  Recent captures\n"
        "Space  Area / window selection\n?  Toggle shortcuts\nEsc  Close immediately"), scroll);
    text->setWordWrap(true);
    text->setTextInteractionFlags(Qt::TextSelectableByKeyboard | Qt::TextSelectableByMouse);
    scroll->setWidget(text);
    layout->addWidget(scroll);
  }
  showShortcuts_ = !showShortcuts_;
  if (showShortcuts_) {
    positionShortcuts();
    shortcutsCard_->show();
    shortcutsCard_->raise();
  } else {
    shortcutsCard_->hide();
    setFocus();
  }
  QSettings settings(captureSettingsPath(), QSettings::IniFormat);
  settings.setValue(QStringLiteral("editor/showShortcuts"), showShortcuts_);
  update();
}

void CaptureEditor::showRecentCaptures() {
  if (busy_ || closed_ || dragging_)
    return;
  if (recentPanel_ && recentPanel_->isVisible()) {
    recentPanel_->hide();
    setFocus();
    return;
  }
  delete recentPanel_;
  recentPanel_ = new QWidget(this);
  recentPanel_->setObjectName(QStringLiteral("captureRecent"));
  recentPanel_->setAutoFillBackground(true);
  auto *layout = new QVBoxLayout(recentPanel_);
  auto *notice = new QLabel(QStringLiteral("Opening a recent capture replaces this draft. Saved PNGs are unchanged."), recentPanel_);
  notice->setWordWrap(true);
  layout->addWidget(notice);
  auto *list = new QListWidget(recentPanel_);
  list->setAccessibleName(QStringLiteral("Recent captures"));
  QString error;
  const auto captures = recentCaptures(error);
  for (const RecentCapture &recent : captures) {
    auto *item = new QListWidgetItem(recent.createdUtc.toLocalTime().toString(Qt::TextDate), list);
    item->setData(Qt::UserRole, recent.id);
  }
  if (!error.isEmpty())
    notice->setText(error);
  else if (captures.isEmpty())
    notice->setText(QStringLiteral("No recent captures. This draft is unchanged."));
  layout->addWidget(list);
  auto *replace = new QCheckBox(QStringLiteral("Discard this draft and open selected capture"), recentPanel_);
  layout->addWidget(replace);
  auto *open = new QPushButton(QStringLiteral("Open selected"), recentPanel_);
  open->setEnabled(false);
  connect(replace, &QCheckBox::toggled, open, [open, captures](bool checked) {
    open->setEnabled(checked && !captures.isEmpty());
  });
  layout->addWidget(open);
  connect(open, &QPushButton::clicked, this, [this, list, replace] {
    if (!replace->isChecked())
      return;
    if (!list->currentItem())
      return;
    const QString id = list->currentItem()->data(Qt::UserRole).toString();
    if (!validRecentCaptureId(id))
      return;
    CaptureDocument document;
    RecentCapture recent;
    QString error;
    if (!loadRecentCapture(id, document, recent, error)) {
      setStatus(error);
      return;
    }
    restoreDocument(document);
    recentPanel_->hide();
    setFocus();
  });
  auto *clear = new QPushButton(QStringLiteral("Clear history"), recentPanel_);
  layout->addWidget(clear);
  connect(clear, &QPushButton::clicked, this, [this, list, notice, open, replace] {
    QString error;
    if (!clearRecentCaptures(error)) {
      notice->setText(error);
      return;
    }
    list->clear();
    replace->setChecked(false);
    replace->setEnabled(false);
    open->setEnabled(false);
    notice->setText(QStringLiteral("History cleared. Saved PNGs and this draft are unchanged."));
  });
  auto *close = new QPushButton(QStringLiteral("Close recent captures"), recentPanel_);
  layout->addWidget(close);
  connect(close, &QPushButton::clicked, this, [this] { recentPanel_->hide(); setFocus(); });
  if (saveAsChooser_)
    saveAsChooser_->hide();
  positionWorkflowPanel(recentPanel_);
  recentPanel_->show();
  list->setCurrentRow(0);
  list->setFocus();
}
