/** @fileoverview Floating toolbar model: a pure layout pass that turns editor
 *  state into positioned controls, plus the matching paint pass.
 */
#pragma once

#include "capture.hpp"
#include "ui-style.hpp"

#include <QColor>
#include <QPainter>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

/** Which property controls the second bar shows. */
enum class ToolbarContext {
  None,
  Stroke,
  Text,
  Redaction,
  Spotlight,
};

struct ToolbarState {
  QRectF frame;
  QSizeF viewport;
  QString activeAction;
  ToolbarContext context = ToolbarContext::None;
  /** Context applies to an existing annotation rather than the next one. */
  bool editingSelection = false;
  bool moreOpen = false;
  bool canUndo = false;
  bool canRedo = false;
  /** Preset index, or -1 when the size sits between presets. */
  int sizeIndex = -1;
  QString sizeLabel;
  /** Preset index, or -1 for a custom color. */
  int colorIndex = -1;
  QColor customColor;
  RedactionStyle redactionStyle = RedactionStyle::Blur;
  bool redactBrush = false;
  SpotlightShape spotlightShape = SpotlightShape::Ellipse;
  bool backdropActive = false;
};

struct ToolbarItem {
  enum class Kind { Icon, Swatch, Primary, MenuRow, Readout };
  enum class Zone { Main, Context, Menu };
  QRectF rect;
  Kind kind = Kind::Icon;
  Zone zone = Zone::Main;
  QString action;
  QString icon;
  QString label;
  QString shortcut;
  QColor color;
  bool selected = false;
  bool enabled = true;
};

struct ToolbarLayout {
  QRectF main;
  QRectF context;
  QRectF menu;
  QVector<ToolbarItem> items;
  QVector<QLineF> dividers;

  /** Topmost control under the pointer; an open menu hides what it covers. */
  [[nodiscard]] const ToolbarItem *itemAt(const QPointF &point) const;
  [[nodiscard]] bool contains(const QPointF &point) const;
};

/** Annotation color presets, in `1`–`6` key order. */
[[nodiscard]] const QVector<QColor> &toolbarColors();

[[nodiscard]] ToolbarLayout layoutToolbar(const ToolbarState &state);
void paintToolbar(QPainter &painter, const ToolbarLayout &layout,
                  const QPointF &cursor, const QRect &bounds,
                  const GlassBackdrop *glass);
