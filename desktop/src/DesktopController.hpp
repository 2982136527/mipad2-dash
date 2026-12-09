#pragma once
#include <QAbstractListModel>
#include <QJsonArray>
#include <QProcess>
#include <QTimer>
#include <QQueue>
#include <QVariantList>
#include <QLocalSocket>
#include <QJsonObject>

struct DesktopApplication {
  QString name;
  QString icon;
  QString desktopId;
  QString executable;
};

class DesktopController final : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(QString workspace READ workspace NOTIFY workspaceChanged)
  Q_PROPERTY(QString activeApp MEMBER activeApp_ NOTIFY windowsChanged)
  Q_PROPERTY(int windowCount READ windowCount NOTIFY windowsChanged)
  Q_PROPERTY(QVariantList applications READ applications CONSTANT)
  Q_PROPERTY(QString error READ error NOTIFY errorChanged)
  Q_PROPERTY(bool refreshBusy READ refreshBusy NOTIFY refreshBusyChanged)
  Q_PROPERTY(bool keyboardVisible READ keyboardVisible NOTIFY keyboardVisibleChanged)
  Q_PROPERTY(bool autoPopupKeyboard READ autoPopupKeyboard WRITE setAutoPopupKeyboard NOTIFY autoPopupKeyboardChanged)
  Q_PROPERTY(bool dashboardPaused READ dashboardPaused CONSTANT)

 public:
  enum Role { NameRole = Qt::UserRole + 1, IconRole, AppIdRole, ContainerRole, FocusedRole, MinimizedRole };
  explicit DesktopController(QObject *parent = nullptr);
  ~DesktopController() override;

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;
  QString workspace() const { return workspace_; }
  QVariantList applications() const;
  QString error() const { return error_; }
  bool refreshBusy() const { return refreshBusy_; }
  bool keyboardVisible() const { return keyboardVisible_; }
  bool autoPopupKeyboard() const { return autoPopupKeyboard_; }
  void setAutoPopupKeyboard(bool enabled);
  bool dashboardPaused() const;
  Q_INVOKABLE void toggleKeyboard();
  Q_INVOKABLE void showKeyboard();
  Q_INVOKABLE void hideKeyboard();

  Q_INVOKABLE void refresh();
  Q_INVOKABLE void launch(const QString &desktopId);
  Q_INVOKABLE void focusWindow(qulonglong containerId);
  Q_INVOKABLE void closeWindow(qulonglong containerId);
  Q_INVOKABLE void requestQuit();
  Q_INVOKABLE void minimizeWindow(qulonglong containerId);
  Q_INVOKABLE void launchFiles();
  Q_INVOKABLE void launchOrFocus(const QString &appId,const QString &desktopId);
  Q_INVOKABLE bool isRunning(const QString &appId) const;
  int windowCount() const {return windows_.size();}

 signals:
  void workspaceChanged();
  void windowsChanged();
  void errorChanged();
  void refreshBusyChanged();
  void keyboardVisibleChanged();
  void autoPopupKeyboardChanged();

 private slots:
  void ipcReadyRead();
  void ipcFinished(int exitCode, QProcess::ExitStatus status);
  void subscriptionReadyRead();
  void scheduleRefresh();
  void refreshKeyboardSettings();
  void keyboardPropertiesChanged(const QString &interface,const QVariantMap &properties,const QStringList &invalidated);

 private:
  struct Window { QString name; QString appId; qulonglong containerId = 0; bool focused = false; bool minimized=false; QJsonObject geometry; };
  struct PendingIpc { QString operation; QByteArray output; };
  void runIpc(const QStringList &arguments, const QString &operation);
  void applyTree(const QByteArray &json);
  void updateWindows(const QVector<Window> &windows,const QString &activeApp);
  void collectWindows(const QJsonArray &nodes, QVector<Window> &windows, QString &workspace) const;
  void rebuildApplications();
  void setError(const QString &error);

  void effectCommand(const QString &method,const QJsonObject &data={});
  void effectResponse();
  void applyEffectWindows(const QJsonArray &nodes);
  QString windowIcon(const QString &appId) const;
  void setKeyboardVisible(bool visible);
  bool effects_=qEnvironmentVariableIsSet("WAYFIRE_SOCKET");
  QLocalSocket effectSocket_;
  QLocalSocket eventSocket_;
  QByteArray effectBuffer_,eventBuffer_;
  QQueue<QString> effectPending_;
  QHash<qulonglong,QJsonObject> keyboardGeometry_;
  QString activeApp_=QStringLiteral("桌面");
  QVector<Window> windows_;
  QVector<DesktopApplication> applications_;
  QString workspace_;
  QString error_;
  QProcess subscription_;
  QProcess ipc_;
  QTimer refreshTimer_;
  QByteArray subscriptionBuffer_;
  PendingIpc pendingIpc_;
  QQueue<QPair<QStringList,QString>> commands_;
  bool refreshBusy_ = false;
  bool quitRequested_ = false;
  bool keyboardVisible_ = false;
  bool autoPopupKeyboard_ = true;
};
