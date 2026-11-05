/** @fileoverview Isolated entry point for output/editor/preview workflow checks. */
#include "capture.hpp"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>

bool runOutputSmoke(QString &error);
bool runEditorWorkflowSmoke(QString &error);
bool runPinWorkflowSmoke(QString &error);

int main(int argc, char **argv) {
  // Detached output children must never recursively execute the suite.
  if (argc > 1) {
    const QString mode = QString::fromLocal8Bit(argv[1]);
    if (mode == QStringLiteral("--pin") || mode == QStringLiteral("--preview") ||
        mode == QStringLiteral("--notify-capture") || mode == QStringLiteral("--file") ||
        mode == QStringLiteral("--recent")) {
      const QString outputLog = qEnvironmentVariable("NIRISNAP_OUTPUT_LOG");
      if (!outputLog.isEmpty()) {
        QFile file(outputLog);
        QByteArray arguments;
        for (int index = 1; index < argc; ++index)
          arguments += QByteArray(argv[index]) + '\n';
        if (!file.open(QIODevice::WriteOnly | QIODevice::Append) ||
            file.write(arguments) != arguments.size())
          return 99;
      }
      const QString record = qEnvironmentVariable("NIRISNAP_WORKFLOW_LAUNCH_LOG");
      if (!record.isEmpty()) {
        QJsonArray arguments;
        for (int index = 1; index < argc; ++index)
          arguments.append(QString::fromLocal8Bit(argv[index]));
        QFile file(record);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Append))
          return 99;
        file.write(QJsonDocument(arguments).toJson(QJsonDocument::Compact) + '\n');
      }
      return 0;
    }
  }
  QTemporaryDir state;
  if (!state.isValid())
    return 1;
  for (const auto *name : {"XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
                           "XDG_STATE_HOME", "XDG_CACHE_HOME"}) {
    const QString path = state.filePath(QString::fromLatin1(name));
    if (!QDir().mkpath(path) ||
        !QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
      return 2;
    qputenv(name, path.toUtf8());
  }
  qunsetenv("NIRISNAP_SMOKE_NATIVE_STABLE_ID");
  qunsetenv("NIRISNAP_SMOKE_COPY");
  qputenv("QT_QPA_PLATFORMTHEME", "generic");
  qputenv("QT_STYLE_OVERRIDE", "Fusion");
  qputenv("QT_FORCE_STDERR_LOGGING", "1");
  QApplication application(argc, argv);
  application.setApplicationName(QStringLiteral("nirisnap"));
  application.setOrganizationName(QStringLiteral("Nirisnap"));
  application.setQuitOnLastWindowClosed(false);
  if (!loadCaptureFonts())
    return 3;
  QString error;
  if (!runOutputSmoke(error)) {
    qCritical().noquote() << "Output workflow:" << error;
    return 10;
  }
  if (!runEditorWorkflowSmoke(error)) {
    qCritical().noquote() << "Editor workflow:" << error;
    return 11;
  }
  if (!runPinWorkflowSmoke(error)) {
    qCritical().noquote() << "Pin workflow:" << error;
    return 12;
  }
  qInfo("Output, editor and preview workflow checks passed");
  return 0;
}
