#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariant>
#include <memory>

#include "audioinput.h"
#include "catalog.h"
#include "editor.h"
#include "preset.h"
#include "settings.h"

class Theme;

// The app's state: which preset is showing and when it changes, the drift
// of the colors, the title, and what the renderer draws. It owns the parts
// QML reaches as singletons of their own: what you've set (Settings), the
// presets and lists (Catalog), the preset showing as a document (Editor),
// and the music coming in (Audio). QML steers this as Backend; the renderer
// reads the compiled preset and the audio from it.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QStringList paletteColors READ paletteColors NOTIFY paletteChanged)
    // Set by the window while glass can't work, whatever the setting says.
    Q_PROPERTY(bool glassHeld MEMBER m_glassHeld)
    Q_PROPERTY(QString activePalette READ effectivePalette NOTIFY paletteChanged)
    // What the About screen shows: this copy's version and build, the
    // system it runs on, what is in its library, and where it keeps things.
    Q_PROPERTY(QVariantMap about READ about NOTIFY aboutChanged)

public:
    // Tests pass a temporary folder and listen = false, so nothing touches
    // the real configuration or the sound system.
    explicit Backend(const QString &configDirectory = {}, bool listen = true, QObject *parent = nullptr);
    ~Backend() override;

    void setTheme(Theme *theme);
    // Shows the named preset or preset file; false with a message if it can't.
    bool open(const QString &nameOrPath, QString *error = nullptr);

    QVariantMap about() const;
    // The colors the preset showing is drawn in, the palette picked or the
    // drift's in place of its own.
    QStringList paletteColors() const;
    bool glassHeld() const { return m_glassHeld; }
    // The track now playing, for the title drawn into the picture.
    void setTrack(const QString &title, const QString &artist);

    // Changing preset.
    Q_INVOKABLE void next();
    Q_INVOKABLE void previous();
    Q_INVOKABLE void random();
    Q_INVOKABLE bool select(const QString &name);
    // The one preset no list shows, kept apart from the library under
    // :/secret (the window shows it for the Konami code). It plays like any
    // other, but it can't be saved, so it never joins the library.
    Q_INVOKABLE void showSecret();
    // A new preset put together from parts of others: one's motion, another's
    // layers, a third's colors and finish. False if nothing workable came up.
    Q_INVOKABLE bool mashup();
    // The one showing in Favorites or out of it again, which says which it
    // was. (Any other preset goes in or out through the Catalog.)
    Q_INVOKABLE bool toggleFavorite();
    // The one showing in Skipped or out of it again, which says which it
    // was; true when it is skipped now, for the window to move on.
    Q_INVOKABLE bool toggleSkipped();
    // What is going on right now, for the debug overlay: when the preset
    // changes next and why not, the levels as formulas see them, and so on.
    Q_INVOKABLE QVariantMap stats() const;

    // For the About screen: puts text on the clipboard, and opens the
    // folder of your presets ("presets") or of the settings ("settings") in
    // the file manager, making it first if it isn't there yet.
    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE bool openFolder(const QString &which);

    // For the renderer, called while the window's thread is paused: the
    // document's compiled form, and how long the change to it takes.
    const CompiledPreset &compiled() const { return m_editor.compiled(); }
    int compiledRevision() const { return m_editor.compiledRevision(); }
    double pendingBlend() const { return m_blend; }
    // The palette in place of the preset's own, if any: wherever the drift
    // has got to, or else the user's pick. None while the preset is being
    // edited, so its own palette shows as it is changed.
    QString effectivePalette() const {
        // The secret preset keeps its own colors: its look is the point.
        if (m_editor.editing() || m_editor.secret())
            return QString();
        return m_settings.colorDrift() && !m_driftPalette.isNull() ? m_driftPalette : m_settings.paletteOverride();
    }
    int transitionIndex() const { return qMax(0, int(presets::transitionStyles().indexOf(m_settings.transition()))); }
    const QList<CompiledPreset> &visitorPool() const { return m_visitorPool; }
    double visitorRate() const { return m_settings.visitors() ? 1.0 : 0.0; }
    QImage titleImage() const { return m_settings.titleStyle() == "picture" ? m_titleImage : QImage(); }
    int titleRevision() const { return m_titleRevision; }
    double progress() const;
    ThemeColors themeColors() const;
    int themeRevision() const { return m_themeRevision; }

    // What Trance hears (QML's Audio). It goes with the backend, which
    // outlives the window and so the thread that draws.
    AudioInput &audio() { return m_audio; }
    // What the user has set (QML's Settings), which goes with the backend too.
    Settings &settings() { return m_settings; }
    // The presets and the lists (QML's Catalog), which go with it too.
    Catalog &catalog() { return m_catalog; }
    Library &library() { return m_catalog.library(); }
    // The preset showing, as a document (QML's Editor).
    Editor &editor() { return m_editor; }

signals:
    void paletteChanged();
    void aboutChanged();
    // A short message for the window to show and let fade.
    void notice(const QString &message);

private:
    void load(int index, double blend);
    // The one showing in the list or out of it, saying which.
    bool toggleCurrentIn(const QString &list);
    // Opens a preset in the editor, to show with that change.
    void adopt(const QJsonObject &json, const QString &name, bool saved, double blend, bool remember = true,
               bool secret = false);
    // What the editor's document became, for the renderer to draw.
    void documentChanged(Editor::Kind kind);
    void advance(bool automatic);
    bool mashup(double blend);
    double quickBlend() const { return qMin(m_settings.blendSeconds(), 1.2); }
    void tick();
    void store(const QString &key, const QVariant &value);

    // What the user has set (QML's Settings), and the file it is kept in;
    // then the presets, whose filters are kept in that file too, and the
    // one showing, which is saved among them.
    Settings m_settings;
    Catalog m_catalog;
    Editor m_editor;
    bool m_starting = true;
    Theme *m_theme = nullptr;
    int m_themeRevision = 0;
    // How long the change to the document opened next takes, when this
    // opened it; otherwise (a new preset) the usual change.
    double m_opening = -1;
    double m_blend = 0;
    int m_drawnRevision = 0;

    bool m_glassHeld = false;
    // Where the mash-up showing took each part from: motion, layers, look
    // and background. Empty for anything else.
    QStringList m_mashupParts;
    QString m_driftPalette; // null until the drift first moves
    QElapsedTimer m_sinceDrift, m_sinceSources;
    double m_driftAfter = 30;
    QList<CompiledPreset> m_visitorPool;
    QImage m_titleImage;
    int m_titleRevision = 0;

    AudioInput m_audio;
    QElapsedTimer m_sinceChange;
    QTimer m_tick;
};
