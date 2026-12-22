/** @fileoverview Shared look for every overlay surface: DMS-derived corner
 *  radii, frosted panels, toasts, tooltips and the shortcut sheet.
 */
#pragma once

#include <QBrush>
#include <QColor>
#include <QImage>
#include <QPainter>
#include <QRect>
#include <QRectF>
#include <QString>

/** Blurred, tinted copy of the frozen frame used to fill floating panels. */
class GlassBackdrop {
public:
  /** Rebuilds from the frozen frame; `logicalSize` is the overlay size. */
  void rebuild(const QImage &source, const QSizeF &logicalSize);
  void clear() { brush_ = QBrush(); }
  [[nodiscard]] bool isNull() const { return brush_.style() == Qt::NoBrush; }
  /** Texture brush aligned to overlay coordinates. */
  [[nodiscard]] const QBrush &brush() const { return brush_; }

private:
  QBrush brush_;
};

/** Translucent hairline that separates a panel from whatever is behind it. */
[[nodiscard]] QColor uiHairline();
/** Tinted fill for selected or hovered controls. */
[[nodiscard]] QColor uiAccentFill();
[[nodiscard]] QColor uiHoverFill();

/** Paints a floating panel; without glass it falls back to a solid tint. */
void drawPanel(QPainter &painter, const QRectF &rect,
               const GlassBackdrop *glass = nullptr, bool shadow = false);
void drawToast(QPainter &painter, const QRect &bounds, const QString &text,
               const GlassBackdrop *glass = nullptr);
/** Tooltip with an optional muted shortcut after the label. */
void drawTooltip(QPainter &painter, const QRect &bounds, const QRectF &anchor,
                 const QString &text, const QString &shortcut,
                 bool preferBelow);
[[nodiscard]] QRectF helpSheetRect(const QRect &bounds);
void drawHelpSheet(QPainter &painter, const QRect &bounds,
                   const GlassBackdrop *glass = nullptr);
