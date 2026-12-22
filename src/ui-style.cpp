#include "ui-style.hpp"
#include "dms.hpp"

#include <QFontMetricsF>
#include <QPixmap>
#include <QVector>

#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr int kGlassDownscale = 8;
constexpr qreal kGlassTint = 0.80;
constexpr qreal kSolidTint = 0.95;

struct HelpEntry {
  const char *keys;
  const char *text;
};
struct HelpGroup {
  const char *title;
  QVector<HelpEntry> entries;
};

const std::array<QVector<HelpGroup>, 2> &helpColumns() {
  static const std::array<QVector<HelpGroup>, 2> columns{
      QVector<HelpGroup>{
          {"Tools",
           {{"R", "Rectangle"},
            {"A", "Arrow"},
            {"L", "Line"},
            {"F", "Pen"},
            {"H", "Highlighter"},
            {"M", "Numbered marker"},
            {"T", "Text"},
            {"D", "Redact, again to change style"},
            {"S", "Spotlight, again to change shape"},
            {"X", "Cut out a strip"}}},
          {"Style",
           {{"1 – 6", "Color"},
            {"I", "Pick color from screen"},
            {"Wheel", "Size"},
            {"Shift", "Square / 45° while drawing"},
            {"B", "Backdrop"}}}},
      QVector<HelpGroup>{
          {"Selection",
           {{"V", "Select and move"},
            {"Arrows", "Nudge 1 px, Shift for 10 px"},
            {"Ctrl Arrows", "Resize"},
            {"Ctrl A", "Whole screen (while selecting)"},
            {"C", "Copy color (while selecting)"},
            {"Delete", "Remove annotation"},
            {"Ctrl Z / Y", "Undo / redo"},
            {"Right-click", "Step back"}}},
          {"Output",
           {{"Enter", "Copy and close"},
            {"Shift Enter", "Copy and save"},
            {"Ctrl S", "Save"},
            {"O", "Copy text (OCR)"},
            {"Shift O", "OCR part of the selection"},
            {"P", "Pin to screen"},
            {"Esc", "Close"}}}}};
  return columns;
}

constexpr qreal kHelpPad = 20.0;
constexpr qreal kHelpColumn = 310.0;
constexpr qreal kHelpGap = 24.0;
constexpr qreal kHelpRow = 24.0;
constexpr qreal kHelpTitle = 28.0;
constexpr qreal kHelpGroupGap = 12.0;
constexpr qreal kHelpKeyColumn = 96.0;

QColor withAlpha(QColor color, qreal alpha) {
  color.setAlphaF(static_cast<float>(alpha));
  return color;
}

/** Three-tap box blur along one axis; the image is already tiny. */
QImage boxBlur(const QImage &source, int radius, bool horizontal) {
  QImage result(source.size(), source.format());
  const int width = source.width();
  const int height = source.height();
  for (int y = 0; y < height; ++y) {
    auto *out = reinterpret_cast<QRgb *>(result.scanLine(y));
    for (int x = 0; x < width; ++x) {
      int red = 0;
      int green = 0;
      int blue = 0;
      for (int offset = -radius; offset <= radius; ++offset) {
        const int sx = horizontal ? std::clamp(x + offset, 0, width - 1) : x;
        const int sy = horizontal ? y : std::clamp(y + offset, 0, height - 1);
        const QRgb pixel =
            reinterpret_cast<const QRgb *>(source.constScanLine(sy))[sx];
        red += qRed(pixel);
        green += qGreen(pixel);
        blue += qBlue(pixel);
      }
      const int count = 2 * radius + 1;
      out[x] = qRgb(red / count, green / count, blue / count);
    }
  }
  return result;
}
} // namespace

void GlassBackdrop::rebuild(const QImage &source, const QSizeF &logicalSize) {
  brush_ = QBrush();
  if (source.isNull() || logicalSize.isEmpty())
    return;
  const QSize small(
      std::max(1, qRound(logicalSize.width() / kGlassDownscale)),
      std::max(1, qRound(logicalSize.height() / kGlassDownscale)));
  // Coarse nearest step first: the blur hides it and it keeps 4K frames cheap.
  QImage image = source.scaled(small * 4, Qt::IgnoreAspectRatio,
                               Qt::FastTransformation)
                     .scaled(small, Qt::IgnoreAspectRatio,
                             Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_RGB32);
  for (int pass = 0; pass < 2; ++pass)
    image = boxBlur(boxBlur(image, 2, true), 2, false);
  {
    QPainter painter(&image);
    painter.fillRect(image.rect(),
                     withAlpha(dmsTheme().surfaceContainer, kGlassTint));
  }
  brush_ = QBrush(QPixmap::fromImage(image));
  brush_.setTransform(QTransform::fromScale(
      logicalSize.width() / small.width(),
      logicalSize.height() / small.height()));
}

QColor uiHairline() { return withAlpha(dmsTheme().onSurface, 0.16); }
QColor uiAccentFill() { return withAlpha(dmsTheme().primary, 0.24); }
QColor uiHoverFill() { return withAlpha(dmsTheme().onSurface, 0.10); }

void drawPanel(QPainter &painter, const QRectF &rect,
               const GlassBackdrop *glass, bool shadow) {
  const DmsTheme &theme = dmsTheme();
  const qreal radius =
      std::min(theme.radiusPanel, std::min(rect.width(), rect.height()) / 2.0);
  painter.save();
  painter.setPen(Qt::NoPen);
  if (shadow) {
    painter.setBrush(QColor(0, 0, 0, 16));
    for (int layer = 5; layer > 0; --layer) {
      const qreal spread = layer * 1.4;
      painter.drawRoundedRect(
          rect.adjusted(-spread, -spread + 2, spread, spread + 2),
          radius + spread, radius + spread);
    }
  }
  if (glass && !glass->isNull())
    painter.setBrush(glass->brush());
  else
    painter.setBrush(withAlpha(theme.surfaceContainer, kSolidTint));
  painter.drawRoundedRect(rect, radius, radius);
  painter.setPen(QPen(uiHairline(), 1));
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), radius - 0.5,
                          radius - 0.5);
  painter.restore();
}

void drawToast(QPainter &painter, const QRect &bounds, const QString &text,
               const GlassBackdrop *glass) {
  if (text.isEmpty())
    return;
  painter.setFont(dmsUiFont(13, true));
  const int width = painter.fontMetrics().horizontalAdvance(text) + 28;
  const QRectF pill(qRound((bounds.width() - width) / 2.0), 18, width, 32);
  drawPanel(painter, pill, glass, true);
  painter.setPen(dmsTheme().onSurface);
  painter.drawText(pill, Qt::AlignCenter, text);
}

void drawTooltip(QPainter &painter, const QRect &bounds, const QRectF &anchor,
                 const QString &text, const QString &shortcut,
                 bool preferBelow) {
  if (text.isEmpty())
    return;
  painter.setFont(dmsUiFont(12));
  const QFontMetrics metrics = painter.fontMetrics();
  const int textWidth = metrics.horizontalAdvance(text);
  const int keyWidth =
      shortcut.isEmpty() ? 0 : metrics.horizontalAdvance(shortcut) + 10;
  const qreal width = textWidth + keyWidth + 20;
  constexpr qreal height = 26;
  const qreal x =
      std::round(std::clamp(anchor.center().x() - width / 2.0, 8.0,
                            std::max(8.0, bounds.width() - width - 8.0)));
  const qreal above = anchor.top() - height - 10;
  const qreal below = anchor.bottom() + 10;
  qreal y = preferBelow ? below : above;
  if (y < 6)
    y = below;
  if (y + height > bounds.height() - 6)
    y = above;
  const QRectF pill(x, std::round(y), width, height);
  drawPanel(painter, pill, nullptr, true);
  painter.setPen(dmsTheme().onSurface);
  painter.drawText(pill.adjusted(10, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
                   text);
  painter.setPen(dmsTheme().onSurfaceVariant);
  painter.drawText(pill.adjusted(0, 0, -10, 0),
                   Qt::AlignRight | Qt::AlignVCenter, shortcut);
}

QRectF helpSheetRect(const QRect &bounds) {
  qreal height = 0;
  for (const QVector<HelpGroup> &column : helpColumns()) {
    qreal columnHeight = (column.size() - 1) * kHelpGroupGap;
    for (const HelpGroup &group : column)
      columnHeight += kHelpTitle + group.entries.size() * kHelpRow;
    height = std::max(height, columnHeight);
  }
  height += 2 * kHelpPad;
  const qreal width = 2 * kHelpPad + 2 * kHelpColumn + kHelpGap;
  return {std::round((bounds.width() - width) / 2.0),
          std::round((bounds.height() - height) / 2.0), width, height};
}

void drawHelpSheet(QPainter &painter, const QRect &bounds,
                   const GlassBackdrop *glass) {
  const DmsTheme &theme = dmsTheme();
  const QRectF panel = helpSheetRect(bounds);
  drawPanel(painter, panel, glass, true);
  qreal x = panel.left() + kHelpPad;
  for (const QVector<HelpGroup> &column : helpColumns()) {
    qreal y = panel.top() + kHelpPad;
    for (const HelpGroup &group : column) {
      painter.setFont(dmsUiFont(12, true));
      painter.setPen(theme.primary);
      painter.drawText(QRectF(x, y, kHelpColumn, kHelpTitle - 6),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       QString::fromUtf8(group.title));
      y += kHelpTitle;
      for (const HelpEntry &entry : group.entries) {
        const QString keys = QString::fromUtf8(entry.keys);
        painter.setFont(dmsUiFont(11, true));
        const qreal keyWidth = std::max<qreal>(
            22, painter.fontMetrics().horizontalAdvance(keys) + 12);
        const QRectF cap(x, y + 2, keyWidth, kHelpRow - 5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(uiHoverFill());
        painter.drawRoundedRect(cap, theme.radiusControl, theme.radiusControl);
        painter.setPen(theme.onSurface);
        painter.drawText(cap, Qt::AlignCenter, keys);
        painter.setFont(dmsUiFont(12));
        painter.setPen(theme.onSurfaceVariant);
        painter.drawText(QRectF(x + kHelpKeyColumn, y,
                                kHelpColumn - kHelpKeyColumn, kHelpRow - 1),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         QString::fromUtf8(entry.text));
        y += kHelpRow;
      }
      y += kHelpGroupGap;
    }
    x += kHelpColumn + kHelpGap;
  }
}
