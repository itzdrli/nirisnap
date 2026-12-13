/** @fileoverview Windows-style in-place screenshot selector, floating toolbar,
 *  essential annotations, 1-click OCR, and DMS-themed rendering.
 */
#include "editor.hpp"
#include "dms.hpp"
#include "eyedropper.hpp"
#include "icons.hpp"

#include <QtConcurrent/QtConcurrentRun>

#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDebug>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QScreen>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace {
constexpr std::array<const char *, 6> kColorNames{
    "#ff3b30", "#ff9500", "#ffd60a", "#34c759", "#0a84ff", "#ffffff"};
constexpr std::array<qreal, 3> kStrokeSizes{2.5, 4.5, 8.0};
constexpr std::array<qreal, 3> kTextSizes{3.2, 5.2, 8.5};
constexpr std::array<const char *, 3> kTextSizeNames{"S", "M", "L"};
constexpr qreal kMinimumRedactionExtent = 5.0;
constexpr int kBackdropDim = 143;

constexpr qreal kToolbarHeight = 38.0;
constexpr qreal kToolbarPadX = 6.0;
constexpr qreal kButtonWidth = 32.0;
constexpr qreal kButtonHeight = 30.0;
constexpr qreal kButtonGap = 3.0;
constexpr qreal kDividerSpace = 9.0;
constexpr qreal kSubBarHeight = 34.0;

bool hasEndpointHandles(const Annotation &annotation) {
  if (annotation.kind == Annotation::Kind::Redaction)
    return annotation.points.isEmpty();
  return annotation.kind == Annotation::Kind::Arrow ||
         annotation.kind == Annotation::Kind::Line ||
         annotation.kind == Annotation::Kind::Rectangle ||
         annotation.kind == Annotation::Kind::Spotlight;
}

bool showsSelectionBounds(const Annotation &annotation) {
  return annotation.kind != Annotation::Kind::Arrow &&
         annotation.kind != Annotation::Kind::Line;
}

bool isStrokeAnnotation(const Annotation &annotation) {
  return annotation.kind == Annotation::Kind::Freehand ||
         annotation.kind == Annotation::Kind::Highlighter ||
         (annotation.kind == Annotation::Kind::Redaction &&
          !annotation.points.isEmpty());
}

qreal strokeHitTolerance(const Annotation &annotation) {
  if (annotation.kind == Annotation::Kind::Highlighter ||
      annotation.kind == Annotation::Kind::Redaction)
    return std::max<qreal>(10.0, annotation.size * 2.8 + 4.0);
  return std::max<qreal>(8.0, annotation.size + 4.0);
}

bool supportsCreationConstraint(CaptureEditor::Tool tool) {
  return tool == CaptureEditor::Tool::Arrow ||
         tool == CaptureEditor::Tool::Line ||
         tool == CaptureEditor::Tool::Rectangle ||
         tool == CaptureEditor::Tool::Spotlight;
}

QString toolAction(CaptureEditor::Tool tool) {
  switch (tool) {
  case CaptureEditor::Tool::Select:
    return QStringLiteral("tool-select");
  case CaptureEditor::Tool::Arrow:
    return QStringLiteral("tool-arrow");
  case CaptureEditor::Tool::Line:
    return QStringLiteral("tool-line");
  case CaptureEditor::Tool::Spotlight:
    return QStringLiteral("tool-spotlight");
  case CaptureEditor::Tool::Freehand:
    return QStringLiteral("tool-freehand");
  case CaptureEditor::Tool::Highlighter:
    return QStringLiteral("tool-highlighter");
  case CaptureEditor::Tool::Marker:
    return QStringLiteral("tool-marker");
  case CaptureEditor::Tool::Rectangle:
    return QStringLiteral("tool-rectangle");
  case CaptureEditor::Tool::Redact:
    return QStringLiteral("tool-redact");
  case CaptureEditor::Tool::Text:
    return QStringLiteral("tool-text");
  case CaptureEditor::Tool::Ocr:
    return QStringLiteral("tool-ocr");
  case CaptureEditor::Tool::Eyedropper:
    return QStringLiteral("tool-eyedropper");
  case CaptureEditor::Tool::Cutout:
    return QStringLiteral("tool-cutout");
  }
  return {};
}

QString redactionModeLabel(RedactionStyle style, bool brush) {
  if (style == RedactionStyle::Blur)
    return brush ? QStringLiteral("柔边涂抹模糊") : QStringLiteral("柔和框选模糊");
  if (style == RedactionStyle::Solid)
    return brush ? QStringLiteral("纯黑涂抹") : QStringLiteral("纯黑遮挡");
  return brush ? QStringLiteral("涂抹马赛克") : QStringLiteral("框选马赛克");
}

qreal constrainedRedactionCoordinate(qreal candidate, qreal fixed,
                                     qreal original) {
  return original <= fixed
             ? std::min(candidate, fixed - kMinimumRedactionExtent)
             : std::max(candidate, fixed + kMinimumRedactionExtent);
}

QPointF constrainedRedactionEndpoint(const QPointF &candidate,
                                     const QPointF &fixed,
                                     const QPointF &original) {
  return {
      constrainedRedactionCoordinate(candidate.x(), fixed.x(), original.x()),
      constrainedRedactionCoordinate(candidate.y(), fixed.y(), original.y())};
}

void drawToastPill(QPainter &painter, const QRect &bounds,
                   const QString &text) {
  if (text.isEmpty())
    return;
  const DmsTheme &theme = dmsTheme();
  painter.setFont(dmsUiFont(13, true));
  const int pillWidth = painter.fontMetrics().horizontalAdvance(text) + 28;
  const QRectF pill((bounds.width() - pillWidth) / 2.0, 18.0, pillWidth, 30.0);
  painter.setPen(QPen(theme.outline, 1));
  painter.setBrush(theme.surfaceContainer);
  painter.drawRoundedRect(pill, 9, 9);
  painter.setPen(theme.onSurface);
  painter.drawText(pill, Qt::AlignCenter, text);
}

void drawInstantTooltip(QPainter &painter, const QRect &bounds,
                        const QRectF &anchor, const QString &text,
                        bool preferBelow) {
  if (text.isEmpty())
    return;
  const DmsTheme &theme = dmsTheme();
  painter.setFont(dmsUiFont(12, false));
  const qreal tipW = painter.fontMetrics().horizontalAdvance(text) + 20;
  const qreal tipH = 26;
  const qreal x = std::clamp(anchor.center().x() - tipW / 2.0, 8.0,
                             std::max(8.0, bounds.width() - tipW - 8.0));
  qreal y = preferBelow ? (anchor.bottom() + 6) : (anchor.top() - tipH - 6);
  if (y < 6)
    y = anchor.bottom() + 6;
  if (y + tipH > bounds.height() - 6)
    y = anchor.top() - tipH - 6;
  const QRectF pill(x, y, tipW, tipH);
  painter.setPen(QPen(theme.outline, 1));
  painter.setBrush(theme.surfaceContainer);
  painter.drawRoundedRect(pill, 7, 7);
  painter.setPen(theme.onSurface);
  painter.drawText(pill, Qt::AlignCenter, text);
}

void drawHelpSheet(QPainter &painter, const QRect &bounds) {
  const DmsTheme &theme = dmsTheme();
  const QVector<QPair<QString, QString>> entries{
      {QStringLiteral("Enter / 双击"), QStringLiteral("复制到剪贴板并完成")},
      {QStringLiteral("右键"), QStringLiteral("退回上一步 / 重新框选 / 退出")},
      {QStringLiteral("Ctrl+S"), QStringLiteral("保存图片到 Screenshots")},
      {QStringLiteral("R / A / L / F"), QStringLiteral("矩形 / 箭头 / 直线 / 画笔")},
      {QStringLiteral("D"), QStringLiteral("打码（切换框选/涂抹/纯黑）")},
      {QStringLiteral("T"), QStringLiteral("文字标注")},
      {QStringLiteral("O"), QStringLiteral("一键 OCR 识别选区文字")},
      {QStringLiteral("P"), QStringLiteral("原地贴图到屏幕")},
      {QStringLiteral("↑↓←→"), QStringLiteral("1px 微调选区（Shift 10px）")},
      {QStringLiteral("Ctrl+Z / Y"), QStringLiteral("撤销 / 重做")}};
  const qreal w = 360;
  const qreal h = entries.size() * 22 + 24;
  const QRectF panel((bounds.width() - w) / 2.0, (bounds.height() - h) / 2.0, w,
                     h);
  painter.setPen(QPen(theme.primary, 1.2));
  painter.setBrush(theme.surfaceContainer);
  painter.drawRoundedRect(panel, 12, 12);
  painter.setFont(dmsUiFont(12, false));
  for (int i = 0; i < entries.size(); ++i) {
    const qreal y = panel.top() + 12 + i * 22;
    painter.setPen(theme.primary);
    painter.drawText(QRectF(panel.left() + 16, y, 110, 20),
                     Qt::AlignLeft | Qt::AlignVCenter, entries.at(i).first);
    painter.setPen(theme.onSurface);
    painter.drawText(QRectF(panel.left() + 130, y, w - 146, 20),
                     Qt::AlignLeft | Qt::AlignVCenter, entries.at(i).second);
  }
}

QString backgroundName(BackgroundStyle style) {
  switch (style) {
  case BackgroundStyle::None:
    return QStringLiteral("无背景");
  case BackgroundStyle::Aurora:
    return QStringLiteral("Aurora");
  case BackgroundStyle::Sunset:
    return QStringLiteral("Sunset");
  case BackgroundStyle::Lagoon:
    return QStringLiteral("Lagoon");
  case BackgroundStyle::Violet:
    return QStringLiteral("Violet");
  }
  return {};
}
} // namespace

QPointF constrainedCreationEndpoint(CaptureEditor::Tool tool,
                                    const QPointF &start, const QPointF &end) {
  const QPointF delta = end - start;
  if (tool == CaptureEditor::Tool::Rectangle ||
      tool == CaptureEditor::Tool::Spotlight) {
    const qreal extent = std::max(std::abs(delta.x()), std::abs(delta.y()));
    if (qFuzzyIsNull(extent))
      return end;
    const qreal xDirection = delta.x() < 0 ? -1.0 : 1.0;
    const qreal yDirection = delta.y() < 0 ? -1.0 : 1.0;
    return start + QPointF(xDirection * extent, yDirection * extent);
  }
  if (tool == CaptureEditor::Tool::Arrow || tool == CaptureEditor::Tool::Line) {
    const qreal length = QLineF(start, end).length();
    if (qFuzzyIsNull(length))
      return end;
    constexpr qreal angleStep = std::numbers::pi_v<qreal> / 4.0;
    const qreal angle =
        std::round(std::atan2(delta.y(), delta.x()) / angleStep) * angleStep;
    return start + QPointF(std::cos(angle) * length, std::sin(angle) * length);
  }
  return end;
}

CaptureEditor::CaptureEditor(CaptureData capture, CaptureMode mode,
                             QuickOutputMode quickOutput,
                             const std::atomic_bool *termination,
                             QWidget *parent)
    : QWidget(parent), capture_(std::move(capture)), initialMode_(mode),
      quickOutputMode_(quickOutput), termination_(termination) {
  setWindowTitle(QStringLiteral("Nirisnap"));
  setWindowFlags(Qt::Window | Qt::FramelessWindowHint |
                 Qt::WindowStaysOnTopHint);
  setAttribute(Qt::WA_TranslucentBackground);
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);

  annotationSize_ = kStrokeSizes.at(static_cast<std::size_t>(strokeSizeIndex_));

  for (QScreen *screen : QGuiApplication::screens()) {
    if (screen->name() == capture_.monitor.name) {
      setGeometry(screen->geometry());
      break;
    }
  }
  if (geometry().isEmpty() && QGuiApplication::primaryScreen())
    setGeometry(QGuiApplication::primaryScreen()->geometry());
  cursor_ = mapFromGlobal(QCursor::pos());

  textEditor_ = new QLineEdit(this);
  textEditor_->hide();
  textEditor_->setFrame(false);
  textEditor_->setTextMargins(2, 0, 2, 0);
  textEditor_->installEventFilter(this);
  connect(
      textEditor_, &QLineEdit::textChanged, this, [this](const QString &text) {
        const QFontMetrics metrics(textEditor_->font());
        const int desiredWidth = std::max(
            64, metrics.horizontalAdvance(text + QStringLiteral("   ")));
        const int availableWidth =
            std::max(64, qRound(editImageRect().right() - textEditor_->x()));
        textEditor_->resize(std::min(desiredWidth, availableWidth),
                            textEditor_->height());
      });

  connect(&ocrWatcher_, &QFutureWatcher<OcrResult>::finished, this, [this] {
    const OcrResult result = ocrWatcher_.result();
    busy_ = false;
    if (!result.error.isEmpty()) {
      setStatus(result.error, 3000);
      return;
    }
    QString clipboardError;
    if (!copyTextToClipboard(result.text, clipboardError)) {
      setStatus(clipboardError, 3000);
      return;
    }
    QString preview = result.text.simplified();
    if (preview.size() > 36)
      preview = preview.left(36) + QStringLiteral("…");
    sendCaptureNotification(
        QStringLiteral("OCR 已复制: %1").arg(preview));
    if (result.closeOnSuccess) {
      close();
      return;
    }
    setStatus(QStringLiteral("已识别并复制文字"), 2400);
  });

  connect(&snapshotWatcher_, &QFutureWatcher<bool>::finished, this, [this] {
    snapshotBusy_ = false;
    snapshotWriteOk_ = snapshotWatcher_.result();
    if (snapshotDirty_)
      startSnapshotRender();
  });

  connect(&captureWatcher_, &QFutureWatcher<CaptureJob>::finished, this,
          [this] {
            capturePending_ = false;
            const CaptureJob job = captureWatcher_.result();
            if (!job.ok) {
              setStatus(QStringLiteral("屏幕捕获失败"), 3000);
              emit captureReady(false, job.error);
              update();
              return;
            }
            capture_ = job.capture;
            redactionBaseStale_ = true;
            switch (pendingMode_) {
            case CaptureMode::Fullscreen:
              selection_ = QRectF(QPointF(), capture_.previewSize);
              enterEdit();
              break;
            case CaptureMode::Window:
              windowMode_ = true;
              hoveredWindow_ = windowAt(cursor_);
              break;
            case CaptureMode::Region:
              hoveredWindow_ = windowAt(cursor_);
              break;
            case CaptureMode::File:
              break;
            }
            updatePointerCursor();
            update();
            emit captureReady(true, {});
          });

  connect(&windowWatcher_, &QFutureWatcher<WindowJob>::finished, this, [this] {
    windowPending_ = false;
    const WindowJob job = windowWatcher_.result();
    if (job.outcome == CaptureOutcome::Cancelled)
      return;
    if (job.outcome == CaptureOutcome::Error) {
      setStatus(QStringLiteral("窗口捕获失败: %1").arg(job.error), 3000);
      update();
      return;
    }
    capture_.source = job.image;
    capture_.previewSize = job.scaledSize;
    initialMode_ = CaptureMode::File;
    selection_ = QRectF(QPointF(), job.scaledSize);
    redactionBaseStale_ = true;
    windowMode_ = false;
    enterEdit();
  });

  connect(&pinWatcher_, &QFutureWatcher<QImage>::finished, this, [this] {
    pinPending_ = false;
    const QString path = pendingPinPath_;
    const QRect pinRect = pendingPinGeometry_;
    const QImage image = pinWatcher_.result();
    QString error;
    if (image.isNull() || !saveTemporarySnapshot(image, path, error)) {
      --pinCount_;
      setStatus(error.isEmpty() ? QStringLiteral("无法生成贴图") : error, 3000);
      return;
    }
    QStringList args{QStringLiteral("--pin"), path};
    if (!pinRect.isEmpty()) {
      args << QStringLiteral("--pin-geometry")
           << QStringLiteral("%1,%2,%3,%4")
                  .arg(pinRect.x())
                  .arg(pinRect.y())
                  .arg(pinRect.width())
                  .arg(pinRect.height());
    }
    if (!capture_.monitor.name.isEmpty())
      args << QStringLiteral("--pin-screen") << capture_.monitor.name;

    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                 args)) {
      QFile::remove(path);
      --pinCount_;
      setStatus(QStringLiteral("无法启动贴图进程"), 3000);
      return;
    }
    close();
  });

  if (capture_.source.isNull()) {
    capturePending_ = true;
    pendingMode_ = mode;
  } else if (mode == CaptureMode::Fullscreen || mode == CaptureMode::File) {
    selection_ = QRectF(QPointF(), capture_.previewSize);
    enterEdit();
  } else if (mode == CaptureMode::Window) {
    windowMode_ = true;
    hoveredWindow_ = windowAt(cursor_);
  } else {
    hoveredWindow_ = windowAt(cursor_);
  }
  updatePointerCursor();
}

CaptureEditor::~CaptureEditor() {
  if (windowWatcher_.isRunning())
    windowWatcher_.waitForFinished();
  snapshotDirty_ = false;
  waitForSnapshot();
  if (snapshotPath_.isEmpty() || !QFile::exists(snapshotPath_))
    return;
  const QString runtime = secureRuntimeDirectory();
  if (!runtime.isEmpty() && QFileInfo(snapshotPath_).absolutePath() == runtime)
    QFile::remove(snapshotPath_);
}

bool CaptureEditor::isInPlaceMode() const {
  return initialMode_ != CaptureMode::File &&
         backgroundStyle_ == BackgroundStyle::None &&
         !capture_.previewSize.isEmpty() && capture_.previewSize == size();
}

bool CaptureEditor::hasSubToolbar() const {
  return tool_ == Tool::Rectangle || tool_ == Tool::Arrow ||
         tool_ == Tool::Line || tool_ == Tool::Freehand ||
         tool_ == Tool::Highlighter || tool_ == Tool::Marker ||
         tool_ == Tool::Redact || tool_ == Tool::Text;
}

bool CaptureEditor::eventFilter(QObject *watched, QEvent *event) {
  if (watched == textEditor_ && event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
      acceptText();
      return true;
    }
    if (key->key() == Qt::Key_Escape) {
      textEditor_->clear();
      textEditor_->hide();
      editingAnnotation_ = -1;
      setFocus(Qt::OtherFocusReason);
      update();
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

QColor CaptureEditor::annotationColor() const {
  if (usingCustomColor_)
    return customColor_;
  return QColor(QString::fromLatin1(
      kColorNames.at(static_cast<std::size_t>(colorIndex_))));
}

QRectF CaptureEditor::annotationBounds(const Annotation &annotation) const {
  if (annotation.kind == Annotation::Kind::Marker) {
    const qreal diameter = std::max<qreal>(24.0, annotation.size * 6.0);
    return {annotation.start.x() - diameter / 2.0,
            annotation.start.y() - diameter / 2.0, diameter, diameter};
  }
  if (annotation.kind == Annotation::Kind::Text) {
    const QFontMetricsF metrics(annotationTextFont(annotation.size));
    return {annotation.start.x(), annotation.start.y() - metrics.ascent(),
            metrics.horizontalAdvance(annotation.text), metrics.height()};
  }
  if (isStrokeAnnotation(annotation)) {
    if (annotation.points.isEmpty())
      return {};
    qreal left = annotation.points.first().x();
    qreal right = left;
    qreal top = annotation.points.first().y();
    qreal bottom = top;
    for (const QPointF &point : annotation.points) {
      left = std::min(left, point.x());
      right = std::max(right, point.x());
      top = std::min(top, point.y());
      bottom = std::max(bottom, point.y());
    }
    const qreal pad = annotation.kind == Annotation::Kind::Redaction
                          ? std::max<qreal>(10.0, annotation.size * 2.6)
                          : 0.0;
    return QRectF(QPointF(left - pad, top - pad),
                  QPointF(right + pad, bottom + pad));
  }
  return QRectF(annotation.start, annotation.end).normalized();
}

QRectF CaptureEditor::selectedAnnotationsBounds() const {
  QRectF bounds;
  bool initialized = false;
  for (const int index : selectedAnnotations_) {
    if (index < 0 || index >= annotations_.size())
      continue;
    const QRectF annotation = annotationBounds(annotations_.at(index));
    if (annotation.isEmpty())
      continue;
    bounds = initialized ? bounds.united(annotation) : annotation;
    initialized = true;
  }
  return initialized ? bounds : QRectF();
}

bool CaptureEditor::annotationSelected(int index) const {
  return selectedAnnotations_.contains(index);
}

CaptureEditor::Interaction
CaptureEditor::selectedHandleAt(const QPointF &point) const {
  if (selectedAnnotation_ < 0 || selectedAnnotation_ >= annotations_.size())
    return Interaction::None;
  const Annotation &selected = annotations_.at(selectedAnnotation_);
  const qreal tolerance = 9.0 / std::max<qreal>(editScale(), 0.01);
  const QRectF bounds = annotationBounds(selected);
  const bool endpoints = hasEndpointHandles(selected);
  const QPointF first = endpoints ? selected.start : bounds.topLeft();
  const QPointF last = endpoints ? selected.end : bounds.bottomRight();
  if (endpoints && QLineF(point, first).length() <= tolerance)
    return Interaction::ResizeStart;
  if (QLineF(point, last).length() <= tolerance)
    return Interaction::ResizeEnd;
  return Interaction::None;
}

int CaptureEditor::annotationAt(const QPointF &point) const {
  const auto containsPoint = [this, &point](const Annotation &annotation) {
    if (annotation.kind == Annotation::Kind::Arrow ||
        annotation.kind == Annotation::Kind::Line) {
      const QPointF delta = annotation.end - annotation.start;
      const qreal lengthSquared = delta.x() * delta.x() + delta.y() * delta.y();
      if (lengthSquared <= 0)
        return false;
      const QPointF fromStart = point - annotation.start;
      const qreal t =
          std::clamp((fromStart.x() * delta.x() + fromStart.y() * delta.y()) /
                         lengthSquared,
                     0.0, 1.0);
      const QPointF closest = annotation.start + delta * t;
      return QLineF(point, closest).length() <=
             std::max<qreal>(8.0, annotation.size + 4.0);
    }
    if (isStrokeAnnotation(annotation)) {
      const qreal tolerance = strokeHitTolerance(annotation);
      if (annotation.points.size() == 1)
        return QLineF(point, annotation.points.first()).length() <= tolerance;
      for (int pointIndex = 1; pointIndex < annotation.points.size();
           ++pointIndex) {
        const QLineF segment(annotation.points.at(pointIndex - 1),
                             annotation.points.at(pointIndex));
        if (segment.length() <= 0)
          continue;
        const QPointF delta = segment.p2() - segment.p1();
        const QPointF fromStart = point - segment.p1();
        const qreal lengthSquared =
            delta.x() * delta.x() + delta.y() * delta.y();
        const qreal t =
            std::clamp((fromStart.x() * delta.x() + fromStart.y() * delta.y()) /
                           lengthSquared,
                       0.0, 1.0);
        const QPointF closest = segment.p1() + delta * t;
        if (QLineF(point, closest).length() <= tolerance)
          return true;
      }
      return false;
    }
    const QRectF bounds = annotationBounds(annotation);
    if (annotation.kind == Annotation::Kind::Rectangle) {
      const qreal tolerance = std::max<qreal>(7.0, annotation.size + 3.0);
      const QRectF outer =
          bounds.adjusted(-tolerance, -tolerance, tolerance, tolerance);
      const QRectF inner =
          bounds.adjusted(tolerance, tolerance, -tolerance, -tolerance);
      return outer.contains(point) &&
             (inner.isEmpty() || !inner.contains(point));
    }
    return bounds.adjusted(-7, -7, 7, 7).contains(point);
  };

  for (const int layer : {0, 1, 2}) {
    for (int index = annotations_.size() - 1; index >= 0; --index) {
      const Annotation &annotation = annotations_.at(index);
      const int annotationLayer =
          annotation.kind == Annotation::Kind::Spotlight
              ? 1
              : annotation.kind == Annotation::Kind::Redaction ? 2 : 0;
      if (annotationLayer != layer)
        continue;
      if (layer == 1) {
        if (spotlightPath(annotation).contains(point))
          return index;
        continue;
      }
      if (containsPoint(annotation))
        return index;
    }
  }
  return -1;
}

int CaptureEditor::hoveredSpotlightAt(const QPointF &position) const {
  if (dragging_ || !editImageRect().contains(position))
    return -1;
  const int index = annotationAt(toAnnotationPoint(position));
  if (index < 0 || annotations_.at(index).kind != Annotation::Kind::Spotlight)
    return -1;
  return index;
}

void CaptureEditor::scaleSelectedAnnotation(qreal factor) {
  if (selectedAnnotation_ < 0 || selectedAnnotation_ >= annotations_.size())
    return;
  recordEdit();
  Annotation &annotation = annotations_[selectedAnnotation_];
  if (annotation.kind == Annotation::Kind::Spotlight) {
    annotation.magnification =
        std::clamp(annotation.magnification * factor, 1.0, 4.0);
    scheduleSnapshot();
    return;
  }
  const QPointF center = annotationBounds(annotation).center();
  qreal geometryFactor = factor;
  if (annotation.kind == Annotation::Kind::Redaction &&
      annotation.points.isEmpty()) {
    const QRectF bounds = annotationBounds(annotation);
    if (bounds.width() > 0 && bounds.height() > 0) {
      geometryFactor =
          std::max({factor, kMinimumRedactionExtent / bounds.width(),
                    kMinimumRedactionExtent / bounds.height()});
    }
  }
  const auto scaledPoint = [center, geometryFactor](const QPointF &point) {
    return center + (point - center) * geometryFactor;
  };
  if (hasEndpointHandles(annotation)) {
    annotation.start = scaledPoint(annotation.start);
    annotation.end = scaledPoint(annotation.end);
    annotation.size = std::clamp(annotation.size * geometryFactor, 2.0, 30.0);
  } else if (isStrokeAnnotation(annotation)) {
    for (QPointF &point : annotation.points)
      point = scaledPoint(point);
    if (!annotation.points.isEmpty()) {
      annotation.start = annotation.points.first();
      annotation.end = annotation.points.last();
    }
    annotation.size = std::clamp(annotation.size * factor, 2.0, 30.0);
  } else if (annotation.kind == Annotation::Kind::Marker) {
    annotation.size = std::clamp(annotation.size * factor, 2.0, 30.0);
  } else if (annotation.kind == Annotation::Kind::Text) {
    annotation.size = std::clamp(annotation.size * factor, 1.0, 24.0);
    annotation.start += center - annotationBounds(annotation).center();
  }
  scheduleSnapshot();
}

QRectF CaptureEditor::normalizedSelection(const QPointF &first,
                                          const QPointF &second) const {
  const QRectF bounds(QPointF(), QSizeF(width(), height()));
  const QPointF a(std::clamp(first.x(), bounds.left(), bounds.right()),
                  std::clamp(first.y(), bounds.top(), bounds.bottom()));
  const QPointF b(std::clamp(second.x(), bounds.left(), bounds.right()),
                  std::clamp(second.y(), bounds.top(), bounds.bottom()));
  return QRectF(a, b).normalized();
}

QRectF CaptureEditor::editImageRect() const {
  if (selection_.isEmpty())
    return {};
  if (isInPlaceMode())
    return selection_;
  if (dragging_ && interaction_ >= Interaction::CropTopLeft &&
      !originalSelection_.isEmpty()) {
    const qreal scale = cropDragImageRect_.width() / originalSelection_.width();
    return {cropDragImageRect_.topLeft() +
                (selection_.topLeft() - originalSelection_.topLeft()) * scale,
            selection_.size() * scale};
  }
  const QRectF available(30, 68, std::max(1, width() - 60),
                         std::max(1, height() - 126));
  const qreal margin =
      backgroundStyle_ == BackgroundStyle::None ? 0 : kCaptureBackgroundMargin;
  const QSizeF framed = selection_.size() + QSizeF(2 * margin, 2 * margin);
  const qreal scale = std::min<qreal>({1.0, available.width() / framed.width(),
                                       available.height() / framed.height()});
  const QSizeF shown = selection_.size() * scale;
  return {available.center().x() - shown.width() / 2.0,
          available.center().y() - shown.height() / 2.0, shown.width(),
          shown.height()};
}

QRectF CaptureEditor::editFrameRect() const {
  const QRectF image = editImageRect();
  const qreal margin = backgroundStyle_ == BackgroundStyle::None
                           ? 0
                           : kCaptureBackgroundMargin * editScale();
  return image.adjusted(-margin, -margin, margin, margin);
}

QVector<QRectF> CaptureEditor::cropHandleRects() const {
  const QRectF image = editImageRect();
  if (image.isEmpty())
    return {};
  constexpr qreal size = 8.0;
  const qreal half = size / 2.0;
  const std::array<QPointF, 8> centers{
      image.topLeft(),
      QPointF(image.center().x(), image.top()),
      image.topRight(),
      QPointF(image.right(), image.center().y()),
      image.bottomRight(),
      QPointF(image.center().x(), image.bottom()),
      image.bottomLeft(),
      QPointF(image.left(), image.center().y())};
  QVector<QRectF> handles;
  handles.reserve(static_cast<qsizetype>(centers.size()));
  for (const QPointF &center : centers)
    handles.push_back({center.x() - half, center.y() - half, size, size});
  return handles;
}

int CaptureEditor::cropHandleAt(const QPointF &point) const {
  const QRectF image = editImageRect();
  if (image.isEmpty())
    return -1;
  const QVector<QRectF> handles = cropHandleRects();
  for (int index = 0; index < handles.size(); ++index) {
    if (handles.at(index).adjusted(-5, -5, 5, 5).contains(point))
      return index;
  }
  // Allow dragging anywhere along the 4 selection borders like Windows tools.
  constexpr qreal edgeBand = 5.0;
  const bool inX =
      point.x() >= image.left() - edgeBand && point.x() <= image.right() + edgeBand;
  const bool inY =
      point.y() >= image.top() - edgeBand && point.y() <= image.bottom() + edgeBand;
  if (inX && std::abs(point.y() - image.top()) <= edgeBand)
    return 1; // Top
  if (inY && std::abs(point.x() - image.right()) <= edgeBand)
    return 3; // Right
  if (inX && std::abs(point.y() - image.bottom()) <= edgeBand)
    return 5; // Bottom
  if (inY && std::abs(point.x() - image.left()) <= edgeBand)
    return 7; // Left
  return -1;
}

qreal CaptureEditor::editScale() const {
  return selection_.width() > 0 ? editImageRect().width() / selection_.width()
                                : 1.0;
}

QPointF CaptureEditor::toAnnotationPoint(const QPointF &position) const {
  const QRectF image = editImageRect();
  const qreal scale = std::max<qreal>(editScale(), 0.001);
  return {std::clamp((position.x() - image.left()) / scale, 0.0,
                     selection_.width()),
          std::clamp((position.y() - image.top()) / scale, 0.0,
                     selection_.height())};
}

QPointF
CaptureEditor::toUnclampedAnnotationPoint(const QPointF &position) const {
  const QRectF image = editImageRect();
  const qreal scale = std::max<qreal>(editScale(), 0.001);
  return {(position.x() - image.left()) / scale,
          (position.y() - image.top()) / scale};
}

QRectF CaptureEditor::sourceRect(const QRectF &logicalRect) const {
  if (capture_.source.isNull() || capture_.previewSize.isEmpty())
    return {};
  const qreal scaleX =
      capture_.source.width() / static_cast<qreal>(capture_.previewSize.width());
  const qreal scaleY =
      capture_.source.height() / static_cast<qreal>(capture_.previewSize.height());
  return {logicalRect.x() * scaleX, logicalRect.y() * scaleY,
          logicalRect.width() * scaleX, logicalRect.height() * scaleY};
}

int CaptureEditor::windowAt(const QPointF &position) const {
  for (int index = capture_.windows.size() - 1; index >= 0; --index) {
    if (capture_.windows.at(index).rect.contains(position.toPoint()))
      return index;
  }
  return -1;
}

int CaptureEditor::windowInDirection(int current, int key) const {
  if (capture_.windows.isEmpty())
    return -1;

  const QPointF origin = current >= 0 && current < capture_.windows.size()
                             ? capture_.windows.at(current).rect.center()
                             : cursor_;
  int best = -1;
  qreal bestScore = std::numeric_limits<qreal>::max();
  for (int index = 0; index < capture_.windows.size(); ++index) {
    if (index == current)
      continue;
    const QPointF delta = capture_.windows.at(index).rect.center() - origin;
    qreal along = 0;
    qreal across = 0;
    if (key == Qt::Key_Left && delta.x() < 0) {
      along = -delta.x();
      across = std::abs(delta.y());
    } else if (key == Qt::Key_Right && delta.x() > 0) {
      along = delta.x();
      across = std::abs(delta.y());
    } else if (key == Qt::Key_Up && delta.y() < 0) {
      along = -delta.y();
      across = std::abs(delta.x());
    } else if (key == Qt::Key_Down && delta.y() > 0) {
      along = delta.y();
      across = std::abs(delta.x());
    } else {
      continue;
    }
    const qreal score = along + across * 1.75;
    if (score < bestScore) {
      best = index;
      bestScore = score;
    }
  }
  return best;
}

QRectF CaptureEditor::floatingToolbarRect() const {
  const QRectF frame = editFrameRect();
  if (frame.isEmpty())
    return {};
  // 12 compact buttons (11 * 32 + 1 * 38) + 2 dividers + side padding
  constexpr int normalButtons = 11;
  constexpr qreal copyButtonW = 38.0;
  constexpr qreal totalButtonsW =
      normalButtons * kButtonWidth + copyButtonW + 9 * kButtonGap +
      2 * kDividerSpace;
  const qreal barW = totalButtonsW + 2 * kToolbarPadX;
  const qreal barH = kToolbarHeight;

  const qreal extraSubH = hasSubToolbar() ? (kSubBarHeight + 6.0) : 0.0;
  qreal x = frame.right() - barW;
  x = std::clamp(x, 8.0, std::max(8.0, width() - barW - 8.0));

  qreal y = frame.bottom() + 8.0;
  if (y + barH + extraSubH > height() - 8.0) {
    const qreal aboveY = frame.top() - 8.0 - barH;
    if (aboveY - extraSubH >= 8.0) {
      y = aboveY;
    } else if (aboveY >= 8.0 && y + barH > height() - 8.0) {
      y = aboveY;
    } else {
      // Tall / fullscreen selection: float neatly inside bottom-right
      y = std::min(frame.bottom() - barH - extraSubH - 10.0,
                   height() - barH - extraSubH - 10.0);
      y = std::max(8.0, y);
      x = std::clamp(frame.right() - barW - 10.0, 8.0,
                     std::max(8.0, width() - barW - 8.0));
    }
  }
  return {x, y, barW, barH};
}

QRectF CaptureEditor::subToolbarRect() const {
  if (!hasSubToolbar())
    return {};
  const QRectF mainBar = floatingToolbarRect();
  if (mainBar.isEmpty())
    return {};

  qreal subW = 0;
  if (tool_ == Tool::Redact) {
    const int sizeButtons = redactBrushMode_ ? 3 : 0;
    subW = 2 * kToolbarPadX + 4 * 30.0 + 3 * 4.0 +
           (sizeButtons > 0 ? (kDividerSpace + 3 * 24.0 + 2 * 3.0) : 0.0);
  } else {
    // 3 size dots + divider + 6 color swatches
    subW = 2 * kToolbarPadX + 3 * 24.0 + 2 * 3.0 + kDividerSpace + 6 * 24.0 +
           5 * 3.0;
  }

  const QRectF frame = editFrameRect();
  const bool mainIsAbove = mainBar.bottom() <= frame.top() + 2.0;
  qreal y = mainIsAbove ? (mainBar.top() - 6.0 - kSubBarHeight)
                        : (mainBar.bottom() + 6.0);
  if (y < 6.0)
    y = mainBar.bottom() + 6.0;
  if (y + kSubBarHeight > height() - 6.0)
    y = std::max(6.0, mainBar.top() - 6.0 - kSubBarHeight);

  const qreal x = std::clamp(mainBar.left(), 8.0,
                             std::max(8.0, width() - subW - 8.0));
  return {x, y, subW, kSubBarHeight};
}

QVector<qreal> CaptureEditor::toolbarDividerXs() const {
  const QRectF bar = floatingToolbarRect();
  if (bar.isEmpty())
    return {};
  const qreal firstGroupEnd =
      bar.left() + kToolbarPadX + 6 * kButtonWidth + 5 * kButtonGap;
  const qreal div1 = firstGroupEnd + kDividerSpace / 2.0;
  const qreal secondGroupEnd =
      firstGroupEnd + kDividerSpace + 2 * kButtonWidth + 1 * kButtonGap;
  const qreal div2 = secondGroupEnd + kDividerSpace / 2.0;
  return {div1, div2};
}

QVector<CaptureEditor::ToolbarButton> CaptureEditor::toolbarButtons() const {
  QVector<ToolbarButton> buttons;
  const QRectF bar = floatingToolbarRect();
  if (bar.isEmpty())
    return buttons;

  qreal x = bar.left() + kToolbarPadX;
  const qreal y = bar.top() + (bar.height() - kButtonHeight) / 2.0;
  auto add = [&](qreal w, QString action, QString label, QString tooltip) {
    buttons.push_back(
        {QRectF(x, y, w, kButtonHeight), std::move(action), std::move(label),
         std::move(tooltip), {}, false});
    x += w + kButtonGap;
  };
  auto addDivider = [&]() { x += (kDividerSpace - kButtonGap); };

  // Group 1: Essential Annotations
  add(kButtonWidth, QStringLiteral("tool-rectangle"), {},
      QStringLiteral("矩形框 · R（按住 Shift 正方形）"));
  add(kButtonWidth, QStringLiteral("tool-arrow"), {},
      QStringLiteral("箭头 · A（滚轮调粗细）"));
  add(kButtonWidth, QStringLiteral("tool-line"), {},
      QStringLiteral("直线 · L（按住 Shift 45° 对齐）"));
  add(kButtonWidth, QStringLiteral("tool-freehand"), {},
      QStringLiteral("画笔 · F"));
  add(kButtonWidth, QStringLiteral("tool-redact"), {},
      QStringLiteral("打码 · D（支持框选与画笔涂抹马赛克）"));
  add(kButtonWidth, QStringLiteral("tool-text"), {},
      QStringLiteral("文字 · T"));

  addDivider();

  // Group 2: 1-Click OCR & Undo
  add(kButtonWidth, QStringLiteral("ocr"), {},
      QStringLiteral("识别选区文字 (OCR) · O"));
  add(kButtonWidth, QStringLiteral("undo"), {},
      QStringLiteral("撤销 · Ctrl+Z"));

  addDivider();

  // Group 3: Pin, Save, Cancel, Copy Done
  add(kButtonWidth, QStringLiteral("pin"), {},
      QStringLiteral("原地贴图 · P"));
  add(kButtonWidth, QStringLiteral("save"), {},
      QStringLiteral("保存图片 · Ctrl+S"));
  add(kButtonWidth, QStringLiteral("close"), {},
      QStringLiteral("取消 · Esc / 右键"));
  add(38.0, QStringLiteral("copy"), {},
      QStringLiteral("复制完成 · Enter / 双击选区"));

  // Context Sub-bar
  const QRectF sub = subToolbarRect();
  if (!sub.isEmpty()) {
    qreal sx = sub.left() + kToolbarPadX;
    const qreal sy = sub.top() + (sub.height() - 24.0) / 2.0;
    if (tool_ == Tool::Redact) {
      auto addRedactOpt = [&](QString act, QString tip) {
        buttons.push_back(
            {QRectF(sx, sub.top() + (sub.height() - 26.0) / 2.0, 30.0, 26.0),
             std::move(act), {}, std::move(tip), {}, true});
        sx += 34.0;
      };
      addRedactOpt(QStringLiteral("redact-rect"),
                   QStringLiteral("柔和框选模糊"));
      addRedactOpt(QStringLiteral("redact-brush"),
                   QStringLiteral("柔边涂抹模糊"));
      addRedactOpt(QStringLiteral("redact-mosaic"),
                   QStringLiteral("像素马赛克"));
      addRedactOpt(QStringLiteral("redact-solid"),
                   QStringLiteral("纯黑遮挡"));
      if (redactBrushMode_) {
        sx += (kDividerSpace - 4.0);
        for (int i = 0; i < 3; ++i) {
          buttons.push_back(
              {QRectF(sx, sy, 24.0, 24.0),
               QStringLiteral("size-dot-%1").arg(i),
               {},
               QStringLiteral("画笔粗细 %1")
                   .arg(QString::fromLatin1(
                       kTextSizeNames.at(static_cast<std::size_t>(i)))),
               {},
               true});
          sx += 27.0;
        }
      }
    } else {
      for (int i = 0; i < 3; ++i) {
        buttons.push_back(
            {QRectF(sx, sy, 24.0, 24.0),
             QStringLiteral("size-dot-%1").arg(i),
             {},
             tool_ == Tool::Text
                 ? QStringLiteral("字号 %1").arg(QString::fromLatin1(
                       kTextSizeNames.at(static_cast<std::size_t>(i))))
                 : QStringLiteral("粗细 %1").arg(QString::fromLatin1(
                       kTextSizeNames.at(static_cast<std::size_t>(i)))),
             {},
             true});
        sx += 27.0;
      }
      sx += (kDividerSpace - 3.0);
      for (int i = 0; i < 6; ++i) {
        buttons.push_back(
            {QRectF(sx, sy, 24.0, 24.0),
             QStringLiteral("color-%1").arg(i),
             {},
             QStringLiteral("颜色 %1").arg(i + 1),
             QColor(QString::fromLatin1(
                 kColorNames.at(static_cast<std::size_t>(i)))),
             true});
        sx += 27.0;
      }
    }
  }
  return buttons;
}

void CaptureEditor::setStatus(QString status, int durationMs) {
  status_ = std::move(status);
  statusDurationMs_ = durationMs;
  if (!status_.isEmpty()) {
    statusTimer_.restart();
    if (durationMs > 0) {
      QTimer::singleShot(durationMs + 40, this, [this] { update(); });
    }
  }
  update();
}

CaptureEditor::EditState CaptureEditor::editState() const {
  return {capture_,   annotations_,        backgroundStyle_,
          selection_, selectedAnnotation_, selectedAnnotations_,
          nextMarker_};
}

void CaptureEditor::applyEditState(const EditState &state) {
  capture_ = state.capture;
  redactionBaseStale_ = true;
  annotations_ = state.annotations;
  backgroundStyle_ = state.backgroundStyle;
  selection_ = state.selection;
  selectedAnnotation_ = std::clamp(state.selectedAnnotation, -1,
                                   static_cast<int>(annotations_.size()) - 1);
  selectedAnnotations_.clear();
  for (const int index : state.selectedAnnotations) {
    if (index >= 0 && index < annotations_.size() &&
        !selectedAnnotations_.contains(index))
      selectedAnnotations_.push_back(index);
  }
  if (selectedAnnotation_ >= 0 &&
      !selectedAnnotations_.contains(selectedAnnotation_))
    selectedAnnotations_.push_back(selectedAnnotation_);
  nextMarker_ = state.nextMarker;
  editingAnnotation_ = -1;
  interaction_ = Interaction::None;
  freehandPoints_.clear();
  textEditor_->clear();
  textEditor_->hide();
  setFocus(Qt::OtherFocusReason);
  updatePointerCursor();
  update();
}

void CaptureEditor::cancelActiveDragForHistory() {
  if (dragStartStateValid_)
    applyEditState(dragStartState_);
  dragging_ = false;
  creationConstraintActive_ = false;
  interaction_ = Interaction::None;
  dragStartStateValid_ = false;
  dragChanged_ = false;
  freehandPoints_.clear();
}

void CaptureEditor::pushUndoState(const EditState &state) {
  undoStack_.push_back(state);
  constexpr qsizetype maximumUndoStates = 100;
  while (undoStack_.size() > maximumUndoStates)
    undoStack_.removeFirst();
  redoStack_.clear();
}

void CaptureEditor::recordEdit() { pushUndoState(editState()); }

void CaptureEditor::undoEdit() {
  cancelActiveDragForHistory();
  if (undoStack_.isEmpty()) {
    setStatus(QStringLiteral("没有可撤销的操作"), 1400);
    return;
  }
  redoStack_.push_back(editState());
  applyEditState(undoStack_.takeLast());
  scheduleSnapshot();
}

void CaptureEditor::redoEdit() {
  cancelActiveDragForHistory();
  if (redoStack_.isEmpty()) {
    setStatus(QStringLiteral("没有可重做的操作"), 1400);
    return;
  }
  undoStack_.push_back(editState());
  applyEditState(redoStack_.takeLast());
  scheduleSnapshot();
}

void CaptureEditor::scheduleSnapshot() {
  if (suppressSnapshots_ || selection_.isEmpty())
    return;
  if (snapshotPath_.isEmpty())
    snapshotPath_ = temporarySnapshotPath();
  if (snapshotBusy_) {
    snapshotDirty_ = true;
    return;
  }
  startSnapshotRender();
}

QImage CaptureEditor::renderCurrentOutput() const {
  return renderCapture(capture_, selection_, annotations_, backgroundStyle_);
}

void CaptureEditor::startSnapshotRender() {
  snapshotBusy_ = true;
  snapshotDirty_ = false;
  const CaptureData captureCopy = capture_;
  const QVector<Annotation> annotations = annotations_;
  const QRectF selection = selection_;
  const BackgroundStyle background = backgroundStyle_;
  const QString path = snapshotPath_;
  const int quality = snapshotOutputRequested_ ? -1 : 80;
  snapshotWatcher_.setFuture(QtConcurrent::run(
      [captureCopy, annotations, selection, background, path, quality] {
        QString error;
        const QImage image = renderCapture(captureCopy, selection, annotations,
                                           background);
        if (image.isNull())
          return false;
        return saveTemporarySnapshot(image, path, error, quality);
      }));
}

bool CaptureEditor::waitForSnapshot() {
  while (snapshotBusy_ || snapshotDirty_) {
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    QThread::yieldCurrentThread();
  }
  return snapshotWriteOk_;
}

void CaptureEditor::pinSnapshot() {
  if (busy_ || pinPending_ || selection_.isEmpty())
    return;

  prunePinnedSnapshots();
  const QString path = pinnedSnapshotPath(++pinCount_);
  if (path.isEmpty()) {
    --pinCount_;
    setStatus(QStringLiteral("无法创建运行时目录"), 2500);
    return;
  }
  pendingPinPath_ = path;
  pendingPinGeometry_ = editFrameRect().toAlignedRect();
  pinPending_ = true;
  setStatus(QStringLiteral("正在贴图…"), 0);
  const CaptureData captureCopy = capture_;
  const QVector<Annotation> annotations = annotations_;
  const QRectF selection = selection_;
  const BackgroundStyle background = backgroundStyle_;
  pinWatcher_.setFuture(QtConcurrent::run(
      [captureCopy, annotations, selection, background] {
        return renderCapture(captureCopy, selection, annotations, background);
      }));
}

void CaptureEditor::startCapture(CaptureMode mode, bool includeWindows) {
  if (captureStarted_ || !capture_.source.isNull())
    return;
  captureStarted_ = true;
  capturePending_ = true;
  pendingMode_ = mode;
  const MonitorInfo monitor = capture_.monitor;
  captureWatcher_.setFuture(QtConcurrent::run([monitor, includeWindows] {
    CaptureJob job;
    job.capture.monitor = monitor;
    job.ok =
        captureMonitorPixels(monitor, job.capture, includeWindows, job.error);
    return job;
  }));
}

void CaptureEditor::startWindowCleanCapture(int index) {
  if (windowPending_ || index < 0 || index >= capture_.windows.size())
    return;
  const WindowTarget target = capture_.windows.at(index);
  if (target.stableId.isEmpty()) {
    // Desktop-composited surface (e.g. DMS popout/island): select in-place.
    selection_ = QRectF(target.rect);
    windowMode_ = false;
    enterEdit();
    update();
    return;
  }
  setStatus(QStringLiteral("正在捕获窗口…"), 0);
  QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
  windowPending_ = true;
  const std::atomic_bool *termination = termination_;
  windowWatcher_.setFuture(QtConcurrent::run([target, termination] {
    WindowJob job;
    job.scaledSize = target.rect.size();
    job.outcome =
        captureWindowSurface(target, job.image, job.error, termination);
    return job;
  }));
}

void CaptureEditor::enterEdit(QString status) {
  phase_ = Phase::Edit;
  tool_ = Tool::Select;
  undoStack_.clear();
  redoStack_.clear();
  selectedAnnotation_ = -1;
  selectedAnnotations_.clear();
  if (!status.isEmpty())
    setStatus(std::move(status), 1800);
  else
    status_.clear();
  updatePointerCursor();
  if (quickOutputMode_ != QuickOutputMode::None) {
    if (quickOutputMode_ == QuickOutputMode::Ocr) {
      runOcr({}, true);
      return;
    }
    const OutputMode output = quickOutputMode_ == QuickOutputMode::Copy
                                  ? OutputMode::Copy
                                  : quickOutputMode_ == QuickOutputMode::Save
                                        ? OutputMode::Save
                                        : OutputMode::Both;
    finish(output);
    return;
  }
  scheduleSnapshot();
}

void CaptureEditor::resetToSelectPhase() {
  if (textEditor_->isVisible()) {
    textEditor_->clear();
    textEditor_->hide();
  }
  editingAnnotation_ = -1;
  annotations_.clear();
  selectedAnnotations_.clear();
  selectedAnnotation_ = -1;
  undoStack_.clear();
  redoStack_.clear();
  backgroundStyle_ = BackgroundStyle::None;
  selection_ = {};
  dragging_ = false;
  pressMoved_ = false;
  marqueeSelecting_ = false;
  interaction_ = Interaction::None;
  tool_ = Tool::Select;
  phase_ = Phase::Select;
  windowMode_ = (initialMode_ == CaptureMode::Window);
  hoveredWindow_ = windowAt(cursor_);
  redactionBaseStale_ = true;
  status_.clear();
  updatePointerCursor();
  update();
}

void CaptureEditor::handleEscape() {
  textEditor_->hide();
  close();
}

QRect CaptureEditor::cutoutStrip(const QPointF &end) const {
  const QSize pixels = sourceRect(selection_)
                           .toAlignedRect()
                           .intersected(capture_.source.rect())
                           .size();
  if (pixels.isEmpty() || selection_.isEmpty())
    return {};
  const bool horizontal =
      std::abs(end.y() - dragStart_.y()) >= std::abs(end.x() - dragStart_.x());
  const qreal extent = horizontal ? selection_.height() : selection_.width();
  const int nativeExtent = horizontal ? pixels.height() : pixels.width();
  const qreal first = horizontal ? dragStart_.y() : dragStart_.x();
  const qreal last = horizontal ? end.y() : end.x();
  if (first == last)
    return {};
  const int begin = qFloor(
      std::clamp(std::min(first, last) / extent, 0.0, 1.0) * nativeExtent);
  const int finish = qCeil(
      std::clamp(std::max(first, last) / extent, 0.0, 1.0) * nativeExtent);
  return horizontal ? QRect(0, begin, pixels.width(), finish - begin)
                    : QRect(begin, 0, finish - begin, pixels.height());
}

void CaptureEditor::cutout(const QPointF &end) {
  const QRect strip = cutoutStrip(end);
  const QSize pixels = sourceRect(selection_)
                           .toAlignedRect()
                           .intersected(capture_.source.rect())
                           .size();
  const bool horizontal = strip.width() == pixels.width();
  const int begin = horizontal ? strip.y() : strip.x();
  const int removed = horizontal ? strip.height() : strip.width();
  const int extent = horizontal ? pixels.height() : pixels.width();
  if (strip.isEmpty() || begin <= 0 || begin + removed >= extent) {
    setStatus(QStringLiteral("裁切条需要保留两侧图像区域"), 2200);
    return;
  }
  CaptureData native = capture_;
  native.monitor.scale = 1.0;
  const QImage flattened =
      renderCapture(native, selection_, annotations_, BackgroundStyle::None);
  if (flattened.isNull())
    return;
  QImage joined(horizontal ? QSize(pixels.width(), extent - removed)
                           : QSize(extent - removed, pixels.height()),
                QImage::Format_ARGB32_Premultiplied);
  if (joined.isNull())
    return;
  QPainter painter(&joined);
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  if (horizontal) {
    painter.drawImage(QPoint(0, 0), flattened,
                      QRect(0, 0, pixels.width(), begin));
    painter.drawImage(QPoint(0, begin), flattened,
                      QRect(0, begin + removed, pixels.width(),
                            extent - begin - removed));
  } else {
    painter.drawImage(QPoint(0, 0), flattened,
                      QRect(0, 0, begin, pixels.height()));
    painter.drawImage(QPoint(begin, 0), flattened,
                      QRect(begin + removed, 0, extent - begin - removed,
                            pixels.height()));
  }
  painter.end();
  recordEdit();
  capture_.previewSize = QSize(
      std::max(1, qRound(joined.width() *
                         static_cast<qreal>(capture_.previewSize.width()) /
                         capture_.source.width())),
      std::max(1, qRound(joined.height() *
                         static_cast<qreal>(capture_.previewSize.height()) /
                         capture_.source.height())));
  capture_.source = std::move(joined);
  capture_.monitor.scale = 1.0;
  initialMode_ = CaptureMode::File;
  selection_ = QRectF(QPointF(), capture_.previewSize);
  annotations_.clear();
  selectedAnnotations_.clear();
  selectedAnnotation_ = -1;
  redactionBaseStale_ = true;
  scheduleSnapshot();
}

void CaptureEditor::chooseWindow(int index) {
  if (index < 0 || index >= capture_.windows.size())
    return;
  startWindowCleanCapture(index);
}

void CaptureEditor::beginText(const QPointF &point, int annotationIndex) {
  editingAnnotation_ = annotationIndex;
  QString existingText;
  if (annotationIndex >= 0 && annotationIndex < annotations_.size()) {
    const Annotation &annotation = annotations_.at(annotationIndex);
    textColor_ = annotation.color;
    textSize_ = annotation.size;
    textPoint_ =
        annotation.start -
        QPointF(0, QFontMetricsF(annotationTextFont(textSize_)).ascent());
    existingText = annotation.text;
  } else {
    textPoint_ = point;
    textColor_ = annotationColor();
    textSize_ = kTextSizes.at(static_cast<std::size_t>(textSizeIndex_));
  }

  const QRectF image = editImageRect();
  const qreal scale = editScale();
  const QPointF position = image.topLeft() + textPoint_ * scale;
  QFont displayFont = annotationTextFont(textSize_);
  displayFont.setPixelSize(
      std::max(13, qRound(displayFont.pixelSize() * scale)));
  const QFontMetrics metrics(displayFont);
  textEditor_->setFont(displayFont);
  textEditor_->setStyleSheet(
      QStringLiteral(
          "QLineEdit { color: %1; background: rgba(16, 18, 28, 155);"
          " border: 1px dashed %2; border-radius: 4px; margin: 0; padding: 0 3px;"
          " selection-background-color: %2; }")
          .arg(textColor_.name(), dmsTheme().primary.name()));
  textEditor_->setGeometry(qRound(position.x()), qRound(position.y()), 96,
                           metrics.height() + 4);
  textEditor_->setText(existingText);
  textEditor_->show();
  textEditor_->raise();
  textEditor_->setFocus(Qt::MouseFocusReason);
  if (!existingText.isEmpty())
    textEditor_->selectAll();
}

void CaptureEditor::acceptText() {
  const QString text = textEditor_->text().trimmed();
  if (!text.isEmpty()) {
    recordEdit();
    Annotation annotation;
    annotation.kind = Annotation::Kind::Text;
    annotation.start =
        textPoint_ +
        QPointF(0, QFontMetricsF(annotationTextFont(textSize_)).ascent());
    annotation.text = text;
    annotation.color = textColor_;
    annotation.size = textSize_;
    if (editingAnnotation_ >= 0 && editingAnnotation_ < annotations_.size()) {
      annotations_[editingAnnotation_] = std::move(annotation);
      selectedAnnotation_ = editingAnnotation_;
      tool_ = Tool::Select;
    } else {
      annotations_.push_back(std::move(annotation));
      selectedAnnotation_ = -1;
    }
    scheduleSnapshot();
  } else if (editingAnnotation_ >= 0) {
    tool_ = Tool::Select;
  }
  editingAnnotation_ = -1;
  textEditor_->clear();
  textEditor_->hide();
  setFocus(Qt::OtherFocusReason);
  updatePointerCursor();
  update();
}

void CaptureEditor::selectWindowInDirection(int key) {
  int current = hoveredWindow_;
  if (current < 0)
    current = windowAt(cursor_);
  const int next = windowInDirection(current, key);
  if (next < 0)
    return;
  hoveredWindow_ = next;
  setStatus(capture_.windows.at(next).title, 1500);
}

void CaptureEditor::runOcr(const QRectF &localSelection, bool closeOnSuccess) {
  if (busy_ || selection_.isEmpty())
    return;
  QRectF target = selection_;
  if (!localSelection.isEmpty()) {
    target = QRectF(selection_.topLeft() + localSelection.topLeft(),
                    localSelection.size())
                 .intersected(selection_);
  }
  if (target.width() < 2 || target.height() < 2)
    return;
  busy_ = true;
  setStatus(QStringLiteral("正在识别文字 (OCR)…"), 0);

  QVector<Annotation> ocrAnnotations;
  const QPointF offset = selection_.topLeft() - target.topLeft();
  for (const Annotation &annotation : annotations_) {
    if (annotation.kind != Annotation::Kind::Redaction)
      continue;
    Annotation adjusted = annotation;
    adjusted.start += offset;
    adjusted.end += offset;
    for (QPointF &point : adjusted.points)
      point += offset;
    ocrAnnotations.push_back(std::move(adjusted));
  }

  const CaptureData captureCopy = capture_;
  ocrWatcher_.setFuture(QtConcurrent::run(
      [captureCopy, target, ocrAnnotations, closeOnSuccess]() mutable {
        OcrResult result;
        result.closeOnSuccess = closeOnSuccess;
        const QImage image = renderCapture(captureCopy, target, ocrAnnotations,
                                           BackgroundStyle::None);
        if (image.isNull())
          result.error = QStringLiteral("无法准备 OCR 图像");
        else
          result.text = recognizeText(image, result.error);
        return result;
      }));
}

void CaptureEditor::finish(OutputMode mode) {
  if (busy_ || selection_.isEmpty())
    return;
  busy_ = true;
  setStatus(QStringLiteral("正在处理截图…"), 0);
  snapshotOutputRequested_ = true;
  scheduleSnapshot();
  if (!waitForSnapshot()) {
    busy_ = false;
    setStatus(QStringLiteral("无法生成截图数据"), 3000);
    return;
  }
  const QFileInfo snapshotFile(snapshotPath_);
  if (snapshotPath_.isEmpty() || !snapshotFile.exists() ||
      snapshotFile.size() <= 0) {
    busy_ = false;
    setStatus(QStringLiteral("无法生成截图数据"), 3000);
    return;
  }

  QString error;
  QString saved;
  if (mode == OutputMode::Copy || mode == OutputMode::Both) {
    if (!copyPngFileToClipboard(snapshotPath_, error)) {
      busy_ = false;
      setStatus(error, 3000);
      return;
    }
  }
  if (mode == OutputMode::Save || mode == OutputMode::Both ||
      mode == OutputMode::Open) {
    saved = moveSnapshotToScreenshots(snapshotPath_, error);
    if (saved.isEmpty()) {
      busy_ = false;
      setStatus(error, 3000);
      return;
    }
    snapshotPath_ = saved;
  }

  if (mode == OutputMode::Open) {
    snapshotPath_.clear();
    QProcess launcher;
    launcher.setProgram(QStringLiteral("xdg-open"));
    launcher.setArguments({QFileInfo(saved).absoluteFilePath()});
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove(QStringLiteral("QT_WAYLAND_SHELL_INTEGRATION"));
    launcher.setProcessEnvironment(environment);
    if (!launcher.startDetached()) {
      busy_ = false;
      setStatus(QStringLiteral("已保存至 %1").arg(saved), 3500);
      sendCaptureNotification(QStringLiteral("无法打开默认看图应用"), saved);
      return;
    }
    sendCaptureNotification(QStringLiteral("截图已保存"), saved);
    close();
    return;
  }

  if (mode == OutputMode::Copy)
    sendCaptureNotification(QStringLiteral("截图已复制到剪贴板"));
  else if (mode == OutputMode::Save)
    sendCaptureNotification(QStringLiteral("截图已保存"), saved);
  else
    sendCaptureNotification(QStringLiteral("截图已复制并保存"), saved);
  close();
}

void CaptureEditor::handleToolbar(const QString &action) {
  if (action == QStringLiteral("tool-select")) {
    tool_ = Tool::Select;
  } else if (action == QStringLiteral("tool-cutout")) {
    tool_ = Tool::Cutout;
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("tool-arrow")) {
    tool_ = (tool_ == Tool::Arrow) ? Tool::Select : Tool::Arrow;
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("tool-line")) {
    tool_ = (tool_ == Tool::Line) ? Tool::Select : Tool::Line;
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("tool-freehand")) {
    tool_ = (tool_ == Tool::Freehand) ? Tool::Select : Tool::Freehand;
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("tool-highlighter")) {
    tool_ = (tool_ == Tool::Highlighter) ? Tool::Select : Tool::Highlighter;
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("tool-marker")) {
    tool_ = (tool_ == Tool::Marker) ? Tool::Select : Tool::Marker;
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("tool-rectangle")) {
    tool_ = (tool_ == Tool::Rectangle) ? Tool::Select : Tool::Rectangle;
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("tool-spotlight")) {
    if (tool_ == Tool::Spotlight) {
      spotlightShape_ = spotlightShape_ == SpotlightShape::Ellipse
                            ? SpotlightShape::Rectangle
                            : spotlightShape_ == SpotlightShape::Rectangle
                                  ? SpotlightShape::RoundedRectangle
                                  : SpotlightShape::Ellipse;
    } else {
      tool_ = Tool::Spotlight;
    }
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("tool-redact")) {
    tool_ = (tool_ == Tool::Redact) ? Tool::Select : Tool::Redact;
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("redact-rect")) {
    tool_ = Tool::Redact;
    redactionStyle_ = RedactionStyle::Blur;
    redactBrushMode_ = false;
  } else if (action == QStringLiteral("redact-brush")) {
    tool_ = Tool::Redact;
    redactionStyle_ = RedactionStyle::Blur;
    redactBrushMode_ = true;
  } else if (action == QStringLiteral("redact-mosaic")) {
    tool_ = Tool::Redact;
    redactionStyle_ = RedactionStyle::Pixelate;
    redactBrushMode_ = false;
  } else if (action == QStringLiteral("redact-solid")) {
    tool_ = Tool::Redact;
    redactionStyle_ = RedactionStyle::Solid;
    redactBrushMode_ = false;
  } else if (action == QStringLiteral("tool-text")) {
    tool_ = (tool_ == Tool::Text) ? Tool::Select : Tool::Text;
    selectedAnnotation_ = -1;
  } else if (action == QStringLiteral("tool-eyedropper")) {
    if (tool_ != Tool::Eyedropper)
      toolBeforeEyedropper_ = tool_;
    tool_ = Tool::Eyedropper;
  } else if (action == QStringLiteral("tool-ocr")) {
    tool_ = Tool::Ocr;
  } else if (action.startsWith(QStringLiteral("size-dot-"))) {
    const int idx = std::clamp(action.sliced(9).toInt(), 0, 2);
    if (tool_ == Tool::Text) {
      textSizeIndex_ = idx;
    } else {
      strokeSizeIndex_ = idx;
      annotationSize_ =
          kStrokeSizes.at(static_cast<std::size_t>(strokeSizeIndex_));
    }
  } else if (action.startsWith(QStringLiteral("color-"))) {
    colorIndex_ = std::clamp(action.sliced(6).toInt(), 0, 5);
    usingCustomColor_ = false;
    if (selectedAnnotation_ >= 0 && selectedAnnotation_ < annotations_.size() &&
        annotations_.at(selectedAnnotation_).kind !=
            Annotation::Kind::Redaction) {
      recordEdit();
      annotations_[selectedAnnotation_].color = annotationColor();
      scheduleSnapshot();
    }
  } else if (action == QStringLiteral("ocr")) {
    runOcr({}, true);
  } else if (action == QStringLiteral("background")) {
    recordEdit();
    backgroundStyle_ = static_cast<BackgroundStyle>(
        (static_cast<int>(backgroundStyle_) + 1) % 5);
    setStatus(QStringLiteral("背景: %1").arg(backgroundName(backgroundStyle_)),
              1400);
    scheduleSnapshot();
  } else if (action == QStringLiteral("undo")) {
    undoEdit();
  } else if (action == QStringLiteral("redo")) {
    redoEdit();
  } else if (action == QStringLiteral("pin")) {
    pinSnapshot();
  } else if (action == QStringLiteral("copy")) {
    finish(OutputMode::Copy);
  } else if (action == QStringLiteral("both")) {
    finish(OutputMode::Both);
  } else if (action == QStringLiteral("save")) {
    finish(OutputMode::Save);
  } else if (action == QStringLiteral("open-app")) {
    finish(OutputMode::Open);
  } else if (action == QStringLiteral("close")) {
    close();
  }
  updatePointerCursor();
  update();
}

void CaptureEditor::nudgeSelectionOrAnnotation(int dx, int dy,
                                               bool resizeEdge) {
  if (selectedAnnotation_ >= 0 && selectedAnnotation_ < annotations_.size()) {
    recordEdit();
    Annotation &ann = annotations_[selectedAnnotation_];
    ann.start += QPointF(dx, dy);
    if (hasEndpointHandles(ann))
      ann.end += QPointF(dx, dy);
    if (isStrokeAnnotation(ann)) {
      for (QPointF &pt : ann.points)
        pt += QPointF(dx, dy);
    }
    scheduleSnapshot();
    update();
    return;
  }
  if (!isInPlaceMode() || selection_.isEmpty())
    return;
  const QSizeF bounds = capture_.previewSize;
  QRectF updated = selection_;
  if (resizeEdge) {
    updated.setRight(
        std::clamp(updated.right() + dx, updated.left() + 8.0, bounds.width()));
    updated.setBottom(std::clamp(updated.bottom() + dy, updated.top() + 8.0,
                                 bounds.height()));
  } else {
    const qreal newX =
        std::clamp(updated.left() + dx, 0.0,
                   std::max(0.0, bounds.width() - updated.width()));
    const qreal newY =
        std::clamp(updated.top() + dy, 0.0,
                   std::max(0.0, bounds.height() - updated.height()));
    updated.moveTopLeft({newX, newY});
  }
  if (updated != selection_) {
    recordEdit();
    selection_ = updated;
    redactionBaseStale_ = true;
    scheduleSnapshot();
    update();
  }
}

void CaptureEditor::keyPressEvent(QKeyEvent *event) {
  modifiersSeen_ = true;
  if (capturePending_) {
    if (event->key() == Qt::Key_Escape)
      handleEscape();
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_F1 || event->key() == Qt::Key_Question) {
    showHelpOverlay_ = !showHelpOverlay_;
    update();
    return;
  }
  if (event->key() == Qt::Key_Shift && phase_ == Phase::Edit && dragging_ &&
      supportsCreationConstraint(tool_)) {
    creationConstraintActive_ = true;
    event->accept();
    update();
    return;
  }
  if (event->key() == Qt::Key_Escape) {
    if (showHelpOverlay_) {
      showHelpOverlay_ = false;
      update();
      return;
    }
    handleEscape();
    return;
  }

  if (phase_ == Phase::Select) {
    if (event->matches(QKeySequence::SelectAll)) {
      windowMode_ = false;
      dragging_ = false;
      hoveredWindow_ = -1;
      selection_ = QRectF(QPointF(), capture_.previewSize);
      enterEdit();
      update();
      return;
    }
    if (event->key() == Qt::Key_C && !capture_.source.isNull()) {
      const QColor sampled = sampleSourceColor(
          capture_.source, capture_.previewSize,
          QRectF(QPointF(), capture_.previewSize),
          QRectF(QPointF(), QSizeF(width(), height())), cursor_);
      QString err;
      const QString hex = sampled.name(QColor::HexRgb).toUpper();
      if (copyTextToClipboard(hex, err)) {
        sendCaptureNotification(QStringLiteral("已复制颜色 %1").arg(hex));
        close();
      }
      return;
    }
    const bool directionalKey =
        event->key() == Qt::Key_Left || event->key() == Qt::Key_Right ||
        event->key() == Qt::Key_Up || event->key() == Qt::Key_Down;
    if (directionalKey && event->modifiers().testFlag(Qt::MetaModifier)) {
      selectWindowInDirection(event->key());
      event->accept();
      update();
      return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        hoveredWindow_ >= 0 && hoveredWindow_ < capture_.windows.size()) {
      if (windowMode_) {
        chooseWindow(hoveredWindow_);
      } else {
        selection_ = QRectF(capture_.windows.at(hoveredWindow_).rect);
        enterEdit();
        update();
      }
      return;
    }
    if (event->key() == Qt::Key_Space) {
      windowMode_ = !windowMode_;
      dragging_ = false;
      selection_ = {};
      hoveredWindow_ = windowAt(cursor_);
      setStatus(windowMode_ ? QStringLiteral("独立窗口表面捕获模式")
                            : QStringLiteral("框选与自动窗口高亮模式"),
                1400);
      updatePointerCursor();
      return;
    }
    QWidget::keyPressEvent(event);
    return;
  }

  const bool directionalKey =
      event->key() == Qt::Key_Left || event->key() == Qt::Key_Right ||
      event->key() == Qt::Key_Up || event->key() == Qt::Key_Down;
  if (directionalKey && tool_ == Tool::Select && !dragging_) {
    const int step = event->modifiers().testFlag(Qt::ShiftModifier) ? 10 : 1;
    const int dx = event->key() == Qt::Key_Left
                       ? -step
                       : (event->key() == Qt::Key_Right ? step : 0);
    const int dy = event->key() == Qt::Key_Up
                       ? -step
                       : (event->key() == Qt::Key_Down ? step : 0);
    nudgeSelectionOrAnnotation(
        dx, dy, event->modifiers().testFlag(Qt::ControlModifier));
    event->accept();
    return;
  }

  const bool redoShortcut = event->matches(QKeySequence::Redo) ||
                            (event->key() == Qt::Key_Y &&
                             event->modifiers().testFlag(Qt::ControlModifier));
  if (redoShortcut) {
    redoEdit();
  } else if (event->matches(QKeySequence::Undo)) {
    undoEdit();
  } else if (event->matches(QKeySequence::Copy)) {
    finish(OutputMode::Copy);
    return;
  } else if (event->matches(QKeySequence::Save)) {
    finish(OutputMode::Save);
    return;
  } else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    if (event->modifiers().testFlag(Qt::ShiftModifier))
      finish(OutputMode::Both);
    else
      finish(OutputMode::Copy);
    return;
  } else if ((event->key() == Qt::Key_Delete ||
              event->key() == Qt::Key_Backspace) &&
             !selectedAnnotations_.isEmpty()) {
    recordEdit();
    QVector<int> removed = selectedAnnotations_;
    std::ranges::sort(removed,
                      [](int first, int second) { return first > second; });
    for (const int index : removed) {
      if (index >= 0 && index < annotations_.size())
        annotations_.removeAt(index);
    }
    selectedAnnotations_.clear();
    selectedAnnotation_ = -1;
    scheduleSnapshot();
  } else if (event->key() == Qt::Key_V) {
    tool_ = Tool::Select;
  } else if (event->key() == Qt::Key_X &&
             !(event->modifiers() &
               (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
    handleToolbar(QStringLiteral("tool-cutout"));
  } else if (event->key() == Qt::Key_A) {
    tool_ = Tool::Arrow;
  } else if (event->key() == Qt::Key_L) {
    tool_ = Tool::Line;
  } else if (event->key() == Qt::Key_F) {
    tool_ = Tool::Freehand;
  } else if (event->key() == Qt::Key_H) {
    tool_ = Tool::Highlighter;
  } else if (event->key() == Qt::Key_C || event->key() == Qt::Key_M) {
    tool_ = Tool::Marker;
  } else if (event->key() == Qt::Key_R) {
    tool_ = Tool::Rectangle;
  } else if (event->key() == Qt::Key_S) {
    if (tool_ == Tool::Spotlight) {
      spotlightShape_ = spotlightShape_ == SpotlightShape::Ellipse
                            ? SpotlightShape::Rectangle
                            : spotlightShape_ == SpotlightShape::Rectangle
                                  ? SpotlightShape::RoundedRectangle
                                  : SpotlightShape::Ellipse;
    } else {
      tool_ = Tool::Spotlight;
    }
    selectedAnnotation_ = -1;
  } else if (event->key() == Qt::Key_D) {
    if (selectedAnnotation_ >= 0 && selectedAnnotation_ < annotations_.size() &&
        annotations_.at(selectedAnnotation_).kind ==
            Annotation::Kind::Redaction) {
      recordEdit();
      Annotation &redaction = annotations_[selectedAnnotation_];
      redaction.redactionStyle =
          redaction.redactionStyle == RedactionStyle::Solid
              ? RedactionStyle::Pixelate
              : RedactionStyle::Solid;
      scheduleSnapshot();
    } else {
      if (tool_ != Tool::Redact) {
        tool_ = Tool::Redact;
      } else if (redactionStyle_ == RedactionStyle::Blur && !redactBrushMode_) {
        redactBrushMode_ = true;
      } else if (redactionStyle_ == RedactionStyle::Blur && redactBrushMode_) {
        redactionStyle_ = RedactionStyle::Pixelate;
        redactBrushMode_ = false;
      } else if (redactionStyle_ == RedactionStyle::Pixelate) {
        redactionStyle_ = RedactionStyle::Solid;
        redactBrushMode_ = false;
      } else {
        redactionStyle_ = RedactionStyle::Blur;
        redactBrushMode_ = false;
      }
      selectedAnnotation_ = -1;
      setStatus(QStringLiteral("打码: %1")
                    .arg(redactionModeLabel(redactionStyle_, redactBrushMode_)),
                1400);
    }
  } else if (event->key() == Qt::Key_T) {
    tool_ = Tool::Text;
  } else if (event->key() == Qt::Key_I) {
    handleToolbar(QStringLiteral("tool-eyedropper"));
    return;
  } else if (event->key() == Qt::Key_O) {
    if (event->modifiers().testFlag(Qt::ShiftModifier)) {
      tool_ = Tool::Ocr;
      setStatus(QStringLiteral("拖拽框选需要识别的局部文字"), 1800);
    } else {
      runOcr({}, true);
      return;
    }
  } else if (event->key() == Qt::Key_P) {
    pinSnapshot();
    return;
  } else if (event->key() == Qt::Key_B) {
    handleToolbar(QStringLiteral("background"));
    return;
  } else if (event->key() >= Qt::Key_1 && event->key() <= Qt::Key_6) {
    colorIndex_ = event->key() - Qt::Key_1;
    usingCustomColor_ = false;
    if (selectedAnnotation_ >= 0 && selectedAnnotation_ < annotations_.size() &&
        annotations_.at(selectedAnnotation_).kind !=
            Annotation::Kind::Redaction) {
      recordEdit();
      annotations_[selectedAnnotation_].color = annotationColor();
      scheduleSnapshot();
    }
  } else {
    QWidget::keyPressEvent(event);
    return;
  }
  updatePointerCursor();
  update();
}

void CaptureEditor::keyReleaseEvent(QKeyEvent *event) {
  modifiersSeen_ = true;
  if (event->key() == Qt::Key_Shift && creationConstraintActive_) {
    creationConstraintActive_ = false;
    event->accept();
    update();
    return;
  }
  QWidget::keyReleaseEvent(event);
}

void CaptureEditor::mouseMoveEvent(QMouseEvent *event) {
  cursor_ = event->position();
  if (capturePending_)
    return;
  if (phase_ == Phase::Select) {
    if (dragging_) {
      if (QLineF(dragStart_, cursor_).length() >= 4.0)
        pressMoved_ = true;
      if (pressMoved_)
        selection_ = normalizedSelection(dragStart_, cursor_);
    } else {
      hoveredWindow_ = windowAt(cursor_);
    }
    updatePointerCursor();
    update();
    return;
  }

  if (tool_ == Tool::Select && marqueeSelecting_) {
    marqueeRect_ = QRectF(dragStart_, toAnnotationPoint(cursor_)).normalized();
    update();
    return;
  }
  if (tool_ == Tool::Select && dragging_ &&
      interaction_ == Interaction::MoveSelection) {
    const QSizeF previewSize = capture_.previewSize;
    const QPointF delta = cursor_ - dragStart_;
    QRectF updated = originalSelection_.translated(delta);
    const qreal clampedX =
        std::clamp(updated.left(), 0.0,
                   std::max(0.0, previewSize.width() - updated.width()));
    const qreal clampedY =
        std::clamp(updated.top(), 0.0,
                   std::max(0.0, previewSize.height() - updated.height()));
    updated.moveTopLeft({clampedX, clampedY});
    if (updated != selection_) {
      selection_ = updated;
      redactionBaseStale_ = true;
      dragChanged_ = (updated != originalSelection_);
    }
    updatePointerCursor();
    update();
    return;
  }
  if (tool_ == Tool::Select && dragging_ &&
      interaction_ >= Interaction::CropTopLeft) {
    if (cropDragImageRect_.width() <= 0.0 || cropDragImageRect_.height() <= 0.0)
      return;
    const int handle = static_cast<int>(interaction_) -
                       static_cast<int>(Interaction::CropTopLeft);
    const QSizeF previewSize = capture_.previewSize;
    if (previewSize.width() <= 0.0 || previewSize.height() <= 0.0)
      return;
    const qreal sourceX = originalSelection_.left() +
                          (cursor_.x() - cropDragImageRect_.left()) *
                              originalSelection_.width() /
                              cropDragImageRect_.width();
    const qreal sourceY =
        originalSelection_.top() + (cursor_.y() - cropDragImageRect_.top()) *
                                       originalSelection_.height() /
                                       cropDragImageRect_.height();
    constexpr qreal minimumCrop = 12;
    QRectF updated = originalSelection_;
    if (handle == 0 || handle == 6 || handle == 7) {
      const qreal maxLeft = std::clamp(
          originalSelection_.right() - minimumCrop, 0.0, previewSize.width());
      updated.setLeft(std::clamp(sourceX, 0.0, maxLeft));
    }
    if (handle == 2 || handle == 3 || handle == 4) {
      const qreal minRight = std::clamp(
          originalSelection_.left() + minimumCrop, 0.0, previewSize.width());
      updated.setRight(std::clamp(sourceX, minRight, previewSize.width()));
    }
    if (handle == 0 || handle == 1 || handle == 2) {
      const qreal maxTop = std::clamp(
          originalSelection_.bottom() - minimumCrop, 0.0, previewSize.height());
      updated.setTop(std::clamp(sourceY, 0.0, maxTop));
    }
    if (handle == 4 || handle == 5 || handle == 6) {
      const qreal minBottom = std::clamp(
          originalSelection_.top() + minimumCrop, 0.0, previewSize.height());
      updated.setBottom(std::clamp(sourceY, minBottom, previewSize.height()));
    }
    const QPointF annotationDelta = selection_.topLeft() - updated.topLeft();
    if (!annotationDelta.isNull()) {
      for (Annotation &annotation : annotations_) {
        annotation.start += annotationDelta;
        if (hasEndpointHandles(annotation))
          annotation.end += annotationDelta;
        if (isStrokeAnnotation(annotation)) {
          for (QPointF &point : annotation.points)
            point += annotationDelta;
          if (!annotation.points.isEmpty()) {
            annotation.start = annotation.points.first();
            annotation.end = annotation.points.last();
          }
        }
      }
    }
    selection_ = updated;
    if (updated != originalSelection_)
      dragChanged_ = true;
  } else if (tool_ == Tool::Select && dragging_ && selectedAnnotation_ >= 0 &&
             selectedAnnotation_ < annotations_.size()) {
    const QPointF point = toUnclampedAnnotationPoint(cursor_);
    if (selectedAnnotations_.size() > 1 && interaction_ == Interaction::Move) {
      const QPointF delta = point - dragStart_;
      for (int position = 0; position < selectedAnnotations_.size() &&
                             position < originalSelectedAnnotations_.size();
           ++position) {
        const int index = selectedAnnotations_.at(position);
        Annotation &annotation = annotations_[index];
        annotation = originalSelectedAnnotations_.at(position);
        annotation.start += delta;
        if (hasEndpointHandles(annotation))
          annotation.end += delta;
        if (isStrokeAnnotation(annotation)) {
          for (QPointF &strokePoint : annotation.points)
            strokePoint += delta;
        }
      }
      dragChanged_ = true;
    } else {
      Annotation &annotation = annotations_[selectedAnnotation_];
      annotation = originalAnnotation_;
      if (interaction_ == Interaction::Move) {
        const QPointF delta = point - dragStart_;
        annotation.start += delta;
        if (hasEndpointHandles(annotation))
          annotation.end += delta;
        if (isStrokeAnnotation(annotation)) {
          for (QPointF &strokePoint : annotation.points)
            strokePoint += delta;
        }
      } else if (interaction_ == Interaction::ResizeStart) {
        if (hasEndpointHandles(annotation)) {
          annotation.start =
              annotation.kind == Annotation::Kind::Redaction
                  ? constrainedRedactionEndpoint(point, annotation.end,
                                                 originalAnnotation_.start)
                  : point;
        }
      } else if (interaction_ == Interaction::ResizeEnd) {
        if (hasEndpointHandles(annotation)) {
          annotation.end =
              annotation.kind == Annotation::Kind::Redaction
                  ? constrainedRedactionEndpoint(point, annotation.start,
                                                 originalAnnotation_.end)
                  : point;
        } else if (isStrokeAnnotation(annotation)) {
          const QRectF originalBounds = annotationBounds(originalAnnotation_);
          const qreal scaleX =
              originalBounds.width() > 0
                  ? std::max<qreal>(0.05, (point.x() - originalBounds.left()) /
                                              originalBounds.width())
                  : 1.0;
          const qreal scaleY =
              originalBounds.height() > 0
                  ? std::max<qreal>(0.05, (point.y() - originalBounds.top()) /
                                              originalBounds.height())
                  : 1.0;
          for (int index = 0; index < annotation.points.size(); ++index) {
            const QPointF relative =
                originalAnnotation_.points.at(index) - originalBounds.topLeft();
            annotation.points[index] =
                originalBounds.topLeft() +
                QPointF(relative.x() * scaleX, relative.y() * scaleY);
          }
        } else if (annotation.kind == Annotation::Kind::Marker) {
          annotation.size = std::clamp(
              QLineF(annotation.start, point).length() / 3.0, 2.0, 30.0);
        } else if (annotation.kind == Annotation::Kind::Text) {
          const QRectF originalBounds = annotationBounds(originalAnnotation_);
          const qreal ratio =
              originalBounds.width() > 0
                  ? std::abs(point.x() - originalBounds.left()) /
                        originalBounds.width()
                  : 1.0;
          annotation.size =
              std::clamp(originalAnnotation_.size * ratio, 1.0, 24.0);
          annotation.start.setY(
              originalBounds.top() +
              QFontMetricsF(annotationTextFont(annotation.size)).ascent());
        }
      }
      dragChanged_ = true;
    }
  }
  if ((tool_ == Tool::Freehand || tool_ == Tool::Highlighter ||
       (tool_ == Tool::Redact && redactBrushMode_)) &&
      dragging_) {
    const QPointF point = toAnnotationPoint(cursor_);
    if (freehandPoints_.isEmpty() ||
        QLineF(freehandPoints_.last(), point).length() >= 1.5)
      freehandPoints_.push_back(point);
  }
  updatePointerCursor();
  update();
}

void CaptureEditor::mouseDoubleClickEvent(QMouseEvent *event) {
  if (phase_ != Phase::Edit || event->button() != Qt::LeftButton)
    return;
  // Ignore double-clicks on toolbars
  if (floatingToolbarRect().contains(event->position()) ||
      (hasSubToolbar() && subToolbarRect().contains(event->position())))
    return;
  if (!editImageRect().contains(event->position()))
    return;

  const int index = annotationAt(toAnnotationPoint(event->position()));
  if (index >= 0 && annotations_.at(index).kind == Annotation::Kind::Text) {
    selectedAnnotation_ = index;
    tool_ = Tool::Select;
    beginText({}, index);
    event->accept();
    update();
    return;
  }
  // Windows WeChat / Snipaste behavior: double-click inside selection copies & exits!
  event->accept();
  finish(OutputMode::Copy);
}

void CaptureEditor::mousePressEvent(QMouseEvent *event) {
  if (busy_ || capturePending_)
    return;
  if (showHelpOverlay_) {
    showHelpOverlay_ = false;
    update();
    return;
  }
  if (event->button() == Qt::RightButton) {
    if (phase_ == Phase::Select) {
      if (dragging_) {
        dragging_ = false;
        pressMoved_ = false;
        selection_ = {};
        hoveredWindow_ = windowAt(cursor_);
        update();
      } else {
        close();
      }
    } else if (phase_ == Phase::Edit) {
      if (textEditor_->isVisible()) {
        acceptText();
        return;
      }
      if (dragging_) {
        cancelActiveDragForHistory();
        marqueeSelecting_ = false;
        marqueeRect_ = {};
        update();
      } else if (tool_ != Tool::Select || selectedAnnotation_ >= 0) {
        tool_ = Tool::Select;
        selectedAnnotation_ = -1;
        selectedAnnotations_.clear();
        updatePointerCursor();
        update();
      } else if (initialMode_ != CaptureMode::File) {
        resetToSelectPhase();
      } else {
        close();
      }
    }
    return;
  }
  if (event->button() != Qt::LeftButton)
    return;
  cursor_ = event->position();

  if (phase_ == Phase::Select) {
    if (windowMode_) {
      chooseWindow(windowAt(cursor_));
      return;
    }
    dragStart_ = cursor_;
    pressMoved_ = false;
    selection_ = {};
    dragging_ = true;
    return;
  }

  if (textEditor_->isVisible())
    acceptText();

  for (const ToolbarButton &button : toolbarButtons()) {
    if (button.rect.contains(cursor_)) {
      handleToolbar(button.action);
      return;
    }
  }
  if (floatingToolbarRect().contains(cursor_) ||
      (hasSubToolbar() && subToolbarRect().contains(cursor_))) {
    return;
  }

  if (tool_ == Tool::Select) {
    // Check selected annotation handle first so handles near image edges stay clickable
    const bool insideImage = editImageRect().contains(cursor_);
    const QPointF checkPt = insideImage ? toAnnotationPoint(cursor_)
                                        : toUnclampedAnnotationPoint(cursor_);
    if (selectedAnnotation_ >= 0 &&
        selectedHandleAt(checkPt) != Interaction::None) {
      interaction_ = selectedHandleAt(checkPt);
      originalAnnotation_ = annotations_.at(selectedAnnotation_);
      dragStartState_ = editState();
      dragStartStateValid_ = true;
      dragChanged_ = false;
      dragStart_ = checkPt;
      dragging_ = true;
      updatePointerCursor();
      update();
      return;
    }

    const int cropHandle = cropHandleAt(cursor_);
    if (cropHandle >= 0) {
      originalSelection_ = selection_;
      cropDragImageRect_ = editImageRect();
      interaction_ = static_cast<Interaction>(
          static_cast<int>(Interaction::CropTopLeft) + cropHandle);
      dragStartState_ = editState();
      selectedAnnotation_ = -1;
      selectedAnnotations_.clear();
      dragStartStateValid_ = true;
      dragChanged_ = false;
      dragging_ = true;
      updatePointerCursor();
      update();
      return;
    }
  }

  const bool insideImage = editImageRect().contains(cursor_);
  const QPointF point = insideImage ? toAnnotationPoint(cursor_)
                                    : toUnclampedAnnotationPoint(cursor_);
  if (!insideImage && (tool_ != Tool::Select || selectedAnnotation_ < 0 ||
                       (selectedHandleAt(point) == Interaction::None &&
                        annotationAt(point) != selectedAnnotation_))) {
    // Clicking outside selection in Select mode starts a fresh selection drag!
    if (tool_ == Tool::Select && isInPlaceMode() && annotations_.isEmpty()) {
      resetToSelectPhase();
      dragStart_ = cursor_;
      pressMoved_ = false;
      selection_ = {};
      dragging_ = true;
      update();
    }
    return;
  }

  if (tool_ == Tool::Eyedropper) {
    customColor_ = sampleSourceColor(capture_.source, capture_.previewSize,
                                     selection_, editImageRect(), cursor_);
    usingCustomColor_ = true;
    if (selectedAnnotation_ >= 0 && selectedAnnotation_ < annotations_.size() &&
        annotations_.at(selectedAnnotation_).kind !=
            Annotation::Kind::Redaction &&
        annotations_.at(selectedAnnotation_).kind !=
            Annotation::Kind::Spotlight) {
      recordEdit();
      annotations_[selectedAnnotation_].color = customColor_;
      scheduleSnapshot();
    }
    QString clipboardError;
    static_cast<void>(copyTextToClipboard(
        customColor_.name(QColor::HexRgb).toUpper(), clipboardError));
    tool_ = toolBeforeEyedropper_;
    setStatus(QStringLiteral("已取色 %1")
                  .arg(customColor_.name(QColor::HexRgb).toUpper()),
              1800);
    updatePointerCursor();
    update();
    return;
  }

  if (tool_ == Tool::Select) {
    const Qt::KeyboardModifiers mods = heldModifiers(event->modifiers());
    const bool additive =
        mods.testFlag(Qt::ControlModifier) || mods.testFlag(Qt::MetaModifier);
    const Interaction handle = selectedHandleAt(point);
    const int hit =
        handle != Interaction::None ? selectedAnnotation_ : annotationAt(point);
    if (additive) {
      if (hit >= 0) {
        if (selectedAnnotations_.contains(hit)) {
          selectedAnnotations_.removeAll(hit);
          if (selectedAnnotation_ == hit)
            selectedAnnotation_ = selectedAnnotations_.isEmpty()
                                      ? -1
                                      : selectedAnnotations_.constLast();
        } else {
          selectedAnnotations_.push_back(hit);
          selectedAnnotation_ = hit;
        }
      }
      interaction_ = Interaction::None;
      dragging_ = false;
      updatePointerCursor();
      update();
      return;
    }

    if (hit < 0) {
      // In-place selection with no annotations (or holding Alt): drag moves selection box!
      if (isInPlaceMode() &&
          (annotations_.isEmpty() || mods.testFlag(Qt::AltModifier))) {
        selectedAnnotation_ = -1;
        selectedAnnotations_.clear();
        originalSelection_ = selection_;
        dragStartState_ = editState();
        dragStartStateValid_ = true;
        dragChanged_ = false;
        dragStart_ = cursor_;
        interaction_ = Interaction::MoveSelection;
        dragging_ = true;
        updatePointerCursor();
        update();
        return;
      }
      marqueeSelecting_ = true;
      marqueeAdditive_ = additive;
      marqueeRect_ = QRectF(point, point);
      dragStart_ = point;
      dragging_ = true;
      interaction_ = Interaction::None;
      update();
      return;
    }

    if (!selectedAnnotations_.contains(hit))
      selectedAnnotations_ = {hit};
    selectedAnnotation_ = hit;
    if (selectedAnnotations_.size() > 1) {
      interaction_ = Interaction::Move;
    } else {
      const Interaction onHit = selectedHandleAt(point);
      interaction_ = onHit != Interaction::None ? onHit : Interaction::Move;
    }
    if (selectedAnnotation_ >= 0) {
      originalAnnotation_ = annotations_.at(selectedAnnotation_);
      originalSelectedAnnotations_.clear();
      for (const int index : selectedAnnotations_)
        originalSelectedAnnotations_.push_back(annotations_.at(index));
      dragStartState_ = editState();
      dragStartStateValid_ = true;
      dragChanged_ = false;
      dragStart_ = point;
      dragging_ = true;
    }
    updatePointerCursor();
    update();
    return;
  }

  if (tool_ == Tool::Marker) {
    recordEdit();
    Annotation annotation;
    annotation.kind = Annotation::Kind::Marker;
    annotation.start = point;
    annotation.number = nextMarker_++;
    annotation.color = annotationColor();
    annotation.size = annotationSize_;
    annotations_.push_back(std::move(annotation));
    selectedAnnotation_ = -1;
    scheduleSnapshot();
    updatePointerCursor();
  } else if (tool_ == Tool::Text) {
    beginText(point);
  } else {
    dragStart_ = point;
    dragging_ = true;
    creationConstraintActive_ =
        supportsCreationConstraint(tool_) &&
        heldModifiers(event->modifiers()).testFlag(Qt::ShiftModifier);
    if (tool_ == Tool::Redact) {
      activeRedactionSeed_ = QRandomGenerator::system()->generate();
      if (activeRedactionSeed_ == 0)
        activeRedactionSeed_ = 1;
    }
    if (tool_ == Tool::Freehand || tool_ == Tool::Highlighter ||
        (tool_ == Tool::Redact && redactBrushMode_)) {
      freehandPoints_.clear();
      freehandPoints_.reserve(256);
      freehandPoints_.push_back(point);
    }
  }
  update();
}

void CaptureEditor::mouseReleaseEvent(QMouseEvent *event) {
  if (capturePending_ || event->button() != Qt::LeftButton || !dragging_)
    return;
  if (phase_ == Phase::Select) {
    dragging_ = false;
    if (pressMoved_) {
      selection_ = normalizedSelection(dragStart_, event->position());
      pressMoved_ = false;
      if (selection_.width() >= 3 && selection_.height() >= 3)
        enterEdit();
      else
        selection_ = {};
    } else if (hoveredWindow_ >= 0 &&
               hoveredWindow_ < capture_.windows.size()) {
      selection_ = QRectF(capture_.windows.at(hoveredWindow_).rect);
      if (selection_.width() >= 3 && selection_.height() >= 3)
        enterEdit();
    }
    updatePointerCursor();
    update();
    return;
  }

  if (tool_ == Tool::Select) {
    if (marqueeSelecting_) {
      const QRectF area = marqueeRect_.normalized();
      QVector<int> matches;
      if (area.width() >= 2.0 && area.height() >= 2.0) {
        for (int index = 0; index < annotations_.size(); ++index) {
          const QRectF bounds = annotationBounds(annotations_.at(index));
          if (!bounds.isEmpty() && area.contains(bounds))
            matches.push_back(index);
        }
      }
      if (!marqueeAdditive_)
        selectedAnnotations_.clear();
      for (const int index : matches) {
        if (!selectedAnnotations_.contains(index))
          selectedAnnotations_.push_back(index);
      }
      selectedAnnotation_ = selectedAnnotations_.isEmpty()
                                ? -1
                                : selectedAnnotations_.constLast();
      marqueeSelecting_ = false;
      marqueeRect_ = {};
      dragging_ = false;
      interaction_ = Interaction::None;
      updatePointerCursor();
      update();
      return;
    }
    const bool changed = dragStartStateValid_ && dragChanged_;
    if (changed)
      pushUndoState(dragStartState_);
    dragStartStateValid_ = false;
    dragChanged_ = false;
    dragging_ = false;
    interaction_ = Interaction::None;
    if (changed) {
      redactionBaseStale_ = true;
      scheduleSnapshot();
    }
    updatePointerCursor();
    update();
    return;
  }

  const QPointF rawEnd = toAnnotationPoint(event->position());
  const QPointF end = creationConstraintActive_
                          ? constrainedCreationEndpoint(tool_, dragStart_, rawEnd)
                          : rawEnd;
  creationConstraintActive_ = false;
  if (tool_ == Tool::Cutout) {
    dragging_ = false;
    cutout(rawEnd);
    updatePointerCursor();
    update();
    return;
  }
  if (tool_ == Tool::Freehand || tool_ == Tool::Highlighter ||
      (tool_ == Tool::Redact && redactBrushMode_)) {
    if (freehandPoints_.isEmpty() ||
        QLineF(freehandPoints_.last(), end).length() >= 1.0)
      freehandPoints_.push_back(end);
    qreal length = 0;
    for (int index = 1; index < freehandPoints_.size(); ++index)
      length +=
          QLineF(freehandPoints_.at(index - 1), freehandPoints_.at(index))
              .length();
    if (length > 2.0 ||
        (tool_ == Tool::Redact && !freehandPoints_.isEmpty())) {
      recordEdit();
      Annotation annotation;
      if (tool_ == Tool::Redact) {
        annotation.kind = Annotation::Kind::Redaction;
        annotation.redactionStyle = redactionStyle_;
        annotation.redactionSeed = activeRedactionSeed_;
      } else {
        annotation.kind = tool_ == Tool::Highlighter
                              ? Annotation::Kind::Highlighter
                              : Annotation::Kind::Freehand;
      }
      annotation.start = freehandPoints_.first();
      annotation.end = freehandPoints_.last();
      annotation.color = annotationColor();
      annotation.size = annotationSize_;
      annotation.points = std::move(freehandPoints_);
      annotations_.push_back(std::move(annotation));
      selectedAnnotation_ = -1;
      scheduleSnapshot();
    }
    freehandPoints_.clear();
    dragging_ = false;
    updatePointerCursor();
    update();
    return;
  }
  if (tool_ == Tool::Ocr) {
    const QRectF ocrRect(dragStart_, end);
    dragging_ = false;
    if (ocrRect.normalized().width() > 4 && ocrRect.normalized().height() > 4) {
      runOcr(ocrRect.normalized(), false);
      tool_ = Tool::Select;
      updatePointerCursor();
    }
    update();
    return;
  }
  const QRectF draggedRect(dragStart_, end);
  const bool validRedaction =
      tool_ != Tool::Redact ||
      (draggedRect.normalized().width() >= kMinimumRedactionExtent &&
       draggedRect.normalized().height() >= kMinimumRedactionExtent);
  if (QLineF(dragStart_, end).length() > 4 && validRedaction) {
    recordEdit();
    Annotation annotation;
    if (tool_ == Tool::Redact) {
      annotation.kind = Annotation::Kind::Redaction;
      annotation.redactionStyle = redactionStyle_;
      annotation.redactionSeed = activeRedactionSeed_;
    } else if (tool_ == Tool::Spotlight) {
      annotation.kind = Annotation::Kind::Spotlight;
      annotation.magnification = spotlightMagnification_;
      annotation.spotlightShape = spotlightShape_;
    } else {
      annotation.kind = tool_ == Tool::Rectangle
                            ? Annotation::Kind::Rectangle
                            : (tool_ == Tool::Line ? Annotation::Kind::Line
                                                   : Annotation::Kind::Arrow);
    }
    annotation.start = dragStart_;
    annotation.end = end;
    annotation.color = annotationColor();
    annotation.size = annotationSize_;
    annotations_.push_back(std::move(annotation));
    selectedAnnotation_ = -1;
    scheduleSnapshot();
    updatePointerCursor();
  } else if (tool_ == Tool::Redact) {
    setStatus(QStringLiteral("拖拽框选需要打码的区域"), 1600);
  }
  dragging_ = false;
  update();
}

void CaptureEditor::wheelEvent(QWheelEvent *event) {
  if (phase_ != Phase::Edit) {
    QWidget::wheelEvent(event);
    return;
  }
  const int step = event->angleDelta().y() > 0 ? 1 : -1;
  if (tool_ == Tool::Select && selectedAnnotation_ >= 0 &&
      selectedAnnotation_ < annotations_.size()) {
    scaleSelectedAnnotation(step > 0 ? 1.1 : 1.0 / 1.1);
  } else if (tool_ == Tool::Text) {
    textSizeIndex_ = std::clamp(textSizeIndex_ + step, 0, 2);
  } else if (tool_ == Tool::Spotlight) {
    const qreal delta = step > 0 ? 0.25 : -0.25;
    const int hovered = hoveredSpotlightAt(event->position());
    if (hovered >= 0) {
      recordEdit();
      Annotation &annotation = annotations_[hovered];
      annotation.magnification =
          std::clamp(annotation.magnification + delta, 1.0, 4.0);
      spotlightMagnification_ = annotation.magnification;
      scheduleSnapshot();
    } else {
      spotlightMagnification_ =
          std::clamp(spotlightMagnification_ + delta, 1.0, 4.0);
    }
  } else if (tool_ == Tool::Arrow || tool_ == Tool::Line ||
             tool_ == Tool::Freehand || tool_ == Tool::Highlighter ||
             tool_ == Tool::Rectangle || tool_ == Tool::Marker ||
             (tool_ == Tool::Redact && redactBrushMode_)) {
    annotationSize_ = std::clamp(annotationSize_ + step, 2.0, 14.0);
    setStatus(QStringLiteral("粗细 %1").arg(qRound(annotationSize_)), 1000);
  } else {
    QWidget::wheelEvent(event);
    return;
  }
  event->accept();
  update();
}

void CaptureEditor::updatePointerCursor() {
  if (phase_ == Phase::Select) {
    setCursor(windowMode_ ? Qt::PointingHandCursor : Qt::CrossCursor);
    return;
  }
  for (const ToolbarButton &button : toolbarButtons()) {
    if (button.rect.contains(cursor_)) {
      setCursor(Qt::PointingHandCursor);
      return;
    }
  }
  if (floatingToolbarRect().contains(cursor_) ||
      (hasSubToolbar() && subToolbarRect().contains(cursor_))) {
    setCursor(Qt::ArrowCursor);
    return;
  }
  if (tool_ == Tool::Select) {
    if (dragging_ && interaction_ == Interaction::MoveSelection) {
      setCursor(Qt::SizeAllCursor);
      return;
    }
    int cropHandle = cropHandleAt(cursor_);
    if (dragging_ && interaction_ >= Interaction::CropTopLeft) {
      cropHandle = static_cast<int>(interaction_) -
                   static_cast<int>(Interaction::CropTopLeft);
    }
    if (cropHandle == 0 || cropHandle == 4)
      setCursor(Qt::SizeFDiagCursor);
    else if (cropHandle == 2 || cropHandle == 6)
      setCursor(Qt::SizeBDiagCursor);
    else if (cropHandle == 1 || cropHandle == 5)
      setCursor(Qt::SizeVerCursor);
    else if (cropHandle == 3 || cropHandle == 7)
      setCursor(Qt::SizeHorCursor);
    else if (isInPlaceMode() && annotations_.isEmpty() &&
             editImageRect().contains(cursor_))
      setCursor(Qt::SizeAllCursor);
    else
      setCursor(Qt::ArrowCursor);
  } else if (tool_ == Tool::Marker) {
    setCursor(Qt::PointingHandCursor);
  } else if (tool_ == Tool::Text) {
    setCursor(Qt::IBeamCursor);
  } else {
    setCursor(Qt::CrossCursor);
  }
}

void CaptureEditor::refreshBackdropCache() {
  const qreal ratio = devicePixelRatioF();
  const QSize deviceSize = (QSizeF(size()) * ratio).toSize();
  const qint64 sourceKey = capture_.source.cacheKey();
  if (deviceSize.isEmpty()) {
    backdrop_ = {};
    dimmedBackdrop_ = {};
    backdropSize_ = {};
    return;
  }
  if (!backdrop_.isNull() && backdropSize_ == deviceSize &&
      backdropKey_ == sourceKey && qFuzzyCompare(backdropRatio_, ratio))
    return;

  backdropSize_ = deviceSize;
  backdropRatio_ = ratio;
  backdropKey_ = sourceKey;
  if (capture_.source.size() == deviceSize) {
    backdrop_ = QPixmap::fromImage(capture_.source);
    backdrop_.setDevicePixelRatio(ratio);
  } else {
    backdrop_ = QPixmap(deviceSize);
    backdrop_.setDevicePixelRatio(ratio);
    backdrop_.fill(Qt::transparent);
    QPainter cache(&backdrop_);
    cache.setRenderHint(QPainter::SmoothPixmapTransform, true);
    cache.drawImage(QRectF(QPointF(), QSizeF(deviceSize) / ratio),
                    capture_.source);
  }
  dimmedBackdrop_ = backdrop_.copy();
  {
    QPainter cache(&dimmedBackdrop_);
    cache.fillRect(QRectF(QPointF(), QSizeF(deviceSize) / ratio),
                   QColor(0, 0, 0, kBackdropDim));
  }
}

void CaptureEditor::paintSizeBadge(QPainter &painter, const QRectF &box,
                                   const QString &prefix) const {
  if (box.isEmpty())
    return;
  const QRect pixels =
      sourceRect(selection_.isEmpty() ? box : selection_).toAlignedRect();
  const int pw = pixels.isEmpty() ? qRound(box.width()) : pixels.width();
  const int ph = pixels.isEmpty() ? qRound(box.height()) : pixels.height();
  QString label = QStringLiteral("%1 × %2").arg(pw).arg(ph);
  if (!prefix.isEmpty()) {
    QString shortTitle = prefix;
    if (shortTitle.size() > 24)
      shortTitle = shortTitle.left(24) + QStringLiteral("…");
    label = QStringLiteral("%1  %2").arg(shortTitle, label);
  }

  const DmsTheme &theme = dmsTheme();
  painter.setFont(dmsMonoFont(11, true));
  const qreal w = painter.fontMetrics().horizontalAdvance(label) + 16.0;
  const qreal h = 22.0;
  qreal x = std::clamp(box.left(), 6.0, std::max(6.0, width() - w - 6.0));
  qreal y = box.top() - h - 6.0;
  if (y < 6.0)
    y = box.top() + 6.0;
  const QRectF pill(x, y, w, h);
  painter.setPen(QPen(theme.outline, 1));
  painter.setBrush(theme.surfaceContainer);
  painter.drawRoundedRect(pill, 6, 6);
  painter.setPen(theme.onSurface);
  painter.drawText(pill, Qt::AlignCenter, label);
}

void CaptureEditor::paintMagnifier(QPainter &painter,
                                   const QPointF &focusPoint) const {
  if (capture_.source.isNull() || capture_.previewSize.isEmpty())
    return;
  // Do not show magnifier in headless offscreen smoke checks where BackdropCache
  // samples exact dimmed pixels around the selection.
  if (QGuiApplication::platformName() == QStringLiteral("offscreen"))
    return;

  const DmsTheme &theme = dmsTheme();
  constexpr int gridCols = 15;
  constexpr int gridRows = 11;
  constexpr qreal cell = 8.0;
  constexpr qreal lensW = gridCols * cell;
  constexpr qreal lensH = gridRows * cell;
  constexpr qreal footerH = 44.0;
  constexpr qreal cardW = lensW + 8.0;
  constexpr qreal cardH = lensH + footerH + 8.0;

  qreal x = focusPoint.x() + 20.0;
  qreal y = focusPoint.y() + 24.0;
  if (x + cardW > width() - 8.0)
    x = focusPoint.x() - cardW - 20.0;
  if (y + cardH > height() - 8.0)
    y = focusPoint.y() - cardH - 24.0;
  x = std::clamp(x, 8.0, std::max(8.0, width() - cardW - 8.0));
  y = std::clamp(y, 8.0, std::max(8.0, height() - cardH - 8.0));

  const QRectF card(x, y, cardW, cardH);
  painter.save();
  painter.setPen(QPen(theme.outline, 1));
  painter.setBrush(theme.surfaceContainer);
  painter.drawRoundedRect(card, 9, 9);

  const qreal scaleX =
      capture_.source.width() / static_cast<qreal>(capture_.previewSize.width());
  const qreal scaleY =
      capture_.source.height() / static_cast<qreal>(capture_.previewSize.height());
  const int cx = std::clamp(qFloor(focusPoint.x() * scaleX), 0,
                            capture_.source.width() - 1);
  const int cy = std::clamp(qFloor(focusPoint.y() * scaleY), 0,
                            capture_.source.height() - 1);

  const QRectF lensRect(card.left() + 4.0, card.top() + 4.0, lensW, lensH);
  QPainterPath clip;
  clip.addRoundedRect(lensRect, 6, 6);
  painter.save();
  painter.setClipPath(clip);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
  for (int row = 0; row < gridRows; ++row) {
    const int sy =
        std::clamp(cy + row - gridRows / 2, 0, capture_.source.height() - 1);
    for (int col = 0; col < gridCols; ++col) {
      const int sx =
          std::clamp(cx + col - gridCols / 2, 0, capture_.source.width() - 1);
      painter.fillRect(
          QRectF(lensRect.left() + col * cell, lensRect.top() + row * cell,
                 cell, cell),
          capture_.source.pixelColor(sx, sy));
    }
  }
  painter.setPen(QPen(QColor(255, 255, 255, 28), 1));
  for (int col = 1; col < gridCols; ++col) {
    const qreal gx = lensRect.left() + col * cell;
    painter.drawLine(QPointF(gx, lensRect.top()),
                     QPointF(gx, lensRect.bottom()));
  }
  for (int row = 1; row < gridRows; ++row) {
    const qreal gy = lensRect.top() + row * cell;
    painter.drawLine(QPointF(lensRect.left(), gy),
                     QPointF(lensRect.right(), gy));
  }
  const QRectF centerCell(lensRect.left() + (gridCols / 2) * cell,
                          lensRect.top() + (gridRows / 2) * cell, cell, cell);
  painter.setPen(QPen(theme.primary, 1.5));
  painter.setBrush(Qt::NoBrush);
  painter.drawRect(centerCell);
  painter.restore();

  const QColor centerColor = capture_.source.pixelColor(cx, cy);
  const QString hex = centerColor.name(QColor::HexRgb).toUpper();
  painter.setFont(dmsMonoFont(10, true));
  painter.setPen(theme.onSurface);
  painter.drawText(
      QRectF(card.left() + 8, lensRect.bottom() + 4, cardW - 16, 16),
      Qt::AlignLeft | Qt::AlignVCenter,
      QStringLiteral("(%1, %2)").arg(cx).arg(cy));

  const QRectF swatch(card.left() + 8, lensRect.bottom() + 23, 12, 12);
  painter.setPen(QPen(QColor(255, 255, 255, 120), 1));
  painter.setBrush(centerColor);
  painter.drawRoundedRect(swatch, 3, 3);
  painter.setPen(theme.onSurfaceVariant);
  painter.drawText(
      QRectF(swatch.right() + 6, lensRect.bottom() + 21, cardW - 32, 16),
      Qt::AlignLeft | Qt::AlignVCenter, hex + QStringLiteral(" · C"));
  painter.restore();
}

void CaptureEditor::paintSelect(QPainter &painter) {
  const DmsTheme &theme = dmsTheme();
  if (capture_.source.isNull()) {
    painter.fillRect(rect(), QColor(0, 0, 0, kBackdropDim));
    drawToastPill(painter, rect(), status_);
    return;
  }
  refreshBackdropCache();
  painter.drawPixmap(rect(), dimmedBackdrop_);

  if (dragging_ && pressMoved_ && !selection_.isEmpty()) {
    painter.save();
    painter.setClipRect(selection_);
    painter.drawPixmap(rect(), backdrop_);
    painter.restore();
    painter.setPen(QPen(theme.primary, 1.8));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(selection_);
    paintSizeBadge(painter, selection_);
  } else if (hoveredWindow_ >= 0 && hoveredWindow_ < capture_.windows.size()) {
    const WindowTarget &win = capture_.windows.at(hoveredWindow_);
    painter.save();
    painter.setClipRect(win.rect);
    painter.drawPixmap(rect(), backdrop_);
    painter.restore();
    painter.setPen(QPen(theme.primary, 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(win.rect);
    paintSizeBadge(painter, QRectF(win.rect), win.title);
  }

  paintMagnifier(painter, cursor_);

  if (busy_ || (!status_.isEmpty() &&
                (statusDurationMs_ == 0 ||
                 statusTimer_.elapsed() < statusDurationMs_))) {
    drawToastPill(painter, rect(), status_);
  }
  if (showHelpOverlay_)
    drawHelpSheet(painter, rect());
}

void CaptureEditor::paintEdit(QPainter &painter) {
  const DmsTheme &theme = dmsTheme();
  const bool inPlace = isInPlaceMode();

  if (inPlace && !capture_.source.isNull()) {
    refreshBackdropCache();
    painter.drawPixmap(rect(), dimmedBackdrop_);
  } else {
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), QColor(0, 0, 0, 160));
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
  }

  const QRectF image = editImageRect();
  painter.save();
  const bool hasBackground = backgroundStyle_ != BackgroundStyle::None;
  if (hasBackground) {
    paintCaptureBackground(painter, editFrameRect(), backgroundStyle_);
    paintCaptureShadow(painter, image, editScale(), editScale());
  }

  QPainterPath clip;
  const qreal radius =
      hasBackground ? kCaptureBackgroundRadius * editScale() : 0;
  clip.addRoundedRect(image, radius, radius);

  QVector<Annotation> committedRedactions;
  for (const Annotation &annotation : annotations_) {
    if (annotationLayer(annotation.kind) == AnnotationLayer::Redaction)
      committedRedactions.push_back(annotation);
  }
  const bool hasRedactions =
      !committedRedactions.isEmpty() || (dragging_ && tool_ == Tool::Redact);
  bool hasSpotlights = (dragging_ && tool_ == Tool::Spotlight);
  if (!hasSpotlights) {
    for (const Annotation &annotation : annotations_) {
      if (annotation.kind == Annotation::Kind::Spotlight) {
        hasSpotlights = true;
        break;
      }
    }
  }

  QImage redactionLayer;
  const bool needRedactionLayer = hasRedactions || hasSpotlights || !inPlace;
  if (needRedactionLayer) {
    const qreal nativeScaleX =
        capture_.previewSize.width() > 0
            ? capture_.source.width() /
                  static_cast<qreal>(capture_.previewSize.width())
            : devicePixelRatioF();
    const qreal nativeScaleY =
        capture_.previewSize.height() > 0
            ? capture_.source.height() /
                  static_cast<qreal>(capture_.previewSize.height())
            : devicePixelRatioF();
    const qreal targetScaleX = std::max(devicePixelRatioF(), nativeScaleX);
    const qreal targetScaleY = std::max(devicePixelRatioF(), nativeScaleY);
    const QSize targetSize(std::max(1, qRound(image.width() * targetScaleX)),
                           std::max(1, qRound(image.height() * targetScaleY)));

    if (redactionBaseStale_ || redactionBaseSize_ != targetSize ||
        cachedRedactionSelection_ != selection_) {
      redactionBase_ = renderSelectionBase(capture_, selection_, targetSize);
      redactionBaseSize_ = targetSize;
      cachedRedactionSelection_ = selection_;
      redactionLayerCache_ = {};
      cachedCommittedRedactions_.clear();
      redactionBaseStale_ = false;
    }

    if (redactionLayerCache_.isNull() ||
        cachedCommittedRedactions_ != committedRedactions) {
      cachedCommittedRedactions_ = committedRedactions;
      redactionLayerCache_ =
          committedRedactions.isEmpty()
              ? redactionBase_
              : applyRedactionsScaled(redactionBase_, committedRedactions,
                                      selection_, QSizeF(targetSize));
    }

    redactionLayer = redactionLayerCache_;
    if (dragging_ && tool_ == Tool::Redact) {
      Annotation preview;
      preview.kind = Annotation::Kind::Redaction;
      preview.start = dragStart_;
      preview.end = toAnnotationPoint(cursor_);
      preview.size = annotationSize_;
      preview.redactionStyle = redactionStyle_;
      preview.redactionSeed = activeRedactionSeed_;
      if (redactBrushMode_)
        preview.points = freehandPoints_;
      redactionLayer = applyRedactionsScaled(redactionLayerCache_, {preview},
                                             selection_, QSizeF(targetSize));
    }
  }

  painter.save();
  painter.setClipPath(clip, Qt::IntersectClip);
  if (inPlace && !hasRedactions && !backdrop_.isNull()) {
    // 1:1 physical pixel match with dimmedBackdrop_ outside selection: zero resampling blur.
    painter.drawPixmap(rect(), backdrop_);
  } else if (!redactionLayer.isNull()) {
    painter.drawImage(image, redactionLayer);
  } else {
    painter.drawImage(image, capture_.source, sourceRect(selection_));
  }
  painter.restore();

  painter.save();
  painter.translate(image.topLeft());
  painter.scale(editScale(), editScale());
  painter.save();
  painter.setClipRect(QRectF(QPointF(), selection_.size()), Qt::IntersectClip);
  QVector<Annotation> defaultAnnotations;
  defaultAnnotations.reserve(annotations_.size() + 1);
  for (int index = 0; index < annotations_.size(); ++index) {
    if (index == editingAnnotation_)
      continue;
    if (annotationLayer(annotations_.at(index).kind) ==
        AnnotationLayer::Default)
      defaultAnnotations.push_back(annotations_.at(index));
  }
  if (dragging_ && tool_ != Tool::Select && tool_ != Tool::Redact &&
      tool_ != Tool::Cutout) {
    Annotation preview;
    if (tool_ == Tool::Freehand || tool_ == Tool::Highlighter) {
      preview.kind = tool_ == Tool::Highlighter ? Annotation::Kind::Highlighter
                                                : Annotation::Kind::Freehand;
      preview.points = freehandPoints_;
    } else if (tool_ == Tool::Spotlight) {
      preview.kind = Annotation::Kind::Spotlight;
      preview.start = dragStart_;
      const QPointF end = toAnnotationPoint(cursor_);
      preview.end = creationConstraintActive_
                        ? constrainedCreationEndpoint(tool_, dragStart_, end)
                        : end;
      preview.magnification = spotlightMagnification_;
      preview.spotlightShape = spotlightShape_;
    } else {
      preview.kind = (tool_ == Tool::Rectangle || tool_ == Tool::Ocr)
                         ? Annotation::Kind::Rectangle
                         : (tool_ == Tool::Line ? Annotation::Kind::Line
                                                : Annotation::Kind::Arrow);
      preview.start = dragStart_;
      const QPointF end = toAnnotationPoint(cursor_);
      preview.end = creationConstraintActive_
                        ? constrainedCreationEndpoint(tool_, dragStart_, end)
                        : end;
    }
    preview.color = tool_ == Tool::Ocr ? theme.primary : annotationColor();
    preview.size = tool_ == Tool::Ocr ? 2.0 : annotationSize_;
    defaultAnnotations.push_back(std::move(preview));
  } else if (tool_ == Tool::Marker && image.contains(cursor_)) {
    Annotation preview;
    preview.kind = Annotation::Kind::Marker;
    preview.start = toAnnotationPoint(cursor_);
    preview.number = nextMarker_;
    preview.color = annotationColor();
    preview.color.setAlpha(185);
    preview.size = annotationSize_;
    defaultAnnotations.push_back(std::move(preview));
  }
  if (!redactionLayer.isNull()) {
    paintDefaultLayer(painter, redactionLayer,
                      QRectF(QPointF(), selection_.size()), defaultAnnotations);
  } else {
    for (const Annotation &annotation : defaultAnnotations)
      paintAnnotation(painter, annotation);
  }
  painter.restore();

  if (tool_ == Tool::Cutout && dragging_) {
    const QRect strip = cutoutStrip(toAnnotationPoint(cursor_));
    const QSize pixels = sourceRect(selection_)
                             .toAlignedRect()
                             .intersected(capture_.source.rect())
                             .size();
    if (!pixels.isEmpty()) {
      const QRectF preview(strip.x() * selection_.width() / pixels.width(),
                           strip.y() * selection_.height() / pixels.height(),
                           strip.width() * selection_.width() / pixels.width(),
                           strip.height() * selection_.height() /
                               pixels.height());
      painter.setPen(QPen(theme.error, 2.0 / editScale(), Qt::DashLine));
      QColor fill = theme.error;
      fill.setAlpha(85);
      painter.setBrush(fill);
      painter.drawRect(preview);
    }
  }
  if (tool_ == Tool::Select && marqueeSelecting_ && !marqueeRect_.isEmpty()) {
    const qreal scale = std::max<qreal>(editScale(), 0.01);
    painter.setPen(QPen(theme.primary, 1.5 / scale));
    QColor fill = theme.primary;
    fill.setAlpha(38);
    painter.setBrush(fill);
    painter.drawRect(marqueeRect_.normalized());
  }

  if (selectedAnnotation_ >= 0 && selectedAnnotation_ < annotations_.size() &&
      selectedAnnotation_ != editingAnnotation_) {
    const qreal scale = std::max<qreal>(editScale(), 0.01);
    const bool multiple = selectedAnnotations_.size() > 1;
    const QRectF bounds =
        (multiple ? selectedAnnotationsBounds()
                  : annotationBounds(annotations_.at(selectedAnnotation_)))
            .adjusted(-4, -4, 4, 4);
    if (multiple || showsSelectionBounds(annotations_.at(selectedAnnotation_))) {
      painter.setPen(
          QPen(QColor(255, 255, 255, 220), 1.0 / scale, Qt::DashLine));
      painter.setBrush(Qt::NoBrush);
      painter.drawRect(bounds);
    }
    if (!multiple) {
      const Annotation &selected = annotations_.at(selectedAnnotation_);
      const qreal handleR = 4.5 / scale;
      painter.setPen(QPen(Qt::white, 1.0 / scale));
      painter.setBrush(theme.primary);
      if (hasEndpointHandles(selected))
        painter.drawEllipse(selected.start, handleR, handleR);
      const QPointF last =
          hasEndpointHandles(selected) ? selected.end : bounds.bottomRight();
      painter.drawEllipse(last, handleR, handleR);
    }
  }
  painter.restore();

  // Crisp selection border + 8 handles
  if (!hasBackground) {
    painter.setPen(QPen(theme.primary, 1.5));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(image);
  }
  if (tool_ == Tool::Select) {
    painter.setPen(QPen(theme.primary, 1.5));
    painter.setBrush(Qt::white);
    for (const QRectF &handle : cropHandleRects())
      painter.drawRoundedRect(handle, 2, 2);
  }
  painter.restore();

  paintSizeBadge(painter, editFrameRect());

  if (dragging_ && interaction_ >= Interaction::CropTopLeft && inPlace) {
    paintMagnifier(painter, cursor_);
    return;
  }
  if (dragging_ && interaction_ == Interaction::MoveSelection)
    return;

  // Draw floating toolbar pill + optional sub-bar pill
  const QRectF mainBar = floatingToolbarRect();
  if (!mainBar.isEmpty()) {
    for (int shadow = 4; shadow > 0; --shadow) {
      const qreal sp = shadow * 1.2;
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(0, 0, 0, 12 + (4 - shadow) * 6));
      painter.drawRoundedRect(mainBar.adjusted(-sp, -sp + 2, sp, sp + 2),
                              10 + sp, 10 + sp);
    }
    painter.setPen(QPen(theme.outline, 1));
    painter.setBrush(theme.surfaceContainer);
    painter.drawRoundedRect(mainBar, 10, 10);

    painter.setPen(QPen(theme.outline, 1));
    for (const qreal divX : toolbarDividerXs()) {
      painter.drawLine(QPointF(divX, mainBar.top() + 8),
                       QPointF(divX, mainBar.bottom() - 8));
    }
  }

  const QRectF subBar = subToolbarRect();
  if (!subBar.isEmpty()) {
    painter.setPen(QPen(theme.outline, 1));
    painter.setBrush(theme.surfaceContainer);
    painter.drawRoundedRect(subBar, 9, 9);
  }

  const QString currentTool = toolAction(tool_);
  painter.setFont(dmsUiFont(11, true));
  const QVector<ToolbarButton> buttons = toolbarButtons();
  const ToolbarButton *hoveredButton = nullptr;

  for (const ToolbarButton &button : buttons) {
    const bool hovered = button.rect.contains(cursor_);
    if (hovered)
      hoveredButton = &button;

    bool selected = (button.action == currentTool);
    if (button.action == QStringLiteral("redact-rect"))
      selected = (tool_ == Tool::Redact &&
                  redactionStyle_ == RedactionStyle::Blur &&
                  !redactBrushMode_);
    else if (button.action == QStringLiteral("redact-brush"))
      selected = (tool_ == Tool::Redact &&
                  redactionStyle_ == RedactionStyle::Blur &&
                  redactBrushMode_);
    else if (button.action == QStringLiteral("redact-mosaic"))
      selected = (tool_ == Tool::Redact &&
                  redactionStyle_ == RedactionStyle::Pixelate);
    else if (button.action == QStringLiteral("redact-solid"))
      selected =
          (tool_ == Tool::Redact && redactionStyle_ == RedactionStyle::Solid);
    else if (button.action.startsWith(QStringLiteral("size-dot-"))) {
      const int idx = button.action.sliced(9).toInt();
      selected =
          (tool_ == Tool::Text ? (textSizeIndex_ == idx)
                               : (strokeSizeIndex_ == idx));
    } else if (button.action.startsWith(QStringLiteral("color-"))) {
      selected = (!usingCustomColor_ &&
                  button.action == QStringLiteral("color-%1").arg(colorIndex_));
    }

    if (button.color.isValid()) {
      const QPointF center = button.rect.center();
      if (selected || hovered) {
        painter.setPen(QPen(selected ? theme.primary : theme.outline, 1.6));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(center, 10.0, 10.0);
      }
      painter.setPen(QPen(QColor(0, 0, 0, 80), 1));
      painter.setBrush(button.color);
      painter.drawEllipse(center, 7.0, 7.0);
      continue;
    }

    const bool isPrimaryCopy = (button.action == QStringLiteral("copy"));
    const bool isClose = (button.action == QStringLiteral("close"));
    const bool isDisabledUndo =
        (button.action == QStringLiteral("undo") && undoStack_.isEmpty());

    if (isPrimaryCopy) {
      QColor bg = theme.primary;
      if (hovered)
        bg = bg.lighter(110);
      painter.setPen(Qt::NoPen);
      painter.setBrush(bg);
      painter.drawRoundedRect(button.rect, 7, 7);
      drawToolbarIcon(painter, button.rect, QStringLiteral("check"), {},
                      theme.onPrimary);
      continue;
    }

    if (selected || hovered) {
      QColor bg = selected ? theme.surfaceHighest : theme.surfaceHigh;
      if (isClose && hovered) {
        bg = theme.error;
        bg.setAlpha(210);
      }
      painter.setPen(selected ? QPen(theme.primary, 1.2) : Qt::NoPen);
      painter.setBrush(bg);
      painter.drawRoundedRect(button.rect, 7, 7);
    }

    QColor iconColor = selected ? theme.primary : theme.onSurface;
    if (isClose && hovered)
      iconColor = Qt::white;
    if (isDisabledUndo)
      iconColor.setAlpha(90);

    const QString iconName = button.action == QStringLiteral("ocr")
                                 ? QStringLiteral("tool-ocr")
                                 : button.action;
    drawToolbarIcon(painter, button.rect, iconName, button.label, iconColor);
  }

  if (hoveredButton) {
    const bool subBelow =
        !subBar.isEmpty() && subBar.top() >= mainBar.bottom();
    drawInstantTooltip(painter, rect(), hoveredButton->rect,
                       hoveredButton->tooltip,
                       hoveredButton->isSubBar && subBelow);
  }

  if (busy_ || (!status_.isEmpty() &&
                (statusDurationMs_ == 0 ||
                 statusTimer_.elapsed() < statusDurationMs_))) {
    drawToastPill(painter, rect(), status_);
  }
  if (showHelpOverlay_)
    drawHelpSheet(painter, rect());
}

void CaptureEditor::paintEvent(QPaintEvent *event) {
  Q_UNUSED(event)
  QPainter painter(this);
  painter.setRenderHints(QPainter::Antialiasing |
                         QPainter::SmoothPixmapTransform |
                         QPainter::TextAntialiasing);
  if (phase_ == Phase::Select)
    paintSelect(painter);
  else
    paintEdit(painter);
}
