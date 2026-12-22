#include "toolbar.hpp"
#include "dms.hpp"
#include "icons.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace {
constexpr qreal kPad = 4.0;
constexpr qreal kGap = 2.0;
constexpr qreal kButton = 32.0;
constexpr qreal kSmallButton = 28.0;
constexpr qreal kSwatch = 24.0;
constexpr qreal kDivider = 11.0;
constexpr qreal kMainHeight = kButton + 2 * kPad;
constexpr qreal kContextHeight = kSmallButton + 2 * kPad;
constexpr qreal kFrameGap = 8.0;
constexpr qreal kBarGap = 6.0;
constexpr qreal kEdge = 8.0;
constexpr qreal kMenuWidth = 232.0;
constexpr qreal kMenuRow = 32.0;

using Kind = ToolbarItem::Kind;
using Zone = ToolbarItem::Zone;

/** Lays controls left to right from the origin; bars are placed afterwards. */
struct Row {
  Zone zone;
  qreal height;
  qreal x = kPad;
  QVector<ToolbarItem> items;
  QVector<qreal> dividers;

  ToolbarItem &add(qreal width, qreal itemHeight, Kind kind, QString action,
                   QString label, QString shortcut = {}) {
    ToolbarItem item;
    item.rect = {x, (height - itemHeight) / 2.0, width, itemHeight};
    item.kind = kind;
    item.zone = zone;
    item.icon = action;
    item.action = std::move(action);
    item.label = std::move(label);
    item.shortcut = std::move(shortcut);
    items.push_back(std::move(item));
    x += width + kGap;
    return items.last();
  }
  void divide() {
    dividers.push_back(x - kGap + kDivider / 2.0);
    x += kDivider - kGap;
  }
  [[nodiscard]] qreal width() const { return x - kGap + kPad; }

  void placeInto(ToolbarLayout &layout, const QRectF &bar) const {
    for (ToolbarItem item : items) {
      item.rect.translate(bar.topLeft());
      layout.items.push_back(std::move(item));
    }
    for (const qreal divider : dividers) {
      const qreal dx = std::floor(bar.left() + divider) + 0.5;
      layout.dividers.push_back(
          {dx, bar.top() + 10.0, dx, bar.bottom() - 10.0});
    }
  }
};

struct MenuEntry {
  const char *action;
  const char *label;
  const char *shortcut;
};
constexpr std::array<MenuEntry, 7> kMenuEntries{{
    {"tool-highlighter", "Highlighter", "H"},
    {"tool-spotlight", "Spotlight", "S"},
    {"tool-cutout", "Cut out", "X"},
    {"background", "Backdrop", "B"},
    {"tool-ocr", "OCR part of selection", "Shift O"},
    {"open-app", "Save and open", ""},
    {"help", "Shortcuts", "F1"},
}};

const MenuEntry *activeMenuTool(const QString &action) {
  for (const MenuEntry &entry : kMenuEntries) {
    if (action == QLatin1String(entry.action))
      return &entry;
  }
  return nullptr;
}

Row buildMain(const ToolbarState &state) {
  Row row{Zone::Main, kMainHeight, kPad, {}, {}};
  const auto tool = [&](const char *action, const char *label,
                        const char *shortcut) {
    ToolbarItem &item =
        row.add(kButton, kButton, Kind::Icon, QString::fromLatin1(action),
                QString::fromLatin1(label), QString::fromLatin1(shortcut));
    item.selected = item.action == state.activeAction;
  };
  tool("tool-rectangle", "Rectangle", "R");
  tool("tool-arrow", "Arrow", "A");
  tool("tool-line", "Line", "L");
  tool("tool-freehand", "Pen", "F");
  tool("tool-text", "Text", "T");
  tool("tool-marker", "Numbered marker", "M");
  tool("tool-redact", "Redact", "D");
  ToolbarItem &more = row.add(kButton, kButton, Kind::Icon,
                              QStringLiteral("more"), QStringLiteral("More"));
  // A tool picked from the menu takes over the button so it stays visible.
  if (const MenuEntry *active = activeMenuTool(state.activeAction)) {
    more.icon = QString::fromLatin1(active->action);
    more.label = QString::fromLatin1(active->label);
    more.selected = true;
  }
  more.selected = more.selected || state.moreOpen;
  row.divide();
  row.add(kButton, kButton, Kind::Icon, QStringLiteral("undo"),
          QStringLiteral("Undo"), QStringLiteral("Ctrl Z"))
      .enabled = state.canUndo;
  row.add(kButton, kButton, Kind::Icon, QStringLiteral("redo"),
          QStringLiteral("Redo"), QStringLiteral("Ctrl Y"))
      .enabled = state.canRedo;
  row.divide();
  row.add(kButton, kButton, Kind::Icon, QStringLiteral("ocr"),
          QStringLiteral("Copy text"), QStringLiteral("O"))
      .icon = QStringLiteral("tool-ocr");
  tool("pin", "Pin to screen", "P");
  tool("save", "Save", "Ctrl S");
  tool("close", "Close", "Esc");
  row.x += 2;
  row.add(76, kButton, Kind::Primary, QStringLiteral("copy"),
          QStringLiteral("Copy"), QStringLiteral("Enter"))
      .icon = QStringLiteral("check");
  return row;
}

void addSizes(Row &row, const ToolbarState &state) {
  static constexpr std::array<const char *, 3> kNames{"Small", "Medium",
                                                      "Large"};
  for (int index = 0; index < 3; ++index) {
    ToolbarItem &item =
        row.add(kSwatch, kSmallButton, Kind::Icon,
                QStringLiteral("size-dot-%1").arg(index),
                QString::fromLatin1(kNames.at(static_cast<std::size_t>(index))),
                QStringLiteral("Wheel"));
    item.selected = state.sizeIndex == index;
  }
  row.add(30, kSmallButton, Kind::Readout, QString(), state.sizeLabel);
}

void addColors(Row &row, const ToolbarState &state) {
  const QVector<QColor> &colors = toolbarColors();
  for (int index = 0; index < colors.size(); ++index) {
    ToolbarItem &item =
        row.add(kSwatch, kSmallButton, Kind::Swatch,
                QStringLiteral("color-%1").arg(index),
                QStringLiteral("Color"), QString::number(index + 1));
    item.color = colors.at(index);
    item.selected = state.colorIndex == index;
  }
  ToolbarItem &custom =
      row.add(kSwatch, kSmallButton, Kind::Swatch,
              QStringLiteral("tool-eyedropper"),
              QStringLiteral("Pick color from screen"), QStringLiteral("I"));
  custom.selected = state.colorIndex < 0;
  if (custom.selected)
    custom.color = state.customColor;
}

Row buildContext(const ToolbarState &state) {
  Row row{Zone::Context, kContextHeight, kPad, {}, {}};
  const auto option = [&](const char *action, const char *label,
                          bool selected) {
    row.add(kSmallButton, kSmallButton, Kind::Icon,
            QString::fromLatin1(action), QString::fromLatin1(label))
        .selected = selected;
  };
  switch (state.context) {
  case ToolbarContext::None:
    return row;
  case ToolbarContext::Stroke:
  case ToolbarContext::Text: {
    addSizes(row, state);
    row.divide();
    addColors(row, state);
    break;
  }
  case ToolbarContext::Redaction: {
    const bool blur = state.redactionStyle == RedactionStyle::Blur;
    const bool brush = state.redactBrush && !state.editingSelection;
    option("redact-rect", "Blur", blur && !brush);
    if (!state.editingSelection)
      option("redact-brush", "Blur brush", blur && brush);
    option("redact-mosaic", "Mosaic",
           state.redactionStyle == RedactionStyle::Pixelate);
    option("redact-solid", "Solid",
           state.redactionStyle == RedactionStyle::Solid);
    if (brush) {
      row.divide();
      addSizes(row, state);
    }
    break;
  }
  case ToolbarContext::Spotlight:
    option("spot-ellipse", "Ellipse",
           state.spotlightShape == SpotlightShape::Ellipse);
    option("spot-rect", "Rectangle",
           state.spotlightShape == SpotlightShape::Rectangle);
    option("spot-rounded", "Rounded rectangle",
           state.spotlightShape == SpotlightShape::RoundedRectangle);
    row.divide();
    row.add(40, kSmallButton, Kind::Readout, QString(), state.sizeLabel);
    row.divide();
    addColors(row, state);
    break;
  }
  if (state.editingSelection) {
    row.divide();
    row.add(kSmallButton, kSmallButton, Kind::Icon, QStringLiteral("delete"),
            QStringLiteral("Remove"), QStringLiteral("Delete"));
  }
  return row;
}

qreal clampX(qreal x, qreal width, qreal viewportWidth) {
  return std::round(
      std::clamp(x, kEdge, std::max(kEdge, viewportWidth - width - kEdge)));
}
} // namespace

const QVector<QColor> &toolbarColors() {
  static const QVector<QColor> colors{
      QColor(QStringLiteral("#ff3b30")), QColor(QStringLiteral("#ff9500")),
      QColor(QStringLiteral("#ffd60a")), QColor(QStringLiteral("#34c759")),
      QColor(QStringLiteral("#0a84ff")), QColor(QStringLiteral("#ffffff"))};
  return colors;
}

const ToolbarItem *ToolbarLayout::itemAt(const QPointF &point) const {
  const bool inMenu = menu.contains(point);
  for (const ToolbarItem &item : items) {
    if ((item.zone == Zone::Menu) == inMenu && item.kind != Kind::Readout &&
        item.rect.contains(point))
      return &item;
  }
  return nullptr;
}

bool ToolbarLayout::contains(const QPointF &point) const {
  return main.contains(point) || context.contains(point) ||
         menu.contains(point);
}

ToolbarLayout layoutToolbar(const ToolbarState &state) {
  ToolbarLayout layout;
  const QRectF &frame = state.frame;
  if (frame.isEmpty())
    return layout;
  const qreal viewWidth = state.viewport.width();
  const qreal viewHeight = state.viewport.height();

  // The context bar's space is always reserved so that picking a tool never
  // makes the main bar jump to the other side of the selection.
  const Row main = buildMain(state);
  constexpr qreal reserve = kContextHeight + kBarGap;
  qreal x = frame.right() - main.width();
  qreal y = frame.bottom() + kFrameGap;
  bool outward = true; // context bar and menu extend downwards
  if (y + kMainHeight + reserve > viewHeight - kEdge) {
    const qreal above = frame.top() - kFrameGap - kMainHeight;
    if (above - reserve >= kEdge) {
      y = above;
      outward = false;
    } else {
      // Tall or fullscreen selection: float inside its bottom-right corner.
      y = std::max(kEdge, std::min(frame.bottom(), viewHeight) - kMainHeight -
                              12.0);
      x -= 12.0;
      outward = false;
    }
  }
  layout.main = {clampX(x, main.width(), viewWidth), std::round(y),
                 main.width(), kMainHeight};
  main.placeInto(layout, layout.main);

  const Row context = buildContext(state);
  if (!context.items.isEmpty()) {
    const qreal contextY = outward
                               ? layout.main.bottom() + kBarGap
                               : layout.main.top() - kBarGap - kContextHeight;
    layout.context = {clampX(layout.main.right() - context.width(),
                             context.width(), viewWidth),
                      contextY, context.width(), kContextHeight};
    context.placeInto(layout, layout.context);
  }

  if (state.moreOpen) {
    qreal anchor = layout.main.left();
    for (const ToolbarItem &item : std::as_const(layout.items)) {
      if (item.action == QStringLiteral("more"))
        anchor = item.rect.left();
    }
    const qreal height = kMenuEntries.size() * kMenuRow + 2 * kPad;
    qreal menuY = outward ? layout.main.bottom() + kBarGap
                          : layout.main.top() - kBarGap - height;
    if (menuY + height > viewHeight - kEdge)
      menuY = layout.main.top() - kBarGap - height;
    if (menuY < kEdge)
      menuY = std::min(layout.main.bottom() + kBarGap,
                       viewHeight - kEdge - height);
    layout.menu = {clampX(anchor, kMenuWidth, viewWidth), std::round(menuY),
                   kMenuWidth, height};
    qreal rowY = layout.menu.top() + kPad;
    for (const MenuEntry &entry : kMenuEntries) {
      ToolbarItem item;
      item.rect = {layout.menu.left() + kPad, rowY, kMenuWidth - 2 * kPad,
                   kMenuRow};
      item.kind = Kind::MenuRow;
      item.zone = Zone::Menu;
      item.action = QString::fromLatin1(entry.action);
      item.icon = item.action;
      item.label = QString::fromLatin1(entry.label);
      item.shortcut = QString::fromLatin1(entry.shortcut);
      item.selected =
          item.action == state.activeAction ||
          (state.backdropActive && item.action == QStringLiteral("background"));
      layout.items.push_back(std::move(item));
      rowY += kMenuRow;
    }
  }
  return layout;
}

namespace {
void paintItem(QPainter &painter, const ToolbarItem &item, bool hovered) {
  const DmsTheme &theme = dmsTheme();
  const qreal radius = theme.radiusControl;
  painter.setPen(Qt::NoPen);

  switch (item.kind) {
  case Kind::Readout:
    painter.setFont(dmsMonoFont(11));
    painter.setPen(theme.onSurfaceVariant);
    painter.drawText(item.rect, Qt::AlignCenter, item.label);
    return;
  case Kind::Swatch: {
    const QPointF center = item.rect.center();
    const QRectF chip(center.x() - 8, center.y() - 8, 16, 16);
    if (item.selected || hovered) {
      painter.setPen(
          QPen(item.selected ? theme.primary : theme.onSurfaceVariant, 2));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(chip.adjusted(-3, -3, 3, 3), radius + 2,
                              radius + 2);
    }
    if (!item.color.isValid()) {
      drawToolbarIcon(painter, item.rect, item.icon, {}, theme.onSurface);
      return;
    }
    painter.setPen(QPen(uiHairline(), 1));
    painter.setBrush(item.color);
    painter.drawRoundedRect(chip.adjusted(0.5, 0.5, -0.5, -0.5), radius,
                            radius);
    return;
  }
  case Kind::Primary: {
    painter.setBrush(hovered ? theme.primary.lighter(110) : theme.primary);
    painter.drawRoundedRect(item.rect, radius, radius);
    const QRectF icon(item.rect.left() + 6, item.rect.top(), 24,
                      item.rect.height());
    drawToolbarIcon(painter, icon, item.icon, {}, theme.onPrimary);
    painter.setFont(dmsUiFont(13, true));
    painter.setPen(theme.onPrimary);
    painter.drawText(item.rect.adjusted(32, 0, -4, 0),
                     Qt::AlignLeft | Qt::AlignVCenter, item.label);
    return;
  }
  case Kind::Icon:
  case Kind::MenuRow:
    break;
  }

  const bool danger = hovered && (item.action == QStringLiteral("close") ||
                                  item.action == QStringLiteral("delete"));
  if (item.enabled && (item.selected || hovered)) {
    painter.setBrush(danger          ? theme.error
                     : item.selected ? uiAccentFill()
                                     : uiHoverFill());
    painter.drawRoundedRect(item.rect, radius, radius);
  }
  QColor ink = danger          ? theme.surfaceContainer
               : item.selected ? theme.primary
                               : theme.onSurface;
  ink.setAlpha(item.enabled ? 255 : 80);
  if (item.kind == Kind::Icon) {
    drawToolbarIcon(painter, item.rect, item.icon, {}, ink);
    return;
  }
  drawToolbarIcon(painter,
                  {item.rect.left() + 4, item.rect.top(), 28, item.rect.height()},
                  item.icon, {}, ink);
  painter.setFont(dmsUiFont(13));
  painter.setPen(ink);
  painter.drawText(item.rect.adjusted(40, 0, 0, 0),
                   Qt::AlignLeft | Qt::AlignVCenter, item.label);
  painter.setFont(dmsUiFont(12));
  painter.setPen(theme.onSurfaceVariant);
  painter.drawText(item.rect.adjusted(0, 0, -10, 0),
                   Qt::AlignRight | Qt::AlignVCenter, item.shortcut);
}
} // namespace

void paintToolbar(QPainter &painter, const ToolbarLayout &layout,
                  const QPointF &cursor, const QRect &bounds,
                  const GlassBackdrop *glass) {
  if (layout.main.isEmpty())
    return;
  const ToolbarItem *hovered = layout.itemAt(cursor);
  drawPanel(painter, layout.main, glass, true);
  if (!layout.context.isEmpty())
    drawPanel(painter, layout.context, glass, true);
  painter.setPen(QPen(uiHairline(), 1));
  painter.drawLines(layout.dividers);
  for (const ToolbarItem &item : layout.items) {
    if (item.zone != Zone::Menu)
      paintItem(painter, item, &item == hovered);
  }
  if (!layout.menu.isEmpty()) {
    drawPanel(painter, layout.menu, glass, true);
    for (const ToolbarItem &item : layout.items) {
      if (item.zone == Zone::Menu)
        paintItem(painter, item, &item == hovered);
    }
    return;
  }
  if (hovered) {
    // Point away from the neighbouring bar so the tip never covers it.
    const bool contextBelow = layout.context.top() > layout.main.top();
    const bool below = hovered->zone == Zone::Context ? contextBelow
                       : layout.context.isEmpty()     ? false
                                                      : !contextBelow;
    drawTooltip(painter, bounds, hovered->rect, hovered->label,
                hovered->shortcut, below);
  }
}
