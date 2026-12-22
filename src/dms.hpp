/** @fileoverview Dux Modular Shell (DMS) theme sync and screenshot IPC helpers. */
#pragma once

#include "capture.hpp"

#include <QByteArray>
#include <QColor>
#include <QFont>
#include <QRect>
#include <QString>
#include <QVector>

struct DmsTheme {
  bool active = false;
  bool lightMode = false;
  QColor primary{QStringLiteral("#38bdf8")};
  QColor onPrimary{QStringLiteral("#0d0f1e")};
  QColor primaryContainer{QStringLiteral("#1e3a5f")};
  QColor onPrimaryContainer{QStringLiteral("#f0f6fc")};
  QColor surfaceContainer{20, 23, 36, 244};
  QColor surfaceHigh{30, 34, 52, 246};
  QColor surfaceHighest{45, 51, 77, 250};
  QColor onSurface{QStringLiteral("#f2f4f8")};
  QColor onSurfaceVariant{QStringLiteral("#a8b2c8")};
  QColor outline{255, 255, 255, 42};
  QColor error{QStringLiteral("#ff6e6e")};
  /** Corner radii from DMS's shape scale: panels, controls, tiny handles. */
  qreal radiusPanel = 8.0;
  qreal radiusControl = 4.0;
  qreal radiusHandle = 2.0;
  QString fontFamily;
  QString monoFontFamily;
};

/** Loads active DMS Material 3 colors and typography from ~/.cache/dms. */
[[nodiscard]] DmsTheme loadDmsThemeFromCacheDir(const QString &cacheDir);
/** Applies the corner radius chosen in DMS settings.json, if readable. */
void loadDmsRadii(const QString &settingsPath, DmsTheme &theme);
/** Cached DMS theme for the running session (with sleek fallback). */
[[nodiscard]] const DmsTheme &dmsTheme();
/** Builds a clean UI font preferring DMS typography with CJK fallback. */
[[nodiscard]] QFont dmsUiFont(int pixelSize, bool bold = false);
/** Builds a monospace font preferring DMS mono typography. */
[[nodiscard]] QFont dmsMonoFont(int pixelSize, bool bold = false);

/** Whether live DMS IPC calls should be attempted in this session. */
[[nodiscard]] bool dmsIpcEnabled();
/** Parses `dms ipc call screenshot getSurfaces` JSON into monitor-local targets. */
[[nodiscard]] QVector<WindowTarget>
parseDmsSurfaces(const QByteArray &json, const QRect &monitorGeometry);

/**
 * RAII handshake for `dms ipc call screenshot begin` / `end`, keeping open DMS
 * popouts, control center, and islands stable while capturing.
 */
class DmsScreenshotSession final {
public:
  explicit DmsScreenshotSession(bool enabled = true);
  ~DmsScreenshotSession();

  DmsScreenshotSession(const DmsScreenshotSession &) = delete;
  DmsScreenshotSession &operator=(const DmsScreenshotSession &) = delete;

  [[nodiscard]] bool isActive() const { return active_; }

private:
  bool active_ = false;
};
