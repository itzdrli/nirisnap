/** @fileoverview Implements DMS theme/font sync and screenshot IPC handshake. */
#include "dms.hpp"

#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace {
QColor parseHexColor(const QJsonObject &object, const QString &key,
                     const QColor &fallback, int alpha = 255) {
  const QString value = object.value(key).toString().trimmed();
  if (value.isEmpty())
    return fallback;
  QColor parsed(value);
  if (!parsed.isValid())
    return fallback;
  parsed.setAlpha(alpha);
  return parsed;
}

QString resolveInstalledFont(const QString &preferred) {
  const QString trimmed = preferred.trimmed();
  if (trimmed.isEmpty())
    return {};
  const QStringList families = QFontDatabase::families();
  for (const QString &family : families) {
    if (family.compare(trimmed, Qt::CaseInsensitive) == 0)
      return family;
  }
  return {};
}
} // namespace

DmsTheme loadDmsThemeFromCacheDir(const QString &cacheDir) {
  DmsTheme theme;
  if (cacheDir.isEmpty())
    return theme;

  QFile colorsFile(QDir(cacheDir).filePath(QStringLiteral("dms-colors.json")));
  if (colorsFile.open(QIODevice::ReadOnly)) {
    QJsonParseError err;
    const QJsonDocument doc =
        QJsonDocument::fromJson(colorsFile.readAll(), &err);
    if (err.error == QJsonParseError::NoError && doc.isObject()) {
      const QJsonObject root = doc.object();
      const QString mode =
          root.value(QStringLiteral("mode")).toString(QStringLiteral("dark"));
      theme.lightMode = (mode == QStringLiteral("light"));
      const QJsonObject colorsRoot =
          root.value(QStringLiteral("colors")).toObject();
      const QJsonObject palette =
          colorsRoot
              .value(theme.lightMode ? QStringLiteral("light")
                                     : QStringLiteral("dark"))
              .toObject();
      if (!palette.isEmpty()) {
        theme.active = true;
        theme.primary =
            parseHexColor(palette, QStringLiteral("primary"), theme.primary);
        theme.onPrimary = parseHexColor(palette, QStringLiteral("on_primary"),
                                        theme.onPrimary);
        theme.primaryContainer =
            parseHexColor(palette, QStringLiteral("primary_container"),
                          theme.primaryContainer);
        theme.onPrimaryContainer =
            parseHexColor(palette, QStringLiteral("on_primary_container"),
                          theme.onPrimaryContainer);
        theme.surfaceContainer =
            parseHexColor(palette, QStringLiteral("surface_container"),
                          theme.surfaceContainer, 244);
        theme.surfaceHigh =
            parseHexColor(palette, QStringLiteral("surface_container_high"),
                          theme.surfaceHigh, 246);
        theme.surfaceHighest =
            parseHexColor(palette, QStringLiteral("surface_container_highest"),
                          theme.surfaceHighest, 250);
        theme.onSurface = parseHexColor(palette, QStringLiteral("on_surface"),
                                        theme.onSurface);
        theme.onSurfaceVariant =
            parseHexColor(palette, QStringLiteral("on_surface_variant"),
                          theme.onSurfaceVariant);
        QColor outline =
            parseHexColor(palette, QStringLiteral("outline"), theme.outline, 72);
        theme.outline = outline;
        theme.error =
            parseHexColor(palette, QStringLiteral("error"), theme.error);
      }
    }
  }

  QFile typoFile(
      QDir(cacheDir).filePath(QStringLiteral("dms-typography.json")));
  if (typoFile.open(QIODevice::ReadOnly)) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(typoFile.readAll(), &err);
    if (err.error == QJsonParseError::NoError && doc.isObject()) {
      const QJsonObject obj = doc.object();
      theme.fontFamily =
          resolveInstalledFont(obj.value(QStringLiteral("fontFamily")).toString());
      theme.monoFontFamily = resolveInstalledFont(
          obj.value(QStringLiteral("monoFontFamily")).toString());
    }
  }

  return theme;
}

void loadDmsRadii(const QString &settingsPath, DmsTheme &theme) {
  QFile file(settingsPath);
  if (!file.open(QIODevice::ReadOnly))
    return;
  const QJsonObject settings = QJsonDocument::fromJson(file.readAll()).object();
  if (settings.isEmpty())
    return;
  // Mirrors DMS Shape.js: the l/s/xs corner tokens scaled by strength / 50, or
  // one fixed radius everywhere. Capped so extreme settings still fit a bar.
  constexpr qreal kMaxPanel = 16.0;
  constexpr qreal kMaxControl = 12.0;
  constexpr qreal kMaxHandle = 4.0;
  qreal panel = 0;
  qreal control = 0;
  qreal handle = 0;
  if (settings.value(QStringLiteral("radiusMode")).toString() ==
      QStringLiteral("fixed")) {
    panel = std::clamp(
        settings.value(QStringLiteral("fixedRadius")).toDouble(16.0), 0.0,
        32.0);
    control = std::round(panel * 8.0 / 12.0);
    handle = std::round(panel * 4.0 / 12.0);
  } else {
    const qreal scale =
        std::clamp(settings.value(QStringLiteral("radiusStrength")).toDouble(50),
                   0.0, 100.0) /
        50.0;
    panel = std::round(16.0 * scale);
    control = std::round(8.0 * scale);
    handle = std::round(4.0 * scale);
  }
  theme.radiusPanel = std::min(panel, kMaxPanel);
  theme.radiusControl = std::min(control, kMaxControl);
  theme.radiusHandle = std::min(handle, kMaxHandle);
}

const DmsTheme &dmsTheme() {
  static const DmsTheme cached = [] {
    if (qEnvironmentVariable("NIRISNAP_DISABLE_DMS_THEME") ==
        QStringLiteral("1"))
      return DmsTheme{};
    const bool offscreen =
        QGuiApplication::platformName() == QStringLiteral("offscreen");
    if (offscreen && qEnvironmentVariable("NIRISNAP_FORCE_DMS_THEME") !=
                         QStringLiteral("1"))
      return DmsTheme{};
    QString cacheDir = qEnvironmentVariable("NIRISNAP_DMS_CACHE_DIR");
    if (cacheDir.isEmpty()) {
      const QString genericCache =
          QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
      if (!genericCache.isEmpty())
        cacheDir = QDir(genericCache).filePath(QStringLiteral("dms"));
    }
    DmsTheme theme = loadDmsThemeFromCacheDir(cacheDir);
    loadDmsRadii(
        QDir(QStandardPaths::writableLocation(
                 QStandardPaths::GenericConfigLocation))
            .filePath(QStringLiteral("DankMaterialShell/settings.json")),
        theme);
    return theme;
  }();
  return cached;
}

QFont dmsUiFont(int pixelSize, bool bold) {
  const DmsTheme &theme = dmsTheme();
  QFont font = theme.fontFamily.isEmpty()
                   ? QFontDatabase::systemFont(QFontDatabase::GeneralFont)
                   : QFont(theme.fontFamily);
  font.setPixelSize(std::max(9, pixelSize));
  font.setWeight(bold ? QFont::DemiBold : QFont::Normal);
  font.setItalic(false);
  return font;
}

QFont dmsMonoFont(int pixelSize, bool bold) {
  const DmsTheme &theme = dmsTheme();
  QFont font = theme.monoFontFamily.isEmpty()
                   ? QFontDatabase::systemFont(QFontDatabase::FixedFont)
                   : QFont(theme.monoFontFamily);
  font.setPixelSize(std::max(9, pixelSize));
  font.setWeight(bold ? QFont::DemiBold : QFont::Normal);
  return font;
}

bool dmsIpcEnabled() {
  if (qEnvironmentVariable("NIRISNAP_DISABLE_DMS_IPC") == QStringLiteral("1"))
    return false;
  if (qEnvironmentVariable("NIRISNAP_FORCE_DMS_IPC") == QStringLiteral("1"))
    return true;
  if (QGuiApplication::platformName() == QStringLiteral("offscreen"))
    return false;
  if (qEnvironmentVariable("WAYLAND_DISPLAY").isEmpty())
    return false;
  return !QStandardPaths::findExecutable(QStringLiteral("dms")).isEmpty();
}

QVector<WindowTarget> parseDmsSurfaces(const QByteArray &json,
                                       const QRect &monitorGeometry) {
  QVector<WindowTarget> result;
  if (json.trimmed().isEmpty() || monitorGeometry.isEmpty())
    return result;

  QJsonParseError err;
  const QJsonDocument doc = QJsonDocument::fromJson(json.trimmed(), &err);
  if (err.error != QJsonParseError::NoError || !doc.isArray())
    return result;

  const QRect localBounds(QPoint(), monitorGeometry.size());
  for (const QJsonValue &val : doc.array()) {
    if (!val.isObject())
      continue;
    const QJsonObject obj = val.toObject();
    const int globalX = qRound(obj.value(QStringLiteral("x")).toDouble());
    const int globalY = qRound(obj.value(QStringLiteral("y")).toDouble());
    const int width = qRound(obj.value(QStringLiteral("width")).toDouble());
    const int height = qRound(obj.value(QStringLiteral("height")).toDouble());
    if (width <= 0 || height <= 0)
      continue;

    QRect local(globalX - monitorGeometry.x(), globalY - monitorGeometry.y(),
                width, height);
    local = local.intersected(localBounds);
    if (local.width() < 8 || local.height() < 8)
      continue;

    QString name = obj.value(QStringLiteral("name")).toString().trimmed();
    const QString type = obj.value(QStringLiteral("type")).toString().trimmed();
    if (name.isEmpty())
      name = type.isEmpty() ? QStringLiteral("DMS Surface") : type;
    // Empty stableId marks a desktop-composited DMS surface (cropped from the
    // already-captured monitor frame instead of `niri screenshot-window --id`).
    result.push_back({local, QString(), name});
  }
  return result;
}

DmsScreenshotSession::DmsScreenshotSession(bool enabled) {
  if (!enabled || !dmsIpcEnabled())
    return;
  QProcess proc;
  proc.setProcessChannelMode(QProcess::SeparateChannels);
  proc.start(QStringLiteral("dms"),
             {QStringLiteral("ipc"), QStringLiteral("call"),
              QStringLiteral("screenshot"), QStringLiteral("begin")});
  if (!proc.waitForStarted(200))
    return;
  proc.closeWriteChannel();
  if (!proc.waitForFinished(350)) {
    proc.kill();
    return;
  }
  if (proc.exitCode() == 0 &&
      proc.readAllStandardOutput().contains("SCREENSHOT_MODE_ON")) {
    active_ = true;
  }
}

DmsScreenshotSession::~DmsScreenshotSession() {
  if (!active_)
    return;
  QProcess::startDetached(
      QStringLiteral("dms"),
      {QStringLiteral("ipc"), QStringLiteral("call"),
       QStringLiteral("screenshot"), QStringLiteral("end")});
}
