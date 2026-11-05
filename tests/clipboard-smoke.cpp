/** @fileoverview Tests clipboard image loading without a live compositor. */
#include "clipboard-smoke.hpp"

#include "capture.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QScopeGuard>
#include <QTemporaryDir>

namespace {
/** Writes an executable fake command. */
bool writeExecutable(const QString &path, const QByteArray &contents) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly) ||
      file.write(contents) != contents.size())
    return false;
  file.close();
  return QFile::setPermissions(path, QFileDevice::ReadOwner |
                                         QFileDevice::WriteOwner |
                                         QFileDevice::ExeOwner);
}

/** Checks that an offered PNG is decoded. */
bool runImageCheck(QString &error) {
  QImage image;
  if (!loadClipboardImage(image, error))
    return false;
  if (image.size() != QSize(3, 2) ||
      image.pixelColor(1, 0) != QColor(18, 52, 86) ||
      image.pixelColor(2, 1) != QColor(171, 205, 239)) {
    error = QStringLiteral("Clipboard image pixels were not preserved");
    return false;
  }
  return true;
}

/** Checks that a text-only clipboard reports a clear failure. */
bool runTextOnlyCheck(QString &error) {
  qputenv("NIRISNAP_TEST_CLIPBOARD_TEXT_ONLY", "1");
  QImage image(1, 1, QImage::Format_ARGB32);
  QString clipboardError;
  if (loadClipboardImage(image, clipboardError) || !image.isNull() ||
      !clipboardError.contains(QStringLiteral("image"),
                               Qt::CaseInsensitive)) {
    error = QStringLiteral("Text-only clipboard was not rejected clearly");
    return false;
  }
  return true;
}

/** Checks that a failed image transfer keeps the wl-paste error. */
bool runReadFailureCheck(QString &error) {
  qunsetenv("NIRISNAP_TEST_CLIPBOARD_TEXT_ONLY");
  qputenv("NIRISNAP_TEST_CLIPBOARD_READ_FAILURE", "1");
  QImage image;
  QString clipboardError;
  if (loadClipboardImage(image, clipboardError) || !image.isNull() ||
      !clipboardError.contains(QStringLiteral("clipboard changed"),
                               Qt::CaseInsensitive)) {
    error = QStringLiteral("Clipboard transfer failure lost its cause");
    return false;
  }
  return true;
}
/** Exercises the encoded-byte boundary and fallback without large fixtures. */
bool runLimitChecks(qint64 bytes, QString &error) {
  QImage image;
  QString detail;
  if (!loadClipboardImage(image, detail, bytes)) {
    error = QStringLiteral("Exactly-at-limit clipboard rejected: %1").arg(detail);
    return false;
  }
  if (loadClipboardImage(image, detail, bytes - 1) || !image.isNull() ||
      !detail.contains(QStringLiteral("too large"))) {
    error = QStringLiteral("Over-limit clipboard was not rejected clearly");
    return false;
  }
  qputenv("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE", "endless");
  QElapsedTimer timer;
  timer.start();
  if (loadClipboardImage(image, detail, bytes) || !image.isNull() ||
      !detail.contains(QStringLiteral("too large")) || timer.elapsed() > 3000) {
    error = QStringLiteral("Endless clipboard producer was not stopped promptly");
    return false;
  }
  qputenv("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE", "fallback");
  if (!loadClipboardImage(image, detail, bytes)) {
    error =
        QStringLiteral("Oversize first format blocked fallback: %1").arg(detail);
    return false;
  }
  qputenv("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE", "timeout");
  timer.restart();
  if (loadClipboardImage(image, detail, bytes) || !image.isNull() ||
      !detail.contains(QStringLiteral("timed out")) ||
      timer.elapsed() < 4500 || timer.elapsed() > 7000) {
    error = QStringLiteral("Clipboard transfer timeout was not preserved");
    return false;
  }
  qputenv("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE", "all-large");
  if (loadClipboardImage(image, detail, bytes) || !image.isNull() ||
      !detail.contains(QStringLiteral("too large"))) {
    error = QStringLiteral("All oversize formats were not rejected clearly");
    return false;
  }
  qunsetenv("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE");
  return true;
}
} // namespace

bool runClipboardSmoke(QString &error) {
  QTemporaryDir directory;
  if (!directory.isValid()) {
    error = QStringLiteral("Could not create clipboard-test directory");
    return false;
  }

  const QString imagePath =
      QDir(directory.path()).filePath(QStringLiteral("clipboard.png"));
  QImage expected(3, 2, QImage::Format_ARGB32);
  expected.fill(Qt::transparent);
  expected.setPixelColor(1, 0, QColor(18, 52, 86));
  expected.setPixelColor(2, 1, QColor(171, 205, 239));
  if (!expected.save(imagePath, "PNG") ||
      !expected.save(imagePath + QStringLiteral(".bmp"), "BMP")) {
    error = QStringLiteral("Could not create clipboard-test image");
    return false;
  }

  const QString fakeWlPaste =
      QDir(directory.path()).filePath(QStringLiteral("wl-paste"));
  const QByteArray script = QByteArrayLiteral(
      "#!/usr/bin/env bash\n"
      "set -euo pipefail\n"
      "if [[ \"${1:-}\" == \"--list-types\" ]]; then\n"
      "  if [[ -n \"${NIRISNAP_TEST_CLIPBOARD_TEXT_ONLY:-}\" ]]; then\n"
      "    printf 'text/plain;charset=utf-8\\n'\n"
      "  else\n"
      "    printf 'text/plain\\nimage/png\\n'\n"
      "    if [[ ${NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE:-} == fallback || "
      "${NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE:-} == all-large ]]; then\n"
      "      printf 'image/bmp\\n'\n"
      "    fi\n"
      "  fi\n"
      "  exit 0\n"
      "fi\n"
      "if [[ \"${1:-}\" == \"--no-newline\" && \"${2:-}\" == \"--type\" "
      "&& \"${3:-}\" == image/* ]]; then\n"
      "  case ${NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE:-} in\n"
      "    timeout) exec sleep 30 ;;\n"
      "    endless|all-large) while :; do printf '%01024d' 0; done ;;\n"
      "    fallback) if [[ $3 == image/png ]]; then\n"
      "      while :; do printf '%01024d' 0; done\n"
      "    fi\n"
      "    exec cat -- \"$NIRISNAP_TEST_CLIPBOARD_IMAGE.bmp\" ;;\n"
      "  esac\n"
      "  if [[ -n \"${NIRISNAP_TEST_CLIPBOARD_READ_FAILURE:-}\" ]]; then\n"
      "    printf 'clipboard changed before image transfer\\n' >&2\n"
      "    exit 1\n"
      "  fi\n"
      "  cat -- \"$NIRISNAP_TEST_CLIPBOARD_IMAGE\"\n"
      "  exit 0\n"
      "fi\n"
      "exit 1\n");
  if (!writeExecutable(fakeWlPaste, script)) {
    error = QStringLiteral("Could not create fake wl-paste command");
    return false;
  }

  const bool pathWasSet = qEnvironmentVariableIsSet("PATH");
  const QByteArray oldPath = qgetenv("PATH");
  const bool imageWasSet =
      qEnvironmentVariableIsSet("NIRISNAP_TEST_CLIPBOARD_IMAGE");
  const QByteArray oldImage = qgetenv("NIRISNAP_TEST_CLIPBOARD_IMAGE");
  const bool textOnlyWasSet =
      qEnvironmentVariableIsSet("NIRISNAP_TEST_CLIPBOARD_TEXT_ONLY");
  const QByteArray oldTextOnly = qgetenv("NIRISNAP_TEST_CLIPBOARD_TEXT_ONLY");
  const bool readFailureWasSet =
      qEnvironmentVariableIsSet("NIRISNAP_TEST_CLIPBOARD_READ_FAILURE");
  const QByteArray oldReadFailure =
      qgetenv("NIRISNAP_TEST_CLIPBOARD_READ_FAILURE");
  const bool limitModeWasSet =
      qEnvironmentVariableIsSet("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE");
  const QByteArray oldLimitMode = qgetenv("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE");
  const auto restoreEnvironment = qScopeGuard([=] {
    limitModeWasSet ? qputenv("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE", oldLimitMode)
                   : qunsetenv("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE");
    pathWasSet ? qputenv("PATH", oldPath) : qunsetenv("PATH");
    imageWasSet ? qputenv("NIRISNAP_TEST_CLIPBOARD_IMAGE", oldImage)
                : qunsetenv("NIRISNAP_TEST_CLIPBOARD_IMAGE");
    textOnlyWasSet
        ? qputenv("NIRISNAP_TEST_CLIPBOARD_TEXT_ONLY", oldTextOnly)
        : qunsetenv("NIRISNAP_TEST_CLIPBOARD_TEXT_ONLY");
    readFailureWasSet
        ? qputenv("NIRISNAP_TEST_CLIPBOARD_READ_FAILURE", oldReadFailure)
        : qunsetenv("NIRISNAP_TEST_CLIPBOARD_READ_FAILURE");
  });
  qputenv("PATH", directory.path().toUtf8() + ':' + oldPath);
  qputenv("NIRISNAP_TEST_CLIPBOARD_IMAGE", imagePath.toUtf8());
  qunsetenv("NIRISNAP_TEST_CLIPBOARD_TEXT_ONLY");
  qunsetenv("NIRISNAP_TEST_CLIPBOARD_READ_FAILURE");

  qunsetenv("NIRISNAP_TEST_CLIPBOARD_LIMIT_MODE");
  return runImageCheck(error) &&
         runLimitChecks(QFile(imagePath).size(), error) &&
         runTextOnlyCheck(error) && runReadFailureCheck(error);
}
