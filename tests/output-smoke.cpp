#include "output-smoke.hpp"
#include "output.hpp"
#include "pin-file.hpp"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSettings>
#include <QThread>
#include <functional>
#include <unistd.h>

namespace {
struct Environment {
  QList<QPair<QByteArray,QByteArray>> saved;
  void set(const QByteArray &key, const QByteArray &value) {
    saved.append({key,qgetenv(key.constData())}); qputenv(key.constData(),value);
  }
  ~Environment() {
    for (auto it = saved.crbegin(); it != saved.crend(); ++it)
      if (it->second.isNull()) qunsetenv(it->first.constData());
      else qputenv(it->first.constData(),it->second);
  }
};
bool writeFile(const QString &path, const QByteArray &bytes, bool executable = false) {
  QFile f(path);
  return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() &&
      f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                       (executable ? QFileDevice::ExeOwner : QFileDevice::Permissions{}));
}
QByteArray readFile(const QString &path) {
  QFile f(path); if (!f.open(QIODevice::ReadOnly)) return {}; return f.readAll();
}
bool waitForLog(const QString &path, const QByteArray &text) {
  for (int i=0;i<200;++i) {
    if (readFile(path).contains(text)) return true;
    QThread::msleep(5);
  }
  return false;
}
}

bool runOutputSmoke(QString &error) {
  QTemporaryDir root;
  auto check = [&](bool ok, const QString &message) {
    if (!ok) error = message;
    return ok;
  };
  if (!check(root.isValid(),"temporary directory")) return false;
  Environment env;
  env.set("XDG_CONFIG_HOME", (root.path()+"/config").toUtf8());
  env.set("XDG_DATA_HOME", (root.path()+"/data").toUtf8());
  env.set("XDG_RUNTIME_DIR", root.path().toUtf8());
  const QString bin = root.path()+"/bin";
  QDir().mkpath(bin);
  const QString log = root.path()+"/command-log";
  env.set("PATH",bin.toUtf8());
  env.set("NIRISNAP_OUTPUT_LOG",log.toUtf8());
  env.set("NIRISNAP_FAKE_CLIPBOARD",(root.path()+"/clipboard.png").toUtf8());
  env.set("NIRISNAP_SCREENSHOT_DIR",(root.path()+"/screenshots").toUtf8());
  env.set("QT_WAYLAND_SHELL_INTEGRATION","layer-shell");
  const QByteArray logger = "#!/bin/sh\nprintf '%s\\n' \"$0\" \"$@\" >> \"$NIRISNAP_OUTPUT_LOG\"\n";
  if (!writeFile(bin+"/wl-copy",logger+"/bin/cat >\"$NIRISNAP_FAKE_CLIPBOARD\"\nexit \"${NIRISNAP_COPY_EXIT:-0}\"\n",true) ||
      !writeFile(bin+"/wl-paste",logger+"/bin/cat \"$NIRISNAP_FAKE_CLIPBOARD\"\n",true) ||
      !writeFile(bin+"/notify-send",logger+"printf '%s' \"$NIRISNAP_NOTIFY_ACTION\"\n",true) ||
      !writeFile(bin+"/xdg-open",logger+"printf 'shell=%s\\n' \"${QT_WAYLAND_SHELL_INTEGRATION-unset}\" >> \"$NIRISNAP_OUTPUT_LOG\"\n",true)) {
    error = "fake commands"; return false;
  }
  if (!check(captureAutosaveEnabled() && captureHistoryEnabled(),"settings default true")) return false;
  QSettings settings(captureSettingsPath(),QSettings::IniFormat);
  settings.setValue("output/autosave",false); settings.sync();
  CaptureDocument d;
  d.capture.source = QImage(20,20,QImage::Format_ARGB32);
  d.capture.source.fill(Qt::red);
  d.capture.previewSize = QSize(10,10);
  d.capture.monitor.name = "not persisted";
  d.capture.windows.append({QRect(0,0,5,5),"private-id","private-title"});
  d.selection = QRectF(2.25,2.25,5,5);
  Annotation line; line.kind = Annotation::Kind::Line; line.start = {1,1};
  line.end = {4,4}; line.color = Qt::blue; line.text = "editable";
  line.points = {{1,1},{2,2}}; line.redactionSeed = 0xffffffffu;
  d.annotations = {line};
  const QString path = root.path()+"/export ; literal.png";
  auto result = completeCapture(d,OutputAction::Save,path,OutputFeedback::None);
  if (!check(result.completed && !result.recentId.isEmpty() && result.warning.isEmpty(),
             "save/history: "+result.error+result.warning)) return false;
  const QString history = root.path()+"/data/nirisnap/history";
  const QString recordPath = history+"/"+result.recentId+".json";
  const QByteArray originalRecord = readFile(recordPath);
  if (!check(!originalRecord.contains("private-title") && !originalRecord.contains("private-id") &&
      !originalRecord.contains("not persisted") &&
      (QFileInfo(recordPath).permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther)) == 0 &&
      (QFileInfo(history).permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther)) == 0,
      "private history metadata and permissions")) return false;
  CaptureDocument restored; RecentCapture recent;
  if (!loadRecentCapture(result.recentId,restored,recent,error)) return false;
  if (!check(restored.capture.source.pixelColor(0,0).alpha() == 0 &&
      restored.capture.source.pixelColor(5,5) == QColor(Qt::red) &&
      restored.selection == d.selection && restored.annotations == d.annotations &&
      restored.capture.windows.isEmpty() && restored.capture.monitor.name.isEmpty() &&
      renderCapture(restored.capture,restored.selection,restored.annotations,restored.background) ==
      renderCapture(d.capture,d.selection,d.annotations,d.background),
      "roundtrip, outside-selection mask, fractional crop equivalence")) return false;
  // Scale is document geometry, not monitor identity; mismatched density must roundtrip too.
  d.capture.monitor.scale = 1.5;
  result = completeCapture(d,OutputAction::Save,path,OutputFeedback::None);
  if (!loadRecentCapture(result.recentId,restored,recent,error) ||
      !check(restored.capture.monitor.scale == 1.5 &&
      renderCapture(restored.capture,restored.selection,restored.annotations,restored.background) ==
      renderCapture(d.capture,d.selection,d.annotations,d.background),"high DPI density roundtrip")) return false;
  CaptureDocument dense = d;
  dense.capture.monitor.scale = 5;
  const auto denseResult = completeCapture(dense,OutputAction::Save,root.path()+"/dense.png",OutputFeedback::None);
  CaptureDocument denseRestored; RecentCapture denseRecent;
  if (!loadRecentCapture(denseResult.recentId,denseRestored,denseRecent,error) ||
      !check(denseRestored.capture.monitor.scale == 1 && denseRestored.annotations.isEmpty() &&
             denseRestored.capture.source == QImage(denseResult.exportPath),
             "unusual trusted densities flatten instead of storing unsafe metadata")) return false;
  d.capture.monitor.scale = 1;
  const QString id = result.recentId;
  const auto created = recent.createdUtc;
  const int beforeReplace = recentCaptures(error).size();
  d.recentId = id;
  result = completeCapture(d,OutputAction::Save,path,OutputFeedback::None);
  if (!loadRecentCapture(id,restored,recent,error) ||
      !check(result.recentId == id && recent.createdUtc > created && recentCaptures(error).size() == beforeReplace,
             "same ID refresh, not duplicate")) return false;
  d.recentId.clear();
  Annotation redact; redact.kind = Annotation::Kind::Redaction; redact.start = {0,0};
  redact.end = {5,5}; redact.color = Qt::black; redact.redactionStyle = RedactionStyle::Solid;
  d.annotations = {redact}; d.background = BackgroundStyle::Lagoon;
  result = completeCapture(d,OutputAction::Save,root.path()+"/redacted.png",OutputFeedback::None);
  if (!loadRecentCapture(result.recentId,restored,recent,error) ||
      !check(restored.annotations.isEmpty() && restored.background == BackgroundStyle::None &&
      restored.selection == QRectF(QPointF(),restored.capture.source.size()) &&
      restored.capture.source == QImage(result.exportPath),"redaction flatten includes final background")) return false;
  d.annotations.clear(); d.background = BackgroundStyle::None;
  for (int i=0;i<6;++i) {
    result = completeCapture(d,OutputAction::Save,root.path()+QString("/saved-%1.png").arg(i),OutputFeedback::None);
    if (!check(result.completed && result.warning.isEmpty(),"retention save")) return false;
  }
  auto records = recentCaptures(error);
  if (!check(records.size() == 5 && !QFileInfo::exists(recordPath) && QFileInfo::exists(path),
             "five entry retention never deletes durable exports")) return false;
  if (!check(!validRecentCaptureId("../escape") && !validRecentCaptureId(QString(32,'A')) &&
      !loadRecentCapture("../escape",restored,recent,error),"ID validation")) return false;
  const QString testId(32,'a'); const QString testPath = history+"/"+testId+".json";
  if (!check(QFile::link(path,testPath) && !loadRecentCapture(testId,restored,recent,error),
             "record symlink rejection")) return false;
  QFile::remove(testPath);
  QJsonObject object = QJsonDocument::fromJson(originalRecord).object(); object["id"] = testId;
  auto reject = [&](const std::function<void(QJsonObject &)> &mutate, const QString &name) {
    auto bad = object; mutate(bad);
    return writeFile(testPath,QJsonDocument(bad).toJson()) &&
      check(!loadRecentCapture(testId,restored,recent,error),name);
  };
  if (!reject([](auto &o){o["schema"]=2;},"unsupported schema") ||
      !reject([](auto &o){o["background"]=0.5;},"fractional enum") ||
      !reject([](auto &o){o["scale"]=-1;},"invalid scale") ||
      !reject([](auto &o){o["scale"]=4.25;},"metadata scale above four") ||
      !reject([](auto &o){o["preview"]=QJsonArray{1,1};o["selection"]=QJsonArray{0,0,1,1};},"metadata density above four") ||
      !reject([](auto &o){o["selection"]=QJsonArray{0,0,-1,5};},"invalid selection") ||
      !reject([](auto &o){o["preview"]=QJsonArray{16384,16384};},"pixel limit") ||
      !reject([](auto &o){o["png"]="not base64!";},"malformed png") ||
      !reject([](auto &o){QJsonArray a; for(int i=0;i<4097;++i)a.append(QJsonObject{});o["annotations"]=a;},"annotation limit")) return false;
  QFile::remove(testPath);
  if (!writeFile(testPath,"not JSON") || !check(!loadRecentCapture(testId,restored,recent,error),"malformed JSON")) return false;
  QFile sparse(testPath);
  if (!sparse.open(QIODevice::WriteOnly) || !sparse.resize(128*1024*1024+1)) { error = "sparse size test"; return false; }
  sparse.close();
  if (!check(!loadRecentCapture(testId,restored,recent,error),"encoded record size limit")) return false;
  QFile::remove(testPath);
  CaptureDocument invalid = d; invalid.selection.setWidth(-1);
  CaptureDocument excessive = d; excessive.capture.previewSize = QSize(1,1);
  excessive.selection = QRectF(0,0,1,1); excessive.background = BackgroundStyle::Aurora;
  excessive.capture.source = QImage(4096,4096,QImage::Format_ARGB32); excessive.capture.source.fill(Qt::red);
  if (!check(!completeCapture(excessive,OutputAction::Save,root.path()+"/huge.png",OutputFeedback::None).completed,
             "render allocation bounded before background expansion")) return false;
  if (!check(!completeCapture(invalid,OutputAction::Save,root.path()+"/invalid.png",OutputFeedback::None).completed &&
      !completeCapture(d,OutputAction::Save,"relative.png",OutputFeedback::None).completed &&
      !completeCapture(d,OutputAction::Save,root.path()+"/wrong.jpg",OutputFeedback::None).completed,
      "invalid output inputs")) return false;
  settings.setValue("history/enabled",false); settings.sync();
  result = completeCapture(d,OutputAction::Save,root.path()+"/no-history.png",OutputFeedback::None);
  if (!check(result.completed && result.recentId.isEmpty(),"history disabled setting")) return false;
  settings.setValue("history/enabled",true); settings.sync();
  // Fake clipboard only; CopyOnly must not persist even with autosave/history enabled.
  settings.setValue("output/autosave",true); settings.sync();
  const int count = recentCaptures(error).size();
  result = completeCapture(d,OutputAction::CopyOnly,{},OutputFeedback::None);
  if (!check(result.completed && result.copied && result.exportPath.isEmpty() && result.recentId.isEmpty() &&
      recentCaptures(error).size() == count,"CopyOnly persistence bypass")) return false;
  if (!check(waitForLog(log,"Screenshot copied to clipboard"),"copy-only plain notification")) return false;
  env.set("NIRISNAP_COPY_EXIT","1");
  const QString partial = root.path()+"/partial.png";
  result = completeCapture(d,OutputAction::Both,partial,OutputFeedback::None);
  if (!check(!result.completed && !result.error.isEmpty() && result.exportPath == partial &&
      QFileInfo::exists(partial),"clipboard failure preserves successful export")) return false;
  env.set("NIRISNAP_COPY_EXIT","0");
  if (!clearRecentCaptures(error) || !check(QFileInfo::exists(partial) && recentCaptures(error).isEmpty(),"clear preserves exports")) return false;
  // A symlinked history directory fails closed, but the explicit PNG remains successful.
  const QString blocked = root.path()+"/blocked"; QDir().mkpath(blocked);
  if (!QDir().rmdir(history) || !QFile::link(blocked,history)) { error = "history symlink setup"; return false; }
  result = completeCapture(d,OutputAction::Save,root.path()+"/history-failure.png",OutputFeedback::None);
  if (!check(result.completed && !result.warning.isEmpty() && result.recentId.isEmpty(),"history failure is warning")) return false;
  QFile::remove(history); QDir().mkpath(history);
  QFile::remove(log);
  if (!openCaptureFile(path,error) || !waitForLog(log,"shell=unset") ||
      !revealCaptureFile(path,error) || !waitForLog(log,root.path().toUtf8())) return false;
  if (!check(waitForLog(log,path.toUtf8()+"\n") && readFile(log).contains("shell=unset"),
             "xdg-open fixed literal argv and sanitized shell environment")) return false;
  env.set("NIRISNAP_NOTIFY_ACTION","open\n"); QFile::remove(log);
  if (!check(runCaptureNotification(path,{}) == 0 && waitForLog(log,"shell=unset") &&
      readFile(log).contains("--expire-time\n7000\n--wait\n--action=open=Open\n--action=edit=Edit\n--icon\n"+path.toUtf8()+"\nScreenshot saved\n"),
      "notification action argv and open dispatch")) return false;
  env.set("NIRISNAP_NOTIFY_ACTION",QByteArray(1024,'x'));
  if (!check(runCaptureNotification(path,{}) == 1,"bounded notification action output")) return false;
  env.set("NIRISNAP_NOTIFY_ACTION","open; echo unsafe\n");
  if (!check(runCaptureNotification(path,{}) == 1 && runCaptureNotification({}, {}) == 1 &&
      runCaptureNotification(path,"../bad") == 1,"exact action and helper input validation")) return false;
  QFile::remove(log); env.set("NIRISNAP_NOTIFY_ACTION","edit\n");
  if (!check(runCaptureNotification(path,QString(32,'b'),"monitor ; literal") == 0 &&
      waitForLog(log,"--file\n"+path.toUtf8()+"\n--handoff-monitor\nmonitor ; literal\n"),
      "pruned recent edit falls back to file, fixed argv")) return false;
  settings.setValue("output/autosave",false); settings.sync(); QFile::remove(log);
  result = completeCapture(d,OutputAction::Copy,{},OutputFeedback::Preview);
  if (!check(result.completed && result.exportPath.isEmpty() && !result.recentId.isEmpty() &&
      waitForLog(log,"--preview\n"),"autosave off preview dispatch")) return false;
  const auto args = readFile(log).split('\n');
  const int index = args.indexOf("--preview");
  if (!check(index >= 0 && args.size()>index+1 && QFileInfo::exists(QString::fromUtf8(args[index+1])) &&
      QImage(QString::fromUtf8(args[index+1])).size() == QSize(11,11),"preview owns full-resolution runtime PNG")) return false;
  const QString previewPath = QString::fromUtf8(args[index+1]);
  if (!check(runCaptureNotification(previewPath,{}) == 1,
             "runtime images are never exposed as notification icons")) return false;
  {
    PinSnapshotFile owner(previewPath);
    if (!check(owner.isLocked(),"runtime preview ownership lock")) return false;
  }
  if (!check(!QFileInfo::exists(previewPath),"expired preview removes its owned runtime PNG")) return false;
  QFile::remove(log);
  result = completeCapture(d,OutputAction::Copy,{},OutputFeedback::None);
  if (!check(result.completed && result.exportPath.isEmpty() &&
      waitForLog(log,"Screenshot copied to clipboard") && !readFile(log).contains("Screenshot saved"),
      "autosave-off plain feedback does not claim a saved export")) return false;
  QFile::remove(log);
  result = completeCapture(d,OutputAction::Pin,{},OutputFeedback::None);
  if (!check(result.completed && waitForLog(log,"--pin\n") && readFile(log).contains("--recent-id\n"+result.recentId.toUtf8()+"\n"),
             "explicit permanent pin argv")) return false;
  const auto pinArgs = readFile(log).split('\n'); const int pinIndex = pinArgs.indexOf("--pin");
  if (pinIndex >= 0 && pinArgs.size() > pinIndex+1) QFile::remove(QString::fromUtf8(pinArgs[pinIndex+1]));
  QFile::remove(log); env.set("NIRISNAP_NOTIFY_ACTION","edit\n");
  if (!check(runCaptureNotification(path,result.recentId,"monitor literal") == 0 &&
      waitForLog(log,"--recent\n"+result.recentId.toUtf8()+"\n--handoff-monitor\nmonitor literal\n"),
      "retained notification edit argv")) return false;
  QFile::remove(log);
  env.set("NIRISNAP_SCREENSHOT_DIR",QDir::current().relativeFilePath(root.path()+"/relative-shots").toUtf8());
  result = completeCapture(d,OutputAction::Save,{},OutputFeedback::Notification);
  if (!check(result.completed && result.exportPath.startsWith(root.path()+"/relative-shots/") &&
      waitForLog(log,"--notify-capture\n"+result.exportPath.toUtf8()+"\n"),
      "default durable naming and notification helper dispatch")) return false;
  QFile::remove(log);
  result = completeCapture(d,OutputAction::Open,root.path()+"/open-output.png",OutputFeedback::Preview);
  if (!check(result.completed && waitForLog(log,result.exportPath.toUtf8()) && !readFile(log).contains("--preview"),
             "Open has no additional preview")) return false;
  error.clear(); return true;
}
