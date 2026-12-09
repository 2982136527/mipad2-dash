#include "SystemStatus.hpp"
#include <QFile>
#include <QDir>
#include <QStorageInfo>
#include <QNetworkReply>
#include <QUrlQuery>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QSettings>
#include <QProcess>
#include <QDateTime>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <algorithm>
#include <cmath>

static QByteArray readFile(const QString &path) { QFile f(path); return f.open(QIODevice::ReadOnly)?f.readAll():QByteArray(); }
static QString rate(double bytes) {return bytes<1024?QString::number(bytes,'f',0)+" B/s":bytes<1048576?QString::number(bytes/1024,'f',1)+" KB/s":QString::number(bytes/1048576,'f',1)+" MB/s";}

SystemStatus::SystemStatus(QObject *parent):QObject(parent) {
  QSettings settings;
  weatherConfigured_=settings.contains("weather/latitude");
  latitude_=settings.value("weather/latitude").toDouble();
  longitude_=settings.value("weather/longitude").toDouble();
  weatherCity_=settings.value("weather/city").toString();
  elapsed_.start();sample();readVolume();
  connect(&timer_,&QTimer::timeout,this,&SystemStatus::sample);timer_.start(2000);
  connect(&weatherTimer_,&QTimer::timeout,this,&SystemStatus::refreshWeather);weatherTimer_.start(900000);
  if(weatherConfigured_)refreshWeather();
  QDBusInterface manager("org.freedesktop.login1","/org/freedesktop/login1","org.freedesktop.login1.Manager",QDBusConnection::systemBus());
  auto *watcher=new QDBusPendingCallWatcher(manager.asyncCall("GetSession",qEnvironmentVariable("XDG_SESSION_ID")),this);
  connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher]{QDBusPendingReply<QDBusObjectPath> reply=*watcher;if(!reply.isError())sessionPath_=reply.value().path();watcher->deleteLater();});
}

void SystemStatus::sample() {
  const QList<QByteArray> fields=readFile("/proc/stat").split('\n').first().simplified().split(' ');
  quint64 total=0,idle=0;
  for(int i=1;i<std::min(9,int(fields.size()));i++){const auto n=fields[i].toULongLong();total+=n;if(i==4||i==5)idle+=n;}
  if(cpuTotal_&&total>cpuTotal_)cpu_=std::round(std::clamp(100.0*(1.0-double(idle-cpuIdle_)/double(total-cpuTotal_)),0.0,100.0));
  cpuTotal_=total;cpuIdle_=idle;
  quint64 memTotal=0,available=0,shared=0,swapTotal=0,swapFree=0;
  for(const auto &line:readFile("/proc/meminfo").split('\n')){
    const auto f=line.simplified().split(' ');
    if(f.size()<2)continue;
    if(f[0]=="MemTotal:")memTotal=f[1].toULongLong();
    if(f[0]=="MemAvailable:")available=f[1].toULongLong();
    if(f[0]=="Shmem:")shared=f[1].toULongLong();
    if(f[0]=="SwapTotal:")swapTotal=f[1].toULongLong();
    if(f[0]=="SwapFree:")swapFree=f[1].toULongLong();
  }
  if(memTotal){memory_=std::round(1000.0*double(memTotal-available)/memTotal)/10.0;memoryDetail_=QStringLiteral("%1 / %2 GiB").arg(double(memTotal-available)/1048576,0,'f',2).arg(double(memTotal)/1048576,0,'f',2);}
  memorySharedDetail_=QStringLiteral("%1 MiB").arg(double(shared)/1024,0,'f',0);
  swapDetail_=QStringLiteral("%1 / %2 MiB").arg(double(swapTotal-swapFree)/1024,0,'f',0).arg(double(swapTotal)/1024,0,'f',0);
  QStorageInfo storage(QDir::homePath());
  if(storage.isValid()&&storage.bytesTotal()>0){disk_=std::round(1000.0*double(storage.bytesTotal()-storage.bytesAvailable())/storage.bytesTotal())/10.0;diskDetail_=QStringLiteral("%1 GB 可用").arg(storage.bytesAvailable()/1073741824.0,0,'f',1);}
  quint64 rx=0,tx=0;QString active;
  for(const auto &line:readFile("/proc/net/dev").split('\n')){
    int colon=line.indexOf(':');if(colon<0)continue;
    QString name=QString::fromUtf8(line.left(colon)).trimmed();if(name=="lo")continue;
    const auto f=line.mid(colon+1).simplified().split(' ');if(f.size()<16)continue;
    rx+=f[0].toULongLong();tx+=f[8].toULongLong();
    if(readFile("/sys/class/net/"+name+"/operstate").trimmed()=="up")active=name;
  }
  double seconds=elapsed_.restart()/1000.0;
  if(seconds>0&&rx_&&rx>=rx_&&tx>=tx_){download_=rate((rx-rx_)/seconds);upload_=rate((tx-tx_)/seconds);}else{download_="0 B/s";upload_="0 B/s";}
  rx_=rx;tx_=tx;network_=active.isEmpty()?QStringLiteral("未连接"):active;
  QDir backlight("/sys/class/backlight");const auto lights=backlight.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
  if(!lights.isEmpty()){const QString path=backlight.filePath(lights.first());int max=readFile(path+"/max_brightness").trimmed().toInt();if(max)brightness_=readFile(path+"/brightness").trimmed().toInt()*100/max;}
  battery_=QStringLiteral("电池信息不可用");
  QDir supplies("/sys/class/power_supply");
  for(const auto &name:supplies.entryList(QDir::Dirs|QDir::NoDotAndDotDot)){
    const QString p=supplies.filePath(name);
    if(readFile(p+"/type").trimmed()!="Battery")continue;
    auto capacity=readFile(p+"/capacity").trimmed();if(!capacity.isEmpty())battery_=QString::fromUtf8(capacity)+QStringLiteral("% · 硬件读数");
  }
  emit changed();
}

void SystemStatus::readVolume() {
  auto *p=new QProcess(this);
  connect(p,&QProcess::finished,this,[this,p](int code,QProcess::ExitStatus){
    if(!code){const QString text=QString::fromUtf8(p->readAllStandardOutput());int a=text.indexOf('['),b=text.indexOf('%',a);if(a>=0&&b>a)volume_=text.mid(a+1,b-a-1).toInt();emit changed();}p->deleteLater();
  });
  p->start("amixer",{"-M","sget","Speaker"});
}

void SystemStatus::setBrightness(int value) {
  value=std::clamp(value,5,100);
  const QDir d("/sys/class/backlight");const auto devices=d.entryList(QDir::Dirs|QDir::NoDotAndDotDot);if(devices.isEmpty()||sessionPath_.isEmpty())return;
  const auto name=devices.first();uint max=readFile(d.filePath(name)+"/max_brightness").trimmed().toUInt();
  QDBusInterface session("org.freedesktop.login1",sessionPath_,"org.freedesktop.login1.Session",QDBusConnection::systemBus());
  auto *watcher=new QDBusPendingCallWatcher(session.asyncCall("SetBrightness",QStringLiteral("backlight"),name,uint(max*value/100)),this);
  connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher]{QDBusPendingReply<> reply=*watcher;error_=reply.isError()?QStringLiteral("当前会话没有亮度控制权限"):QString();sample();watcher->deleteLater();});
}

void SystemStatus::setVolume(int value) {
  auto *p=new QProcess(this);
  connect(p,&QProcess::finished,this,[this,p](int code,QProcess::ExitStatus){error_=code?QStringLiteral("音量设备暂不可用"):QString();readVolume();emit changed();p->deleteLater();});
  p->start("amixer",{"-M","sset","Speaker",QString::number(std::clamp(value,0,100))+"%"});
}

void SystemStatus::searchCity(const QString &name) {
  if(name.trimmed().isEmpty())return;
  const unsigned generation=++cityGeneration_;
  cities_.clear();emit citiesChanged();
  QUrl url("https://geocoding-api.open-meteo.com/v1/search");QUrlQuery query;query.addQueryItem("name",name.trimmed());query.addQueryItem("count","5");query.addQueryItem("language","zh");url.setQuery(query);
  QNetworkRequest request(url);request.setTransferTimeout(10000);auto *reply=networkManager_.get(request);
  connect(reply,&QNetworkReply::finished,this,[this,reply,generation]{
    if(generation!=cityGeneration_){reply->deleteLater();return;}
    cities_.clear();
    if(reply->error()==QNetworkReply::NoError){
      for(const auto &entry:QJsonDocument::fromJson(reply->readAll()).object()["results"].toArray()){
        const auto city=entry.toObject();cities_.append(QVariantMap{{"name",city["name"].toString()},{"region",city["admin1"].toString()+" · "+city["country"].toString()},{"latitude",city["latitude"].toDouble()},{"longitude",city["longitude"].toDouble()}});
      }
      error_=cities_.isEmpty()?QStringLiteral("未找到城市，请尝试英文名"):QString();
    }else error_=QStringLiteral("城市搜索网络不可用");
    emit citiesChanged();emit changed();reply->deleteLater();
  });
}
void SystemStatus::selectCity(int index) {
  if(index<0||index>=cities_.size())return;
  const auto city=cities_[index].toMap();weatherCity_=city["name"].toString();latitude_=city["latitude"].toDouble();longitude_=city["longitude"].toDouble();weatherConfigured_=true;
  QSettings s;s.setValue("weather/latitude",latitude_);s.setValue("weather/longitude",longitude_);s.setValue("weather/city",weatherCity_);refreshWeather();
}
void SystemStatus::refreshWeather() {
  if(!weatherConfigured_)return;
  const unsigned generation=++weatherGeneration_;
  QUrl url("https://api.open-meteo.com/v1/forecast");QUrlQuery q;q.addQueryItem("latitude",QString::number(latitude_,'f',2));q.addQueryItem("longitude",QString::number(longitude_,'f',2));q.addQueryItem("current","temperature_2m,weather_code");url.setQuery(q);
  QNetworkRequest request(url);request.setTransferTimeout(10000);auto *reply=networkManager_.get(request);
  connect(reply,&QNetworkReply::finished,this,[this,reply,generation]{
    if(generation!=weatherGeneration_){reply->deleteLater();return;}
    const auto current=QJsonDocument::fromJson(reply->readAll()).object()["current"].toObject();
    if(reply->error()==QNetworkReply::NoError&&current.contains("temperature_2m")){
      const int code=current["weather_code"].toInt();const QString condition=code==0?QStringLiteral("晴"):code<=3?QStringLiteral("多云"):code<=48?QStringLiteral("雾"):code<=67?QStringLiteral("雨"):code<=77?QStringLiteral("雪"):QStringLiteral("阵雨");
      weather_=condition+"  "+QString::number(current["temperature_2m"].toDouble(),'f',0)+QStringLiteral("°C");weatherIcon_=code==0?"weather-clear":code<=3?"weather-few-clouds":code<=48?"weather-fog":code<=67?"weather-showers":code<=77?"weather-snow":"weather-storm";
    }else weather_=QStringLiteral("天气暂不可用");
    emit weatherChanged();reply->deleteLater();
  });
}

NotificationCenter::NotificationCenter(QObject *parent):QObject(parent) {
  auto bus=QDBusConnection::sessionBus();
  if(bus.registerService("org.freedesktop.Notifications"))bus.registerObject("/org/freedesktop/Notifications",this,QDBusConnection::ExportScriptableSlots|QDBusConnection::ExportScriptableInvokables|QDBusConnection::ExportScriptableSignals);
}
QStringList NotificationCenter::GetCapabilities() const {return {"body","persistence"};}
QString NotificationCenter::GetServerInformation(QString &vendor,QString &version,QString &spec) const {vendor="MiPad";version="0.2";spec="1.2";return "Latte Desktop";}
uint NotificationCenter::Notify(const QString &app,uint replaces,const QString &,const QString &summary,const QString &body,const QStringList &,const QVariantMap &,int) {
  uint id=replaces?replaces:nextId_++;
  for(int i=0;i<items_.size();i++)if(items_[i].toMap()["id"].toUInt()==id){items_.removeAt(i);break;}
  items_.prepend(QVariantMap{{"id",id},{"app",app.left(80)},{"summary",summary.left(160)},{"body",body.left(500)},{"time",QDateTime::currentDateTime().toString("hh:mm")}});
  while(items_.size()>30)items_.removeLast();
  latestSummary_=summary.left(160);latestBody_=body.left(500);unread_=std::min(unread_+1,30);emit changed();emit toast();return id;
}
void NotificationCenter::CloseNotification(uint id){for(int i=0;i<items_.size();i++)if(items_[i].toMap()["id"].toUInt()==id){items_.removeAt(i);emit NotificationClosed(id,3);emit changed();return;}}
void NotificationCenter::dismiss(uint id){CloseNotification(id);}
void NotificationCenter::clear(){for(const auto &n:items_)emit NotificationClosed(n.toMap()["id"].toUInt(),2);items_.clear();unread_=0;emit changed();}
void NotificationCenter::markRead(){unread_=0;emit changed();}
