#include "InputMethod.hpp"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDebug>
#include <QSettings>
#include <QFile>
#include <QStandardPaths>
#include <QGuiApplication>
#include <QtGui/qguiapplication_platform.h>
#include <algorithm>
#include <cstring>
#include <wayland-client.h>
#include "input-method-v1-client.h"

static const zwp_input_method_v1_listener methodListener = {
    .activate = [](void *data, zwp_input_method_v1 *im, zwp_input_method_context_v1 *ctx)
    { InputMethod::onActivate(data, im, ctx); },
    .deactivate = [](void *data, zwp_input_method_v1 *im, zwp_input_method_context_v1 *ctx)
    { InputMethod::onDeactivate(data, im, ctx); },
};

static const wl_registry_listener registryListener = {
    .global = [](void *data, wl_registry *reg, uint32_t name, const char *interface, uint32_t version)
    { InputMethod::onGlobal(data, reg, name, interface, version); },
    .global_remove = [](void *, wl_registry *, uint32_t) {},
};

InputMethod::InputMethod(QObject *parent):QObject(parent) {
  auto *native=qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
  if(!native)return;
  display_=native->display();
  if(!display_)return;
  registry_=wl_display_get_registry(display_);
  wl_registry_add_listener(registry_,&registryListener,this);
  wl_display_roundtrip(display_);
  QSettings settings;
  autoPopup_=settings.value(QStringLiteral("keyboard/auto-popup"),true).toBool();
  auto bus=QDBusConnection::sessionBus();
  if(bus.registerService(QStringLiteral("sm.puri.OSK0")))
    bus.registerObject(QStringLiteral("/sm/puri/OSK0"),this,
        QDBusConnection::ExportScriptableSlots|QDBusConnection::ExportScriptableProperties);
}

InputMethod::~InputMethod() {
  if(context_)zwp_input_method_context_v1_destroy(context_);
  if(method_)zwp_input_method_v1_destroy(method_);
  if(registry_)wl_registry_destroy(registry_);
}

void InputMethod::onGlobal(void *data, wl_registry *reg, unsigned name, const char *interface, unsigned version) {
  auto *self=static_cast<InputMethod*>(data);
  if(std::strcmp(interface,zwp_input_method_v1_interface.name)!=0)return;
  self->method_=static_cast<zwp_input_method_v1*>(wl_registry_bind(reg,name,&zwp_input_method_v1_interface,std::min(version,1u)));
  zwp_input_method_v1_add_listener(self->method_,&methodListener,self);
}

void InputMethod::onActivate(void *data, zwp_input_method_v1 *, zwp_input_method_context_v1 *ctx) {
  auto *self=static_cast<InputMethod*>(data);
  if(self->context_&&self->context_!=ctx)zwp_input_method_context_v1_destroy(self->context_);
  self->context_=ctx;
  self->active_=true;
  emit self->activeChanged();
  // A fresh text request clears the "user folded me away" latch; whether that
  // raises the keyboard is the auto-popup switch's call.
  self->dismissed_=false;
  if(self->autoPopup_)self->applyVisible(true,false);
}

void InputMethod::onDeactivate(void *data, zwp_input_method_v1 *, zwp_input_method_context_v1 *ctx) {
  auto *self=static_cast<InputMethod*>(data);
  if(self->context_==ctx){zwp_input_method_context_v1_destroy(self->context_);self->context_=nullptr;}
  self->active_=false;
  emit self->activeChanged();
  self->dismissed_=false;
  self->applyVisible(false,false);
}

void InputMethod::publishProperties() {
  QDBusMessage signal=QDBusMessage::createSignal(QStringLiteral("/sm/puri/OSK0"),
      QStringLiteral("org.freedesktop.DBus.Properties"),QStringLiteral("PropertiesChanged"));
  signal<<QStringLiteral("sm.puri.OSK0")
        <<QVariantMap{{QStringLiteral("Visible"),visible_},{QStringLiteral("AutoPopup"),autoPopup_}}
        <<QStringList();
  QDBusConnection::sessionBus().send(signal);
}

void InputMethod::applyVisible(bool visible,bool byUser) {
  // Hiding on the user's own tap latches, so the field they are still typing in
  // cannot immediately raise the keyboard again.
  if(byUser)dismissed_=!visible;
  if(visible_==visible)return;
  visible_=visible;
  emit visibleChanged();
  publishProperties();
}

void InputMethod::SetVisible(bool visible) {
  applyVisible(visible,true);
}

void InputMethod::RequestVisible() {
  // An application asked for a keyboard: obey the auto-popup switch, and stay
  // hidden when the user already folded it away for this field.
  dismissed_=false;
  if(autoPopup_)applyVisible(true,false);
}

void InputMethod::SetAutoPopup(bool enabled) {
  if(autoPopup_==enabled)return;
  autoPopup_=enabled;
  QSettings settings;
  settings.setValue(QStringLiteral("keyboard/auto-popup"),autoPopup_);
  settings.sync();
  emit autoPopupChanged();
  publishProperties();
}

void InputMethod::hide() {
  applyVisible(false,true);
}

QString InputMethod::voicePath() {
  const QString runtime=QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
  return (runtime.isEmpty()?QStringLiteral("/tmp"):runtime)+QStringLiteral("/latte-voice.raw");
}

void InputMethod::commitText(const QString &text) {
  if(text.isEmpty())return;
  QProcess::startDetached(QStringLiteral("wtype"),{QStringLiteral("--"),text});
}

void InputMethod::sendKey(unsigned) {
  // Keys are injected by name instead; kept for API symmetry.
}

void InputMethod::typeKey(const QString &name) {
  QProcess::startDetached(QStringLiteral("wtype"),{QStringLiteral("-k"),name});
}

void InputMethod::startVoice() {
  if(recording_)return;
  if(recorder_){recorder_->deleteLater();recorder_=nullptr;}
  captureBuffer_.clear();
  recorder_=new QProcess(this);
  connect(recorder_,&QProcess::readyReadStandardOutput,this,[this]{
    if(recorder_)captureBuffer_.append(recorder_->readAllStandardOutput());
  });
  recorder_->start(QStringLiteral("arecord"),{QStringLiteral("-q"),QStringLiteral("-D"),QStringLiteral("plughw:0,0"),
      QStringLiteral("-f"),QStringLiteral("S16_LE"),QStringLiteral("-r"),QStringLiteral("16000"),
      QStringLiteral("-c"),QStringLiteral("1"),QStringLiteral("-t"),QStringLiteral("raw"),QStringLiteral("-")});
  if(!recorder_->waitForStarted(1500)){recorder_->deleteLater();recorder_=nullptr;return;}
  recording_=true;emit recordingChanged();
}

void InputMethod::stopVoice() {
  if(!recording_)return;
  recording_=false;emit recordingChanged();
  if(recorder_){recorder_->terminate();recorder_->waitForFinished(1200);captureBuffer_.append(recorder_->readAllStandardOutput());recorder_->deleteLater();recorder_=nullptr;}
  QFile capture(voicePath());
  if(capture.open(QIODevice::WriteOnly)){capture.write(captureBuffer_);capture.close();}
  if(captureBuffer_.size()>12000)transcribe();
}

void InputMethod::transcribe() {
  auto *p=new QProcess(this);
  connect(p,&QProcess::finished,this,[this,p](int code,QProcess::ExitStatus){
    const QString text=QString::fromUtf8(p->readAllStandardOutput()).trimmed();
    if(!code&&!text.isEmpty()){commitText(text);emit voiceText(text);}
    p->deleteLater();
  });
  p->start(QStringLiteral("python3"),{QStringLiteral("/opt/mipad-desktop/scripts/voice-transcribe"),voicePath()});
}
