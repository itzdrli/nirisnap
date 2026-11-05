/** @fileoverview Completed outputs and private recent capture documents. */
#pragma once

#include "capture.hpp"
#include <QDateTime>

struct CaptureDocument {
  CaptureData capture;
  QRectF selection;
  QVector<Annotation> annotations;
  BackgroundStyle background = BackgroundStyle::None;
  QString recentId; // Re-outputting a recent replaces that entry.
};

struct RecentCapture {
  QString id;
  QDateTime createdUtc;
  QString exportPath;
};

enum class OutputAction { Copy, Save, Both, Open, CopyOnly, Pin };
enum class OutputFeedback { Preview, Notification, None };
struct OutputResult {
  bool completed = false;
  bool copied = false;
  QString exportPath;
  QString recentId;
  QString error;
  QString warning; // Output succeeded, but ancillary persistence/UI failed.
};

[[nodiscard]] QString captureSettingsPath();
[[nodiscard]] bool captureAutosaveEnabled();
[[nodiscard]] bool captureHistoryEnabled();
[[nodiscard]] bool validRecentCaptureId(const QString &id);
// Worker-only: render, output, retain sanitized history, then announce.
[[nodiscard]] OutputResult completeCapture(
    const CaptureDocument &document, OutputAction action,
    const QString &saveAsPath = {},
    OutputFeedback feedback = OutputFeedback::Preview);
[[nodiscard]] QVector<RecentCapture> recentCaptures(QString &error);
[[nodiscard]] bool loadRecentCapture(const QString &id,
                                     CaptureDocument &document,
                                     RecentCapture &recent, QString &error);
[[nodiscard]] bool clearRecentCaptures(QString &error);
[[nodiscard]] bool openCaptureFile(const QString &path, QString &error);
// Opens the containing folder; does not promise file-manager selection.
[[nodiscard]] bool revealCaptureFile(const QString &path, QString &error);
// One bounded notification listener; no capture, clipboard, or overlay lock.
int runCaptureNotification(const QString &exportPath, const QString &recentId,
                           const QString &monitorName = {});
