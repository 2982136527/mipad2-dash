#include "FileModel.hpp"
#include "InputDevices.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QLocale>
#include <QMimeDatabase>
#include <QProcess>
#include <QProcessEnvironment>
#undef signals
#include <gio/gdesktopappinfo.h>
#define signals Q_SIGNALS
#include <QStandardPaths>
#include <QUrl>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusConnection>

void FileModel::showKeyboard(){
  if(physicalTypingKeyboardPresent())return;
  if(physicalTypingKeyboardPresent())return;
  auto message=QDBusMessage::createMethodCall("sm.puri.OSK0","/sm/puri/OSK0","sm.puri.OSK0","SetVisible");
  message<<true;
  QDBusConnection::sessionBus().asyncCall(message,2000);
}

FileModel::FileModel(QObject *parent) : QAbstractListModel(parent) {
  refreshTimer_.setSingleShot(true);
  refreshTimer_.setInterval(120);
  connect(&watcher_, &QFileSystemWatcher::directoryChanged, this,
          [this] { refreshTimer_.start(); });
  connect(&refreshTimer_, &QTimer::timeout, this, &FileModel::reload);
  navigate(QDir::homePath());
}

int FileModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : entries_.size();
}

QVariant FileModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() < 0 || index.row() >= entries_.size())
    return {};
  const auto &entry = entries_.at(index.row());
  switch (role) {
    case NameRole: return entry.fileName();
    case IconRole:
      return entry.isDir() ? QStringLiteral("folder")
                           : QMimeDatabase().mimeTypeForFile(entry, QMimeDatabase::MatchExtension).iconName();
    case PathRole: return entry.absoluteFilePath();
    case DirectoryRole: return entry.isDir();
    case SizeTextRole:
      return entry.isDir() ? QStringLiteral("文件夹") : QLocale().formattedDataSize(entry.size());
    case ModifiedTextRole: return entry.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    default: return {};
  }
}

QHash<int, QByteArray> FileModel::roleNames() const {
  return {{NameRole, "name"}, {IconRole, "icon"}, {PathRole, "path"},
          {DirectoryRole, "directory"}, {SizeTextRole, "sizeText"},
          {ModifiedTextRole, "modifiedText"}};
}

QVariantList FileModel::shortcuts() const {
  QVariantList result;
  const auto add = [&result](const QString &name, const QString &icon, const QString &path) {
    result.append(QVariantMap{{QStringLiteral("name"), name},
                              {QStringLiteral("icon"), icon},
                              {QStringLiteral("path"), path}});
  };
  add(QStringLiteral("个人文件夹"), QStringLiteral("user-home"), QDir::homePath());
  add(QStringLiteral("桌面"), QStringLiteral("user-desktop"), QStandardPaths::writableLocation(QStandardPaths::DesktopLocation));
  add(QStringLiteral("文稿"), QStringLiteral("folder-documents"), QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
  add(QStringLiteral("下载"), QStringLiteral("folder-download"), QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
  add(QStringLiteral("图片"), QStringLiteral("folder-pictures"), QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
  add(QStringLiteral("音乐"), QStringLiteral("folder-music"), QStandardPaths::writableLocation(QStandardPaths::MusicLocation));
  add(QStringLiteral("视频"), QStringLiteral("folder-videos"), QStandardPaths::writableLocation(QStandardPaths::MoviesLocation));
  return result;
}

void FileModel::setError(const QString &message) {
  if (error_ == message) return;
  error_ = message;
  emit errorChanged();
}

QString FileModel::absolutePath(const QString &path) const {
  QString local = path;
  if (local.startsWith(QStringLiteral("file:"))) local = QUrl(local).toLocalFile();
  if (local == QStringLiteral("~")) local = QDir::homePath();
  else if (local.startsWith(QStringLiteral("~/"))) local = QDir::homePath() + local.mid(1);
  return QDir::cleanPath(QDir(currentPath_).absoluteFilePath(local));
}

bool FileModel::changeDirectory(const QString &path) {
  if (path.isEmpty()) {
    setError(QStringLiteral("此位置未配置。"));
    return false;
  }
  const QString destination = absolutePath(path);
  const QFileInfo info(destination);
  if (!info.exists()) {
    setError(QStringLiteral("文件夹不存在：%1").arg(destination));
    return false;
  }
  if (!info.isDir()) {
    setError(QStringLiteral("此位置不是文件夹：%1").arg(destination));
    return false;
  }
  if (!info.isReadable() || !info.isExecutable()) {
    setError(QStringLiteral("没有读取或进入此文件夹的权限：%1").arg(destination));
    return false;
  }
  if (!watcher_.directories().isEmpty()) watcher_.removePaths(watcher_.directories());
  currentPath_ = destination;
  query_.clear();
  watcher_.addPath(currentPath_);
  setError({});
  emit currentPathChanged();
  reload();
  return true;
}

void FileModel::navigate(const QString &path) {
  if (!changeDirectory(path)) return;
  if (historyIndex_ >= 0 && history_.at(historyIndex_) == currentPath_) return;
  history_ = history_.mid(0, historyIndex_ + 1);
  history_.append(currentPath_);
  historyIndex_ = history_.size() - 1;
  emit historyChanged();
}

void FileModel::back() {
  if (canBack() && changeDirectory(history_.at(historyIndex_ - 1))) {
    --historyIndex_;
    emit historyChanged();
  }
}

void FileModel::forward() {
  if (canForward() && changeDirectory(history_.at(historyIndex_ + 1))) {
    ++historyIndex_;
    emit historyChanged();
  }
}

void FileModel::up() {
  navigate(QFileInfo(currentPath_).dir().absolutePath());
}

void FileModel::reload() {
  const QFileInfo current(currentPath_);
  QFileInfoList entries;
  if (!current.exists() || !current.isDir() || !current.isReadable()) {
    setError(QStringLiteral("当前文件夹不可访问，请返回或选择其他位置。"));
  } else {
    if (!watcher_.directories().contains(currentPath_)) watcher_.addPath(currentPath_);
    QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System;
    if (showHidden_) filters |= QDir::Hidden;
    const auto listing = QDir(currentPath_).entryInfoList(filters, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    for (const auto &entry : listing) {
      if (entry.fileName().contains(query_, Qt::CaseInsensitive)) entries.append(entry);
    }
  }
  beginResetModel();
  entries_ = entries;
  endResetModel();
  emit countChanged();
}

void FileModel::refresh() {
  setError({});
  reload();
}

void FileModel::search(const QString &query) {
  query_ = query;
  reload();
}

void FileModel::setShowHidden(bool visible) {
  if (showHidden_ == visible) return;
  showHidden_ = visible;
  emit showHiddenChanged();
  reload();
}

void FileModel::open(const QString &path) {
  const QString source = absolutePath(path);
  const QFileInfo info(source);
  if (info.isDir()) {
    navigate(source);
    return;
  }
  if (!info.exists()) {
    setError(QStringLiteral("文件已不存在：%1").arg(source));
    return;
  }
  if(!info.isReadable()){
    setError(QStringLiteral("没有读取此文件的权限：%1").arg(info.fileName()));
    return;
  }
  const auto mime=QMimeDatabase().mimeTypeForFile(info);
  const QString type=info.size()==0?QStringLiteral("text/plain"):mime.name();
  GAppInfo *application=g_app_info_get_default_for_type(type.toUtf8().constData(),false);
  if(!application){
    setError(QStringLiteral("未安装可打开此类型的应用：%1（%2）").arg(info.fileName(),type));
    return;
  }
  const QString applicationName=QString::fromUtf8(g_app_info_get_display_name(application));
  QString desktopFile;
  if(G_IS_DESKTOP_APP_INFO(application))desktopFile=QString::fromUtf8(g_desktop_app_info_get_filename(G_DESKTOP_APP_INFO(application)));
  g_object_unref(application);
  setError({});
  auto *process = new QProcess(this);
  auto environment=QProcessEnvironment::systemEnvironment();
  environment.remove(QStringLiteral("QT_WAYLAND_SHELL_INTEGRATION"));
  process->setProcessEnvironment(environment);
  process->setWorkingDirectory(currentPath_);
  process->setStandardOutputFile(QProcess::nullDevice());
  process->setStandardErrorFile(qEnvironmentVariable("XDG_RUNTIME_DIR")+QStringLiteral("/mipad-desktop/applications.log"),QIODevice::Append);
  connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
    setError(QStringLiteral("无法打开文件：%1").arg(process->errorString()));
    if (error == QProcess::FailedToStart) process->deleteLater();
  });
  connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, process, applicationName, source](int code, QProcess::ExitStatus status) {
    if (code != 0 || status != QProcess::NormalExit)
      setError(QStringLiteral("无法使用“%1”打开“%2”；应用启动失败，请检查该应用。")
               .arg(applicationName,QFileInfo(source).fileName()));
    process->deleteLater();
  });
  if(!desktopFile.isEmpty())process->start(QStringLiteral("gio"),{QStringLiteral("launch"),desktopFile,source});
  else process->start(QStringLiteral("gio"),{QStringLiteral("open"),source});
}

bool FileModel::validName(const QString &name) {
  if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")
      || name.contains(QLatin1Char('/')) || name.contains(QChar::Null)) {
    setError(QStringLiteral("名称不能为空、不能为 . 或 ..，也不能包含 / 或空字符。"));
    return false;
  }
  return true;
}

bool FileModel::rename(const QString &path, const QString &newName) {
  if (!validName(newName)) return false;
  const QString source = absolutePath(path);
  const QString destination = QFileInfo(source).dir().filePath(newName);
  if (source == destination) { setError({}); return true; }
  const QFileInfo target(destination);
  if (target.exists() || target.isSymLink()) {
    setError(QStringLiteral("同名项目已存在，不会覆盖。"));
    return false;
  }
  if (!QDir().rename(source, destination)) {
    setError(QStringLiteral("重命名失败，请检查名称和文件夹权限。"));
    return false;
  }
  refresh();
  return true;
}

bool FileModel::makeFolder(const QString &name) {
  if (!validName(name)) return false;
  const QString destination = QDir(currentPath_).filePath(name);
  const QFileInfo target(destination);
  if (target.exists() || target.isSymLink()) {
    setError(QStringLiteral("同名项目已存在，不会覆盖。"));
    return false;
  }
  if (!QDir(currentPath_).mkdir(name)) {
    setError(QStringLiteral("无法新建文件夹，请检查文件夹权限。"));
    return false;
  }
  refresh();
  return true;
}

bool FileModel::trash(const QString &path) {
  QFile file(absolutePath(path));
  if (!file.moveToTrash()) {
    setError(QStringLiteral("无法移到废纸篓：%1").arg(file.errorString()));
    return false;
  }
  refresh();
  return true;
}

void FileModel::copy(const QString &path) {
  const QFileInfo source(absolutePath(path));
  if (source.isDir() || !source.isFile()) {
    setError(QStringLiteral("仅支持复制普通文件，暂不支持复制文件夹。"));
    return;
  }
  copySource_ = source.absoluteFilePath();
  setError({});
  emit canPasteChanged();
}

bool FileModel::paste() {
  if (copySource_.isEmpty()) return false;
  const QFileInfo source(copySource_);
  if (!source.isFile() || source.isDir()) {
    setError(QStringLiteral("复制来源已不存在或不再是普通文件。"));
    return false;
  }
  const QString destination = QDir(currentPath_).filePath(source.fileName());
  const QFileInfo target(destination);
  if (target.exists() || target.isSymLink()) {
    setError(QStringLiteral("同名项目已存在，不会覆盖；请先重命名。"));
    return false;
  }
  QFile file(copySource_);
  if (!file.copy(destination)) {
    setError(QStringLiteral("粘贴失败：%1").arg(file.errorString()));
    return false;
  }
  refresh();
  return true;
}
