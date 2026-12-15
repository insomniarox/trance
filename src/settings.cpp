#include "settings.h"

#include <QJSEngine>
#include <QStringList>

#include "audiocapture.h"
#include "preset.h"

namespace {

Settings *sharedSettings = nullptr;

const QStringList &titleStyles() {
    static const QStringList styles{"corner", "picture", "off"};
    return styles;
}

// Equal for a setting's purposes, zero included.
bool same(double a, double b) { return qFuzzyCompare(a + 1, b + 1); }

} // namespace

Settings::Settings(const QString &file, QObject *parent) : QObject(parent), m_file(file, QSettings::IniFormat) {
    // What was saved, held to what it may be. Nothing is written back here:
    // a file is only ever changed by a change.
    m_source = m_file.value("source", "system").toString();
    // The demo track is for a try: Trance doesn't start out playing music.
    if (!AudioCapture::isSource(m_source) || m_source == "demo")
        m_source = "system";
    m_sensitivity = qBound(0.2, m_file.value("sensitivity", 1.0).toDouble(), 4.0);
    m_cycleSeconds = qBound(0, m_file.value("cycleSeconds", 30).toInt(), 3600);
    m_shuffle = m_file.value("shuffle", true).toBool();
    m_locked = m_file.value("locked", false).toBool();
    m_mashups = m_file.value("mashups", false).toBool();
    m_blendSeconds = qBound(0.0, m_file.value("blendSeconds", 4.0).toDouble(), 20.0);
    m_transition = m_file.value("transition", "mixed").toString();
    if (!presets::transitionStyles().contains(m_transition))
        m_transition = "mixed";
    m_ripples = m_file.value("ripples", true).toBool();
    m_visitors = m_file.value("visitors", true).toBool();
    m_paletteOverride = m_file.value("paletteOverride").toString();
    if (!presets::paletteNames().contains(m_paletteOverride))
        m_paletteOverride.clear();
    m_colorDrift = m_file.value("colorDrift", false).toBool();
    m_quality = qBound(0.25, m_file.value("quality", 1.0).toDouble(), 1.0);
    m_maxLines = m_file.value("maxLines", 1440).toInt() >= 2160 ? 2160 : 1440;
    m_glass = m_file.value("glass", false).toBool();
    m_glassOpacity = qBound(0.0, m_file.value("glassOpacity", 0.0).toDouble(), 1.0);
    // Older settings only said whether titles were shown at all.
    m_titleStyle = m_file.value("titleStyle", m_file.value("showTitles", true).toBool() ? "corner" : "off").toString();
    if (!titleStyles().contains(m_titleStyle))
        m_titleStyle = "corner";
    m_showNames = m_file.value("showNames", false).toBool();
    m_debug = m_file.value("debug", false).toBool();
}

void Settings::setShared(Settings *settings) { sharedSettings = settings; }

Settings *Settings::create(QQmlEngine *, QJSEngine *) {
    // Made and kept by its owner, not by the engine.
    if (sharedSettings)
        QJSEngine::setObjectOwnership(sharedSettings, QJSEngine::CppOwnership);
    return sharedSettings;
}

void Settings::setSource(const QString &source) {
    const QString wanted = AudioCapture::isSource(source) ? source : QString("system");
    if (wanted == m_source)
        return;
    m_source = wanted;
    m_file.setValue("source", wanted);
    emit sourceChanged();
}

void Settings::setSensitivity(double sensitivity) {
    sensitivity = qBound(0.2, sensitivity, 4.0);
    if (same(sensitivity, m_sensitivity))
        return;
    m_sensitivity = sensitivity;
    m_file.setValue("sensitivity", sensitivity);
    emit sensitivityChanged();
}

void Settings::setCycleSeconds(int seconds) {
    seconds = qBound(0, seconds, 3600);
    if (seconds == m_cycleSeconds)
        return;
    m_cycleSeconds = seconds;
    m_file.setValue("cycleSeconds", seconds);
    emit cycleSecondsChanged();
}

void Settings::setShuffle(bool shuffle) {
    if (shuffle == m_shuffle)
        return;
    m_shuffle = shuffle;
    m_file.setValue("shuffle", shuffle);
    emit shuffleChanged();
}

void Settings::setLocked(bool locked) {
    if (locked == m_locked)
        return;
    m_locked = locked;
    m_file.setValue("locked", locked);
    emit lockedChanged();
}

void Settings::setMashups(bool on) {
    if (on == m_mashups)
        return;
    m_mashups = on;
    m_file.setValue("mashups", on);
    emit mashupsChanged();
}

void Settings::setBlendSeconds(double seconds) {
    seconds = qBound(0.0, seconds, 20.0);
    if (same(seconds, m_blendSeconds))
        return;
    m_blendSeconds = seconds;
    m_file.setValue("blendSeconds", seconds);
    emit blendSecondsChanged();
}

void Settings::setTransition(const QString &style) {
    if (style == m_transition || !presets::transitionStyles().contains(style))
        return;
    m_transition = style;
    m_file.setValue("transition", style);
    emit transitionChanged();
}

void Settings::setRipples(bool on) {
    if (on == m_ripples)
        return;
    m_ripples = on;
    m_file.setValue("ripples", on);
    emit ripplesChanged();
}

void Settings::setVisitors(bool on) {
    if (on == m_visitors)
        return;
    m_visitors = on;
    m_file.setValue("visitors", on);
    emit visitorsChanged();
}

void Settings::setPaletteOverride(const QString &name) {
    const QString wanted = presets::paletteNames().contains(name) ? name : QString();
    if (wanted == m_paletteOverride)
        return;
    m_paletteOverride = wanted;
    m_file.setValue("paletteOverride", wanted);
    emit paletteOverrideChanged();
}

void Settings::setColorDrift(bool on) {
    if (on == m_colorDrift)
        return;
    m_colorDrift = on;
    m_file.setValue("colorDrift", on);
    emit colorDriftChanged();
}

void Settings::setQuality(double quality) {
    quality = qBound(0.25, quality, 1.0);
    if (same(quality, m_quality))
        return;
    m_quality = quality;
    m_file.setValue("quality", quality);
    emit qualityChanged();
}

void Settings::setMaxLines(int lines) {
    lines = lines >= 2160 ? 2160 : 1440;
    if (lines == m_maxLines)
        return;
    m_maxLines = lines;
    m_file.setValue("maxLines", lines);
    emit maxLinesChanged();
}

void Settings::setGlass(bool glass) {
    if (glass == m_glass)
        return;
    m_glass = glass;
    m_file.setValue("glass", glass);
    emit glassChanged();
}

void Settings::setGlassOpacity(double opacity) {
    opacity = qBound(0.0, opacity, 1.0);
    if (same(opacity, m_glassOpacity))
        return;
    m_glassOpacity = opacity;
    m_file.setValue("glassOpacity", opacity);
    emit glassOpacityChanged();
}

void Settings::setTitleStyle(const QString &style) {
    if (style == m_titleStyle || !titleStyles().contains(style))
        return;
    m_titleStyle = style;
    m_file.setValue("titleStyle", style);
    emit titleStyleChanged();
}

void Settings::setShowNames(bool show) {
    if (show == m_showNames)
        return;
    m_showNames = show;
    m_file.setValue("showNames", show);
    emit showNamesChanged();
}

void Settings::setDebug(bool debug) {
    if (debug == m_debug)
        return;
    m_debug = debug;
    m_file.setValue("debug", debug);
    emit debugChanged();
}

QString Settings::cyclePalette() {
    const QStringList names = presets::paletteNames();
    const int index = names.indexOf(m_paletteOverride);
    setPaletteOverride(index + 1 < names.size() ? names[index + 1] : QString());
    return m_paletteOverride;
}

QString Settings::cycleTitleStyle() {
    setTitleStyle(titleStyles().at((titleStyles().indexOf(m_titleStyle) + 1) % titleStyles().size()));
    return m_titleStyle;
}
