/** @fileoverview Synthetic editor workflow checks, with isolated storage only. */
#include "editor-workflow-smoke.hpp"
#include "editor.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QListWidget>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest/QTest>

namespace {
bool waitUntil(const std::function<bool()> &condition) {
  QElapsedTimer timer;
  timer.start();
  while (!condition() && timer.elapsed() < 10000) {
    QApplication::processEvents();
    QThread::msleep(5);
  }
  return condition();
}
CaptureData syntheticCapture() {
  CaptureData capture;
  capture.source = QImage(640, 480, QImage::Format_ARGB32_Premultiplied);
  capture.source.fill(QColor(40, 90, 130));
  capture.previewSize = capture.source.size();
  capture.monitor.geometry = QRect(QPoint(), capture.previewSize);
  capture.monitor.pixelSize = capture.previewSize;
  return capture;
}
void showEditor(CaptureEditor &editor) {
  editor.resize(640, 480);
  editor.setOutputFeedback(OutputFeedback::None);
  editor.show();
  QTest::qWait(20);
}
}

bool runEditorWorkflowSmoke(QString &error) {
  QTemporaryDir fixture;
  if (!fixture.isValid()) {
    error = QStringLiteral("Workflow fixture unavailable");
    return false;
  }
  const QList<QByteArray> keys{"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_RUNTIME_DIR",
                              "NIRISNAP_SCREENSHOT_DIR", "PATH", "NIRISNAP_EDITOR_TEST_OPEN",
                              "NIRISNAP_EDITOR_TEST_OCR", "NIRISNAP_EDITOR_TEST_COPY"};
  QList<QByteArray> previous;
  for (const auto &key : keys)
    previous.append(qgetenv(key.constData()));
  const auto cleanup = qScopeGuard([&] {
    QThreadPool::globalInstance()->waitForDone();
    for (qsizetype i = 0; i < keys.size(); ++i) {
      if (previous[i].isNull())
        qunsetenv(keys[i].constData());
      else
        qputenv(keys[i].constData(), previous[i]);
    }
  });
  for (const QString &dir : {QStringLiteral("config"), QStringLiteral("data"),
                            QStringLiteral("runtime"), QStringLiteral("exports")})
    {
      QDir().mkpath(fixture.filePath(dir));
      QFile::setPermissions(fixture.filePath(dir), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
  qputenv("XDG_CONFIG_HOME", fixture.filePath(QStringLiteral("config")).toUtf8());
  qputenv("XDG_DATA_HOME", fixture.filePath(QStringLiteral("data")).toUtf8());
  qputenv("XDG_RUNTIME_DIR", fixture.filePath(QStringLiteral("runtime")).toUtf8());
  qputenv("NIRISNAP_SCREENSHOT_DIR", fixture.filePath(QStringLiteral("exports")).toUtf8());
  qputenv("PATH", fixture.path().toUtf8());
  // No real viewer, clipboard command, notification or capture executable exists here.
  QFile launcher(fixture.filePath(QStringLiteral("xdg-open")));
  qputenv("NIRISNAP_EDITOR_TEST_OPEN", fixture.filePath(QStringLiteral("viewer.log")).toUtf8());
  if (!launcher.open(QIODevice::WriteOnly) ||
      launcher.write("#!/bin/sh\nprintf '%s\\n' \"$1\" > \"$NIRISNAP_EDITOR_TEST_OPEN\"\nexit 0\n") < 0) {
    error = QStringLiteral("Could not write fake viewer");
    return false;
  }
  launcher.close();
  launcher.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  QSettings settings(captureSettingsPath(), QSettings::IniFormat);
  settings.setValue(QStringLiteral("editor/showShortcuts"), true);
  settings.setValue(QStringLiteral("history/enabled"), true);
  settings.sync();

  CaptureEditor editor(syntheticCapture(), CaptureEditor::CaptureMode::File);
  showEditor(editor);
  auto *card = editor.findChild<QWidget *>(QStringLiteral("captureShortcuts"));
  if (!card || !card->isVisible()) {
    error = QStringLiteral("Default shortcuts card missing");
    return false;
  }
  QWidget *toolbarHit = editor.childAt(QPoint(editor.width() - 40, 28));
  if (toolbarHit && (toolbarHit == card || card->isAncestorOf(toolbarHit))) {
    error = QStringLiteral("Shortcuts card covers toolbar controls on a narrow display");
    return false;
  }
  QTest::keyClick(&editor, Qt::Key_Question);
  settings.sync();
  if (card->isVisible() || settings.value(QStringLiteral("editor/showShortcuts")).toBool()) {
    error = QStringLiteral("Shortcut hide was not persisted");
    return false;
  }
  CaptureEditor next(syntheticCapture(), CaptureEditor::CaptureMode::File);
  showEditor(next);
  if (next.findChild<QWidget *>(QStringLiteral("captureShortcuts"))) {
    error = QStringLiteral("Hidden shortcuts preference was ignored");
    return false;
  }
  next.close();

  CaptureDocument layered = editor.currentDocument();
  Annotation marker;
  marker.kind = Annotation::Kind::Marker;
  marker.start = QPointF(100, 100);
  marker.end = marker.start;
  marker.color = Qt::red;
  marker.number = 9;
  layered.annotations.append(marker);
  layered.background = BackgroundStyle::Lagoon;
  editor.restoreDocument(layered);
  const QImage restored = editor.renderCurrentOutput();
  QTest::keyClick(&editor, Qt::Key_Z, Qt::ControlModifier);
  if (editor.currentDocument().annotations != layered.annotations ||
      editor.currentDocument().background != layered.background ||
      editor.renderCurrentOutput() != restored) {
    error = QStringLiteral("Restored document layers or fresh undo session changed");
    return false;
  }

  QTest::keyClick(&editor, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
  auto *chooser = editor.findChild<QFileDialog *>(QStringLiteral("captureSaveAs"));
  if (!chooser || chooser->isWindow() || !chooser->isVisible()) {
    error = QStringLiteral("Save As is not an embedded child chooser");
    return false;
  }
  auto *fileName = chooser->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
  if (!fileName) {
    error = QStringLiteral("Save As filename editor is unavailable");
    return false;
  }
  fileName->setText(QStringLiteral("question"));
  QTest::keyClick(fileName, Qt::Key_Question);
  if (fileName->text() != QStringLiteral("question?") || card->isVisible()) {
    error = QStringLiteral("Shortcuts consumed a question mark in the Save As filename");
    return false;
  }
  chooser->reject();
  if (editor.renderCurrentOutput() != restored || !editor.isVisible()) {
    error = QStringLiteral("Save As cancellation changed draft");
    return false;
  }
  QTest::keyClick(&editor, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
  chooser->selectFile(fixture.filePath(QStringLiteral("not-png.jpg")));
  QMetaObject::invokeMethod(chooser, "accepted", Qt::DirectConnection);
  QApplication::processEvents();
  if (!editor.isVisible() || editor.renderCurrentOutput() != restored ||
      QFile::exists(fixture.filePath(QStringLiteral("not-png.jpg")))) {
    error = QStringLiteral("Non-PNG Save As changed draft");
    return false;
  }
  chooser->selectFile(fixture.filePath(QStringLiteral("missing/fail.png")));
  QMetaObject::invokeMethod(chooser, "accepted", Qt::DirectConnection);
  if (!waitUntil([&] { return !editor.outputPending(); })) {
    error = QStringLiteral("Failed Save As completion did not arrive");
    return false;
  }
  if (!editor.isVisible() || editor.renderCurrentOutput() != restored) {
    error = QStringLiteral("Failed Save As closed or changed draft");
    return false;
  }
  chooser->hide();
  const QString existing = fixture.filePath(QStringLiteral("existing.png"));
  QFile existingFile(existing);
  if (!existingFile.open(QIODevice::WriteOnly) ||
      existingFile.write("existing PNG sentinel") != 21) {
    error = QStringLiteral("Could not write overwrite sentinel");
    return false;
  }
  existingFile.close();
  chooser->selectFile(existing);
  QMetaObject::invokeMethod(chooser, "accepted", Qt::DirectConnection);
  auto *overwrite = editor.findChild<QWidget *>(QStringLiteral("captureOverwrite"));
  if (!overwrite || overwrite->isWindow()) {
    error = QStringLiteral("Overwrite confirmation is not an embedded child");
    return false;
  }
  for (auto *button : overwrite->findChildren<QPushButton *>())
    if (button->text() == QStringLiteral("Cancel"))
      button->click();
  if (!existingFile.open(QIODevice::ReadOnly) ||
      existingFile.readAll() != "existing PNG sentinel" || editor.renderCurrentOutput() != restored) {
    error = QStringLiteral("Overwrite cancellation changed file or draft");
    return false;
  }
  existingFile.close();

  const auto future = QtConcurrent::run([layered] {
    return completeCapture(layered, OutputAction::Save, {}, OutputFeedback::None);
  });
  const OutputResult retained = future.result();
  if (!retained.completed || retained.recentId.isEmpty()) {
    error = QStringLiteral("Could not retain synthetic layered history: %1").arg(retained.error);
    return false;
  }
  QTest::keyClick(&editor, Qt::Key_H, Qt::ControlModifier);
  auto *recent = editor.findChild<QWidget *>(QStringLiteral("captureRecent"));
  auto *list = recent ? recent->findChild<QListWidget *>() : nullptr;
  auto *replace = recent ? recent->findChild<QCheckBox *>() : nullptr;
  QPushButton *open = nullptr;
  if (recent)
    for (auto *button : recent->findChildren<QPushButton *>())
      if (button->text() == QStringLiteral("Open selected"))
        open = button;
  if (!list || list->count() != 1 || !replace || !open || open->isEnabled()) {
    error = QStringLiteral("Recent capture list lacks safe draft replacement controls");
    return false;
  }
  replace->setChecked(true);
  open->click();
  if (editor.currentDocument().recentId != retained.recentId ||
      editor.currentDocument().annotations != layered.annotations) {
    error = QStringLiteral("Recent Open did not restore current layers");
    return false;
  }

  QTest::keyClick(&editor, Qt::Key_H, Qt::ControlModifier);
  recent = editor.findChild<QWidget *>(QStringLiteral("captureRecent"));
  for (auto *button : recent->findChildren<QPushButton *>())
    if (button->text() == QStringLiteral("Clear history"))
      button->click();
  QString historyError;
  if (!recentCaptures(historyError).isEmpty() || !historyError.isEmpty() ||
      editor.currentDocument().annotations != layered.annotations || !QFile::exists(retained.exportPath)) {
    error = QStringLiteral("Clear history changed draft or durable export");
    return false;
  }
  QTest::keyClick(&editor, Qt::Key_H, Qt::ControlModifier);
  QTest::keyClick(&editor, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
  const QString saved = fixture.filePath(QStringLiteral("explicit.png"));
  chooser->selectFile(saved);
  QMetaObject::invokeMethod(chooser, "accepted", Qt::DirectConnection);
  if (!waitUntil([&] { return !editor.outputPending(); }) || editor.isVisible() || !QFile::exists(saved)) {
    error = QStringLiteral("Asynchronous Save As did not finish and close");
    return false;
  }

  editor.waitForSnapshot();
  if (QFile::exists(temporarySnapshotPath())) {
    error = QStringLiteral("Completed output retained its working snapshot");
    return false;
  }

  CaptureEditor closing(syntheticCapture(), CaptureEditor::CaptureMode::File);
  showEditor(closing);
  QTest::keyClick(&closing, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
  auto *closingChooser = closing.findChild<QFileDialog *>();
  closingChooser->selectFile(fixture.filePath(QStringLiteral("closed.png")));
  QMetaObject::invokeMethod(closingChooser, "accepted", Qt::DirectConnection);
  QTest::keyClick(closingChooser, Qt::Key_Escape);
  QThreadPool::globalInstance()->waitForDone();
  QApplication::processEvents();
  if (closing.isVisible()) {
    error = QStringLiteral("Async completion resurrected Escape-closed editor");
    return false;
  }

  CaptureEditor opening(syntheticCapture(), CaptureEditor::CaptureMode::File);
  opening.setOutputFeedback(OutputFeedback::None);
  opening.resize(1000, 700);
  opening.show();
  QTest::qWait(20);
  // 640x480 image centers at y=110; Open follows Save in the existing toolbar.
  QTest::mouseClick(&opening, Qt::LeftButton, Qt::NoModifier, QPoint(842, 92));
  if (!waitUntil([&] { return !opening.isVisible(); }) ||
      !waitUntil([&] { return QFile::exists(fixture.filePath(QStringLiteral("viewer.log"))); })) {
    error = QStringLiteral("Asynchronous Open did not dispatch fake viewer");
    return false;
  }

  CaptureData windows = syntheticCapture();
  windows.windows.append({QRect(30, 30, 160, 120), QStringLiteral("1"), {}});
  CaptureEditor pointer(windows, CaptureEditor::CaptureMode::Window);
  showEditor(pointer);
  QEnterEvent enter(QPointF(70, 70), QPointF(70, 70), QPointF(70, 70));
  QApplication::sendEvent(&pointer, &enter);
  // Enter initializes hover without needing an intervening pointer move.
  const QImage hovered = pointer.grab().toImage();
  QEnterEvent outside(QPointF(400, 350), QPointF(400, 350), QPointF(400, 350));
  QApplication::sendEvent(&pointer, &outside);
  if (pointer.grab().toImage() == hovered) {
    error = QStringLiteral("Pointer enter did not initialize window hover");
    return false;
  }
  pointer.close();

  qputenv("NIRISNAP_EDITOR_TEST_OCR", fixture.filePath("ocr-started").toUtf8());
  qputenv("NIRISNAP_EDITOR_TEST_COPY", fixture.filePath("clipboard-touched").toUtf8());
  for (const QString &command : {QStringLiteral("tesseract"), QStringLiteral("wl-copy")}) {
    QFile stub(fixture.filePath(command));
    const QByteArray body = command == QStringLiteral("tesseract")
        ? QByteArray("#!/bin/sh\n: > \"$NIRISNAP_EDITOR_TEST_OCR\"\n/bin/sleep 0.2\nprintf 'private synthetic text\\n'\n")
        : QByteArray("#!/bin/sh\n: > \"$NIRISNAP_EDITOR_TEST_COPY\"\nexit 1\n");
    if (!stub.open(QIODevice::WriteOnly) || stub.write(body) != body.size() ||
        !stub.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)) {
      error = QStringLiteral("Could not create delayed OCR fixture");
      return false;
    }
  }
  {
    CaptureEditor ocr(syntheticCapture(), CaptureEditor::CaptureMode::File);
    showEditor(ocr);
    QTest::keyClick(&ocr, Qt::Key_O);
    QTest::mousePress(&ocr, Qt::LeftButton, Qt::NoModifier, QPoint(180, 150));
    QTest::mouseMove(&ocr, QPoint(280, 240), 20);
    QTest::mouseRelease(&ocr, Qt::LeftButton, Qt::NoModifier, QPoint(280, 240));
    if (!waitUntil([&] { return QFile::exists(fixture.filePath("ocr-started")); })) {
      error = QStringLiteral("Delayed OCR did not start");
      return false;
    }
    QTest::keyClick(&ocr, Qt::Key_Escape);
    QThreadPool::globalInstance()->waitForDone();
    QTest::qWait(20);
    if (ocr.isVisible() || QFile::exists(fixture.filePath("clipboard-touched"))) {
      error = QStringLiteral("Closed editor published late OCR results");
      return false;
    }
  }
  return true;
}
