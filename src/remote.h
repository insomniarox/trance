#pragma once

#include <QCoreApplication>
#include <QLocalServer>
#include <QString>
#include <functional>

class Editor;
class Settings;
class Show;

// How `trance next` and friends reach a running window, so a key binding
// can steer it: over a local socket, which is a Unix socket on Linux and a
// named pipe on Windows. One line goes each way. The command sends a word
// and, where it takes one, a space and what it is about ("Select Neon
// Tunnel"); the window answers "ok", "ok" and a value, or "no". A change of
// preset, or quitting, while there are unsaved changes is answered
// "unsaved" and not done. A word the window doesn't know is answered
// "unknown" (before 0.4.3, "no").
//
// The words: Next, Previous, Random, Select, Mashup, ToggleLock, Current,
// Source, since 0.4.3 Version ("ok 0.4.3") and Quit, and since 0.4.4 State, which
// answers what Current, Source and ToggleLock act on as one line of JSON:
// ok {"preset":"Neon Tunnel","source":"system","locked":false}. After 0.5.0,
// Open, which shows a preset's file ("Open /home/me/glow.json"), as a second
// `trance open` hands it over. Scripts and the Omarchy plugin rely on them,
// so words are only added: renaming or removing one, or a key of State's,
// breaks them.
namespace remote {

// Where a window listens: one place for each user.
QString defaultName();

// The lock a window holds for as long as it is open, so only one is: a
// second start hands what it was asked to open to the first (handOver in
// cli.h) and goes. Two windows would each keep their own copy of the
// settings, lists and presets, and overwrite each other's.
QString lockPath();

// The window's side. Only the window holding the lock makes one, so it
// takes the place from whatever a window that crashed left there.
class Server : public QObject {
public:
    // Steers what shows; holds the preset while the document has unsaved
    // changes; locks and listens through the settings.
    Server(Show &show, Settings &settings, const Editor &editor, QObject *parent = nullptr,
           const QString &name = defaultName());

    bool isListening() const { return m_server.isListening(); }

    // What Quit does once it has answered; quitting the app, but for tests.
    void setQuit(std::function<void()> quit) { m_quit = std::move(quit); }

private:
    // Longer than any request, in bytes; one longer is not answered.
    static constexpr qint64 MaxRequest = 4096;

    void welcome();
    QString answer(const QString &word, const QString &argument);
    // Select a listed preset, or Open a file: "ok", "broken" or "no".
    QString showPreset(const QString &word, const QString &argument);

    Show &m_show;
    Settings &m_settings;
    const Editor &m_editor;
    const QString m_name;
    QLocalServer m_server;
    std::function<void()> m_quit = [] { QCoreApplication::quit(); };
};

// The command's side: sends one request and waits for the answer. A
// window that took the request but gave no answer in time is told apart
// from none being there, as it may still carry the request out.
enum class Sent { NoWindow, NoAnswer, Answered };
Sent send(const QString &request, QString *reply, const QString &name = defaultName(), int timeoutMs = 2000);

} // namespace remote
