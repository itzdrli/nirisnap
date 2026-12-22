#pragma once

#include "capture.hpp"
#include "toolbar.hpp"
#include "ui-style.hpp"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QLineEdit>
#include <QPixmap>
#include <QRegion>
#include <QWidget>

class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QWheelEvent;
class QPainter;

class CaptureEditor final : public QWidget {
  Q_OBJECT
public:
  enum class CaptureMode { Region, Window, Fullscreen, File };

  explicit CaptureEditor(
      CaptureData capture, CaptureMode mode = CaptureMode::Region,
      QuickOutputMode quickOutput = QuickOutputMode::None,
      const std::atomic_bool *termination = nullptr, QWidget *parent = nullptr);
  ~CaptureEditor() override;

signals:
  /** Emitted (GUI thread) after a background monitor capture finishes. */
  void captureReady(bool ok, const QString &error);

public:
  void startCapture(CaptureMode mode, bool includeWindows);
  bool waitForSnapshot();
  [[nodiscard]] QImage renderCurrentOutput() const;
  const CaptureData &captureData() const { return capture_; }
  [[nodiscard]] QRectF currentSelection() const { return selection_; }
  [[nodiscard]] QRectF currentEditImageRect() const { return editImageRect(); }
  [[nodiscard]] QRectF currentToolbarRect() const {
    return toolbarLayout().main;
  }
  [[nodiscard]] ToolbarLayout currentToolbarLayout() const {
    return toolbarLayout();
  }
  [[nodiscard]] const QVector<Annotation> &currentAnnotations() const {
    return annotations_;
  }
  void setSuppressSnapshots(bool suppress) { suppressSnapshots_ = suppress; }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void keyReleaseEvent(QKeyEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;

public:
  enum class Tool {
    Select,
    Arrow,
    Line,
    Freehand,
    Highlighter,
    Spotlight,
    Marker,
    Rectangle,
    Redact,
    Text,
    Ocr,
    Eyedropper,
    Cutout
  };

private:
  enum class Phase { Select, Edit };
  enum class OutputMode { Copy, Save, Both, Open };
  enum class Interaction {
    None,
    Move,
    MoveSelection,
    ResizeStart,
    ResizeEnd,
    CropTopLeft,
    CropTop,
    CropTopRight,
    CropRight,
    CropBottomRight,
    CropBottom,
    CropBottomLeft,
    CropLeft
  };

  /** What the pointer alone can change on screen, for partial repaints. */
  struct PointerDamage {
    QRegion chrome;
    QRect box;
    QRect toolbar;
    QString hovered;
    [[nodiscard]] QRegion mergedWith(const PointerDamage &other) const;
  };

  struct OcrResult {
    QString text;
    QString error;
    bool closeOnSuccess = false;
  };

  struct EditState {
    CaptureData capture;
    QVector<Annotation> annotations;
    BackgroundStyle backgroundStyle = BackgroundStyle::None;
    QRectF selection;
    int selectedAnnotation = -1;
    QVector<int> selectedAnnotations;
    int nextMarker = 1;
  };

  [[nodiscard]] bool isInPlaceMode() const;
  /** Selected annotations that the context bar should restyle. */
  [[nodiscard]] QVector<int> styleTargets() const;
  [[nodiscard]] ToolbarContext toolbarContext() const;
  [[nodiscard]] ToolbarLayout toolbarLayout() const;
  [[nodiscard]] const GlassBackdrop *activeGlass();

  [[nodiscard]] QRectF annotationBounds(const Annotation &annotation) const;
  [[nodiscard]] QRectF selectedAnnotationsBounds() const;
  [[nodiscard]] bool annotationSelected(int index) const;
  [[nodiscard]] Qt::KeyboardModifiers
  heldModifiers(Qt::KeyboardModifiers reported) const {
    return modifiersSeen_ ? reported : Qt::KeyboardModifiers(Qt::NoModifier);
  }
  [[nodiscard]] Interaction selectedHandleAt(const QPointF &point) const;
  [[nodiscard]] int annotationAt(const QPointF &point) const;
  [[nodiscard]] int hoveredSpotlightAt(const QPointF &position) const;
  [[nodiscard]] QRectF normalizedSelection(const QPointF &first,
                                           const QPointF &second) const;
  [[nodiscard]] QVector<QRectF> cropHandleRects() const;
  [[nodiscard]] int cropHandleAt(const QPointF &point) const;
  [[nodiscard]] QRectF editImageRect() const;
  [[nodiscard]] QRectF editFrameRect() const;
  [[nodiscard]] qreal editScale() const;
  [[nodiscard]] QPointF toAnnotationPoint(const QPointF &position) const;
  [[nodiscard]] QPointF
  toUnclampedAnnotationPoint(const QPointF &position) const;
  [[nodiscard]] QRectF sourceRect(const QRectF &logicalRect) const;
  [[nodiscard]] int windowAt(const QPointF &position) const;
  [[nodiscard]] int windowInDirection(int current, int key) const;
  [[nodiscard]] QColor annotationColor() const;

  [[nodiscard]] QRect cutoutStrip(const QPointF &end) const;
  void cutout(const QPointF &end);
  void acceptText();
  void applyEditState(const EditState &state);
  void cancelActiveDragForHistory();
  void beginText(const QPointF &point, int annotationIndex = -1);
  void chooseWindow(int index);
  [[nodiscard]] EditState editState() const;
  void enterEdit(QString status = {});
  void resetToSelectPhase();
  void scheduleSnapshot();
  void startSnapshotRender();
  void pinSnapshot();
  void startWindowCleanCapture(int index);
  void pushUndoState(const EditState &state);
  void recordEdit();
  void redoEdit();
  void selectWindowInDirection(int key);
  void finish(OutputMode mode);
  void handleEscape();
  void handleToolbar(const QString &action);
  void toggleTool(Tool tool);
  void applySizePreset(int index);
  void applyColorPreset(int index);
  void applyColorToSelection();
  void applyRedactionStyle(RedactionStyle style, bool brush);
  void applySpotlightShape(SpotlightShape shape);
  void clearAnnotationSelection();
  void deleteSelectedAnnotations();
  void paintEdit(QPainter &painter);
  void paintSelect(QPainter &painter);
  [[nodiscard]] PointerDamage pointerDamage() const;
  [[nodiscard]] QRectF magnifierRect(const QPointF &focusPoint) const;
  void paintMagnifier(QPainter &painter, const QPointF &focusPoint) const;
  void paintSizeBadge(QPainter &painter, const QRectF &box,
                      const QString &prefix = {}) const;
  void refreshBackdropCache();
  void runOcr(const QRectF &localSelection = {}, bool closeOnSuccess = true);
  void setStatus(QString status, int durationMs = 2200);
  void scaleSelectedAnnotation(qreal factor);
  void nudgeSelectionOrAnnotation(int dx, int dy, bool resizeEdge);
  void undoEdit();
  void updatePointerCursor();

  CaptureData capture_;
  CaptureMode initialMode_ = CaptureMode::Region;
  Phase phase_ = Phase::Select;
  Tool tool_ = Tool::Select;
  Tool toolBeforeEyedropper_ = Tool::Select;
  bool modifiersSeen_ = false;
  QRectF selection_;
  QPointF dragStart_;
  bool pressMoved_ = false;
  QRectF originalSelection_;
  QRectF cropDragImageRect_;
  QRectF marqueeRect_;
  QPointF cursor_;
  bool dragging_ = false;
  bool creationConstraintActive_ = false;
  bool marqueeSelecting_ = false;
  bool marqueeAdditive_ = false;
  Interaction interaction_ = Interaction::None;
  QVector<QPointF> freehandPoints_;
  bool windowMode_ = false;
  bool showHelpOverlay_ = false;
  bool moreOpen_ = false;
  BackgroundStyle backgroundStyle_ = BackgroundStyle::None;
  bool busy_ = false;
  bool usingCustomColor_ = false;
  int hoveredWindow_ = -1;
  int colorIndex_ = 0;
  QColor customColor_ = QColor(QStringLiteral("#ff3b30"));
  int nextMarker_ = 1;
  qreal annotationSize_ = 4.0;
  int textSizeIndex_ = 1;
  qreal spotlightMagnification_ = 2.0;
  SpotlightShape spotlightShape_ = SpotlightShape::Ellipse;
  RedactionStyle redactionStyle_ = RedactionStyle::Blur;
  bool redactBrushMode_ = false;
  quint32 activeRedactionSeed_ = 0;
  QRectF cachedRedactionSelection_;
  QVector<Annotation> cachedCommittedRedactions_;
  QImage redactionLayerCache_;
  QImage redactionBase_;
  QSize redactionBaseSize_;
  bool redactionBaseStale_ = true;
  QPixmap backdrop_;
  QPixmap dimmedBackdrop_;
  QSize backdropSize_;
  qreal backdropRatio_ = 0.0;
  qint64 backdropKey_ = 0;
  GlassBackdrop glass_;
  qint64 glassKey_ = 0;
  QSize glassSize_;
  QFutureWatcher<bool> snapshotWatcher_;
  bool snapshotBusy_ = false;
  bool snapshotDirty_ = false;
  bool snapshotWriteOk_ = true;
  bool snapshotOutputRequested_ = false;
  bool suppressSnapshots_ = false;
  struct CaptureJob {
    bool ok = false;
    CaptureData capture;
    QString error;
  };
  QFutureWatcher<CaptureJob> captureWatcher_;
  bool capturePending_ = false;
  bool captureStarted_ = false;
  CaptureMode pendingMode_ = CaptureMode::Region;
  struct WindowJob {
    CaptureOutcome outcome = CaptureOutcome::Error;
    QImage image;
    QSize scaledSize;
    QString error;
  };
  QFutureWatcher<WindowJob> windowWatcher_;
  bool windowPending_ = false;
  QFutureWatcher<QImage> pinWatcher_;
  bool pinPending_ = false;
  QString pendingPinPath_;
  QRect pendingPinGeometry_;
  QVector<Annotation> annotations_;
  int selectedAnnotation_ = -1;
  int editingAnnotation_ = -1;
  Annotation originalAnnotation_;
  QVector<EditState> undoStack_;
  QVector<EditState> redoStack_;
  EditState dragStartState_;
  bool dragStartStateValid_ = false;
  bool dragChanged_ = false;
  QString snapshotPath_;
  QuickOutputMode quickOutputMode_ = QuickOutputMode::None;
  const std::atomic_bool *termination_ = nullptr;
  int pinCount_ = 0;
  QString status_;
  QElapsedTimer statusTimer_;
  int statusDurationMs_ = 0;
  QLineEdit *textEditor_ = nullptr;
  QPointF textPoint_;
  QVector<Annotation> originalSelectedAnnotations_;
  QVector<int> selectedAnnotations_;
  qreal textSize_ = 5.0;
  QColor textColor_;
  QFutureWatcher<OcrResult> ocrWatcher_;
};

[[nodiscard]] QPointF constrainedCreationEndpoint(CaptureEditor::Tool tool,
                                                  const QPointF &start,
                                                  const QPointF &end);
