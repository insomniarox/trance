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
#include "preset.h"
#include "settings.h"

class Theme;

// The app's state: which preset is showing, the copy of it being edited,
// the settings, and the music coming in. QML reads and steers it as
// `backend`; the renderer reads the compiled preset and the audio from it.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString currentName READ currentName NOTIFY currentChanged)
    Q_PROPERTY(bool currentIsYours READ currentIsYours NOTIFY currentChanged)
    Q_PROPERTY(bool currentShadowsBuiltin READ currentShadowsBuiltin NOTIFY currentChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY presetChanged)
    Q_PROPERTY(int revision READ revision NOTIFY presetChanged)
    Q_PROPERTY(QVariantList layers READ layers NOTIFY layersChanged)
    Q_PROPERTY(QVariantList problems READ problems NOTIFY problemsChanged)
    Q_PROPERTY(QString presetText READ presetText NOTIFY presetChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY presetChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY presetChanged)
    Q_PROPERTY(QVariantMap schema READ schema CONSTANT)
    Q_PROPERTY(QStringList paletteColors READ paletteColors NOTIFY paletteChanged)

    // Set by the window while glass can't work, whatever the setting says.
    Q_PROPERTY(bool glassHeld MEMBER m_glassHeld)
    Q_PROPERTY(QString activePalette READ effectivePalette NOTIFY paletteChanged)
    Q_PROPERTY(bool editing READ editing WRITE setEditing NOTIFY editingChanged)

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
    QString currentName() const { return m_currentName; }
    bool currentIsYours() const;
    // Yours, and standing in for a built-in of the same name, which is
    // hidden until yours is deleted.
    bool currentShadowsBuiltin() const;
    bool dirty() const { return m_json != m_saved; }
    int revision() const { return m_revision; }
    QVariantList layers() const;
    QVariantList problems() const;
    QString presetText() const;
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    QVariantMap schema() const { return presets::schema(); }
    QStringList paletteColors() const;
    QJsonObject json() const { return m_json; }

    // The tallest picture worked out: 1440 lines, or 2160 for a 4K screen.
    bool glassHeld() const { return m_glassHeld; }
    // How dark the glass is: 0 is clear wherever the picture is black, 1 is
    // solid, which looks the same as no glass at all.
    // Where a new track's name appears: "corner" (over the picture),
    // "picture" (drawn into it, for the flow to carry off), or "off".
    // Whether a preset's name is shown when it comes on.
    // The overlay of what is running: preset, frame rate, sound.
    bool editing() const { return m_editing; }
    // The track now playing, for the title drawn into the picture.
    void setTrack(const QString &title, const QString &artist);
    void setEditing(bool editing);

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

    // Editing the working copy. A path is "name", "feedback.zoom",
    // "post.bloom" or "layers.2.color".
    Q_INVOKABLE QVariant param(const QString &path) const;
    Q_INVOKABLE bool isSet(const QString &path) const;
    // Whether this differs from the preset as it was last saved or opened:
    // a setting ("post.bloom", "layers.2.color"), a layer ("layers.2"), a
    // whole section ("feedback") or a code block ("pixel").
    Q_INVOKABLE bool isEdited(const QString &path) const;
    Q_INVOKABLE void setParam(const QString &path, const QVariant &value);
    Q_INVOKABLE void resetParam(const QString &path);
    Q_INVOKABLE QString problemAt(const QString &path) const;
    Q_INVOKABLE QString colorPreview(const QString &color) const;
    Q_INVOKABLE void addLayer(const QString &type);
    Q_INVOKABLE void removeLayer(int index);
    Q_INVOKABLE void moveLayer(int index, int delta);
    Q_INVOKABLE void duplicateLayer(int index);
    Q_INVOKABLE bool setPresetText(const QString &text);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();

    // Keeping it. Saving under a name of its own renames one of your
    // presets; saving as makes a copy and leaves the one it came from as it
    // was. Neither writes over another of your presets.
    Q_INVOKABLE bool save();
    Q_INVOKABLE bool saveAs(const QString &name);
    Q_INVOKABLE void revert();
    Q_INVOKABLE bool newPreset(const QString &name);
    // By name rather than whichever is showing, which may have changed
    // since the question was asked.
    Q_INVOKABLE bool deletePreset(const QString &name);

    // For the About screen: puts text on the clipboard, and opens the
    // folder of your presets ("presets") or of the settings ("settings") in
    // the file manager, making it first if it isn't there yet.
    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE bool openFolder(const QString &which);

    // For the renderer, called while the window's thread is paused.
    const CompiledPreset &compiled() const { return m_compiled; }
    int compiledRevision() const { return m_compiledRevision; }
    double pendingBlend() const { return m_blend; }
    // The palette in place of the preset's own, if any: wherever the drift
    // has got to, or else the user's pick. None while the preset is being
    // edited, so its own palette shows as it is changed.
    QString effectivePalette() const {
        // The secret preset keeps its own colors: its look is the point.
        if (m_editing || m_secret)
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
    void setEngineError(const QString &error);

    // What Trance hears (QML's Audio). It goes with the backend, which
    // outlives the window and so the thread that draws.
    AudioInput &audio() { return m_audio; }
    // What the user has set (QML's Settings), which goes with the backend too.
    Settings &settings() { return m_settings; }
    // The presets and the lists (QML's Catalog), which go with it too.
    Catalog &catalog() { return m_catalog; }
    Library &library() { return m_catalog.library(); }

signals:
    void currentChanged();
    void presetChanged();
    void layersChanged();
    void problemsChanged();
    void paletteChanged();
    void editingChanged();
    void aboutChanged();
    // A short message for the window to show and let fade.
    void notice(const QString &message);

private:
    void load(int index, double blend);
    // The one showing in the list or out of it, saying which.
    bool toggleCurrentIn(const QString &list);
    void adopt(const QJsonObject &json, const QString &name, bool saved, double blend, bool remember = true,
               bool secret = false);
    void advance(bool automatic);
    bool mashup(double blend);
    double quickBlend() const { return qMin(m_settings.blendSeconds(), 1.2); }
    void recompile(double blend);
    void pushUndo(const QString &key);
    void changed(bool structure);
    void tick();
    void store(const QString &key, const QVariant &value);
    bool write(bool rename);
    // Whether a preset of the user's other than the one showing has this name.
    bool takenByAnother(const QString &name) const;
    const Field *fieldAt(const QStringList &parts) const;

    // What the user has set (QML's Settings), and the file it is kept in;
    // then the presets, whose filters are kept in that file too.
    Settings m_settings;
    Catalog m_catalog;
    bool m_starting = true;
    Theme *m_theme = nullptr;
    int m_themeRevision = 0;

    QString m_currentName;
    QJsonObject m_json, m_saved;
    QList<QJsonObject> m_undo, m_redo;
    QString m_lastEditKey;
    QElapsedTimer m_lastEdit;
    int m_revision = 0;

    CompiledPreset m_compiled;
    int m_compiledRevision = 0;
    double m_blend = 0;
    QList<Problem> m_problems;
    QString m_engineError;

    bool m_glassHeld = false;
    // Where the mash-up showing took each part from: motion, layers, look
    // and background. Empty for anything else.
    QStringList m_mashupParts;
    // The preset showing is the secret one: saving is refused, and it keeps
    // its own colors whatever the palette setting or the drift.
    bool m_secret = false;
    QString m_driftPalette; // null until the drift first moves
    QElapsedTimer m_sinceDrift, m_sinceSources;
    double m_driftAfter = 30;
    QList<CompiledPreset> m_visitorPool;
    QImage m_titleImage;
    int m_titleRevision = 0;
    bool m_editing = false;

    AudioInput m_audio;
    QElapsedTimer m_sinceChange;
    QTimer m_tick;
};
