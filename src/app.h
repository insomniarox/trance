#pragma once

#include <QJSEngine>
#include <QObject>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include "audioinput.h"
#include "catalog.h"
#include "editor.h"
#include "settings.h"
#include "show.h"

class Theme;

// The app, as its parts: it makes them in the order they need each other
// and keeps them for the app's life, which is longer than the window's and
// so than the thread that draws. What you've set (Settings), the presets and
// lists (Catalog), the preset showing as a document (Editor), the music
// (Audio) and what is on screen (Show) each reach QML as a singleton of
// their own; this one, as App, answers the About screen and passes on what
// any of them has to say.
//
// Only main() and the tests know it: none of the parts include this.
class App : public QObject {
    Q_OBJECT
    // What the About screen shows: this copy's version and build, the
    // system it runs on, what is in its library, and where it keeps things.
    Q_PROPERTY(QVariantMap about READ about NOTIFY aboutChanged)

public:
    // Tests pass a temporary folder and listen = false, so nothing touches
    // the real configuration or the sound system.
    explicit App(const QString &configDirectory = {}, bool listen = true, QObject *parent = nullptr);
    ~App() override;

    // The one QML is given as the singleton App, made by main().
    static void setShared(App *app);
    static App *shared();

    // The desktop theme, whose colors the parts show.
    void setTheme(Theme *theme);

    QVariantMap about() const;
    // For the About screen: puts text on the clipboard, and opens the
    // folder of your presets ("presets") or of the settings ("settings") in
    // the file manager, making it first if it isn't there yet.
    Q_INVOKABLE void copyText(const QString &text);
    // Puts a preset on the clipboard as JSON; the one showing as it stands,
    // with what was changed in it.
    Q_INVOKABLE void copyPreset(const QString &name);
    Q_INVOKABLE bool openFolder(const QString &which);

    Settings &settings() { return m_settings; }
    Catalog &catalog() { return m_catalog; }
    Library &library() { return m_catalog.library(); }
    Editor &editor() { return m_editor; }
    AudioInput &audio() { return m_audio; }
    Show &show() { return m_show; }

signals:
    void aboutChanged();
    // A short message for the window to show and let fade, from any part.
    void notice(const QString &message);

private:
    // Each made from those before it: the settings' file holds the
    // filters, the library holds what the document is saved to, and the
    // show draws on all of them.
    Settings m_settings;
    Catalog m_catalog;
    Editor m_editor;
    AudioInput m_audio;
    Show m_show;
};

// App can be made without arguments, and for such a class QML_SINGLETON
// would make a new one for the engine: this stand-in hands QML main()'s
// (see qmlsingletons.h).
struct AppSingleton {
    Q_GADGET
    QML_FOREIGN(App)
    QML_NAMED_ELEMENT(App)
    QML_SINGLETON

public:
    static App *create(QQmlEngine *, QJSEngine *) {
        App *app = App::shared();
        if (app)
            QJSEngine::setObjectOwnership(app, QJSEngine::CppOwnership);
        return app;
    }
};
