#include "DesktopController.hpp"
#include "InputDevices.hpp"
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QFileInfo>
#include <algorithm>
#include <utility>
#include <QDBusInterface>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#undef signals
#include <gio/gdesktopappinfo.h>
#define signals Q_SIGNALS

DesktopController::DesktopController(QObject *parent) : QAbstractListModel(parent) {
  ipc_.setProcessChannelMode(QProcess::SeparateChannels);
  connect(&ipc_, &QProcess::readyReadStandardOutput, this, &DesktopController::ipcReadyRead);
  connect(&ipc_, &QProcess::finished, this, &DesktopController::ipcFinished);
  connect(&subscription_, &QProcess::readyReadStandardOutput, this, &DesktopController::subscriptionReadyRead);
  connect(&subscription_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
    setError(QStringLiteral("Sway IPC subscription stopped"));
  });
  refreshTimer_.setSingleShot(true);
  refreshTimer_.setInterval(250);
  connect(&refreshTimer_, &QTimer::timeout, this, &DesktopController::refresh);
  QDBusConnection::sessionBus().connect(QStringLiteral("sm.puri.OSK0"),QStringLiteral("/sm/puri/OSK0"),
    QStringLiteral("org.freedesktop.DBus.Properties"),QStringLiteral("PropertiesChanged"),this,
    SLOT(keyboardPropertiesChanged(QString,QVariantMap,QStringList)));
  refreshKeyboardSettings();
  rebuildApplications();
  if(effects_){
    connect(&effectSocket_,&QLocalSocket::connected,this,&DesktopController::refresh);
    connect(&effectSocket_,&QLocalSocket::readyRead,this,&DesktopController::effectResponse);
    connect(&effectSocket_,&QLocalSocket::errorOccurred,this,[this](QLocalSocket::LocalSocketError){setError(QStringLiteral("窗口服务已断开"));});
    effectSocket_.connectToServer(qEnvironmentVariable("WAYFIRE_SOCKET"));
    connect(&eventSocket_,&QLocalSocket::connected,this,[this]{
      const QByteArray json=QJsonDocument(QJsonObject{{"method","window-rules/events/watch"},{"data",QJsonObject{{"events",QJsonArray{"view-mapped","view-unmapped","view-focused","view-minimized","view-title-changed"}}}}}).toJson(QJsonDocument::Compact);
      quint32 len=json.size();eventSocket_.write(reinterpret_cast<const char*>(&len),4);eventSocket_.write(json);
    });
    connect(&eventSocket_,&QLocalSocket::readyRead,this,[this]{
      eventBuffer_+=eventSocket_.readAll();
      while(eventBuffer_.size()>=4){quint32 len;memcpy(&len,eventBuffer_.constData(),4);if(len>4*1024*1024){eventSocket_.abort();return;}if(eventBuffer_.size()<4+len)break;eventBuffer_.remove(0,4+len);scheduleRefresh();}
    });
    eventSocket_.connectToServer(qEnvironmentVariable("WAYFIRE_SOCKET"));
  }else{
    connect(&subscription_,&QProcess::finished,this,[this](int,QProcess::ExitStatus){if(!quitRequested_)QCoreApplication::exit(1);});
    subscription_.start(QStringLiteral("swaymsg"), {QStringLiteral("-r"), QStringLiteral("-m"), QStringLiteral("-t"), QStringLiteral("SUBSCRIBE"), QStringLiteral("[\"window\",\"workspace\",\"shutdown\"]")});
    refresh();
  }
}

DesktopController::~DesktopController() {
  subscription_.terminate();
  if (!subscription_.waitForFinished(500)) { subscription_.kill(); subscription_.waitForFinished(500); }
}

int DesktopController::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : windows_.size();
}

QVariant DesktopController::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() < 0 || index.row() >= windows_.size()) return {};
  const Window &window = windows_[index.row()];
  switch (role) {
    case NameRole: return window.name;
    case IconRole: return windowIcon(window.appId);
    case MinimizedRole: return window.minimized;
    case AppIdRole: return window.appId;
    case ContainerRole: return QVariant::fromValue<qulonglong>(window.containerId);
    case FocusedRole: return window.focused;
    default: return {};
  }
}

QHash<int, QByteArray> DesktopController::roleNames() const {
  return {{NameRole,"name"},{IconRole,"icon"},{AppIdRole,"appId"},{ContainerRole,"containerId"},{FocusedRole,"focused"},{MinimizedRole,"minimized"}};
}

void DesktopController::setError(const QString &error) {
  if (error_ == error) return;
  error_ = error;
  emit errorChanged();
}

void DesktopController::runIpc(const QStringList &arguments, const QString &operation) {
  if (ipc_.state() != QProcess::NotRunning) {
    if (operation == QStringLiteral("refresh")) scheduleRefresh();
    else commands_.enqueue({arguments,operation});
    return;
  }
  pendingIpc_ = {operation, {}};
  if (operation == QStringLiteral("refresh") && !refreshBusy_) {
    refreshBusy_ = true;
    emit refreshBusyChanged();
  }
  ipc_.start(QStringLiteral("swaymsg"), arguments);
}

void DesktopController::refresh() {
  if(effects_){if(!effectPending_.contains("window-rules/list-views"))effectCommand("window-rules/list-views");return;}
  runIpc({QStringLiteral("-r"),QStringLiteral("-t"),QStringLiteral("get_tree")},QStringLiteral("refresh"));
}

void DesktopController::ipcReadyRead() {
  pendingIpc_.output += ipc_.readAllStandardOutput();
}

void DesktopController::ipcFinished(int exitCode, QProcess::ExitStatus status) {
  pendingIpc_.output += ipc_.readAllStandardOutput();
  const QString operation = pendingIpc_.operation;
  const QByteArray output = std::exchange(pendingIpc_.output, {});
  pendingIpc_.operation.clear();
  if(!commands_.isEmpty()){
    const auto command=commands_.dequeue();
    QTimer::singleShot(0,this,[this,command]{runIpc(command.first,command.second);});
  }
  if (operation == QStringLiteral("refresh")) {
    refreshBusy_ = false;
    emit refreshBusyChanged();
    if (status == QProcess::NormalExit && exitCode == 0) {
      setError({});
      applyTree(output);
    } else setError(QStringLiteral("Cannot read Sway windows"));
    return;
  }
  if (status != QProcess::NormalExit || exitCode != 0) {
    setError(QStringLiteral("Window request failed"));
    return;
  }
  setError({});
  if (operation.startsWith(QStringLiteral("close:"))) scheduleRefresh();
  else if (operation == QStringLiteral("quit")) {
    quitRequested_ = true;
    QCoreApplication::quit();
  }
}

void DesktopController::subscriptionReadyRead() {
  subscriptionBuffer_ += subscription_.readAllStandardOutput();
  for (;;) {
    const qsizetype newline = subscriptionBuffer_.indexOf('\n');
    if (newline < 0) break;
    const QByteArray line = subscriptionBuffer_.left(newline);
    subscriptionBuffer_.remove(0, newline + 1);
    const QJsonObject event=QJsonDocument::fromJson(line).object();
    if (event.value(QStringLiteral("change")).toString()==QStringLiteral("exit")) { quitRequested_=true;QCoreApplication::quit();return; }
    scheduleRefresh();
  }
}

void DesktopController::scheduleRefresh() { if (!quitRequested_) refreshTimer_.start(); }

void DesktopController::collectWindows(const QJsonArray &nodes, QVector<Window> &windows, QString &workspace) const {
  for (const QJsonValue &value : nodes) {
    const QJsonObject node = value.toObject();
    const QString type = node.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("workspace") && node.value(QStringLiteral("focused")).toBool()) workspace = node.value(QStringLiteral("name")).toString();
    if (type == QStringLiteral("con") && node.value(QStringLiteral("pid")).toInt() > 0) {
      Window window;
      window.name = node.value(QStringLiteral("name")).toString();
      window.appId = node.value(QStringLiteral("app_id")).toString();
      window.containerId = node.value(QStringLiteral("id")).toVariant().toULongLong();
      window.focused = node.value(QStringLiteral("focused")).toBool();
      if (window.containerId) windows.append(window);
    }
    collectWindows(node.value(QStringLiteral("nodes")).toArray(), windows, workspace);
    collectWindows(node.value(QStringLiteral("floating_nodes")).toArray(), windows, workspace);
  }
}

void DesktopController::applyTree(const QByteArray &json) {
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject()) { setError(QStringLiteral("Invalid window-manager response")); return; }
  QVector<Window> windows;
  QString workspace;
  collectWindows(document.object().value(QStringLiteral("nodes")).toArray(), windows, workspace);
  if (workspace_ != workspace) { workspace_ = workspace; emit workspaceChanged(); }
  QString active=QStringLiteral("桌面");
  for(const auto &window:windows)if(window.focused)active=window.name;
  updateWindows(windows,active);
}

void DesktopController::updateWindows(const QVector<Window> &windows,const QString &active){
  bool changed=activeApp_!=active;
  for(int i=windows_.size()-1;i>=0;--i){
    const auto id=windows_[i].containerId;
    if(std::none_of(windows.cbegin(),windows.cend(),[id](const Window &w){return w.containerId==id;})){
      beginRemoveRows({},i,i);windows_.removeAt(i);endRemoveRows();changed=true;
    }
  }
  for(int i=0;i<windows.size();++i){
    const auto &incoming=windows[i];
    int found=i;
    while(found<windows_.size()&&windows_[found].containerId!=incoming.containerId)++found;
    if(found==windows_.size()){
      beginInsertRows({},i,i);windows_.insert(i,incoming);endInsertRows();changed=true;
    }else{
      if(found!=i){beginMoveRows({},found,found,{},i);windows_.move(found,i);endMoveRows();changed=true;}
      const auto previous=windows_[i];windows_[i]=incoming;
      if(previous.name!=incoming.name||previous.appId!=incoming.appId||previous.focused!=incoming.focused||previous.minimized!=incoming.minimized){
        emit dataChanged(index(i),index(i));changed=true;
      }
    }
  }
  activeApp_=active;
  if(changed)emit windowsChanged();
}

void DesktopController::rebuildApplications() {
  GList *apps = g_app_info_get_all();
  for (GList *item = apps; item; item = item->next) {
    auto *app = G_APP_INFO(item->data);
    if (!g_app_info_should_show(app)) continue;
    DesktopApplication entry;
    entry.name = QString::fromUtf8(g_app_info_get_display_name(app));
    entry.desktopId = QString::fromUtf8(g_app_info_get_id(app));
    entry.executable = QString::fromUtf8(g_app_info_get_executable(app));
    GIcon *icon = g_app_info_get_icon(app);
    if (icon && G_IS_THEMED_ICON(icon)) {
      const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(icon));
      if (names && names[0]) entry.icon = QString::fromUtf8(names[0]);
    }
    applications_.append(entry);
  }
  g_list_free_full(apps, g_object_unref);
  std::sort(applications_.begin(), applications_.end(), [](const DesktopApplication &a,const DesktopApplication &b){return a.name.localeAwareCompare(b.name)<0;});
}

QVariantList DesktopController::applications() const {
  QVariantList apps;
  for (const DesktopApplication &entry : applications_)
    apps.append(QVariantMap{{"name",entry.name},{"icon",entry.icon},{"desktopId",entry.desktopId},{"executable",entry.executable}});
  return apps;
}

void DesktopController::launch(const QString &desktopId) {
  if(desktopId=="foot.desktop"){
    QProcess::startDetached("foot",{"--config=/opt/mipad-desktop/foot/foot.ini"});return;
  }
  if(desktopId.compare("thunar.desktop",Qt::CaseInsensitive)==0||desktopId=="latte-files.desktop"){launchFiles();return;}
  for (const DesktopApplication &entry : applications_) {
    if (entry.desktopId.compare(desktopId,Qt::CaseInsensitive)!=0) continue;
    GDesktopAppInfo *info = g_desktop_app_info_new(entry.desktopId.toUtf8().constData());
    if (!info) { setError(QStringLiteral("Application entry disappeared")); return; }
    const QString filename=QString::fromUtf8(g_desktop_app_info_get_filename(info));
    g_object_unref(info);
    auto *process=new QProcess(this);
    // Launched applications outlive gio; do not leave them writing into a
    // QProcess pipe that closes when the short-lived launcher exits.
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(qEnvironmentVariable("XDG_RUNTIME_DIR")+QStringLiteral("/mipad-desktop/applications.log"),QIODevice::Append);
    connect(process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError){setError(QStringLiteral("Application launcher could not start"));});
    connect(process,&QProcess::finished,this,[this,process](int code,QProcess::ExitStatus status){
      if(code!=0 || status!=QProcess::NormalExit)setError(QStringLiteral("Application launcher failed; details are in the private session log"));
      else {setError({});scheduleRefresh();}
      process->deleteLater();
    });
    process->start(QStringLiteral("gio"),{QStringLiteral("launch"),filename});
    return;
  }
  setError(QStringLiteral("Application is not installed"));
}

void DesktopController::focusWindow(qulonglong containerId) {
  if(effects_){effectCommand("wm-actions/set-minimized",{{"view_id",qint64(containerId)},{"state",false}});effectCommand("window-rules/focus-view",{{"id",qint64(containerId)}});return;}
  runIpc({QStringLiteral("-r"),QStringLiteral("[con_id=%1] focus").arg(containerId)},QStringLiteral("focus"));
}

void DesktopController::closeWindow(qulonglong containerId) {
  if(effects_){effectCommand("window-rules/close-view",{{"id",qint64(containerId)}});return;}
  const bool exists = std::any_of(windows_.cbegin(), windows_.cend(), [containerId](const Window &window){return window.containerId==containerId;});
  if (!exists) { scheduleRefresh(); return; }
  runIpc({QStringLiteral("-r"),QStringLiteral("[con_id=%1] kill").arg(containerId)},QStringLiteral("close:%1").arg(containerId));
}

void DesktopController::keyboardPropertiesChanged(const QString &interface,const QVariantMap &properties,const QStringList &) {
  if (interface!=QStringLiteral("sm.puri.OSK0")) return;
  if (properties.contains(QStringLiteral("AutoPopup"))) {
    const bool autoPopup=properties.value(QStringLiteral("AutoPopup")).toBool();
    if (autoPopupKeyboard_!=autoPopup) { autoPopupKeyboard_=autoPopup; emit autoPopupKeyboardChanged(); }
  }
  if (!properties.contains(QStringLiteral("Visible"))) return;
  const bool visible=properties.value(QStringLiteral("Visible")).toBool();
  if (keyboardVisible_!=visible) {
    keyboardVisible_=visible;emit keyboardVisibleChanged();
    if(effects_)QTimer::singleShot(200,this,[this]{
      if(keyboardVisible_)effectCommand("window-rules/list-outputs");
      else{for(auto i=keyboardGeometry_.cbegin();i!=keyboardGeometry_.cend();++i)effectCommand("window-rules/configure-view",{{"id",qint64(i.key())},{"geometry",i.value()}});keyboardGeometry_.clear();}
    });
  }
}

void DesktopController::refreshKeyboardSettings(){
  // The keyboard process owns the policy; pull its current state once the shell
  // starts so the quick-settings switch and the panel button show reality.
  const QStringList properties{QStringLiteral("Visible"),QStringLiteral("AutoPopup")};
  for(const auto &name:properties){
    auto message=QDBusMessage::createMethodCall("sm.puri.OSK0","/sm/puri/OSK0",
        "org.freedesktop.DBus.Properties","Get");
    message<<QStringLiteral("sm.puri.OSK0")<<name;
    auto *watcher=new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message,3000),this);
    connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher,name]{
      QDBusPendingReply<QDBusVariant> reply=*watcher;
      watcher->deleteLater();
      if(reply.isError())return;
      const bool value=reply.value().variant().toBool();
      if(name==QStringLiteral("AutoPopup")&&autoPopupKeyboard_!=value){
        autoPopupKeyboard_=value;emit autoPopupKeyboardChanged();
      }else if(name==QStringLiteral("Visible")&&keyboardVisible_!=value){
        keyboardVisible_=value;emit keyboardVisibleChanged();
      }
    });
  }
}

void DesktopController::setKeyboardVisible(bool visible){
  // Explicit user action: the panel button and the sheet switch always win over
  // the auto-popup policy.
  auto message=QDBusMessage::createMethodCall("sm.puri.OSK0","/sm/puri/OSK0","sm.puri.OSK0","SetVisible");
  message<<visible;
  auto *watcher=new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message,2000),this);
  connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher]{
    QDBusPendingReply<> reply=*watcher;
    if(reply.isError())setError(QStringLiteral("屏幕键盘未响应"));
    watcher->deleteLater();
  });
}
void DesktopController::showKeyboard(){
  // Application/QML focus asking for a keyboard: the keyboard process decides
  // whether auto-popup is allowed, so no policy lives here.
  if(physicalTypingKeyboardPresent())return;
  auto message=QDBusMessage::createMethodCall("sm.puri.OSK0","/sm/puri/OSK0","sm.puri.OSK0","RequestVisible");
  QDBusConnection::sessionBus().asyncCall(message,2000);
}
void DesktopController::toggleKeyboard(){setKeyboardVisible(!keyboardVisible_);}
void DesktopController::hideKeyboard(){setKeyboardVisible(false);}
void DesktopController::setAutoPopupKeyboard(bool enabled){
  if(autoPopupKeyboard_==enabled)return;
  autoPopupKeyboard_=enabled;emit autoPopupKeyboardChanged();
  auto message=QDBusMessage::createMethodCall("sm.puri.OSK0","/sm/puri/OSK0","sm.puri.OSK0","SetAutoPopup");
  message<<enabled;
  QDBusConnection::sessionBus().asyncCall(message,2000);
}

void DesktopController::requestQuit() { quitRequested_=true;QCoreApplication::quit(); }

void DesktopController::effectCommand(const QString &method,const QJsonObject &data){
  if(effectSocket_.state()!=QLocalSocket::ConnectedState){setError(QStringLiteral("窗口服务未连接"));return;}
  const QByteArray json=QJsonDocument(QJsonObject{{"method",method},{"data",data}}).toJson(QJsonDocument::Compact);
  quint32 len=json.size();effectPending_.enqueue(method);
  effectSocket_.write(reinterpret_cast<const char*>(&len),4);effectSocket_.write(json);
}
void DesktopController::effectResponse(){
  effectBuffer_+=effectSocket_.readAll();
  while(effectBuffer_.size()>=4){
    quint32 len;memcpy(&len,effectBuffer_.constData(),4);
    if(len>4*1024*1024){effectSocket_.abort();setError(QStringLiteral("窗口服务响应异常"));return;}
    if(effectBuffer_.size()<4+len)return;
    const auto document=QJsonDocument::fromJson(effectBuffer_.mid(4,len));effectBuffer_.remove(0,4+len);
    const QString method=effectPending_.isEmpty()?QString():effectPending_.dequeue();
    if(document.isObject()&&document.object().contains("error")){setError(document.object()["error"].toString());continue;}
    if(method=="window-rules/list-views"&&document.isArray())applyEffectWindows(document.array());
    else if(method=="window-rules/list-outputs"&&keyboardVisible_&&document.isArray()&&!document.array().isEmpty()){
      const auto area=document.array().first().toObject()["workarea"].toObject();
      for(const auto &window:windows_)if(window.focused&&!window.minimized){
        auto geometry=window.geometry;
        if(geometry["y"].toInt()+geometry["height"].toInt()>area["y"].toInt()+area["height"].toInt()-10){
          if(!keyboardGeometry_.contains(window.containerId))keyboardGeometry_.insert(window.containerId,geometry);
          int height=std::min(geometry["height"].toInt(),area["height"].toInt()-20);
          geometry["height"]=height;geometry["y"]=area["y"].toInt()+10;
          effectCommand("window-rules/configure-view",{{"id",qint64(window.containerId)},{"geometry",geometry}});
        }
      }
    }else scheduleRefresh();
  }
}
void DesktopController::applyEffectWindows(const QJsonArray &nodes){
  QVector<Window> windows;QString active=QStringLiteral("桌面");
  for(const auto &value:nodes){
    const auto n=value.toObject();
    if(n["role"]!="toplevel"||(!n["mapped"].toBool()&&!n["minimized"].toBool()))continue;
    Window w;w.name=n["title"].toString();w.appId=n["app-id"].toString();w.containerId=n["id"].toInteger();w.focused=n["activated"].toBool();w.minimized=n["minimized"].toBool();w.geometry=n["geometry"].toObject();
    if(w.focused)active=w.appId=="latte-files"?QStringLiteral("文件"):w.appId=="foot"?QStringLiteral("终端"):w.name;
    windows.append(w);
  }
  const bool terminalFocused=std::any_of(windows.cbegin(),windows.cend(),[](const Window &w){return w.focused&&w.appId=="foot";});
  if(terminalFocused&&activeApp_!=active&&!physicalTypingKeyboardPresent())showKeyboard();
  updateWindows(windows,active);
}
QString DesktopController::windowIcon(const QString &appId) const{
  if(appId=="latte-files")return "system-file-manager";
  if(appId=="foot")return "utilities-terminal";
  for(const auto &app:applications_)if(app.desktopId.compare(appId+".desktop",Qt::CaseInsensitive)==0||app.executable==appId)return app.icon;
  return "application-x-executable";
}
bool DesktopController::dashboardPaused() const{return QFileInfo::exists(QStringLiteral("/run/mipad-desktop-profiling"));}
bool DesktopController::isRunning(const QString &appId) const {return std::any_of(windows_.cbegin(),windows_.cend(),[&](const Window &w){return w.appId==appId;});}
void DesktopController::launchFiles(){
  QProcess::startDetached(QCoreApplication::applicationFilePath(),{"--files"});
}
void DesktopController::launchOrFocus(const QString &appId,const QString &desktopId){
  for(const auto &w:windows_)if(w.appId==appId){focusWindow(w.containerId);return;}
  if(appId=="latte-files")launchFiles();else launch(desktopId);
}
void DesktopController::minimizeWindow(qulonglong id){
  if(effects_)effectCommand("wm-actions/set-minimized",{{"view_id",qint64(id)},{"state",true}});
  else runIpc({QStringLiteral("[con_id=%1] move scratchpad").arg(id)},"minimize");
}
