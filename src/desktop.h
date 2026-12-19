#pragma once

#include <QByteArray>
#include <QHash>
#include <QLockFile>
#include <QObject>
#include <QPointF>
#include <QStringList>
#include <memory>

class QQuickWindow;
class QScreen;
class QSocketNotifier;
class Show;

// Trance as part of the desktop: `trance wallpaper`, behind the windows, and
// `trance screensaver`, over everything. Both are the picture and nothing
// else, on every screen, through the compositor's layer shell, so they are
// for Wayland compositors that have one (Hyprland, Sway, KDE Plasma).
//
// They show what the window is set to show, but never change it: each runs
// on a copy of the configuration folder, made when it starts. Which of them
// runs when is left to whoever starts them, such as the Omarchy plugin.
namespace desktop {

// Names the Omarchy plugin finds Trance's windows by, from outside: every
// window's app id (Hyprland's class), and the layer-shell scope of each
// kind. Renamed, the plugin no longer sees Trance running, or draws its
// wallpaper under Trance's screensaver; nothing here would fail, so
// commandsDoWhatTheySay pins them.
inline constexpr char AppId[] = "trance";
inline constexpr char ScreensaverScope[] = "trance-screensaver";
inline constexpr char WallpaperScope[] = "trance-wallpaper";

// Copies settings, lists and presets to a folder that is emptied first, with
// glass set as asked. The demo track, which would play out loud, becomes
// what else is playing. False if the folder can't be written.
bool copyConfig(const QString &from, const QString &to, bool glass);

// Says when somebody is back: a key, a button, the wheel, a touch, or the
// pointer moved by more than a nudge of the table.
class Dismissal : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    bool eventFilter(QObject *watched, QEvent *event) override;
    // A window that goes with its screen: another can be made at its address.
    void forget(QObject *window) { m_seen.remove(window); }

signals:
    void dismissed();

private:
    // Where the pointer was first seen on each window: appearing under it
    // counts as no movement.
    QHash<QObject *, QPointF> m_seen;
};

// What whoever started the wallpaper says on its standard input, a word to
// a line: `hide` takes it off the desktop, and `show` brings it back as it
// was rather than started over, at once either way. Anything else is passed
// over, and the end of the input changes nothing. Not on Windows, which has
// no wallpaper.
class Orders : public QObject {
    Q_OBJECT
public:
    // Reads file: the standard input, but for tests.
    explicit Orders(int file, QObject *parent = nullptr);
    // False once the input has ended.
    bool listening() const;

signals:
    void hidden(bool hidden);

private:
    void readable();

    int m_file;
    QSocketNotifier *m_notifier = nullptr;
    QByteArray m_line;
};

// One run of either command. Made before the App, which it has a folder
// for, and shown once the rest is there.
class Session {
public:
    Session();
    ~Session();

    static bool isCommand(const QString &word) { return word == "wallpaper" || word == "screensaver"; }
    // Takes the arguments, the only such run's lock, and the copy. False,
    // with the reason, if it can't run.
    bool begin(const QStringList &arguments, QString *error);
    QString folder() const { return m_folder; }
    void show(Show &show);
    // The windows, which have to go before what they draw.
    void hide();

private:
    void cover(QScreen *screen);
    void setHidden(bool hidden);

    bool m_screensaver = false, m_glass = false, m_hidden = false;
    Show *m_show = nullptr;
    QString m_folder;
    std::unique_ptr<QLockFile> m_lock;
    Dismissal m_dismissal;
    std::unique_ptr<Orders> m_orders;
    QHash<QScreen *, QQuickWindow *> m_windows;
};

} // namespace desktop
