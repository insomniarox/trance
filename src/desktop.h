#pragma once

#include <QHash>
#include <QLockFile>
#include <QObject>
#include <QStringList>
#include <memory>

class QQuickWindow;
class QScreen;
class Show;

// Trance as part of the desktop: `trance wallpaper`, behind the windows. It is
// the picture and nothing else, on every screen, through the compositor's
// layer shell, so it is for Wayland compositors that have one (Hyprland, Sway,
// KDE Plasma).
//
// It shows what the window is set to show, but never changes it: it runs on a
// copy of the configuration folder, made when it starts. When it runs is left
// to whoever starts it, such as the Omarchy plugin.
namespace desktop {

// Copies settings, lists and presets to a folder that is emptied first, with
// glass set as asked. The demo track, which would play out loud, becomes
// what else is playing. False if the folder can't be written.
bool copyConfig(const QString &from, const QString &to, bool glass);

// One run of the command. Made before the App, which it has a folder
// for, and shown once the rest is there.
class Session {
public:
    Session();
    ~Session();

    static bool isCommand(const QString &word) { return word == "wallpaper"; }
    // Takes the arguments, the only such run's lock, and the copy. False,
    // with the reason, if it can't run.
    bool begin(const QStringList &arguments, QString *error);
    QString folder() const { return m_folder; }
    void show(Show &show);
    // The windows, which have to go before what they draw.
    void hide();

private:
    void cover(QScreen *screen);

    bool m_glass = false;
    QString m_folder;
    std::unique_ptr<QLockFile> m_lock;
    QObject m_screens; // what listens for them coming and going
    QHash<QScreen *, QQuickWindow *> m_windows;
};

} // namespace desktop
