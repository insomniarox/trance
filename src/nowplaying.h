#pragma once

#include <QObject>
#include <QString>

// The track that is playing, from whichever media player says so (Spotify, a
// browser, mpv, ...), so its title can be shown when it changes.
//
// Who is asked differs by system, and so does the file the asking is in:
// nowplaying_mpris.cpp on Linux, where players say it over MPRIS, and
// nowplaying_smtc.cpp on Windows, where they say it to the system's media
// controls.
class NowPlaying : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString artist READ artist NOTIFY changed)

public:
    explicit NowPlaying(QObject *parent = nullptr);

    // The one QML is given as the singleton NowPlaying, made by whoever made
    // the window and outliving its engine.
    static void setShared(NowPlaying *playing);
    static NowPlaying *shared();

    QString title() const { return m_title; }
    QString artist() const { return m_artist; }

signals:
    void changed();

protected:
    // For the system's side (and a test's stand-in): what is playing now. A track without a title,
    // or the one already showing, changes nothing.
    void take(const QString &title, const QString &artist) {
        if (title.isEmpty() || (title == m_title && artist == m_artist))
            return;
        m_title = title;
        m_artist = artist;
        emit changed();
    }

private:
    QString m_title, m_artist;
};
