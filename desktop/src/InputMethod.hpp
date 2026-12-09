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
  Q_PROPERTY(bool recording READ recording NOTIFY recordingChanged)
  Q_PROPERTY(bool Visible READ active NOTIFY activeChanged)
 public:
  static void onGlobal(void *data, wl_registry *reg, unsigned name, const char *interface, unsigned version);
  static void onActivate(void *data, zwp_input_method_v1 *method, zwp_input_method_context_v1 *context);
  static void onDeactivate(void *data, zwp_input_method_v1 *method, zwp_input_method_context_v1 *context);

  explicit InputMethod(QObject *parent=nullptr);
  ~InputMethod() override;
  bool active() const { return active_; }
  bool recording() const { return recording_; }
  Q_INVOKABLE void commitText(const QString &text);
  Q_INVOKABLE void sendKey(unsigned sym);
  Q_INVOKABLE void backspace() { typeKey(QStringLiteral("BackSpace")); }
  Q_INVOKABLE void enter() { typeKey(QStringLiteral("Return")); }
  Q_INVOKABLE void startVoice();
  Q_INVOKABLE void stopVoice();
 public slots:
  Q_SCRIPTABLE void SetVisible(bool visible);
 signals:
  void activeChanged();
  void recordingChanged();
  void voiceText(const QString &text);
 private:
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
  bool recording_=false;
};
