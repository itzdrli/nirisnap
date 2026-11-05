/** @fileoverview Exercises preview lifetimes without mapping Wayland layers. */
#include "../src/pin.cpp"
#include <QTemporaryDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QTest>

bool runPinWorkflowSmoke(QString &error) {
  QTemporaryDir files;
  QImage image(40, 30, QImage::Format_RGB32);
  image.fill(Qt::green);
  const QString path = files.filePath(QStringLiteral("saved capture.png"));
  if (!files.isValid() || !image.save(path)) {
    error = QStringLiteral("Could not prepare preview fixture");
    return false;
  }
  const auto leave = [](QWidget &widget) {
    QEvent event(QEvent::Leave);
    QApplication::sendEvent(&widget, &event);
  };
  {
    PinWindow preview(image, path, PinOptions{50, {}, {}});
    preview.show();
    QApplication::processEvents();
    leave(preview);
    QTest::qWait(100);
    if (preview.isVisible() || !QFileInfo::exists(path)) {
      error = QStringLiteral("Timed preview did not expire without deleting export");
      return false;
    }
  }
  {
    PinWindow preview(image, path, PinOptions{50, {}, {}});
    preview.show();
    QApplication::processEvents();
    QEnterEvent enter(QPointF(20, 20), QPointF(20, 20), QPointF(20, 20));
    QApplication::sendEvent(&preview, &enter);
    QTest::qWait(100);
    if (!preview.isVisible()) {
      error = QStringLiteral("Hovered preview expired");
      return false;
    }
    QTest::keyClick(&preview, Qt::Key_T);
    leave(preview);
    QTest::qWait(100);
    if (!preview.isVisible()) {
      error = QStringLiteral("Kept preview expired");
      return false;
    }
    QTest::keyClick(&preview, Qt::Key_P, Qt::ControlModifier);
    leave(preview);
    QTest::qWait(100);
    if (preview.isVisible()) {
      error = QStringLiteral("Unpinned preview did not resume expiry");
      return false;
    }
  }
  {
    PinWindow pin(image, path, {});
    pin.show();
    QApplication::processEvents();
    leave(pin);
    QTest::qWait(100);
    if (!pin.isVisible()) {
      error = QStringLiteral("Explicit pin unexpectedly expired");
      return false;
    }
    pin.close();
  }
  {
    PinWindow preview(image, path, PinOptions{50, {}, {}});
    preview.show();
    QApplication::processEvents();
    const QPoint center = preview.rect().center();
    QTest::mousePress(&preview, Qt::LeftButton, Qt::NoModifier, center);
    QMouseEvent move(QEvent::MouseMove, center + QPoint(20, 20),
                     preview.mapToGlobal(center + QPoint(20, 20)),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&preview, &move);
    QTest::mouseRelease(&preview, Qt::LeftButton, Qt::NoModifier, center);
    leave(preview);
    QTest::qWait(100);
    if (!preview.isVisible()) {
      error = QStringLiteral("Dragged preview was not kept permanently");
      return false;
    }
    preview.close();
  }
  {
    const QByteArray previous = qgetenv("NIRISNAP_WORKFLOW_LAUNCH_LOG");
    const auto restore = qScopeGuard([&] {
      if (previous.isNull()) qunsetenv("NIRISNAP_WORKFLOW_LAUNCH_LOG");
      else qputenv("NIRISNAP_WORKFLOW_LAUNCH_LOG", previous);
    });
    const QString logPath = files.filePath(QStringLiteral("edit-launch.json"));
    qputenv("NIRISNAP_WORKFLOW_LAUNCH_LOG", logPath.toUtf8());
    PinWindow preview(image, path, PinOptions{50, QStringLiteral("missing"), {}});
    preview.show();
    QApplication::processEvents();
    QJsonArray expected{QStringLiteral("--file"), path};
    if (preview.screen() && !preview.screen()->name().isEmpty()) {
      expected.append(QStringLiteral("--handoff-monitor"));
      expected.append(preview.screen()->name());
    }
    QTest::keyClick(&preview, Qt::Key_E);
    if (!QTest::qWaitFor([&] { return QFile::exists(logPath); }, 2000)) {
      error = QStringLiteral("Preview Edit did not launch the helper");
      return false;
    }
    QFile log(logPath);
    if (!log.open(QIODevice::ReadOnly) ||
        QJsonDocument::fromJson(log.readAll()).array() != expected ||
        preview.isVisible() || !QFile::exists(path)) {
      error = QStringLiteral("Preview Edit did not preserve export and current-monitor handoff");
      return false;
    }
  }
  return true;
}
