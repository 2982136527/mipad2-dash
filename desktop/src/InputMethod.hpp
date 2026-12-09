#pragma once
#include <QObject>
#include <QByteArray>
#include <QProcess>
#include <cstdint>

struct zwp_input_method_v1;
struct zwp_input_method_context_v1;
struct wl_display;
struct wl_registry;

/**
 * On-screen keyboard backend. The input-method-v1 context is used only to learn
 * when a text field wants a keyboard; text itself is injected through the
 * virtual-keyboard protocol (wtype), which Wayfire relays to the focused client.
 */
class InputMethod final : public QObject {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "sm.puri.OSK0")
  Q_PROPERTY(bool active READ active NOTIFY activeChanged)
  Q_PROPERTY(bool visible READ visible NOTIFY visibleChanged)
  Q_PROPERTY(bool AutoPopup READ autoPopup NOTIFY autoPopupChanged)
  Q_PROPERTY(bool recording READ recording NOTIFY recordingChanged)
  Q_PROPERTY(bool Visible READ visible NOTIFY visibleChanged)
 public:
  static void onGlobal(void *data, wl_registry *reg, unsigned name, const char *interface, unsigned version);
  static void onActivate(void *data, zwp_input_method_v1 *method, zwp_input_method_context_v1 *context);
  static void onDeactivate(void *data, zwp_input_method_v1 *method, zwp_input_method_context_v1 *context);

  explicit InputMethod(QObject *parent=nullptr);
  ~InputMethod() override;
  bool active() const { return active_; }
  bool visible() const { return visible_; }
  bool autoPopup() const { return autoPopup_; }
  bool recording() const { return recording_; }
  Q_INVOKABLE void commitText(const QString &text);
  Q_INVOKABLE void sendKey(unsigned sym);
  Q_INVOKABLE void backspace() { typeKey(QStringLiteral("BackSpace")); }
  Q_INVOKABLE void enter() { typeKey(QStringLiteral("Return")); }
  Q_INVOKABLE void hide();
  Q_INVOKABLE void startVoice();
  Q_INVOKABLE void stopVoice();
 public slots:
  Q_SCRIPTABLE void SetVisible(bool visible);
  Q_SCRIPTABLE void RequestVisible();
  Q_SCRIPTABLE void SetAutoPopup(bool enabled);
 signals:
  void activeChanged();
  void visibleChanged();
  void autoPopupChanged();
  void recordingChanged();
  void voiceText(const QString &text);
 private:
  void applyVisible(bool visible, bool byUser);
  void publishProperties();
  void typeKey(const QString &name);
  void transcribe();
  static QString voicePath();
  wl_display *display_=nullptr;
  wl_registry *registry_=nullptr;
  zwp_input_method_v1 *method_=nullptr;
  zwp_input_method_context_v1 *context_=nullptr;
  QProcess *recorder_=nullptr;
  QByteArray captureBuffer_;
  bool active_=false;
  bool visible_=false;
  bool autoPopup_=true;
  bool dismissed_=false;
  bool recording_=false;
};
