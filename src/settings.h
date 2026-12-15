#pragma once

#include <QObject>
#include <QSettings>
#include <QString>
#include <QtQml/qqmlregistration.h>

class QJSEngine;
class QQmlEngine;

// What the user has set, kept in settings.ini: how Trance listens, how and
// when the presets change, how the picture is drawn, and what is on screen.
// QML reaches it as the singleton Settings.
//
// Each setting has its own change signal, so what depends on one is asked
// again only when that one changes. What a change sets off elsewhere (the
// music listened to anew, the change timer started over, the colors
// drifting afresh) is up to whoever listens for it: the App for the music,
// the Show for the rest.
//
// The file keeps the keys, defaults and limits Trance has always used; the
// website's scripts write some of them. It also holds what the others keep
// there themselves (the preset last shown, the browser's filters), through
// file().
class Settings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // Sound.
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(double sensitivity READ sensitivity WRITE setSensitivity NOTIFY sensitivityChanged)
    // Changing preset.
    Q_PROPERTY(int cycleSeconds READ cycleSeconds WRITE setCycleSeconds NOTIFY cycleSecondsChanged)
    Q_PROPERTY(bool shuffle READ shuffle WRITE setShuffle NOTIFY shuffleChanged)
    Q_PROPERTY(bool locked READ locked WRITE setLocked NOTIFY lockedChanged)
    Q_PROPERTY(bool mashups READ mashups WRITE setMashups NOTIFY mashupsChanged)
    Q_PROPERTY(double blendSeconds READ blendSeconds WRITE setBlendSeconds NOTIFY blendSecondsChanged)
    Q_PROPERTY(QString transition READ transition WRITE setTransition NOTIFY transitionChanged)
    Q_PROPERTY(bool ripples READ ripples WRITE setRipples NOTIFY ripplesChanged)
    Q_PROPERTY(bool visitors READ visitors WRITE setVisitors NOTIFY visitorsChanged)
    // The picture.
    Q_PROPERTY(QString paletteOverride READ paletteOverride WRITE setPaletteOverride NOTIFY paletteOverrideChanged)
    Q_PROPERTY(bool colorDrift READ colorDrift WRITE setColorDrift NOTIFY colorDriftChanged)
    Q_PROPERTY(double quality READ quality WRITE setQuality NOTIFY qualityChanged)
    Q_PROPERTY(int maxLines READ maxLines WRITE setMaxLines NOTIFY maxLinesChanged)
    Q_PROPERTY(bool glass READ glass WRITE setGlass NOTIFY glassChanged)
    Q_PROPERTY(double glassOpacity READ glassOpacity WRITE setGlassOpacity NOTIFY glassOpacityChanged)
    // On screen.
    Q_PROPERTY(QString titleStyle READ titleStyle WRITE setTitleStyle NOTIFY titleStyleChanged)
    Q_PROPERTY(bool showNames READ showNames WRITE setShowNames NOTIFY showNamesChanged)
    Q_PROPERTY(bool debug READ debug WRITE setDebug NOTIFY debugChanged)

public:
    // The file to keep them in. It can't be left out, so QML never makes a
    // Settings of its own: it is given this one (setShared).
    explicit Settings(const QString &file, QObject *parent = nullptr);

    static void setShared(Settings *settings);
    static Settings *create(QQmlEngine *, QJSEngine *);

    // The file itself, for the keys that aren't settings of this kind yet.
    QSettings &file() { return m_file; }
    const QSettings &file() const { return m_file; }

    QString source() const { return m_source; }
    double sensitivity() const { return m_sensitivity; }
    int cycleSeconds() const { return m_cycleSeconds; }
    bool shuffle() const { return m_shuffle; }
    bool locked() const { return m_locked; }
    bool mashups() const { return m_mashups; }
    double blendSeconds() const { return m_blendSeconds; }
    QString transition() const { return m_transition; }
    bool ripples() const { return m_ripples; }
    bool visitors() const { return m_visitors; }
    QString paletteOverride() const { return m_paletteOverride; }
    bool colorDrift() const { return m_colorDrift; }
    double quality() const { return m_quality; }
    int maxLines() const { return m_maxLines; }
    bool glass() const { return m_glass; }
    double glassOpacity() const { return m_glassOpacity; }
    QString titleStyle() const { return m_titleStyle; }
    bool showNames() const { return m_showNames; }
    bool debug() const { return m_debug; }

    // What isn't one of the kind is put right: out of range is brought into
    // it, an unknown name becomes the usual one or none.
    void setSource(const QString &source);
    void setSensitivity(double sensitivity);
    void setCycleSeconds(int seconds);
    void setShuffle(bool shuffle);
    void setLocked(bool locked);
    void setMashups(bool on);
    void setBlendSeconds(double seconds);
    void setTransition(const QString &style);
    void setRipples(bool on);
    void setVisitors(bool on);
    void setPaletteOverride(const QString &name);
    void setColorDrift(bool on);
    void setQuality(double quality);
    void setMaxLines(int lines);
    void setGlass(bool glass);
    void setGlassOpacity(double opacity);
    void setTitleStyle(const QString &style);
    void setShowNames(bool show);
    void setDebug(bool debug);

    // The keyboard's shortcuts: the next of each, which is returned.
    // Palettes go from each preset's own colors through every named one.
    Q_INVOKABLE QString cyclePalette();
    Q_INVOKABLE QString cycleTitleStyle();

signals:
    void sourceChanged();
    void sensitivityChanged();
    void cycleSecondsChanged();
    void shuffleChanged();
    void lockedChanged();
    void mashupsChanged();
    void blendSecondsChanged();
    void transitionChanged();
    void ripplesChanged();
    void visitorsChanged();
    void paletteOverrideChanged();
    void colorDriftChanged();
    void qualityChanged();
    void maxLinesChanged();
    void glassChanged();
    void glassOpacityChanged();
    void titleStyleChanged();
    void showNamesChanged();
    void debugChanged();

private:
    QSettings m_file;
    QString m_source = "system";
    double m_sensitivity = 1.0;
    int m_cycleSeconds = 30;
    bool m_shuffle = true;
    bool m_locked = false;
    bool m_mashups = false;
    double m_blendSeconds = 4.0;
    QString m_transition = "mixed";
    bool m_ripples = true;
    bool m_visitors = true;
    QString m_paletteOverride;
    bool m_colorDrift = false;
    double m_quality = 1.0;
    int m_maxLines = 1440;
    bool m_glass = false;
    double m_glassOpacity = 0;
    QString m_titleStyle = "corner";
    bool m_showNames = false;
    bool m_debug = false;
};
