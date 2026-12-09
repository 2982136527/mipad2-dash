#include "DesktopController.hpp"
#include "SystemStatus.hpp"
#include "FileModel.hpp"
#include "InputMethod.hpp"
#include <QGuiApplication>
#include <QLocale>
#include <QQuickStyle>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <LayerShellQt/Shell>
#include <cstdio>
#include <unistd.h>

int main(int argc,char **argv) {
  if(geteuid()==0){std::fputs("mipad-shell refuses to run as root\n",stderr);return 1;}
  if(!qEnvironmentVariableIsSet("WAYLAND_DISPLAY")||!qEnvironmentVariableIsSet("XDG_RUNTIME_DIR")){
    std::fputs("mipad-shell requires an active Wayland login session\n",stderr);return 1;
  }
  const bool fileMode=argc>1&&QByteArray(argv[1])=="--files";
  const bool keyboardMode=argc>1&&QByteArray(argv[1])=="--keyboard";
  if(!fileMode)LayerShellQt::Shell::useLayerShell();
  else qunsetenv("QT_WAYLAND_SHELL_INTEGRATION");
  QLocale::setDefault(QLocale(QLocale::Chinese,QLocale::China));
  QGuiApplication app(argc,argv);
  QCoreApplication::setOrganizationName(QStringLiteral("Latte"));
  QCoreApplication::setApplicationName(fileMode?QStringLiteral("latte-files"):keyboardMode?QStringLiteral("latte-keyboard"):QStringLiteral("latte-shell"));
  QGuiApplication::setDesktopFileName(fileMode?QStringLiteral("latte-files"):QStringLiteral("latte-shell"));
  QQuickStyle::setStyle(QStringLiteral("Basic"));
  QQmlApplicationEngine engine;
  if(keyboardMode){
    auto *im=new InputMethod(&engine);
    engine.rootContext()->setContextProperty(QStringLiteral("im"),im);
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/MiPad/Shell/qml/Keyboard.qml")));
  }else if(fileMode){
    auto *files=new FileModel(&engine);
    if(argc>2)files->navigate(QString::fromLocal8Bit(argv[2]));
    engine.rootContext()->setContextProperty(QStringLiteral("files"),files);
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/MiPad/Shell/qml/Files.qml")));
  }else{
    auto *controller=new DesktopController(&engine);
    auto *system=new SystemStatus(&engine);
    auto *notifications=new NotificationCenter(&engine);
    engine.rootContext()->setContextProperty(QStringLiteral("desktop"),controller);
    engine.rootContext()->setContextProperty(QStringLiteral("systemStatus"),system);
    engine.rootContext()->setContextProperty(QStringLiteral("notifications"),notifications);
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/MiPad/Shell/qml/Main.qml")));
  }
  if(engine.rootObjects().isEmpty())return 1;
  return app.exec();
}
