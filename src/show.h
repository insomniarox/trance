#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include "audioinput.h"
#include "catalog.h"
#include "editor.h"
#include "preset.h"
#include "settings.h"

class QJSEngine;
class QQmlEngine;
class Theme;

// What is on screen and when it changes: which preset the Editor opens, and
// with what change, the timed change on the beat, mash-ups, the secret
// preset, the colors drifting, the title, and the visitors. QML steers it as
// the singleton Show, and the renderer reads what to draw from it, only
// while the window's thread waits (VisualizerItem's synchronize()).
//
// It uses the others and none of them uses it: the presets (Catalog) to
// choose from, the document (Editor) it opens them in, what you've set
// (Settings), and the music (Audio), which decides when the change lands.
class Show : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QStringList paletteColors READ paletteColors NOTIFY paletteChanged)
    // Set by the window while glass can't work, whatever the setting says.
    Q_PROPERTY(bool glassHeld MEMBER m_glassHeld)
    Q_PROPERTY(QString activePalette READ effectivePalette NOTIFY paletteChanged)
    // The presets a mash-up on screen was put together from (motion, layers,
    // look, background); empty for any other preset. Its name is only the
    // first two, so a preset of yours with a × in its name is never taken
    // for one.
    Q_PROPERTY(QStringList mashupParts READ mashupParts NOTIFY mashupPartsChanged)

public:
    Show(Settings &settings, Catalog &catalog, Editor &editor, AudioInput &audio, QObject *parent = nullptr);
    ~Show() override;

    static void setShared(Show *show);
    static Show *create(QQmlEngine *, QJSEngine *);

    // Opens the preset shown last time, or Neon Tunnel; called once the
    // modules are wired, so that whatever listens hears the first one too.
    void start();
    void setTheme(Theme *theme);
    // Shows the named preset or preset file; false with a message if it can't.
    bool open(const QString &nameOrPath, QString *error = nullptr);

    // The colors the preset showing is drawn in, the palette picked or the
    // drift's in place of its own.
    QStringList paletteColors() const;
    bool glassHeld() const { return m_glassHeld; }
    QStringList mashupParts() const { return m_mashupParts; }
    // The track now playing, for the title drawn into the picture.
    void setTrack(const QString &title, const QString &artist);

    // Held, as a hidden wallpaper is, neither the timed change nor the
    // color drift moves; let go, the time to the next change starts over.
    void setHeld(bool held);

    // Changing preset. Previous goes back to what was showing before, a
    // mash-up never saved included, passing over what the changes leave out;
    // with nothing left to go back to it steps back through the list.
    Q_INVOKABLE void next();
    Q_INVOKABLE void previous();
    Q_INVOKABLE void random();
    // True when it came on; found says whether the library has it at all,
    // for the remote to tell "no such preset" from "it can't be shown".
    Q_INVOKABLE bool select(const QString &name) { return select(name, nullptr); }
    bool select(const QString &name, bool *found);
    // The one preset no list shows, kept apart from the library under
    // :/secret (the window shows it for the Konami code). It plays like any
    // other, but it can't be saved, so it never joins the library.
    Q_INVOKABLE void showSecret();
    // Back to the preset shown last, as after a new one is thrown away.
    Q_INVOKABLE void showLast();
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

    // For the renderer, called while the window's thread waits: the
    // document's compiled form and how long the change to it takes, the
    // palette, the theme, the title, the visitors, and the settings and the
    // music it draws with.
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
    const Settings &settings() const { return m_settings; }
    AudioInput &audio() const { return m_audio; }
    // A shader the driver refused, which the editor lists with the rest.
    void setEngineError(const QString &error) { m_editor.setEngineError(error); }

signals:
    void paletteChanged();
    void mashupPartsChanged();
    // A short message for the window to show and let fade.
    void notice(const QString &message);

private:
    // Something that was showing. A preset of the library is kept by name, so
    // it comes back as it is saved now; anything else, a mash-up or a file
    // opened from elsewhere, as it was opened, with the mash-up's parts. An
    // empty name is nothing to go back to.
    struct Shown {
        QString name;
        QJsonObject json;
        QStringList parts;
    };
    // Shows that preset of the library; false when it can't be shown.
    bool load(int index, double blend);
    // The one showing in the list or out of it, saying which.
    bool toggleCurrentIn(const QString &list);
    // Opens a preset in the editor, to show with that change.
    void adopt(const QJsonObject &json, const QString &name, bool saved, double blend, bool remember = true,
               bool secret = false, bool fromLibrary = false);
    // The preset shown last, as kept for the next start, or Neon Tunnel.
    int lastIndex() const;
    // What the editor's document became, for the renderer to draw.
    void documentChanged(Editor::Kind kind);
    void advance(bool automatic);
    bool mashup(double blend);
    // The note under Blend time in the settings, and the README, say 1.2 s.
    double quickBlend() const { return qMin(m_settings.blendSeconds(), 1.2); }
    QString listedName() const;
    // Shows that one again; false when it can't be, or the changes leave it out.
    bool goBackTo(const Shown &shown);
    // Another document is open: what was showing is something to go back to.
    void keepPast();
    void setMashupParts(const QStringList &parts);
    void tick();
    QString waitingFor() const;
    QVariantMap upNext() const;
    void store(const QString &key, const QVariant &value);

    Settings &m_settings;
    Catalog &m_catalog;
    Editor &m_editor;
    AudioInput &m_audio;
    bool m_starting = true;
    Theme *m_theme = nullptr;
    int m_themeRevision = 0;
    // How long the change to the document opened next takes, when this
    // opened it; otherwise (a new preset) the usual change.
    double m_opening = -1;
    double m_blend = 0;
    int m_drawnRevision = 0;

    bool m_glassHeld = false;
    bool m_held = false;
    // Where the mash-up showing took each part from: motion, layers, look
    // and background. Empty for anything else.
    QStringList m_mashupParts;
    // What previous() goes back to, the newest last.
    static constexpr int PastKept = 64;
    QList<Shown> m_past;
    Shown m_showing;
    bool m_goingBack = false;
    QString m_driftPalette; // null until the drift first moves
    QElapsedTimer m_sinceDrift, m_sinceSources;
    double m_driftAfter = 30;
    QList<CompiledPreset> m_visitorPool;
    QImage m_titleImage;
    int m_titleRevision = 0;

    QElapsedTimer m_sinceChange;
    QTimer m_tick;
};
