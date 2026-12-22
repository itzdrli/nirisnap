/** @fileoverview Exercises Windows-style in-place capture editor, DMS sync,
 *  essential annotations, mosaic brush, 1-click OCR, and core engine invariants.
 */
#include "capture.hpp"
#include "cli-path.hpp"
#include "clipboard-smoke.hpp"
#include "dms.hpp"
#include "editor.hpp"
#include "eyedropper.hpp"
#include "instance-lock-smoke.hpp"
#include "pin-layout-smoke.hpp"
#include "pin-lifecycle-smoke.hpp"
#include "transform-smoke.hpp"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QScreen>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>
#include <QWheelEvent>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <fcntl.h>
#include <numbers>
#include <sys/resource.h>
#include <unistd.h>

namespace {
template <typename Editor>
QImage flushedSnapshot(Editor &editor, const QString &) {
  return editor.renderCurrentOutput();
}

/** Cached select-phase painting preserves bright and dimmed capture pixels. */
bool runBackdropCacheRenderingCheck(QString &error) {
  CaptureData capture;
  capture.monitor.geometry = QRect(0, 0, 800, 600);
  capture.monitor.pixelSize = QSize(800, 600);
  capture.monitor.scale = 1.0;
  capture.source = QImage(800, 600, QImage::Format_ARGB32_Premultiplied);
  capture.source.fill(QColor(QStringLiteral("#6480a0")));
  capture.previewSize = capture.source.size();

  CaptureEditor editor(capture);
  editor.resize(800, 600);
  editor.show();
  QApplication::processEvents();
  QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(150, 120));
  QTest::mouseMove(&editor, QPoint(600, 430), 20);
  QApplication::processEvents();
  const QImage ui = editor.grab().toImage();

  for (const QPoint inside : {QPoint(300, 250), QPoint(500, 400)}) {
    if (ui.pixelColor(inside) != capture.source.pixelColor(inside)) {
      error = QStringLiteral("Cached selection backdrop changed source pixels");
      return false;
    }
  }
  for (const QPoint outside : {QPoint(40, 200), QPoint(720, 200)}) {
    const QColor source = capture.source.pixelColor(outside);
    const QColor dimmed = ui.pixelColor(outside);
    const auto matches = [](int actual, int expected) {
      return std::abs(actual - expected) <= 2;
    };
    if (!matches(dimmed.red(), source.red() * (255 - 143) / 255) ||
        !matches(dimmed.green(), source.green() * (255 - 143) / 255) ||
        !matches(dimmed.blue(), source.blue() * (255 - 143) / 255)) {
      error = QStringLiteral("Cached selection backdrop changed dimming");
      return false;
    }
  }
  return true;
}

/** Preview fits the entire export frame; radius and shadow scale with it. */
bool runBackdropParityChecks(QString &error) {
  const QSize widget(800, 600);
  for (const QSize logical :
       {QSize(320, 200), QSize(321, 201), QSize(960, 640), QSize(961, 641)}) {
    for (const qreal ratio : {1.0, 1.25, 1.5, 2.0}) {
      CaptureData capture;
      capture.previewSize = logical;
      capture.monitor.scale = ratio;
      capture.source = QImage(qRound(logical.width() * ratio),
                              qRound(logical.height() * ratio),
                              QImage::Format_ARGB32_Premultiplied);
      capture.source.fill(Qt::white);
      CaptureEditor editor(capture, CaptureEditor::CaptureMode::Fullscreen);
      editor.setSuppressSnapshots(true);
      editor.resize(widget);
      editor.show();
      QTest::keyClick(&editor, Qt::Key_X);
      QTest::mouseMove(&editor, QPoint(5, 5));
      for (int style = 0; style < 5; ++style) {
        if (style)
          QTest::keyClick(&editor, Qt::Key_B);
        QApplication::processEvents();
        const QImage exported = editor.renderCurrentOutput();
        const int margin = style ? 64 : 0;
        if (exported.size() !=
            QSize(qRound(logical.width() * ratio) + 2 * qRound(margin * ratio),
                  qRound(logical.height() * ratio) +
                      2 * qRound(margin * ratio))) {
          error = QStringLiteral("Backdrop changed native export dimensions");
          return false;
        }
      }
    }
  }
  return true;
}

/** Checks that positional local image targets are recognized. */
bool runPositionalImageTargetCheck(QString &error) {
  QTemporaryDir directory;
  if (!directory.isValid()) {
    error = QStringLiteral("Could not create positional target directory");
    return false;
  }
  const QString path =
      QDir(directory.path()).filePath(QStringLiteral("image with # marker.png"));
  QImage image(8, 8, QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::white);
  const QString url = QUrl::fromLocalFile(path).toString();
  const QString previousDirectory = QDir::currentPath();
  const QString colonName = QStringLiteral("image:one.png");
  const QString colonPath = QDir(directory.path()).filePath(colonName);
  const QString remoteLookalikeName =
      QStringLiteral("https:/example.com/image.png");
  const bool savedColonImage = image.save(colonPath, "PNG");
  const bool changedDirectory = QDir::setCurrent(directory.path());
  const QString resolvedColonPath = resolveLocalImagePath(colonName);
  const bool createdRemoteLookalike =
      changedDirectory && QDir().mkpath(QStringLiteral("https:/example.com")) &&
      image.save(remoteLookalikeName, "PNG");
  const QString resolvedRemoteUrl =
      createdRemoteLookalike
          ? resolveLocalImagePath(
                QStringLiteral("https://example.com/image.png"))
          : QStringLiteral("setup failed");
  QDir::setCurrent(previousDirectory);
  if (!image.save(path, "PNG") || resolveLocalImagePath(path) != path ||
      resolveLocalImagePath(url) != path || !changedDirectory ||
      resolvedColonPath != colonPath || !savedColonImage ||
      !createdRemoteLookalike || !resolvedRemoteUrl.isEmpty() ||
      !resolveLocalImagePath(
           QDir(directory.path()).filePath(QStringLiteral("missing.png")))
           .isEmpty()) {
    error =
        QStringLiteral("Local file URL was not recognized as an image target");
    return false;
  }
  return true;
}

/** Guards the working-snapshot lifecycle: create and overwrite in place. */
bool runTemporarySnapshotChecks(QString &error) {
  const QString path = temporarySnapshotPath();
  QImage firstImage(64, 64, QImage::Format_ARGB32_Premultiplied);
  firstImage.fill(QColor(QStringLiteral("#123456")));
  const auto reload = [](const QString &file) {
    return QImage(file).convertToFormat(QImage::Format_ARGB32_Premultiplied);
  };
  if (!saveTemporarySnapshot(firstImage, path, error) ||
      reload(path) != firstImage || reload(path).isNull()) {
    if (error.isEmpty())
      error = QStringLiteral("Snapshot reload did not match the saved image");
    return false;
  }

  QImage secondImage(64, 64, QImage::Format_ARGB32_Premultiplied);
  secondImage.fill(QColor(QStringLiteral("#654321")));
  if (!saveTemporarySnapshot(secondImage, path, error))
    return false;
  if (reload(path) != secondImage) {
    error = QStringLiteral("Overwritten snapshot did not replace the first");
    return false;
  }

  QFile baselineFile(path);
  if (!baselineFile.open(QIODevice::ReadOnly)) {
    error = QStringLiteral("Could not read the valid snapshot baseline");
    return false;
  }
  const QByteArray baseline = baselineFile.readAll();
  baselineFile.close();

  QImage largeImage(512, 512, QImage::Format_ARGB32_Premultiplied);
  quint32 noise = 0x12345678U;
  for (int y = 0; y < largeImage.height(); ++y) {
    for (int x = 0; x < largeImage.width(); ++x) {
      noise ^= noise << 13;
      noise ^= noise >> 17;
      noise ^= noise << 5;
      largeImage.setPixel(x, y, 0xff000000U | (noise & 0x00ffffffU));
    }
  }

  struct rlimit originalLimit{};
  struct sigaction originalSignal{};
  struct sigaction ignoredSignal{};
  ignoredSignal.sa_handler = SIG_IGN;
  sigemptyset(&ignoredSignal.sa_mask);
  if (::getrlimit(RLIMIT_FSIZE, &originalLimit) != 0 ||
      ::sigaction(SIGXFSZ, &ignoredSignal, &originalSignal) != 0) {
    error = QStringLiteral("Could not prepare the interrupted-write check");
    return false;
  }
  struct rlimit limited = originalLimit;
  limited.rlim_cur = std::min<rlim_t>(originalLimit.rlim_cur, 1024);
  const bool limitSet = ::setrlimit(RLIMIT_FSIZE, &limited) == 0;
  QString writeError;
  const int savedStderr = ::dup(STDERR_FILENO);
  const int devnull = ::open("/dev/null", O_WRONLY | O_CLOEXEC);
  if (savedStderr >= 0 && devnull >= 0)
    ::dup2(devnull, STDERR_FILENO);
  const bool interruptedSave =
      limitSet && saveTemporarySnapshot(largeImage, path, writeError);
  if (savedStderr >= 0) {
    ::dup2(savedStderr, STDERR_FILENO);
    ::close(savedStderr);
  }
  if (devnull >= 0)
    ::close(devnull);
  const bool limitRestored = ::setrlimit(RLIMIT_FSIZE, &originalLimit) == 0;
  const bool signalRestored =
      ::sigaction(SIGXFSZ, &originalSignal, nullptr) == 0;

  QFile preservedFile(path);
  const bool preservedOpened = preservedFile.open(QIODevice::ReadOnly);
  const QByteArray preserved = preservedFile.readAll();
  if (!limitSet || interruptedSave || !limitRestored || !signalRestored ||
      !preservedOpened || preserved != baseline) {
    error = QStringLiteral(
        "A failed snapshot write did not preserve the previous PNG");
    return false;
  }

  const QFileInfo fileInfo(path);
  const QFileInfo dirInfo = QFileInfo(fileInfo.absolutePath());
  const QFileDevice::Permissions owner =
      QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
  const QFileDevice::Permissions shared =
      QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
      QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
  if ((dirInfo.permissions() & owner) != owner ||
      (dirInfo.permissions() & shared) != 0 ||
      (fileInfo.permissions() & shared) != 0)
    return false;

  QTemporaryDir securityRoot;
  const QString repairPath =
      QDir(securityRoot.path()).filePath(QStringLiteral("repair-me"));
  if (!securityRoot.isValid() || !QDir().mkdir(repairPath) ||
      !QFile::setPermissions(repairPath, owner | shared) ||
      !ensurePrivateDirectory(repairPath) ||
      (QFileInfo(repairPath).permissions() & shared) != 0) {
    error = QStringLiteral("Private directory permissions were not repaired");
    return false;
  }
  const QString symlinkPath =
      QDir(securityRoot.path()).filePath(QStringLiteral("directory-link"));
  if (!QFile::link(repairPath, symlinkPath) ||
      ensurePrivateDirectory(symlinkPath)) {
    error = QStringLiteral("Private directory accepted a symbolic link");
    return false;
  }
  const QString outsideDirectory =
      QDir(securityRoot.path()).filePath(QStringLiteral("outside"));
  const QFileDevice::Permissions visibleToGroup =
      QFileDevice::ReadGroup | QFileDevice::ExeGroup;
  if (!QDir().mkdir(outsideDirectory) ||
      !QFile::setPermissions(outsideDirectory, owner | visibleToGroup)) {
    error = QStringLiteral("Could not prepare snapshot boundary check");
    return false;
  }
  error.clear();
  const QString outsideSnapshot =
      QDir(outsideDirectory).filePath(QStringLiteral("snapshot.png"));
  if (saveTemporarySnapshot(secondImage, outsideSnapshot, error) ||
      QFile::exists(outsideSnapshot) ||
      (QFileInfo(outsideDirectory).permissions() & visibleToGroup) !=
          visibleToGroup) {
    error = QStringLiteral("Temporary snapshot escaped its private directory");
    return false;
  }
  QFile::remove(path);
  return true;
}

bool runHighlighterRenderingCheck(QString &error) {
  error = QStringLiteral("Highlighter rendering check failed");
  CaptureData capture;
  capture.monitor.scale = 1.0;
  capture.monitor.pixelSize = {200, 100};
  capture.source = QImage(200, 100, QImage::Format_ARGB32_Premultiplied);
  capture.source.fill(Qt::transparent);
  capture.previewSize = capture.source.size();

  Annotation highlight;
  highlight.kind = Annotation::Kind::Highlighter;
  highlight.color = QColor(QStringLiteral("#ffd60a"));
  highlight.size = 4;
  highlight.points = {{50, 50}, {90, 50}, {130, 50}, {170, 50}};
  const QImage rendered = renderCapture(capture, QRectF(0, 0, 200, 100),
                                        {highlight}, BackgroundStyle::None);
  if (rendered.isNull())
    return false;

  int midAlpha = 0;
  bool ok = true;
  for (const int x : {60, 90, 120, 150}) {
    const int a = rendered.pixelColor(x, 50).alpha();
    midAlpha = std::max(midAlpha, a);
    if (a < 96 || a > 160)
      ok = false;
  }
  for (const int offset : {-5, 5}) {
    if (rendered.pixelColor(100, 50 + offset).alpha() <= 0)
      ok = false;
  }
  if (rendered.pixelColor(10, 50).alpha() != 0 || midAlpha == 255)
    ok = false;
  if (!ok) {
    error = QStringLiteral("Highlighter stroke was not translucent/wide");
    return false;
  }
  return true;
}

bool runSecureRedactionChecks(QString &error) {
  error = QStringLiteral("Secure redaction rendering check failed");
  CaptureData capture;
  capture.monitor.scale = 1.0;
  capture.monitor.pixelSize = {96, 72};
  capture.source = QImage(96, 72, QImage::Format_RGB32);
  for (int y = 0; y < capture.source.height(); ++y) {
    for (int x = 0; x < capture.source.width(); ++x) {
      capture.source.setPixelColor(
          x, y, QColor((x * 3) % 256, (y * 5) % 256, ((x + y) * 7) % 256));
    }
  }
  capture.previewSize = capture.source.size();

  Annotation pixelate;
  pixelate.kind = Annotation::Kind::Redaction;
  pixelate.start = {12, 12};
  pixelate.end = {84, 60};
  pixelate.redactionStyle = RedactionStyle::Pixelate;
  pixelate.redactionSeed = 0x1234abcdU;
  const QRect redactionBounds(12, 12, 72, 48);
  const QImage first = renderCapture(capture, QRectF(0, 0, 96, 72), {pixelate},
                                     BackgroundStyle::None);
  const QImage repeated = renderCapture(capture, QRectF(0, 0, 96, 72),
                                        {pixelate}, BackgroundStyle::None);
  if (first.isNull() || first != repeated ||
      first.pixelColor(2, 2) != capture.source.pixelColor(2, 2))
    return false;

  constexpr int blockSize = 12;
  for (int top = redactionBounds.top(); top <= redactionBounds.bottom();
       top += blockSize) {
    for (int left = redactionBounds.left(); left <= redactionBounds.right();
         left += blockSize) {
      const QColor cell = first.pixelColor(left, top);
      if (cell.alpha() != 255)
        return false;
      const int bottom =
          std::min(top + blockSize - 1, redactionBounds.bottom());
      const int right = std::min(left + blockSize - 1, redactionBounds.right());
      for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
          if (first.pixelColor(x, y) != cell)
            return false;
        }
      }
    }
  }

  // Test brush-stroke mosaic redaction too!
  Annotation brushMosaic;
  brushMosaic.kind = Annotation::Kind::Redaction;
  brushMosaic.redactionStyle = RedactionStyle::Pixelate;
  brushMosaic.redactionSeed = 0x99887766U;
  brushMosaic.size = 4.5;
  brushMosaic.points = {{20, 36}, {48, 36}, {76, 36}};
  const QImage brushed = renderCapture(capture, QRectF(0, 0, 96, 72),
                                       {brushMosaic}, BackgroundStyle::None);
  if (brushed.isNull() ||
      brushed.pixelColor(48, 36) == capture.source.pixelColor(48, 36) ||
      brushed.pixelColor(2, 2) != capture.source.pixelColor(2, 2)) {
    error = QStringLiteral("Brush mosaic redaction failed");
    return false;
  }

  Annotation solid = pixelate;
  solid.redactionStyle = RedactionStyle::Solid;
  const QImage solidOutput = renderCapture(capture, QRectF(0, 0, 96, 72),
                                           {solid}, BackgroundStyle::None);
  const QColor solidColor(QStringLiteral("#121216"));
  for (int y = redactionBounds.top(); y <= redactionBounds.bottom(); ++y) {
    for (int x = redactionBounds.left(); x <= redactionBounds.right(); ++x) {
      if (solidOutput.pixelColor(x, y) != solidColor)
        return false;
    }
  }
  return true;
}

bool runCreationConstraintCheck(QString &error) {
  const QPointF start(10, 10);
  const QPointF square = constrainedCreationEndpoint(
      CaptureEditor::Tool::Rectangle, start, QPointF(40, 30));
  if (square != QPointF(40, 40)) {
    error = QStringLiteral(
        "Rectangle creation constraint did not preserve a 1:1 bounding box");
    return false;
  }

  for (const CaptureEditor::Tool tool :
       {CaptureEditor::Tool::Line, CaptureEditor::Tool::Arrow}) {
    const QPointF rawEnd(40, 22);
    const QPointF snapped = constrainedCreationEndpoint(tool, start, rawEnd);
    const QPointF delta = snapped - start;
    const qreal snappedAngle = std::atan2(delta.y(), delta.x());
    constexpr qreal angleStep = std::numbers::pi_v<qreal> / 4.0;
    const qreal steps = snappedAngle / angleStep;
    if (std::abs(steps - std::round(steps)) > 0.0001 ||
        std::abs(QLineF(start, snapped).length() -
                 QLineF(start, rawEnd).length()) > 0.0001) {
      error = QStringLiteral(
          "Line creation constraint did not snap to 45 degrees");
      return false;
    }
  }
  return true;
}

bool runQuickOutputChecks(QString &error) {
  QImage image(32, 24, QImage::Format_ARGB32_Premultiplied);
  image.fill(QColor(QStringLiteral("#345678")));
  QString outputError = QStringLiteral("unchanged");
  if (quickOutput({}, QuickOutputMode::Save, outputError) ||
      outputError == QStringLiteral("unchanged") ||
      quickOutput(image, QuickOutputMode::None, outputError)) {
    error = QStringLiteral("quickOutput accepted an invalid request");
    return false;
  }

  QTemporaryDir directory;
  if (!directory.isValid()) {
    error = QStringLiteral("Could not create quick-output directory");
    return false;
  }
  const QByteArray previousDir = qgetenv("NIRISNAP_SCREENSHOT_DIR");
  qputenv("NIRISNAP_SCREENSHOT_DIR", directory.path().toUtf8());
  outputError.clear();
  const bool saved = quickOutput(image, QuickOutputMode::Save, outputError);
  const QStringList files =
      QDir(directory.path()).entryList({QStringLiteral("*.png")}, QDir::Files);
  if (previousDir.isEmpty())
    qunsetenv("NIRISNAP_SCREENSHOT_DIR");
  else
    qputenv("NIRISNAP_SCREENSHOT_DIR", previousDir);
  if (!saved || !outputError.isEmpty() || files.size() != 1 ||
      QImage(QDir(directory.path()).filePath(files.constFirst())).isNull() ||
      QFile::exists(temporarySnapshotPath())) {
    error = QStringLiteral("quickOutput did not save exactly one PNG");
    return false;
  }
  return true;
}

bool runCrashSnapshotChecks(const CaptureData &capture, QString &error) {
  QTemporaryDir directory;
  if (!directory.isValid()) {
    error = QStringLiteral("Could not create crash-snapshot directory");
    return false;
  }
  const QByteArray previousDir = qgetenv("NIRISNAP_SCREENSHOT_DIR");
  qputenv("NIRISNAP_SCREENSHOT_DIR", directory.path().toUtf8());
  const auto restoreDir = qScopeGuard(
      [&previousDir] { qputenv("NIRISNAP_SCREENSHOT_DIR", previousDir); });
  const QString snapshotPath = temporarySnapshotPath();
  QFile::remove(snapshotPath);
  const auto settleUntilWritten = [&snapshotPath] {
    QElapsedTimer settle;
    settle.start();
    while (!QFile::exists(snapshotPath) && settle.elapsed() < 5000) {
      QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
      QThread::msleep(2);
    }
    return QFile::exists(snapshotPath);
  };
  const auto annotate = [](CaptureEditor &editor) {
    QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier,
                      QPoint(100, 100));
    QTest::mouseMove(&editor, QPoint(650, 470), 20);
    QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier,
                        QPoint(650, 470));
    QTest::keyClick(&editor, Qt::Key_R);
    QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier,
                      QPoint(300, 220));
    QTest::mouseMove(&editor, QPoint(420, 320), 20);
    QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier,
                        QPoint(420, 320));
    QCoreApplication::processEvents();
  };

  {
    CaptureEditor editor(capture);
    editor.resize(800, 600);
    editor.show();
    annotate(editor);
    if (!settleUntilWritten()) {
      error = QStringLiteral("No working snapshot was written while editing");
      return false;
    }
    editor.waitForSnapshot();
    const QImage current = editor.renderCurrentOutput();
    if (QImage(snapshotPath).convertToFormat(QImage::Format_ARGB32) !=
        current.convertToFormat(QImage::Format_ARGB32)) {
      error = QStringLiteral("Working snapshot did not reflect the edit");
      return false;
    }
    QTest::keyClick(&editor, Qt::Key_S, Qt::ControlModifier);
    QCoreApplication::processEvents();
    const QStringList files =
        QDir(directory.path()).entryList({QStringLiteral("*.png")}, QDir::Files);
    if (files.size() != 1 || QFile::exists(snapshotPath)) {
      error = QStringLiteral(
          "Save did not leave exactly one default-encoded screenshot");
      return false;
    }
  }

  {
    CaptureEditor quitEditor(capture);
    quitEditor.resize(800, 600);
    quitEditor.show();
    annotate(quitEditor);
    QTest::keyClick(&quitEditor, Qt::Key_Escape);
    QCoreApplication::processEvents();
    if (!settleUntilWritten() || quitEditor.isVisible()) {
      error = QStringLiteral("Editing before a quit left no snapshot to clean");
      return false;
    }
  }
  if (QFile::exists(snapshotPath)) {
    error = QStringLiteral("Quitting left the working snapshot behind");
    return false;
  }
  return true;
}

bool runAsyncCaptureRegionSmoke(QApplication &application, QString &error) {
  QTemporaryDir commands;
  if (!commands.isValid()) {
    error = QStringLiteral("Could not create async capture command directory");
    return false;
  }
  const auto writeExecutable = [](const QString &path,
                                  const QByteArray &contents) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(contents) != contents.size())
      return false;
    file.close();
    return QFile::setPermissions(path, QFileDevice::ReadOwner |
                                           QFileDevice::WriteOwner |
                                           QFileDevice::ExeOwner);
  };
  const QString fakeNiri =
      QDir(commands.path()).filePath(QStringLiteral("niri"));
  const QString fakeGrim =
      QDir(commands.path()).filePath(QStringLiteral("grim"));
  const QByteArray niriScript =
      QByteArrayLiteral("#!/usr/bin/env bash\n"
                        "case \"$*\" in\n"
                        "  'msg -j focused-output') printf '%s\\n' "
                        "'{\"name\":\"TEST\",\"modes\":[{\"width\":320,"
                        "\"height\":240}],\"current_mode\":0,\"logical\":{"
                        "\"x\":0,\"y\":0,\"width\":320,\"height\":240,"
                        "\"scale\":1,\"transform\":\"Normal\"}}' ;;\n"
                        "  'msg -j windows'|'msg -j workspaces') printf '[]\\n' ;;\n"
                        "  *) exit 64 ;;\n"
                        "esac\n");
  const QByteArray grimScript =
      QByteArrayLiteral("#!/usr/bin/env bash\n"
                        "set -euo pipefail\n"
                        "cat -- \"$NIRISNAP_TEST_PPM\"\n");
  if (!writeExecutable(fakeNiri, niriScript) ||
      !writeExecutable(fakeGrim, grimScript)) {
    error = QStringLiteral("Could not create async capture commands");
    return false;
  }

  QImage source(320, 240, QImage::Format_RGB32);
  source.fill(QColor(QStringLiteral("#28405c")));
  const QString sourcePath =
      QDir(commands.path()).filePath(QStringLiteral("source.ppm"));
  if (!source.save(sourcePath, "PPM")) {
    error = QStringLiteral("Could not create async capture source");
    return false;
  }

  const QByteArray oldPath = qgetenv("PATH");
  const QByteArray oldPpm = qgetenv("NIRISNAP_TEST_PPM");
  qputenv("PATH", commands.path().toUtf8() + ':' + oldPath);
  qputenv("NIRISNAP_TEST_PPM", sourcePath.toUtf8());

  CaptureData capture;
  capture.monitor.name = QStringLiteral("TEST");
  capture.monitor.geometry = {0, 0, 320, 240};
  capture.monitor.pixelSize = {320, 240};
  CaptureEditor editor(capture);
  editor.resize(320, 240);
  editor.show();
  application.processEvents();

  bool ready = false;
  QString captureError;
  QObject::connect(&editor, &CaptureEditor::captureReady, &editor,
                   [&ready, &captureError](bool ok, const QString &message) {
                     ready = ok;
                     captureError = message;
                   });
  editor.startCapture(CaptureEditor::CaptureMode::Region, true);

  QElapsedTimer timer;
  timer.start();
  while (!ready && timer.elapsed() < 5000) {
    application.processEvents();
    QThread::msleep(1);
  }
  if (!ready) {
    error = captureError.isEmpty()
                ? QStringLiteral("Async monitor capture did not complete")
                : captureError;
    editor.close();
    qputenv("PATH", oldPath);
    if (oldPpm.isEmpty())
      qunsetenv("NIRISNAP_TEST_PPM");
    else
      qputenv("NIRISNAP_TEST_PPM", oldPpm);
    return false;
  }

  QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(40, 30));
  QTest::mouseMove(&editor, QPoint(200, 180), 20);
  QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier,
                      QPoint(200, 180));
  application.processEvents();
  const QImage selected = editor.renderCurrentOutput();
  editor.close();
  qputenv("PATH", oldPath);
  if (oldPpm.isEmpty())
    qunsetenv("NIRISNAP_TEST_PPM");
  else
    qputenv("NIRISNAP_TEST_PPM", oldPpm);

  if (selected.size() != QSize(160, 150)) {
    error = QStringLiteral("Async capture region selection produced %1x%2")
                .arg(selected.width())
                .arg(selected.height());
    return false;
  }
  return true;
}

bool runWindowWorkerDrainCheck(QApplication &application, QString &error) {
  QTemporaryDir commands;
  if (!commands.isValid()) {
    error = QStringLiteral("Could not create worker-drain test directory");
    return false;
  }
  const QString fakeNiri =
      QDir(commands.path()).filePath(QStringLiteral("niri"));
  QFile script(fakeNiri);
  const QByteArray contents = QByteArrayLiteral(
      "#!/usr/bin/env bash\n"
      "set -euo pipefail\n"
      "path=''\n"
      "while (($#)); do case \"$1\" in --path) path=$2; shift 2;; *) shift;; esac; done\n"
      "[[ $path = /* ]] || exit 2\n"
      "printf '%s' \"$path\" > \"$NIRISNAP_TEST_EDITOR_CAPTURE_PATH\"\n"
      "(sleep 0.30; cp -- \"$NIRISNAP_TEST_EDITOR_PNG\" \"$path\") >/dev/null 2>&1 &\n");
  if (!script.open(QIODevice::WriteOnly) ||
      script.write(contents) != contents.size()) {
    error = QStringLiteral("Could not write worker-drain fake Niri");
    return false;
  }
  script.close();
  if (!QFile::setPermissions(fakeNiri, QFileDevice::ReadOwner |
                                           QFileDevice::WriteOwner |
                                           QFileDevice::ExeOwner)) {
    error = QStringLiteral("Could not make worker-drain fake Niri executable");
    return false;
  }

  QImage png(4, 3, QImage::Format_RGB32);
  png.fill(Qt::green);
  const QString pngPath =
      QDir(commands.path()).filePath(QStringLiteral("window.png"));
  const QString capturePath =
      QDir(commands.path()).filePath(QStringLiteral("capture-path"));
  if (!png.save(pngPath, "PNG")) {
    error = QStringLiteral("Could not write worker-drain PNG");
    return false;
  }

  const QByteArray originalPath = qgetenv("PATH");
  qputenv("PATH", commands.path().toUtf8() + ':' + originalPath);
  qputenv("NIRISNAP_TEST_EDITOR_PNG", pngPath.toUtf8());
  qputenv("NIRISNAP_TEST_EDITOR_CAPTURE_PATH", capturePath.toUtf8());
  std::atomic_bool termination{false};
  CaptureData capture;
  capture.monitor.geometry = QRect(0, 0, 100, 100);
  capture.monitor.pixelSize = QSize(100, 100);
  capture.monitor.scale = 1.0;
  capture.source = QImage(100, 100, QImage::Format_RGB32);
  capture.source.fill(Qt::black);
  capture.previewSize = capture.source.size();
  capture.windows = {{{10, 10, 60, 60}, QStringLiteral("7"),
                      QStringLiteral("worker")}};

  {
    CaptureEditor editor(capture, CaptureEditor::CaptureMode::Window,
                         QuickOutputMode::None, &termination);
    editor.resize(100, 100);
    editor.show();
    application.processEvents();
    QTest::mouseMove(&editor, QPoint(30, 30), 20);
    QTest::keyClick(&editor, Qt::Key_Return);
    QElapsedTimer timer;
    timer.start();
    while (!QFile::exists(capturePath) && timer.elapsed() < 1000) {
      application.processEvents(QEventLoop::ExcludeUserInputEvents);
      QThread::msleep(5);
    }
    if (!QFile::exists(capturePath)) {
      error = QStringLiteral("Overlay clean-window worker did not start");
      qputenv("PATH", originalPath);
      qunsetenv("NIRISNAP_TEST_EDITOR_PNG");
      qunsetenv("NIRISNAP_TEST_EDITOR_CAPTURE_PATH");
      return false;
    }
    termination.store(true, std::memory_order_release);
  }

  QFile pathFile(capturePath);
  if (!pathFile.open(QIODevice::ReadOnly)) {
    error = QStringLiteral("Could not read overlay worker target path");
    qputenv("PATH", originalPath);
    return false;
  }
  const QString target = QString::fromUtf8(pathFile.readAll());
  QThread::msleep(400);
  QDir runtime(QFileInfo(target).absolutePath());
  runtime.cdUp();
  const bool remains =
      QFile::exists(target) || QFileInfo(target).dir().exists() ||
      !runtime
           .entryList({QStringLiteral("window-*"), QStringLiteral(".delete-*")},
                      QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)
           .isEmpty();
  qputenv("PATH", originalPath);
  qunsetenv("NIRISNAP_TEST_EDITOR_PNG");
  qunsetenv("NIRISNAP_TEST_EDITOR_CAPTURE_PATH");
  if (remains) {
    error = QStringLiteral(
        "CaptureEditor destruction did not drain native worker cleanup");
    return false;
  }
  return true;
}

/** Exercises the new Windows-style in-place workflow, DMS integration & OCR. */
bool runWindowsUxAndDmsChecks(QApplication &application,
                              const QString &outputRoot, QString &error) {
  // 1. DMS theme & surface parsing
  {
    QTemporaryDir dmsCache;
    if (!dmsCache.isValid()) {
      error = QStringLiteral("Could not create DMS cache test dir");
      return false;
    }
    QFile colors(QDir(dmsCache.path()).filePath(QStringLiteral("dms-colors.json")));
    if (!colors.open(QIODevice::WriteOnly)) {
      error = QStringLiteral("Could not write synthetic dms-colors.json");
      return false;
    }
    colors.write(R"({
      "mode": "dark",
      "colors": {
        "dark": {
          "primary": "#7ed4a3",
          "on_primary": "#0d0f1e",
          "surface_container": "#14172a",
          "surface_container_high": "#1c2038",
          "surface_container_highest": "#2a2f4d",
          "on_surface": "#ebe8d2",
          "outline": "#8b90bd",
          "error": "#ff6e6e"
        }
      }
    })");
    colors.close();

    const DmsTheme parsedTheme = loadDmsThemeFromCacheDir(dmsCache.path());
    if (!parsedTheme.active || parsedTheme.lightMode ||
        parsedTheme.primary != QColor(QStringLiteral("#7ed4a3"))) {
      error = QStringLiteral("DMS theme JSON parser failed");
      return false;
    }

    const auto radiiFor = [&dmsCache](const QByteArray &json) {
      const QString path =
          QDir(dmsCache.path()).filePath(QStringLiteral("settings.json"));
      QFile settings(path);
      if (settings.open(QIODevice::WriteOnly))
        settings.write(json);
      settings.close();
      DmsTheme theme;
      loadDmsRadii(path, theme);
      return theme;
    };
    const DmsTheme scaled =
        radiiFor(R"({"radiusMode": "scale", "radiusStrength": 20})");
    const DmsTheme square =
        radiiFor(R"({"radiusMode": "fixed", "fixedRadius": 0})");
    const DmsTheme malformed = radiiFor("not json");
    if (scaled.radiusPanel != 6 || scaled.radiusControl != 3 ||
        scaled.radiusHandle != 2 || square.radiusPanel != 0 ||
        malformed.radiusPanel != DmsTheme{}.radiusPanel) {
      error = QStringLiteral("DMS corner radius was not mirrored");
      return false;
    }

    const QByteArray surfacesJson = R"([
      {"name":"dms:control-center","type":"popout","x":2020,"y":48,"width":360,"height":420},
      {"name":"dms:other-screen","type":"modal","x":100,"y":100,"width":300,"height":200}
    ])";
    const QVector<WindowTarget> targets =
        parseDmsSurfaces(surfacesJson, QRect(1920, 0, 1920, 1080));
    if (targets.size() != 1 || targets.first().rect != QRect(100, 48, 360, 420) ||
        !targets.first().stableId.isEmpty()) {
      error = QStringLiteral("parseDmsSurfaces coordinate translation failed");
      return false;
    }
  }

  // Build synthetic desktop frame
  CaptureData capture;
  capture.monitor.name = QStringLiteral("DP-1");
  capture.monitor.geometry = QRect(0, 0, 960, 640);
  capture.monitor.pixelSize = QSize(960, 640);
  capture.monitor.scale = 1.0;
  capture.source = QImage(960, 640, QImage::Format_ARGB32_Premultiplied);
  {
    QPainter p(&capture.source);
    QLinearGradient bg(0, 0, 960, 640);
    bg.setColorAt(0.0, QColor(QStringLiteral("#142238")));
    bg.setColorAt(1.0, QColor(QStringLiteral("#2c5168")));
    p.fillRect(capture.source.rect(), bg);
    p.setBrush(QColor(QStringLiteral("#1c2038")));
    p.setPen(QPen(QColor(QStringLiteral("#7ed4a3")), 2));
    p.drawRoundedRect(QRect(90, 70, 460, 310), 10, 10);
    p.setPen(QColor(QStringLiteral("#ebe8d2")));
    p.setFont(QFont(QStringLiteral("Noto Sans"), 20, QFont::Bold));
    p.drawText(QRect(110, 100, 420, 60), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Nirisnap Windows UX + DMS"));
    p.setFont(QFont(QStringLiteral("Noto Sans"), 14));
    p.drawText(QRect(110, 170, 420, 120), Qt::AlignLeft | Qt::TextWordWrap,
               QStringLiteral("In-place selection, floating toolbar, mosaic "
                              "brush, and 1-click OCR."));
  }
  capture.previewSize = capture.source.size();
  capture.windows = {
      {{90, 70, 460, 310}, QStringLiteral("11"), QStringLiteral("Terminal")},
      {{600, 50, 310, 380}, QString(), QStringLiteral("dms:control-center")}};

  // 2. Auto-hover single-click selection on DMS surface & Niri window (no Space!)
  {
    CaptureEditor editor(capture);
    editor.setSuppressSnapshots(true);
    editor.resize(960, 640);
    editor.show();
    application.processEvents();

    // Hover DMS surface and click without dragging
    QTest::mouseMove(&editor, QPoint(700, 180));
    QTest::mouseClick(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(700, 180));
    application.processEvents();
    if (editor.currentSelection() != QRectF(600, 50, 310, 380) ||
        editor.currentEditImageRect() != QRectF(600, 50, 310, 380)) {
      error = QStringLiteral("Auto-hover single-click did not select DMS surface in-place");
      return false;
    }
    // Floating toolbar sits right below selection (y = 430 + 8 = 438)
    if (std::abs(editor.currentToolbarRect().top() - 438.0) > 1.5) {
      error = QStringLiteral("Floating toolbar did not anchor below selection");
      return false;
    }

    // Right-click steps back to Select phase without closing overlay!
    QTest::mouseClick(&editor, Qt::RightButton, Qt::NoModifier, QPoint(700, 180));
    application.processEvents();
    if (!editor.isVisible() || !editor.currentSelection().isEmpty()) {
      error = QStringLiteral("Right-click did not reset selection back to Select phase");
      return false;
    }

    // Right-click again with no selection closes overlay!
    QTest::mouseClick(&editor, Qt::RightButton, Qt::NoModifier, QPoint(700, 180));
    application.processEvents();
    if (editor.isVisible()) {
      error = QStringLiteral("Right-click in empty Select phase did not close overlay");
      return false;
    }
  }

  // 3. In-place freeform selection, drag-to-move, arrow nudge, toolbar flip & annotations
  {
    CaptureEditor editor(capture);
    editor.setSuppressSnapshots(true);
    editor.resize(960, 640);
    editor.show();
    application.processEvents();

    // Drag selection near bottom to verify toolbar flips above selection
    QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(100, 260));
    QTest::mouseMove(&editor, QPoint(620, 620));
    QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(620, 620));
    application.processEvents();
    if (editor.currentEditImageRect() != QRectF(100, 260, 520, 360)) {
      error = QStringLiteral("Freeform selection jumped instead of staying in-place");
      return false;
    }
    if (editor.currentToolbarRect().bottom() > 260.0) {
      error = QStringLiteral("Floating toolbar did not flip above bottom-edge selection");
      return false;
    }

    // Drag inside empty selection moves the selection box!
    QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(300, 400));
    QTest::mouseMove(&editor, QPoint(260, 220));
    QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(260, 220));
    application.processEvents();
    if (editor.currentSelection() != QRectF(60, 80, 520, 360)) {
      error = QStringLiteral("Dragging empty selection did not move selection box");
      return false;
    }

    // Arrow nudge: Right (+1px), Shift+Down (+10px)
    QTest::keyClick(&editor, Qt::Key_Right);
    QTest::keyClick(&editor, Qt::Key_Down, Qt::ShiftModifier);
    application.processEvents();
    if (editor.currentSelection() != QRectF(61, 90, 520, 360)) {
      error = QStringLiteral("Arrow keys did not nudge in-place selection");
      return false;
    }

    // Draw Rectangle (R), Arrow (A), Mosaic Brush (D -> D), Text (T)
    const QImage rawCrop = editor.renderCurrentOutput();
    QTest::keyClick(&editor, Qt::Key_R);
    QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(90, 110));
    QTest::mouseMove(&editor, QPoint(260, 180));
    QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(260, 180));

    QTest::keyClick(&editor, Qt::Key_A);
    QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(340, 230));
    QTest::mouseMove(&editor, QPoint(270, 175));
    QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(270, 175));

    // Press D twice -> Brush Mosaic!
    QTest::keyClick(&editor, Qt::Key_D);
    QTest::keyClick(&editor, Qt::Key_D);
    QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(120, 220));
    QTest::mouseMove(&editor, QPoint(240, 220));
    QTest::mouseMove(&editor, QPoint(360, 220));
    QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(360, 220));
    application.processEvents();

    // Save a visual preview of the editor UI with floating toolbar + sub-bar!
    QDir().mkpath(QFileInfo(outputRoot).dir().absolutePath());
    editor.grab().toImage().save(
        outputRoot + QStringLiteral("-win-ui-preview.png"), "PNG");

    const QImage annotated = editor.renderCurrentOutput();
    if (annotated == rawCrop) {
      error = QStringLiteral("Annotations and mosaic brush did not render");
      return false;
    }
    // Undo all 3 annotations restores exact raw crop
    QTest::keyClick(&editor, Qt::Key_Z, Qt::ControlModifier);
    QTest::keyClick(&editor, Qt::Key_Z, Qt::ControlModifier);
    QTest::keyClick(&editor, Qt::Key_Z, Qt::ControlModifier);
    application.processEvents();
    if (editor.renderCurrentOutput() != rawCrop) {
      error = QStringLiteral("Undo did not restore raw crop");
      return false;
    }
    editor.close();
  }

  // 3b. Toolbar controls: overflow menu, restyling a selection, size readout
  {
    CaptureEditor editor(capture);
    editor.setSuppressSnapshots(true);
    editor.resize(960, 640);
    editor.show();
    application.processEvents();
    const auto save = [&](const char *name) {
      application.processEvents();
      editor.grab().toImage().save(outputRoot + QStringLiteral("-ui-") +
                                       QString::fromLatin1(name) +
                                       QStringLiteral(".png"),
                                   "PNG");
    };
    const auto click = [&](const char *action) {
      const ToolbarLayout layout = editor.currentToolbarLayout();
      for (const ToolbarItem &item : layout.items) {
        if (item.action != QString::fromLatin1(action))
          continue;
        const QPoint point = item.rect.center().toPoint();
        QTest::mouseMove(&editor, point);
        QTest::mouseClick(&editor, Qt::LeftButton, Qt::NoModifier, point);
        application.processEvents();
        return true;
      }
      return false;
    };
    const auto drag = [&](QPoint from, QPoint to) {
      QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier, from);
      QTest::mouseMove(&editor, to);
      QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier, to);
      application.processEvents();
    };

    QTest::mouseMove(&editor, QPoint(300, 200));
    save("select");
    {
      CaptureEditor picker(capture);
      picker.setSuppressSnapshots(true);
      picker.resize(960, 640);
      picker.show();
      application.processEvents();
      const auto matches = [&] {
        application.processEvents();
        const QImage shown =
            picker.screen()->grabWindow(picker.winId()).toImage();
        picker.repaint();
        return !shown.isNull() &&
               shown == picker.screen()->grabWindow(picker.winId()).toImage();
      };
      const auto glide = [&](QPoint from, QPoint to) {
        for (int step = 0; step <= 12; ++step) {
          QTest::mouseMove(&picker, from + (to - from) * step / 12);
          application.processEvents();
        }
      };
      glide(QPoint(20, 20), QPoint(900, 500));
      bool clean = matches();
      glide(QPoint(900, 500), QPoint(300, 200));
      clean = clean && matches();
      QTest::mousePress(&picker, Qt::LeftButton, Qt::NoModifier,
                        QPoint(300, 200));
      glide(QPoint(300, 200), QPoint(950, 630));
      glide(QPoint(950, 630), QPoint(40, 5));
      if (!clean || !matches()) {
        error = QStringLiteral("Selecting left stale pixels on screen");
        return false;
      }
      picker.close();
    }
    drag(QPoint(60, 60), QPoint(640, 330));
    const QRectF mainBar = editor.currentToolbarRect();
    if (!click("tool-rectangle") || editor.currentToolbarRect() != mainBar) {
      error = QStringLiteral("Picking a tool moved the main toolbar");
      return false;
    }
    drag(QPoint(100, 100), QPoint(260, 200));
    save("tool");

    // Clicking the outline with the select tool offers its properties.
    QTest::keyClick(&editor, Qt::Key_V);
    QTest::mouseClick(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(180, 100));
    if (!click("color-4") || !click("size-dot-2") ||
        editor.currentAnnotations().size() != 1 ||
        editor.currentAnnotations().first().color != toolbarColors().at(4) ||
        editor.currentAnnotations().first().size != 8.0) {
      error = QStringLiteral("Context bar did not restyle the selection");
      return false;
    }
    save("selected");
    if (!click("delete") || !editor.currentAnnotations().isEmpty()) {
      error = QStringLiteral("Remove button did not delete the selection");
      return false;
    }

    // Overflow menu: outside click only closes it, entries activate tools.
    if (!click("more") || editor.currentToolbarLayout().menu.isEmpty()) {
      error = QStringLiteral("Overflow menu did not open");
      return false;
    }
    save("menu");
    QTest::mouseClick(&editor, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
    if (!editor.currentToolbarLayout().menu.isEmpty() ||
        editor.currentSelection().isEmpty()) {
      error = QStringLiteral("Clicking outside the menu did more than close it");
      return false;
    }
    if (!click("more") || !click("tool-spotlight") || !click("spot-rounded") ||
        !editor.currentToolbarLayout().menu.isEmpty()) {
      error = QStringLiteral("Overflow menu entry did not activate spotlight");
      return false;
    }
    drag(QPoint(120, 110), QPoint(420, 210));
    if (editor.currentAnnotations().size() != 1 ||
        editor.currentAnnotations().first().spotlightShape !=
            SpotlightShape::RoundedRectangle) {
      error = QStringLiteral("Spotlight shape control was ignored");
      return false;
    }
    save("spotlight");

    // The size presets must stop claiming a match once the wheel moves it.
    QTest::keyClick(&editor, Qt::Key_A);
    QWheelEvent wheel(QPointF(200, 200), editor.mapToGlobal(QPointF(200, 200)),
                      {}, QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QApplication::sendEvent(&editor, &wheel);
    const ToolbarLayout sized = editor.currentToolbarLayout();
    for (const ToolbarItem &item : sized.items) {
      if (item.action.startsWith(QStringLiteral("size-dot-")) &&
          item.selected) {
        error = QStringLiteral("Size preset stayed highlighted after the wheel");
        return false;
      }
    }

    // Partial repaints must leave exactly what a full repaint would draw.
    const auto screenMatches = [&](const char *step) {
      application.processEvents();
      const QImage shown = editor.screen()
                               ->grabWindow(editor.winId())
                               .toImage()
                               .convertToFormat(QImage::Format_RGB32);
      editor.repaint();
      const QImage full = editor.screen()
                              ->grabWindow(editor.winId())
                              .toImage()
                              .convertToFormat(QImage::Format_RGB32);
      if (!shown.isNull() && shown == full)
        return true;
      error = QStringLiteral("Partial repaint left stale pixels: %1")
                  .arg(QString::fromLatin1(step));
      return false;
    };
    const auto sweep = [&](QPoint from, QPoint to) {
      for (int step = 0; step <= 12; ++step) {
        QTest::mouseMove(&editor, from + (to - from) * step / 12);
        application.processEvents();
      }
    };
    for (const auto key : {Qt::Key_A, Qt::Key_L, Qt::Key_R, Qt::Key_F,
                           Qt::Key_H, Qt::Key_M, Qt::Key_D, Qt::Key_S}) {
      QTest::keyClick(&editor, key);
      sweep(QPoint(80, 320), QPoint(100, 90));
      if (!screenMatches("tool hover"))
        return false;
      QTest::mousePress(&editor, Qt::LeftButton, Qt::NoModifier,
                        QPoint(100, 90));
      sweep(QPoint(100, 90), QPoint(600, 300));
      sweep(QPoint(600, 300), QPoint(300, 120));
      if (!screenMatches("tool drag"))
        return false;
      QTest::mouseRelease(&editor, Qt::LeftButton, Qt::NoModifier,
                          QPoint(300, 120));
    }
    const QRect bar = editor.currentToolbarRect().toRect();
    sweep(bar.topLeft() + QPoint(4, 20), bar.topRight() + QPoint(-4, 20));
    if (!screenMatches("toolbar hover"))
      return false;
    sweep(bar.topRight() + QPoint(-4, 20), QPoint(900, 600));
    if (!screenMatches("toolbar leave"))
      return false;

    QTest::keyClick(&editor, Qt::Key_F1);
    save("help");
    editor.close();
  }

  // 4. Double-click / Enter copy-only (no disk file clutter) & 1-click OCR (chi_sim+eng)
  {
    QTemporaryDir envDir;
    if (!envDir.isValid()) {
      error = QStringLiteral("Could not create synthetic clipboard/OCR dir");
      return false;
    }
    const QString clipFile =
        QDir(envDir.path()).filePath(QStringLiteral("clipboard.bin"));
    const QString saveDir =
        QDir(envDir.path()).filePath(QStringLiteral("screenshots"));
    QDir().mkpath(saveDir);

    const auto writeCmd = [](const QString &path, const QByteArray &script) {
      QFile f(path);
      if (!f.open(QIODevice::WriteOnly) || f.write(script) != script.size())
        return false;
      f.close();
      return QFile::setPermissions(
          path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    };
    if (!writeCmd(QDir(envDir.path()).filePath(QStringLiteral("wl-copy")),
                  QByteArrayLiteral("#!/bin/sh\ncat > \"$NIRISNAP_TEST_CLIP\"\n")) ||
        !writeCmd(QDir(envDir.path()).filePath(QStringLiteral("wl-paste")),
                  QByteArrayLiteral("#!/bin/sh\ncat \"$NIRISNAP_TEST_CLIP\"\n")) ||
        !writeCmd(
            QDir(envDir.path()).filePath(QStringLiteral("tesseract")),
            QByteArrayLiteral(
                "#!/bin/sh\n"
                "if [ \"$1\" = \"--list-langs\" ]; then\n"
                "  printf 'List of available languages:\\nchi_sim\\neng\\n'\n"
                "  exit 0\n"
                "fi\n"
                "cat >/dev/null\n"
                "printf '识别结果 Hello DMS\\n'\n"))) {
      error = QStringLiteral("Could not write wl-copy/tesseract stubs");
      return false;
    }

    const QByteArray prevPath = qgetenv("PATH");
    const QByteArray prevDir = qgetenv("NIRISNAP_SCREENSHOT_DIR");
    const QByteArray prevLangs = qgetenv("NIRISNAP_OCR_LANGS");
    const QByteArray prevBackend = qgetenv("NIRISNAP_OCR_BACKEND");
    qputenv("PATH", envDir.path().toUtf8() + ':' + prevPath);
    qputenv("NIRISNAP_TEST_CLIP", clipFile.toUtf8());
    qputenv("NIRISNAP_SCREENSHOT_DIR", saveDir.toUtf8());
    qputenv("NIRISNAP_OCR_LANGS", QByteArrayLiteral("chi_sim+eng"));
    qputenv("NIRISNAP_OCR_BACKEND", QByteArrayLiteral("tesseract"));
    const auto restore = qScopeGuard([&] {
      qputenv("PATH", prevPath);
      qunsetenv("NIRISNAP_TEST_CLIP");
      if (prevDir.isEmpty())
        qunsetenv("NIRISNAP_SCREENSHOT_DIR");
      else
        qputenv("NIRISNAP_SCREENSHOT_DIR", prevDir);
      if (prevLangs.isEmpty())
        qunsetenv("NIRISNAP_OCR_LANGS");
      else
        qputenv("NIRISNAP_OCR_LANGS", prevLangs);
      if (prevBackend.isEmpty())
        qunsetenv("NIRISNAP_OCR_BACKEND");
      else
        qputenv("NIRISNAP_OCR_BACKEND", prevBackend);
    });

    // Double-click copies PNG to clipboard and exits WITHOUT writing to saveDir!
    {
      CaptureEditor dblEditor(capture);
      dblEditor.resize(960, 640);
      dblEditor.show();
      application.processEvents();
      QTest::mousePress(&dblEditor, Qt::LeftButton, Qt::NoModifier,
                        QPoint(100, 80));
      QTest::mouseMove(&dblEditor, QPoint(400, 280));
      QTest::mouseRelease(&dblEditor, Qt::LeftButton, Qt::NoModifier,
                          QPoint(400, 280));
      application.processEvents();
      QTest::mouseDClick(&dblEditor, Qt::LeftButton, Qt::NoModifier,
                         QPoint(220, 180));
      application.processEvents();
      if (dblEditor.isVisible() ||
          !QDir(saveDir).entryList(QDir::Files).isEmpty() ||
          QImage(clipFile).size() != QSize(300, 200)) {
        error = QStringLiteral(
            "Double-click did not copy-only and close cleanly");
        return false;
      }
    }

    // Pressing O runs 1-click OCR with chi_sim+eng, copies text, and closes!
    {
      QFile::remove(clipFile);
      CaptureEditor ocrEditor(capture);
      ocrEditor.setSuppressSnapshots(true);
      ocrEditor.resize(960, 640);
      ocrEditor.show();
      application.processEvents();
      QTest::mousePress(&ocrEditor, Qt::LeftButton, Qt::NoModifier,
                        QPoint(100, 80));
      QTest::mouseMove(&ocrEditor, QPoint(500, 260));
      QTest::mouseRelease(&ocrEditor, Qt::LeftButton, Qt::NoModifier,
                          QPoint(500, 260));
      application.processEvents();
      QTest::keyClick(&ocrEditor, Qt::Key_O);
      QElapsedTimer waitOcr;
      waitOcr.start();
      while (ocrEditor.isVisible() && waitOcr.elapsed() < 3000) {
        application.processEvents();
        QThread::msleep(5);
      }
      QFile clipData(clipFile);
      const bool opened = clipData.open(QIODevice::ReadOnly);
      const QString ocrText = QString::fromUtf8(clipData.readAll());
      if (ocrEditor.isVisible() || !opened ||
          ocrText != QStringLiteral("识别结果 Hello DMS")) {
        error = QStringLiteral("1-click chi_sim+eng OCR failed: got '%1'")
                    .arg(ocrText);
        return false;
      }
    }
  }

  return true;
}

} // namespace

int main(int argc, char **argv) {
  const QString heldLockPath =
      qEnvironmentVariable(kInstanceLockHolderVariable);
  if (!heldLockPath.isEmpty())
    return runInstanceLockHolder(heldLockPath);

  QApplication application(argc, argv);
  if (!loadCaptureFonts())
    return 17;

  QTemporaryDir smokeCommands;
  if (!smokeCommands.isValid())
    return 119;
  QFile notifyStub(
      QDir(smokeCommands.path()).filePath(QStringLiteral("notify-send")));
  if (!notifyStub.open(QIODevice::WriteOnly) ||
      notifyStub.write("#!/bin/sh\nexit 0\n") < 0 ||
      !notifyStub.setPermissions(QFile::ReadOwner | QFile::WriteOwner |
                                 QFile::ExeOwner))
    return 119;
  notifyStub.close();
  const QByteArray smokePath = qgetenv("PATH");
  qputenv("PATH", smokeCommands.path().toUtf8() + ':' + smokePath);
  const auto restoreSmokePath =
      qScopeGuard([smokePath] { qputenv("PATH", smokePath); });

  const QString outputRoot =
      argc > 1 ? QString::fromLocal8Bit(argv[1])
               : QDir(QDir::tempPath())
                     .filePath(QStringLiteral("nirisnap-native-smoke"));

  QString snapshotError;
  if (!runBackdropParityChecks(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 124;
  }
  if (!runPositionalImageTargetCheck(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 70;
  }
  if (!runTemporarySnapshotChecks(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 68;
  }
  if (!runHighlighterRenderingCheck(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 69;
  }
  if (!runSecureRedactionChecks(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 71;
  }
  if (!runBackdropCacheRenderingCheck(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 88;
  }
  if (!runCreationConstraintCheck(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 90;
  }
  if (!runQuickOutputChecks(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 73;
  }
  if (!runAsyncCaptureRegionSmoke(application, snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 82;
  }
  if (!runPinLayoutSmoke(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 77;
  }
  if (!runPinLifecycleSmoke(snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 78;
  }
  if (!runWindowWorkerDrainCheck(application, snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 95;
  }

  CaptureData capture;
  capture.monitor.name = QStringLiteral("TEST");
  capture.monitor.geometry = {0, 0, 800, 600};
  capture.monitor.pixelSize = {800, 600};
  capture.monitor.workspaceId = 42;
  capture.source = QImage(800, 600, QImage::Format_ARGB32_Premultiplied);
  capture.source.fill(QColor(QStringLiteral("#1e293b")));
  capture.previewSize = capture.source.size();
  if (!runCrashSnapshotChecks(capture, snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 99;
  }

  if (!runWindowsUxAndDmsChecks(application, outputRoot, snapshotError)) {
    qCritical().noquote() << snapshotError;
    return 130;
  }

  QString clipboardError;
  if (!runClipboardSmoke(clipboardError)) {
    qCritical().noquote() << clipboardError;
    return 89;
  }
  QString transformError;
  if (!runTransformSmoke(transformError)) {
    qCritical().noquote() << transformError;
    return 67;
  }
  QString instanceError;
  if (!runInstanceLockSmoke(instanceError)) {
    qCritical().noquote() << instanceError;
    return 85;
  }
  return 0;
}
