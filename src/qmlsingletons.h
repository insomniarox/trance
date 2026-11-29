#pragma once

// The objects main() makes, handed to QML as its singletons Theme and
// NowPlaying. (App's stand-in is with it, in app.h.)
//
// Each of those classes can be made without arguments, and for such a class
// QML_SINGLETON makes a new one for the engine and never asks a static
// create(). A new App would have read the real settings and listened to
// the music on its own, beside the one the picture is drawn from. A
// QML_FOREIGN stand-in with a create() is Qt's way of handing QML an object
// that already exists. (AudioInput can't be made without arguments, so it
// declares itself.)

#include <QJSEngine>
#include <QtQml/qqmlregistration.h>

#include "nowplaying.h"
#include "theme.h"

namespace qmlsingletons {

// Made and kept by main(), not by the engine.
template <typename T> T *handOver(T *object) {
    if (object)
        QJSEngine::setObjectOwnership(object, QJSEngine::CppOwnership);
    return object;
}

} // namespace qmlsingletons

struct ThemeSingleton {
    Q_GADGET
    QML_FOREIGN(Theme)
    QML_NAMED_ELEMENT(Theme)
    QML_SINGLETON

public:
    static Theme *create(QQmlEngine *, QJSEngine *) { return qmlsingletons::handOver(Theme::shared()); }
};

struct NowPlayingSingleton {
    Q_GADGET
    QML_FOREIGN(NowPlaying)
    QML_NAMED_ELEMENT(NowPlaying)
    QML_SINGLETON

public:
    static NowPlaying *create(QQmlEngine *, QJSEngine *) { return qmlsingletons::handOver(NowPlaying::shared()); }
};
