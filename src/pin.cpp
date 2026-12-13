#include "pin.hpp"
#include "dms.hpp"
#include "icons.hpp"
#include "pin-file.hpp"
#include "pin-layout.hpp"

#include <LayerShellQt/Window>
#include <QApplication>
#include <QBuffer>
#include <QDrag>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMargins>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QProcess>
#include <QScreen>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>
#include <QWidget>
#include <QWindow>

#include <algorithm>
#include <utility>

namespace {

constexpr qreal kCloseButtonSize = 24;
constexpr qreal kCloseButtonInset = 10;
constexpr qreal kControlGap = 5;
constexpr qreal kDragButtonWidth = 32;
constexpr qreal kCornerMargin = 14;
constexpr int kPinGap = 10;
constexpr int kToastMs = 1200;
constexpr int kVisualInset = 6;
constexpr qreal kVisualRadius = 6;

bool copyPngToClipboard(const QImage &image, QString &error) {
  QByteArray png;
  QBuffer buffer(&png);
  buffer.open(QIODevice::WriteOnly);
  if (!image.save(&buffer, "PNG")) {
    error = QStringLiteral("Could not encode PNG");
    return false;
  }

  QProcess copy;
  copy.start(QStringLiteral("wl-copy"),
             {QStringLiteral("--type"), QStringLiteral("image/png")});
  if (!copy.waitForStarted(2000)) {
    error = copy.errorString();
    return false;
  }
  copy.write(png);
  copy.closeWriteChannel();
  if (!copy.waitForFinished(5000) || copy.exitCode() != 0) {
    error = QString::fromUtf8(copy.readAllStandardError()).trimmed();
    if (error.isEmpty())
      error = QStringLiteral("wl-copy failed");
    return false;
  }
  return true;
}

class PinWindow final : public QWidget {
public:
  explicit PinWindow(QImage image, QString path, QSize targetContentSize)
      : image_(std::move(image)), path_(std::move(path)), snapshotFile_(path_) {
    setWindowTitle(QStringLiteral("nirisnap-pin"));
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setMouseTracking(true);

    QSize content = targetContentSize;
    if (content.isEmpty()) {
      const QSize maxArea = availableSize() * 0.65;
      content = image_.size();
      if (content.width() > maxArea.width() ||
          content.height() > maxArea.height()) {
        content = content.scaled(maxArea, Qt::KeepAspectRatio);
      }
    }
    content.setWidth(std::max(64, content.width()));
    content.setHeight(std::max(48, content.height()));
    baseContentSize_ = content;
    resize(content.width() + 2 * kVisualInset,
           content.height() + 2 * kVisualInset);
  }

  [[nodiscard]] bool hasPinLock() const {
    return snapshotFile_.isLocked() && slotLock_.isLocked();
  }

  [[nodiscard]] int slotIndex() const { return slotLock_.index(); }

  [[nodiscard]] QSize availableSize() const {
    const QScreen *target =
        screen() ? screen() : QGuiApplication::primaryScreen();
    return target ? target->geometry().size() : QSize(1920, 1080);
  }

  void applyPosition(QPoint position) {
    position_ = position;
    if (QWindow *handle = windowHandle()) {
      if (LayerShellQt::Window *layer = LayerShellQt::Window::get(handle)) {
        const QSize available = availableSize();
        layer->setDesiredSize(size());
        layer->setMargins(
            QMargins(0, 0, available.width() - position.x() - width(),
                     available.height() - position.y() - height()));
      }
    }
  }

  [[nodiscard]] QPoint currentPosition() const { return position_; }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setOpacity(pinOpacity_);

    const QRectF frame =
        QRectF(rect()).adjusted(kVisualInset, kVisualInset, -kVisualInset,
                                -kVisualInset);
    for (int layer = 5; layer > 0; --layer) {
      const qreal spread = layer * 1.2;
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(0, 0, 0, 12 + (5 - layer) * 5));
      painter.drawRoundedRect(
          frame.adjusted(-spread, -spread, spread, spread),
          kVisualRadius + spread, kVisualRadius + spread);
    }

    QPainterPath clip;
    clip.addRoundedRect(frame, kVisualRadius, kVisualRadius);
    painter.save();
    painter.setClipPath(clip);
    painter.drawImage(frame, image_);
    painter.restore();

    const DmsTheme &theme = dmsTheme();
    QColor border = hovered_ ? theme.primary : QColor(255, 255, 255, 110);
    painter.setPen(QPen(border, hovered_ ? 2.0 : 1.2));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(frame, kVisualRadius, kVisualRadius);

    painter.setOpacity(1.0);
    if (!toast_.isEmpty())
      paintToast(painter);
    if (!hovered_ || width() < 110 || height() < 48)
      return;

    drawControlButton(painter, dragButtonRect(), QStringLiteral("drag-handle"));
    drawControlButton(painter, editButtonRect(), QStringLiteral("edit"));
    drawControlButton(painter, copyButtonRect(), QStringLiteral("copy"));
    drawControlButton(painter, closeButtonRect(), QStringLiteral("close"));
    if (!hoverTip_.isEmpty())
      paintHoverTip(painter);
  }

  void paintHoverTip(QPainter &painter) const {
    painter.setFont(dmsUiFont(11, false));
    const QFontMetrics metrics(painter.font());
    const qreal tipWidth = metrics.horizontalAdvance(hoverTip_) + 18;
    const QRectF pill(
        std::max<qreal>(kVisualInset + 4,
                        this->width() - tipWidth - kCloseButtonInset),
        kCloseButtonInset + kCloseButtonSize + 5, tipWidth, 22);
    painter.setPen(QPen(dmsTheme().outline, 1));
    painter.setBrush(dmsTheme().surfaceContainer);
    painter.drawRoundedRect(pill, 7, 7);
    painter.setPen(dmsTheme().onSurface);
    painter.drawText(pill, Qt::AlignCenter, hoverTip_);
  }

  void drawControlButton(QPainter &painter, const QRectF &buttonRect,
                         const QString &action) const {
    const DmsTheme &theme = dmsTheme();
    const bool closeBtn = action == QStringLiteral("close");
    painter.setPen(QPen(theme.outline, 1));
    painter.setBrush(closeBtn && hoveredControl_ == 0 ? theme.error
                                                      : theme.surfaceContainer);
    painter.drawRoundedRect(buttonRect, 6, 6);
    drawToolbarIcon(painter, buttonRect, action, {}, theme.onSurface);
  }

  void paintToast(QPainter &painter) const {
    painter.setFont(dmsUiFont(12, true));
    const QFontMetrics metrics(painter.font());
    const qreal pillW = metrics.horizontalAdvance(toast_) + 24;
    const QRectF pill((width() - pillW) / 2.0,
                      std::max(8.0, height() - 36.0), pillW, 24);
    painter.setPen(QPen(dmsTheme().outline, 1));
    painter.setBrush(dmsTheme().surfaceContainer);
    painter.drawRoundedRect(pill, 8, 8);
    painter.setPen(dmsTheme().onSurface);
    painter.drawText(pill, Qt::AlignCenter, toast_);
  }

  void mouseDoubleClickEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton &&
        controlRectAt(event->position()) < 0) {
      close();
      return;
    }
    QWidget::mouseDoubleClickEvent(event);
  }

  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() == Qt::MiddleButton ||
        event->button() == Qt::RightButton) {
      close();
      return;
    }
    const QPointF position = event->position();
    if (event->button() == Qt::LeftButton) {
      if (closeButtonRect().contains(position)) {
        close();
        return;
      }
      if (dragButtonRect().contains(position)) {
        beginFileDrag();
        return;
      }
      if (copyButtonRect().contains(position)) {
        QString error;
        showToast(copyPngToClipboard(image_, error)
                      ? QStringLiteral("已复制")
                      : error);
        return;
      }
      if (editButtonRect().contains(position)) {
        reopenInEditor();
        return;
      }
      dragging_ = true;
      dragOffset_ = position.toPoint();
      event->accept();
    }
  }

  void reopenInEditor() {
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                 {path_}))
      showToast(QStringLiteral("无法打开编辑器"));
    else {
      snapshotFile_.preserveForEditor();
      close();
    }
  }

  void mouseMoveEvent(QMouseEvent *event) override {
    const QPointF position = event->position();
    if (dragging_) {
      const QScreen *target =
          screen() ? screen() : QGuiApplication::primaryScreen();
      const QPoint origin = target ? target->geometry().topLeft() : QPoint();
      const QRect bounds(QPoint(), availableSize());
      const QPoint requested = pinPositionFromGlobalPointer(
          event->globalPosition().toPoint(), origin, dragOffset_);
      applyPosition(
          clampPinGeometry(QRect(requested, size()), bounds).topLeft());
      event->accept();
      return;
    }
    const int control =
        (width() >= 110 && height() >= 48) ? controlRectAt(position) : -1;
    setCursor(control >= 0 ? Qt::PointingHandCursor : Qt::OpenHandCursor);
    if (control != hoveredControl_) {
      hoveredControl_ = control;
      hoverTip_ = control >= 0 ? controlTip(control) : QString();
      update();
    }
  }

  void mouseReleaseEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton) {
      dragging_ = false;
      setCursor(Qt::OpenHandCursor);
    }
    QWidget::mouseReleaseEvent(event);
  }

  void beginFileDrag() {
    QMimeData *mime = new QMimeData;
    const QList<QUrl> urls{QUrl::fromLocalFile(path_)};
    mime->setUrls(urls);
    mime->setText(urls.constFirst().toLocalFile());
    QByteArray pngData;
    QBuffer buffer(&pngData);
    buffer.open(QIODevice::WriteOnly);
    if (image_.save(&buffer, "PNG"))
      mime->setData(QStringLiteral("image/png"), pngData);

    QDrag drag(this);
    drag.setMimeData(mime);
    drag.setPixmap(QPixmap::fromImage(image_.scaled(
        256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    drag.exec(Qt::CopyAction | Qt::MoveAction);
  }

  void wheelEvent(QWheelEvent *event) override {
    const int step = event->angleDelta().y() > 0 ? 1 : -1;
    if (event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)) {
      pinOpacity_ = std::clamp(pinOpacity_ + step * 0.08, 0.2, 1.0);
      showToast(QStringLiteral("透明度 %1%").arg(qRound(pinOpacity_ * 100)));
      event->accept();
      return;
    }
    scaleFactor_ = std::clamp(scaleFactor_ * (step > 0 ? 1.1 : 1.0 / 1.1),
                              0.25, 3.0);
    const QSize newContent(
        std::max(64, qRound(baseContentSize_.width() * scaleFactor_)),
        std::max(48, qRound(baseContentSize_.height() * scaleFactor_)));
    const QSize newSize(newContent.width() + 2 * kVisualInset,
                        newContent.height() + 2 * kVisualInset);
    const QPoint center = position_ + QPoint(width() / 2, height() / 2);
    resize(newSize);
    const QRect bounds(QPoint(), availableSize());
    const QPoint topLeft(center.x() - newSize.width() / 2,
                         center.y() - newSize.height() / 2);
    applyPosition(clampPinGeometry(QRect(topLeft, newSize), bounds).topLeft());
    showToast(QStringLiteral("%1%").arg(qRound(scaleFactor_ * 100)));
    event->accept();
  }

  void keyPressEvent(QKeyEvent *event) override {
    if (event->key() == Qt::Key_Escape) {
      close();
      return;
    }
    if (event->matches(QKeySequence::Copy)) {
      QString error;
      showToast(copyPngToClipboard(image_, error)
                    ? QStringLiteral("已复制")
                    : error);
      return;
    }
    QWidget::keyPressEvent(event);
  }

  void enterEvent(QEnterEvent *) override {
    hovered_ = true;
    hoveredControl_ = -1;
    update();
  }

  void leaveEvent(QEvent *) override {
    hovered_ = false;
    hoveredControl_ = -1;
    hoverTip_.clear();
    setCursor(Qt::ArrowCursor);
    update();
  }

private:
  [[nodiscard]] QString controlTip(int index) const {
    switch (index) {
    case 0:
      return QStringLiteral("关闭 · 双击 / 右键 / Esc");
    case 1:
      return QStringLiteral("复制图像 · Ctrl+C");
    case 2:
      return QStringLiteral("重新编辑");
    case 3:
      return QStringLiteral("拖拽文件到其它应用");
    default:
      return {};
    }
  }

  void showToast(QString message) {
    toast_ = std::move(message);
    update();
    QTimer::singleShot(kToastMs, this, [this] {
      toast_.clear();
      update();
    });
  }

  [[nodiscard]] QRectF closeButtonRect() const { return controlRect(0); }
  [[nodiscard]] QRectF copyButtonRect() const { return controlRect(1); }
  [[nodiscard]] QRectF editButtonRect() const { return controlRect(2); }
  [[nodiscard]] QRectF dragButtonRect() const { return controlRect(3); }

  [[nodiscard]] QRectF controlRect(int index) const {
    const qreal right = width() - kCloseButtonSize - kCloseButtonInset;
    if (index < 3) {
      return QRectF(right - index * (kCloseButtonSize + kControlGap),
                    kCloseButtonInset, kCloseButtonSize, kCloseButtonSize);
    }
    return QRectF(kCloseButtonInset, kCloseButtonInset, kDragButtonWidth,
                  kCloseButtonSize);
  }

  [[nodiscard]] int controlRectAt(const QPointF &position) const {
    for (int index = 0; index < 4; ++index) {
      if (controlRect(index).contains(position))
        return index;
    }
    return -1;
  }

  QImage image_;
  QString path_;
  PinSnapshotFile snapshotFile_;
  PinSlotLock slotLock_;
  QSize baseContentSize_;
  qreal scaleFactor_ = 1.0;
  qreal pinOpacity_ = 1.0;
  QPoint position_;
  QPoint dragOffset_;
  bool dragging_ = false;
  QString toast_;
  QString hoverTip_;
  bool hovered_ = false;
  int hoveredControl_ = -1;
};

} // namespace

int runPinnedCapture(const QString &path, const QRect &initialGeometry,
                     const QString &screenName) {
  QImage image(path);
  if (image.isNull()) {
    qWarning("nirisnap: could not load pinned image %s", qUtf8Printable(path));
    return 1;
  }

  QScreen *targetScreen = QGuiApplication::primaryScreen();
  if (!screenName.isEmpty()) {
    for (QScreen *candidate : QGuiApplication::screens()) {
      if (candidate->name() == screenName) {
        targetScreen = candidate;
        break;
      }
    }
  }

  PinWindow window(std::move(image), path, initialGeometry.size());
  if (targetScreen)
    window.setScreen(targetScreen);
  if (!window.hasPinLock()) {
    qWarning("nirisnap: could not lock pinned image %s", qUtf8Printable(path));
    return 1;
  }
  static_cast<void>(window.winId());
  QWindow *handle = window.windowHandle();
  LayerShellQt::Window *layer =
      handle ? LayerShellQt::Window::get(handle) : nullptr;
  if (!handle || !layer) {
    qCritical("nirisnap: could not create pinned layer surface");
    return 1;
  }

  layer->setScope(QStringLiteral("nirisnap-pin"));
  if (targetScreen)
    layer->setScreen(targetScreen);
  LayerShellQt::Window::Anchors anchors;
  anchors.setFlag(LayerShellQt::Window::AnchorBottom);
  anchors.setFlag(LayerShellQt::Window::AnchorRight);
  layer->setAnchors(anchors);

  QPoint initialPos;
  if (!initialGeometry.isEmpty()) {
    const QRect bounds(QPoint(), window.availableSize());
    const QPoint requested(initialGeometry.x() - kVisualInset,
                           initialGeometry.y() - kVisualInset);
    initialPos =
        clampPinGeometry(QRect(requested, window.size()), bounds).topLeft();
  } else {
    initialPos = pinSlotPosition(window.availableSize(), window.size(),
                                 window.size(), window.slotIndex(), kPinGap,
                                 kCornerMargin);
  }
  layer->setExclusiveZone(0);
  layer->setDesiredSize(window.size());
  layer->setKeyboardInteractivity(
      LayerShellQt::Window::KeyboardInteractivityOnDemand);
  layer->setActivateOnShow(false);
  layer->setLayer(LayerShellQt::Window::LayerOverlay);
  window.applyPosition(initialPos);
  window.show();
  return QApplication::exec();
}
