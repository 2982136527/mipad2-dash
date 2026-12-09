#pragma once

#include <QAbstractListModel>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QVariantList>

class FileModel final : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(QString currentPath READ currentPath NOTIFY currentPathChanged)
  Q_PROPERTY(QString error READ error NOTIFY errorChanged)
  Q_PROPERTY(bool canBack READ canBack NOTIFY historyChanged)
  Q_PROPERTY(bool canForward READ canForward NOTIFY historyChanged)
  Q_PROPERTY(int count READ count NOTIFY countChanged)
  Q_PROPERTY(QVariantList shortcuts READ shortcuts CONSTANT)
  Q_PROPERTY(bool showHidden READ showHidden WRITE setShowHidden NOTIFY showHiddenChanged)
  Q_PROPERTY(bool canPaste READ canPaste NOTIFY canPasteChanged)

 public:
  enum Role { NameRole = Qt::UserRole + 1, IconRole, PathRole, DirectoryRole,
              SizeTextRole, ModifiedTextRole };
  explicit FileModel(QObject *parent = nullptr);

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;
  QString currentPath() const { return currentPath_; }
  QString error() const { return error_; }
  bool canBack() const { return historyIndex_ > 0; }
  bool canForward() const { return historyIndex_ + 1 < history_.size(); }
  int count() const { return entries_.size(); }
  QVariantList shortcuts() const;
  bool showHidden() const { return showHidden_; }
  void setShowHidden(bool visible);
  bool canPaste() const { return !copySource_.isEmpty(); }

  Q_INVOKABLE void showKeyboard();
  Q_INVOKABLE void navigate(const QString &path);
  Q_INVOKABLE void open(const QString &path);
  Q_INVOKABLE void back();
  Q_INVOKABLE void forward();
  Q_INVOKABLE void up();
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void search(const QString &query);
  Q_INVOKABLE bool rename(const QString &path, const QString &newName);
  Q_INVOKABLE bool makeFolder(const QString &name);
  Q_INVOKABLE bool trash(const QString &path);
  Q_INVOKABLE void copy(const QString &path);
  Q_INVOKABLE bool paste();

 signals:
  void currentPathChanged();
  void errorChanged();
  void historyChanged();
  void countChanged();
  void showHiddenChanged();
  void canPasteChanged();

 private:
  bool changeDirectory(const QString &path);
  bool validName(const QString &name);
  QString absolutePath(const QString &path) const;
  void setError(const QString &message);
  void reload();

  QFileInfoList entries_;
  QString currentPath_;
  QString error_;
  QString query_;
  QString copySource_;
  QStringList history_;
  int historyIndex_ = -1;
  bool showHidden_ = false;
  QFileSystemWatcher watcher_;
  QTimer refreshTimer_;
};
