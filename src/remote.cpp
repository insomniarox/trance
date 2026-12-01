#include "remote.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QStandardPaths>

#include "audiocapture.h"
#include "editor.h"
#include "settings.h"
#include "show.h"

namespace remote {

QString defaultName() {
#ifdef Q_OS_WIN
    // Pipes are named for the whole machine, so the user's name goes in.
    return "trance-" + qEnvironmentVariable("USERNAME", "user");
#else
    // The directory only its user can get into, and which goes at logout.
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/trance.sock";
#endif
}

Server::Server(Show &show, Settings &settings, const Editor &editor, QObject *parent, const QString &name)
    : QObject(parent), m_show(show), m_settings(settings), m_editor(editor) {
    // A window that is already there keeps the place. If nobody answers,
    // whatever is in the way was left behind by a window that crashed.
    QLocalSocket probe;
    probe.connectToServer(name);
    if (probe.waitForConnected(200))
        return;
    QLocalServer::removeServer(name);
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server.listen(name))
        return;
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *client = m_server.nextPendingConnection()) {
            connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
            connect(client, &QLocalSocket::readyRead, client, [this, client] {
                if (!client->canReadLine())
                    return;
                const QString request = QString::fromUtf8(client->readLine()).trimmed();
                const QString word = request.section(' ', 0, 0);
                const QString reply = answer(word, request.section(' ', 1));
                client->write(reply.toUtf8() + '\n');
                client->flush();
                // The answer is on its way before the window goes.
                if (word == "Quit" && reply == "ok") {
                    client->waitForBytesWritten(1000);
                    QMetaObject::invokeMethod(this, m_quit, Qt::QueuedConnection);
                }
                client->disconnectFromServer();
            });
        }
    });
}

QString Server::answer(const QString &word, const QString &argument) {
    const auto yes = [](bool done) { return QString(done ? "ok" : "no"); };
    // Changing preset or quitting from a key binding would throw away what
    // is being edited without asking, as the window itself never does:
    // refused, and said why, so the command can pass it on.
    static const QStringList changes{"Next", "Previous", "Random", "Select", "Mashup", "Quit"};
    if (changes.contains(word) && m_editor.dirty())
        return "unsaved";
    if (word == "Next")
        m_show.next();
    else if (word == "Previous")
        m_show.previous();
    else if (word == "Random")
        m_show.random();
    else if (word == "ToggleLock")
        m_settings.setLocked(!m_settings.locked());
    else if (word == "Select") {
        // Listed, but it couldn't be shown (it doesn't compile, or its file
        // went), which the window says in a notice: not "no such preset".
        bool found = false;
        return m_show.select(argument, &found) ? QString("ok") : found ? QString("broken") : QString("no");
    } else if (word == "Mashup")
        return yes(m_show.mashup());
    else if (word == "Current")
        return "ok " + m_editor.name();
    else if (word == "State") {
        // Compact, so a name with spaces or quotes in it stays one line.
        const QJsonObject state{{"preset", m_editor.name()}, {"source", m_settings.source()},
                                {"locked", m_settings.locked()}};
        return "ok " + QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Compact));
    }
    else if (word == "Source") {
        // Listens to something else: an id as `trance sources` prints them,
        // or an application's name.
        if (argument.trimmed().isEmpty())
            return "no";
        m_settings.setSource(AudioCapture::isSource(argument) ? argument : "app:" + argument);
    } else if (word == "Version")
        return "ok " + QCoreApplication::applicationVersion();
    else if (word != "Quit")
        return "unknown";
    return "ok";
}

bool send(const QString &request, QString *reply, const QString &name, int timeoutMs) {
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(timeoutMs))
        return false;
    socket.write(request.toUtf8() + '\n');
    QElapsedTimer waited;
    waited.start();
    while (!socket.canReadLine()) {
        const qint64 left = timeoutMs - waited.elapsed();
        if (left <= 0 || !socket.waitForReadyRead(int(left)))
            break;
    }
    if (!socket.canReadLine())
        return false;
    *reply = QString::fromUtf8(socket.readLine()).trimmed();
    return true;
}

} // namespace remote
