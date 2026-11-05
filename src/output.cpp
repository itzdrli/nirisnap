/** Completed outputs and bounded, private, self-contained recent documents. */
#include "output.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
constexpr qint64 maxRecord = 128 * 1024 * 1024;
constexpr qint64 maxPixels = 32 * 1024 * 1024;
constexpr int maxAnnotations = 4096;
constexpr int maxPoints = 100000;
constexpr auto privateFile = QFileDevice::ReadOwner | QFileDevice::WriteOwner;

QString homePath(const char *variable, const QString &fallback) {
  const QString value = qEnvironmentVariable(variable);
  return !value.isEmpty() && QDir::isAbsolutePath(value) ? value : fallback;
}
QString historyPath(QString &error) {
  const QString base = homePath("XDG_DATA_HOME", QDir::homePath()+"/.local/share")+"/nirisnap";
  const QString path = base+"/history";
  if (!ensurePrivateDirectory(base) || !ensurePrivateDirectory(path)) {
    error = QStringLiteral("Could not secure capture history directory");
    return {};
  }
  return path;
}
bool finite(qreal value) { return std::isfinite(value) && std::abs(value) <= 1000000; }
bool pointOk(QPointF p) { return finite(p.x()) && finite(p.y()); }
bool sizeOk(QSize size) {
  return size.width() > 0 && size.height() > 0 && size.width() <= 16384 &&
      size.height() <= 16384 && qint64(size.width()) * size.height() <= maxPixels;
}
bool historyDensityAllowed(const CaptureDocument &d) {
  const QSize pixels = d.capture.source.size();
  const QSize logical = d.capture.previewSize;
  return d.capture.monitor.scale >= 1 && d.capture.monitor.scale <= 4 &&
      pixels.width() >= logical.width() && pixels.height() >= logical.height() &&
      qint64(pixels.width()) <= qint64(logical.width()) * 4 &&
      qint64(pixels.height()) <= qint64(logical.height()) * 4;
}
bool documentOk(const CaptureDocument &d) {
  if (!sizeOk(d.capture.source.size()) || !sizeOk(d.capture.previewSize) ||
      !pointOk(d.selection.topLeft()) || !finite(d.selection.width()) ||
      !finite(d.selection.height()) || d.selection.width() <= 0 || d.selection.height() <= 0 ||
      !QRectF(QPointF(), d.capture.previewSize).contains(d.selection) ||
      !finite(d.capture.monitor.scale) || d.capture.monitor.scale <= 0 || d.capture.monitor.scale > 16 ||
      int(d.background) < 0 || int(d.background) > int(BackgroundStyle::Violet) ||
      d.annotations.size() > maxAnnotations ||
      (!d.recentId.isEmpty() && !validRecentCaptureId(d.recentId))) return false;
  const qreal scaleX = d.capture.monitor.scale > 1 ? d.capture.monitor.scale :
      qreal(d.capture.source.width()) / d.capture.previewSize.width();
  const qreal scaleY = d.capture.monitor.scale > 1 ? d.capture.monitor.scale :
      qreal(d.capture.source.height()) / d.capture.previewSize.height();
  const QRect crop = capturePixelSelection(d.capture,d.selection);
  const qreal margin = d.background == BackgroundStyle::None ? 0 : 2*kCaptureBackgroundMargin;
  const qreal width = std::max(qreal(crop.width()),std::ceil(d.selection.width()*scaleX)) + std::ceil(margin*scaleX);
  const qreal height = std::max(qreal(crop.height()),std::ceil(d.selection.height()*scaleY)) + std::ceil(margin*scaleY);
  if (width > 16384 || height > 16384 || width*height > maxPixels) return false;
  qsizetype points = 0;
  for (const Annotation &a : d.annotations) {
    points += a.points.size();
    if (int(a.kind) < 0 || int(a.kind) > int(Annotation::Kind::Spotlight) ||
        !pointOk(a.start) || !pointOk(a.end) || !a.color.isValid() ||
        !finite(a.size) || a.size <= 0 || a.size > 10000 ||
        !finite(a.magnification) || a.magnification < 1 || a.magnification > 100 ||
        a.number < 0 || a.number > 1000000 || a.text.size() > 65536 || points > maxPoints ||
        int(a.redactionStyle) < 0 || int(a.redactionStyle) > 1 ||
        int(a.spotlightShape) < 0 || int(a.spotlightShape) > 2) return false;
    for (QPointF p : a.points) if (!pointOk(p)) return false;
  }
  return true;
}
QJsonArray point(QPointF p) { return {p.x(), p.y()}; }
bool number(const QJsonValue &v, double &out) {
  if (!v.isDouble()) return false;
  out = v.toDouble(); return finite(out);
}
bool integer(const QJsonValue &v, int &out, int low, int high) {
  double n;
  if (!number(v, n) || n < low || n > high || std::floor(n) != n) return false;
  out = int(n); return true;
}
bool readPoint(const QJsonValue &v, QPointF &p) {
  const auto a = v.toArray(); double x, y;
  if (!v.isArray() || a.size() != 2 || !number(a[0], x) || !number(a[1], y)) return false;
  p = QPointF(x,y); return true;
}
bool writeAtomic(const QString &path, const QByteArray &bytes, QString &error) {
  if (bytes.isEmpty()) { error = "Could not encode capture"; return false; }
  if (QFileInfo(path).isSymLink()) { error = "Refusing symbolic-link destination"; return false; }
  QSaveFile file(path);
  file.setDirectWriteFallback(false);
  if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(privateFile) ||
      file.write(bytes) != bytes.size() || !file.commit()) {
    error = "Could not atomically save capture: "+file.errorString(); return false;
  }
  return true;
}
QString defaultExportPath(QString &error) {
  QString directory = qEnvironmentVariable("NIRISNAP_SCREENSHOT_DIR");
  if (directory.isEmpty()) directory = QDir(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).filePath("Screenshots");
  directory = QDir(directory).absolutePath();
  if (!QDir().mkpath(directory)) {
    error = "Could not create screenshot directory"; return {};
  }
  // A unique suffix avoids implicit overwrites by concurrent output workers.
  return QDir(directory).filePath("screenshot-"+
      QDateTime::currentDateTime().toString("yyyy-MM-dd_HH-mm-ss")+"-"+
      QUuid::createUuid().toString(QUuid::Id128)+".png");
}
QByteArray pngBytes(const QImage &image) {
  QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly);
  if (!image.save(&buffer, "PNG")) return {};
  return bytes;
}
QJsonObject encodeDocument(const CaptureDocument &d, const QImage &rendered,
                           const QString &id, const QString &exportPath) {
  const bool flattened = !historyDensityAllowed(d) || std::any_of(d.annotations.begin(), d.annotations.end(),
      [](const Annotation &a) { return a.kind == Annotation::Kind::Redaction; });
  QImage source;
  QSize preview;
  QRectF selection;
  QJsonArray annotations;
  if (flattened) {
    source = rendered; preview = source.size(); selection = QRectF(QPointF(), preview);
  } else {
    // Preserve pixel density and the outward-rounded fractional crop, never its surroundings.
    source = QImage(d.capture.source.size(), QImage::Format_ARGB32_Premultiplied);
    source.fill(Qt::transparent);
    const QRect crop = capturePixelSelection(d.capture, d.selection);
    QPainter painter(&source);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawImage(crop, d.capture.source, crop);
    painter.end();
    preview = d.capture.previewSize; selection = d.selection;
    for (const Annotation &a : d.annotations) {
      QJsonArray points; for (QPointF p : a.points) points.append(point(p));
      annotations.append(QJsonObject{{"kind", int(a.kind)}, {"start", point(a.start)},
        {"end", point(a.end)}, {"text", a.text}, {"color", a.color.name(QColor::HexArgb)},
        {"size", a.size}, {"number", a.number}, {"points", points},
        {"redactionStyle", int(a.redactionStyle)}, {"magnification", a.magnification},
        {"spotlightShape", int(a.spotlightShape)}, {"redactionSeed", double(a.redactionSeed)}});
    }
  }
  return {{"schema", 1}, {"id", id},
    {"createdUtc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
    {"exportPath", exportPath}, {"png", QString::fromLatin1(pngBytes(source).toBase64())},
    {"preview", QJsonArray{preview.width(), preview.height()}},
    {"scale", flattened ? 1.0 : d.capture.monitor.scale},
    {"selection", QJsonArray{selection.x(), selection.y(), selection.width(), selection.height()}},
    {"background", flattened ? 0 : int(d.background)}, {"annotations", annotations}};
}
bool decodeDocument(const QJsonObject &o, const QString &id, CaptureDocument &d,
                    RecentCapture &r) {
  int schema, background;
  if (!integer(o["schema"], schema, 1, 1) || o["id"].toString() != id ||
      !o["createdUtc"].isString() || !o["exportPath"].isString() ||
      !o["png"].isString() || !o["annotations"].isArray() ||
      !integer(o["background"], background, 0, 4)) return false;
  r = {id, QDateTime::fromString(o["createdUtc"].toString(), Qt::ISODateWithMs), o["exportPath"].toString()};
  if (!r.createdUtc.isValid() || (!r.exportPath.isEmpty() &&
      (!QDir::isAbsolutePath(r.exportPath) || !r.exportPath.endsWith(".png", Qt::CaseInsensitive)))) return false;
  double scale;
  if (!number(o["scale"],scale) || scale < 1 || scale > 4) return false;
  const auto preview = o["preview"].toArray();
  const auto selection = o["selection"].toArray(); int w,h; double x,y,sw,sh;
  if (preview.size() != 2 || !integer(preview[0],w,1,16384) || !integer(preview[1],h,1,16384) ||
      selection.size() != 4 || !number(selection[0],x) || !number(selection[1],y) ||
      !number(selection[2],sw) || !number(selection[3],sh)) return false;
  const auto decoded = QByteArray::fromBase64Encoding(o["png"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
  if (!decoded || decoded.decoded.isEmpty()) return false;
  QByteArray png = decoded.decoded;
  QBuffer buffer(&png); buffer.open(QIODevice::ReadOnly);
  QImageReader reader(&buffer, "PNG");
  if (!sizeOk(reader.size())) return false;
  d = {}; d.capture.source = reader.read(); d.capture.previewSize = QSize(w,h);
  d.capture.monitor.scale = scale;
  d.selection = QRectF(x,y,sw,sh); d.background = BackgroundStyle(background); d.recentId = id;
  const auto annotations = o["annotations"].toArray();
  if (annotations.size() > maxAnnotations) return false;
  qsizetype pointCount = 0;
  for (const auto &value : annotations) {
    if (!value.isObject()) return false;
    const auto a = value.toObject(); Annotation layer; int kind, style, shape, count;
    double size, magnification;
    if (!integer(a["kind"],kind,0,8) || kind == int(Annotation::Kind::Redaction) ||
        !readPoint(a["start"],layer.start) || !readPoint(a["end"],layer.end) ||
        !a["text"].isString() || !a["color"].isString() || !a["points"].isArray() ||
        !number(a["size"],size) || !number(a["magnification"],magnification) ||
        !integer(a["number"],count,0,1000000) || !integer(a["redactionStyle"],style,0,1) ||
        !integer(a["spotlightShape"],shape,0,2)) return false;
    const auto seed = a["redactionSeed"];
    if (!seed.isDouble() || seed.toDouble() < 0 || seed.toDouble() > 4294967295.0 ||
        std::floor(seed.toDouble()) != seed.toDouble()) return false;
    layer.kind = Annotation::Kind(kind); layer.text = a["text"].toString();
    layer.color = QColor(a["color"].toString()); layer.size = size; layer.number = count;
    layer.magnification = magnification; layer.redactionStyle = RedactionStyle(style);
    layer.spotlightShape = SpotlightShape(shape); layer.redactionSeed = quint32(seed.toDouble());
    const auto points = a["points"].toArray(); pointCount += points.size();
    if (pointCount > maxPoints) return false;
    for (const auto &p : points) { QPointF point; if (!readPoint(p,point)) return false; layer.points.append(point); }
    d.annotations.append(layer);
  }
  return documentOk(d) && historyDensityAllowed(d);
}
bool readRecord(const QString &path, const QString &id, CaptureDocument &d,
                RecentCapture &r, QString &error) {
  const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  struct stat st{};
  if (fd < 0) { error = "Could not open private capture record"; return false; }
  if (::fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid() ||
      (st.st_mode & 0077) || st.st_size <= 0 || st.st_size > maxRecord) {
    ::close(fd); error = "Unsafe or oversized capture record"; return false;
  }
  QFile file;
  if (!file.open(fd,QIODevice::ReadOnly,QFileDevice::AutoCloseHandle)) {
    ::close(fd); error = "Could not read capture record"; return false;
  }
  const QByteArray bytes = file.read(maxRecord+1);
  QJsonParseError parse;
  const auto json = QJsonDocument::fromJson(bytes,&parse);
  if (bytes.size() > maxRecord || parse.error != QJsonParseError::NoError ||
      !json.isObject() || !decodeDocument(json.object(),id,d,r)) {
    error = "Malformed or unsupported capture record"; return false;
  }
  return true;
}
QVector<RecentCapture> listRecords(const QString &path, QString &error) {
  QVector<RecentCapture> result;
  for (const QString &name : QDir(path).entryList({"*.json"}, QDir::Files | QDir::System)) {
    const QString id = name.chopped(5);
    if (!validRecentCaptureId(id)) continue;
    CaptureDocument d; RecentCapture r; QString failure;
    if (readRecord(path+"/"+name,id,d,r,failure)) result.append(r);
    else error = failure;
  }
  std::sort(result.begin(),result.end(),[](const auto &a,const auto &b) {
    return a.createdUtc == b.createdUtc ? a.id > b.id : a.createdUtc > b.createdUtc;
  });
  return result;
}
bool lockHistory(QLockFile &lock, QString &error) {
  if (!lock.tryLock(5000)) { error = "Capture history is busy"; return false; }
  return true;
}
QString retain(const CaptureDocument &d, const QImage &image, const QString &exportPath, QString &error) {
  const QString path = historyPath(error); if (path.isEmpty()) return {};
  QLockFile lock(path+"/.lock"); if (!lockHistory(lock,error)) return {};
  const QString id = d.recentId.isEmpty() ? QUuid::createUuid().toString(QUuid::Id128) : d.recentId;
  QJsonObject object = encodeDocument(d,image,id,exportPath);
  if (object["png"].toString().isEmpty()) {
    error = "Could not encode recent capture";
    return {};
  }
  QString ignored;
  const auto previous = listRecords(path,ignored);
  QDateTime timestamp = QDateTime::currentDateTimeUtc();
  if (!previous.isEmpty() && timestamp <= previous.first().createdUtc)
    timestamp = previous.first().createdUtc.addMSecs(1);
  object["createdUtc"] = timestamp.toString(Qt::ISODateWithMs);
  const QByteArray record = QJsonDocument(object).toJson(QJsonDocument::Compact);
  if (record.size() > maxRecord) { error = "Capture history record exceeds size limit"; return {}; }
  if (!writeAtomic(path+"/"+id+".json",record,error)) return {};
  const auto records = listRecords(path,ignored);
  for (qsizetype i = 5; i < records.size(); ++i)
    if (!QFile::remove(path+"/"+records[i].id+".json")) error = "Could not prune capture history";
  return id;
}
bool launch(const QString &program, const QStringList &args, QString &error, bool external = false) {
  QProcess process;
  process.setProgram(program); process.setArguments(args);
  if (external) {
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("QT_WAYLAND_SHELL_INTEGRATION"); process.setProcessEnvironment(env);
  }
  if (!process.startDetached()) { error = "Could not launch "+program; return false; }
  return true;
}
QStringList helperArgs(const QString &mode, const QString &path, const QString &id, const QString &monitor) {
  QStringList args{mode,path};
  if (!id.isEmpty()) args << "--recent-id" << id;
  if (!monitor.isEmpty()) args << "--handoff-monitor" << monitor;
  return args;
}
bool validFile(const QString &path, QString &error) {
  const QFileInfo info(path);
  if (!QDir::isAbsolutePath(path) || !info.isFile() || info.isSymLink() || !info.isReadable()) {
    error = "Capture file must be an existing absolute regular file"; return false;
  }
  return true;
}
} // namespace

QString captureSettingsPath() {
  return homePath("XDG_CONFIG_HOME", QDir::homePath()+"/.config")+"/nirisnap/config.ini";
}
bool captureAutosaveEnabled() { return QSettings(captureSettingsPath(),QSettings::IniFormat).value("output/autosave",true).toBool(); }
bool captureHistoryEnabled() { return QSettings(captureSettingsPath(),QSettings::IniFormat).value("history/enabled",true).toBool(); }
bool validRecentCaptureId(const QString &id) {
  if (id.size() != 32) return false;
  for (QChar c : id) if (!((c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f'))) return false;
  return true;
}
QVector<RecentCapture> recentCaptures(QString &error) {
  error.clear(); const QString path = historyPath(error); if (path.isEmpty()) return {};
  QLockFile lock(path+"/.lock"); if (!lockHistory(lock,error)) return {};
  auto records = listRecords(path,error); if (records.size() > 5) records.resize(5); return records;
}
bool loadRecentCapture(const QString &id, CaptureDocument &d, RecentCapture &r, QString &error) {
  error.clear();
  if (!validRecentCaptureId(id)) { error = "Invalid recent capture ID"; return false; }
  const QString path = historyPath(error); if (path.isEmpty()) return false;
  QLockFile lock(path+"/.lock"); if (!lockHistory(lock,error)) return false;
  CaptureDocument candidate; RecentCapture recent;
  if (!readRecord(path+"/"+id+".json",id,candidate,recent,error)) return false;
  d = std::move(candidate); r = std::move(recent); return true;
}
bool clearRecentCaptures(QString &error) {
  error.clear(); const QString path = historyPath(error); if (path.isEmpty()) return false;
  QLockFile lock(path+"/.lock"); if (!lockHistory(lock,error)) return false;
  for (const QString &name : QDir(path).entryList({"*.json"}, QDir::Files | QDir::System))
    if (validRecentCaptureId(name.chopped(5)) && !QFile::remove(path+"/"+name)) error = "Could not clear capture record";
  return error.isEmpty();
}
bool openCaptureFile(const QString &path, QString &error) {
  error.clear(); return validFile(path,error) && launch("xdg-open",{path},error,true);
}
bool revealCaptureFile(const QString &path, QString &error) {
  error.clear(); return validFile(path,error) && launch("xdg-open",{QFileInfo(path).absolutePath()},error,true);
}
OutputResult completeCapture(const CaptureDocument &input, OutputAction action,
                             const QString &saveAsPath, OutputFeedback feedback) {
  const CaptureDocument d = input;
  OutputResult result;
  if (int(action) < 0 || int(action) > int(OutputAction::Pin) ||
      int(feedback) < 0 || int(feedback) > int(OutputFeedback::None) || !documentOk(d)) {
    result.error = "Invalid capture document or output action"; return result;
  }
  if (!saveAsPath.isEmpty() && (!QDir::isAbsolutePath(saveAsPath) ||
      !saveAsPath.endsWith(".png",Qt::CaseInsensitive) || QFileInfo(saveAsPath).isSymLink())) {
    result.error = "Save As requires an absolute PNG destination"; return result;
  }
  const QImage image = renderCapture(d.capture,d.selection,d.annotations,d.background);
  if (!sizeOk(image.size())) { result.error = "Rendered capture is empty or exceeds limits"; return result; }
  const bool copyOnly = action == OutputAction::CopyOnly;
  const bool save = !copyOnly && (!saveAsPath.isEmpty() || action == OutputAction::Save ||
      action == OutputAction::Both || action == OutputAction::Open || captureAutosaveEnabled());
  const bool copy = copyOnly || action == OutputAction::Copy || action == OutputAction::Both;
  const QString runtime = pinnedSnapshotPath(1);
  if (runtime.isEmpty() || !saveTemporarySnapshot(image,runtime,result.error)) return result;
  QString displayPath = runtime;
  if (save) {
    if (!saveAsPath.isEmpty()) {
      const QByteArray bytes = pngBytes(image);
      if (!writeAtomic(saveAsPath,bytes,result.error)) { QFile::remove(runtime); return result; }
      result.exportPath = saveAsPath;
    } else {
      const QString target = defaultExportPath(result.error);
      const QByteArray bytes = pngBytes(image);
      if (target.isEmpty() || !writeAtomic(target,bytes,result.error)) {
        QFile::remove(runtime); return result;
      }
      result.exportPath = target;
    }
    displayPath = result.exportPath;
  }
  if (copy && !copyPngFileToClipboard(displayPath,result.error)) {
    QFile::remove(runtime); return result;
  }
  result.copied = copy;
  if (!copyOnly && captureHistoryEnabled()) result.recentId = retain(d,image,result.exportPath,result.warning);
  result.completed = true;
  if (copyOnly) {
    sendCaptureNotification(QStringLiteral("Screenshot copied to clipboard"));
    QFile::remove(runtime);
    return result;
  }
  QString failure;
  bool runtimeHandedOff = false;
  if (action == OutputAction::Open) {
    if (!openCaptureFile(displayPath,result.error)) result.completed = false;
  } else if (action == OutputAction::Pin || feedback == OutputFeedback::Preview) {
    const bool launched = launch(QCoreApplication::applicationFilePath(),
        helperArgs(action == OutputAction::Pin ? "--pin" : "--preview",displayPath,
                   result.recentId,d.capture.monitor.name),failure);
    runtimeHandedOff = launched && result.exportPath.isEmpty();
  } else if (feedback == OutputFeedback::Notification) {
    if (!result.exportPath.isEmpty())
      launch(QCoreApplication::applicationFilePath(),helperArgs("--notify-capture",displayPath,
             result.recentId,d.capture.monitor.name),failure);
    else sendCaptureNotification(copy ? "Screenshot copied to clipboard" : "Capture completed");
  } else if (feedback == OutputFeedback::None) {
    const QString message = copy
        ? (save ? "Screenshot saved and copied" : "Screenshot copied to clipboard")
        : "Screenshot saved";
    sendCaptureNotification(message, result.exportPath);
  }
  if (!failure.isEmpty()) {
    if (!result.warning.isEmpty()) result.warning += "; ";
    result.warning += failure;
  }
  if (!runtimeHandedOff) QFile::remove(runtime);
  return result;
}
int runCaptureNotification(const QString &exportPath, const QString &recentId, const QString &monitorName) {
  QString error;
  if (!validFile(exportPath,error) || (!recentId.isEmpty() && !validRecentCaptureId(recentId))) return 1;
  const QString runtime = secureRuntimeDirectory();
  if (!runtime.isEmpty() && QFileInfo(exportPath).canonicalFilePath().startsWith(runtime+"/")) return 1;
  QProcess process;
  QElapsedTimer timer; timer.start();
  process.start("notify-send", {"--app-name", "nirisnap", "--expire-time", "7000", "--wait", "--action=open=Open",
      "--action=edit=Edit", "--icon", exportPath, "Screenshot saved"});
  if (!process.waitForStarted(3000)) return 1;
  QByteArray action;
  qint64 diagnosticBytes = 0;
  do {
    process.waitForFinished(100);
    action += process.readAllStandardOutput();
    diagnosticBytes += process.readAllStandardError().size();
    if (timer.elapsed() >= 60000 || action.size() > 128 || diagnosticBytes > 65536) {
      process.kill(); process.waitForFinished(3000); return 1;
    }
  } while (process.state() != QProcess::NotRunning);
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) return 1;
  if (action == "open\n" || action == "open") return openCaptureFile(exportPath,error) ? 0 : 1;
  if (action == "edit\n" || action == "edit") {
    CaptureDocument d; RecentCapture r;
    const bool retained = !recentId.isEmpty() && loadRecentCapture(recentId,d,r,error);
    QStringList args{retained ? "--recent" : "--file", retained ? recentId : exportPath};
    if (!monitorName.isEmpty()) args << "--handoff-monitor" << monitorName;
    return launch(QCoreApplication::applicationFilePath(),args,error) ? 0 : 1;
  }
  return action.isEmpty() ? 0 : 1;
}
