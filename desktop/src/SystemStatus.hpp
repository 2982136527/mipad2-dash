#pragma once
#include <QObject>
#include <QTimer>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QVariantList>
#include <QDBusContext>

class SystemStatus final : public QObject {
  Q_OBJECT
  Q_PROPERTY(double cpu READ cpu NOTIFY changed)
  Q_PROPERTY(double memory READ memory NOTIFY changed)
  Q_PROPERTY(double disk READ disk NOTIFY changed)
  Q_PROPERTY(QString memoryDetail MEMBER memoryDetail_ NOTIFY changed)
  Q_PROPERTY(QString memorySharedDetail MEMBER memorySharedDetail_ NOTIFY changed)
  Q_PROPERTY(QString swapDetail MEMBER swapDetail_ NOTIFY changed)
  Q_PROPERTY(QString diskDetail MEMBER diskDetail_ NOTIFY changed)
  Q_PROPERTY(QString download MEMBER download_ NOTIFY changed)
  Q_PROPERTY(QString upload MEMBER upload_ NOTIFY changed)
  Q_PROPERTY(QString network MEMBER network_ NOTIFY changed)
  Q_PROPERTY(int brightness MEMBER brightness_ NOTIFY changed)
  Q_PROPERTY(int volume MEMBER volume_ NOTIFY changed)
  Q_PROPERTY(QString battery MEMBER battery_ NOTIFY changed)
  Q_PROPERTY(QString weather MEMBER weather_ NOTIFY weatherChanged)
  Q_PROPERTY(QString weatherCity MEMBER weatherCity_ NOTIFY weatherChanged)
  Q_PROPERTY(QString weatherIcon MEMBER weatherIcon_ NOTIFY weatherChanged)
  Q_PROPERTY(QVariantList cities MEMBER cities_ NOTIFY citiesChanged)
  Q_PROPERTY(QString error MEMBER error_ NOTIFY changed)
 public:
  explicit SystemStatus(QObject *parent=nullptr);
  double cpu() const {return cpu_;}
  double memory() const {return memory_;}
  double disk() const {return disk_;}
  Q_INVOKABLE void searchCity(const QString &name);
  Q_INVOKABLE void selectCity(int index);
  Q_INVOKABLE void setBrightness(int value);
  Q_INVOKABLE void setVolume(int value);
  Q_INVOKABLE void refreshWeather();
 signals:
  void changed();
  void weatherChanged();
  void citiesChanged();
 private:
  void sample();
  void readVolume();
  QTimer timer_,weatherTimer_;
  QElapsedTimer elapsed_;
  QNetworkAccessManager networkManager_;
  quint64 cpuTotal_=0,cpuIdle_=0,rx_=0,tx_=0;
  double cpu_=0,memory_=0,disk_=0;
  double latitude_=0,longitude_=0;
  bool weatherConfigured_=false;
  unsigned cityGeneration_=0,weatherGeneration_=0;
  int brightness_=100,volume_=-1;
  QString memoryDetail_,memorySharedDetail_,swapDetail_,diskDetail_,download_,upload_,network_,battery_;
  QString weather_=QStringLiteral("设置城市"),weatherCity_,weatherIcon_=QStringLiteral("weather-few-clouds");
  QString error_,sessionPath_;
  QVariantList cities_;
};

class NotificationCenter final : public QObject, protected QDBusContext {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")
  Q_PROPERTY(QVariantList items MEMBER items_ NOTIFY changed)
  Q_PROPERTY(int unread MEMBER unread_ NOTIFY changed)
  Q_PROPERTY(QString latestSummary MEMBER latestSummary_ NOTIFY toast)
  Q_PROPERTY(QString latestBody MEMBER latestBody_ NOTIFY toast)
 public:
  explicit NotificationCenter(QObject *parent=nullptr);
 public slots:
  Q_SCRIPTABLE QStringList GetCapabilities() const;
  Q_SCRIPTABLE QString GetServerInformation(QString &vendor,QString &version,QString &specVersion) const;
  Q_SCRIPTABLE uint Notify(const QString &app,uint replacesId,const QString &icon,const QString &summary,
                          const QString &body,const QStringList &actions,const QVariantMap &hints,int timeout);
  Q_SCRIPTABLE void CloseNotification(uint id);
  Q_INVOKABLE void clear();
  Q_INVOKABLE void markRead();
  Q_INVOKABLE void dismiss(uint id);
 signals:
  void changed();
  void toast();
  Q_SCRIPTABLE void NotificationClosed(uint id,uint reason);
 private:
  QVariantList items_;
  uint nextId_=1;
  int unread_=0;
  QString latestSummary_,latestBody_;
};
