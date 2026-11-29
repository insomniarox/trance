#include "backend.h"

#include "audiocapture.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPainter>
#include <QSysInfo>
#include <QUrl>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QStandardPaths>

#include "theme.h"

#include <algorithm>

namespace {

QString configPath(const QString &directory) {
    return directory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/trance"
                               : directory;
}

} // namespace

Backend::Backend(const QString &configDirectory, bool listen, QObject *parent)
    : QObject(parent), m_settings(configPath(configDirectory) + "/settings.ini"),
      m_catalog(configPath(configDirectory) + "/presets", configPath(configDirectory) + "/lists.json", m_settings.file()),
      m_editor(m_catalog), m_audio(listen) {
    connect(&m_catalog, &Catalog::notice, this, &Backend::notice);
    connect(&m_catalog, &Catalog::libraryChanged, this, &Backend::aboutChanged);
    connect(&m_editor, &Editor::notice, this, &Backend::notice);
    connect(&m_editor, &Editor::documentChanged, this, &Backend::documentChanged);
    // A preset saved under a new name is the one to open on next time.
    connect(&m_editor, &Editor::saved, this, [this](const QString &name) { store("lastPreset", name); });
    // Deleted while showing, it makes way for what is now in its place.
    connect(&m_editor, &Editor::showingDeleted, this, [this](int place) { load(place, m_settings.blendSeconds()); });
    // Being edited, the preset holds, and shows its own palette.
    connect(&m_editor, &Editor::editingChanged, this, [this] {
        m_sinceChange.restart();
        emit paletteChanged();
    });
    for (const QJsonObject &visitor : Library::visitors()) {
        CompiledPreset compiled = presets::compile(visitor);
        if (compiled.ok())
            m_visitorPool.append(compiled);
    }
    m_sinceDrift.start();
    m_audio.setSensitivity(m_settings.sensitivity());
    m_audio.listenTo(m_settings.source());
    // What a setting's change sets off here. The values loaded at the start
    // were handed on just above, as these only follow changes.
    connect(&m_settings, &Settings::sensitivityChanged, this,
            [this] { m_audio.setSensitivity(m_settings.sensitivity()); });
    connect(&m_settings, &Settings::sourceChanged, this, [this] { m_audio.listenTo(m_settings.source()); });
    // A new pace, or let go of, the time to the next change starts over.
    connect(&m_settings, &Settings::cycleSecondsChanged, this, [this] { m_sinceChange.restart(); });
    connect(&m_settings, &Settings::lockedChanged, this, [this] { m_sinceChange.restart(); });
    // A palette picked while the colors drift is what they drift on from,
    // and shows at once, rather than waiting under the drift's own.
    connect(&m_settings, &Settings::paletteOverrideChanged, this, [this] {
        if (m_settings.colorDrift()) {
            m_driftPalette = m_settings.paletteOverride().isEmpty() ? QString() : m_settings.paletteOverride();
            m_sinceDrift.restart();
        }
        emit paletteChanged();
    });
    connect(&m_settings, &Settings::colorDriftChanged, this, [this] {
        m_driftPalette = QString();
        m_sinceDrift.restart();
        m_driftAfter = 12;
        emit paletteChanged();
    });

    m_tick.setInterval(50);
    connect(&m_tick, &QTimer::timeout, this, &Backend::tick);
    m_tick.start();
    m_sinceChange.start();

    int index = m_catalog.library().indexOf(m_settings.file().value("lastPreset").toString());
    if (index < 0)
        index = qMax(0, m_catalog.library().indexOf("Neon Tunnel"));
    if (!m_catalog.library().presets().isEmpty())
        load(index, 0);
    m_starting = false;
}

Backend::~Backend() = default;


void Backend::setTheme(Theme *theme) {
    m_theme = theme;
    m_catalog.setTheme(theme);
    m_editor.setTheme(theme);
    if (!theme)
        return;
    connect(theme, &Theme::changed, this, [this] {
        ++m_themeRevision;
        emit paletteChanged();
    });
    ++m_themeRevision;
}

ThemeColors Backend::themeColors() const { return m_theme ? m_theme->colors() : ThemeColors(); }

void Backend::store(const QString &key, const QVariant &value) {
    // Showing the remembered preset at startup is not a change worth writing.
    if (!m_starting)
        m_settings.file().setValue(key, value);
}

// --------------------------------------------------------------- the music

double Backend::progress() const {
    return m_settings.cycleSeconds() > 0 ? qBound(0.0, m_sinceChange.elapsed() / 1000.0 / m_settings.cycleSeconds(), 1.0) : 0.0;
}

void Backend::tick() {
    const AudioFrame frame = m_audio.latest();
    // The debug overlay names what is being listened to and says whether it
    // is there, so while it is up that is looked into now and then.
    if (m_settings.debug() && (!m_sinceSources.isValid() || m_sinceSources.elapsed() > 5000)) {
        m_sinceSources.restart();
        m_audio.refreshSources();
    }
    // Colors drifting on their own, the way G-Force cycles its ColorMaps
    // apart from everything else: the engine fades each new palette in.
    if (m_settings.colorDrift() && m_sinceDrift.elapsed() / 1000.0 > m_driftAfter) {
        m_sinceDrift.restart();
        m_driftAfter = 22 + QRandomGenerator::global()->bounded(20.0);
        // Kept to a family of colors, the drift stays in it too.
        m_driftPalette =
            presets::driftPalette(m_driftPalette, m_catalog.rotation().keep() ? m_catalog.rotation().color() : QString());
        emit paletteChanged();
    }
    // Moving on: when the time is up, wait for the next beat (a few seconds
    // at most) so the change lands with the music. Never while a preset is
    // being edited or has unsaved work.
    if (m_settings.cycleSeconds() <= 0 || m_settings.locked() || m_editor.editing() || m_editor.dirty())
        return;
    const double elapsed = m_sinceChange.elapsed() / 1000.0;
    if (elapsed >= m_settings.cycleSeconds() && (frame.beat > 0.75f || frame.silent || elapsed >= m_settings.cycleSeconds() + 4) &&
        m_catalog.rotation().pool().size() >= 2)
        advance(true);
}

// ----------------------------------------------------------- which preset

// ------------------------------------------------------------------ about

namespace {

QString compiler() {
#if defined(_MSC_VER) && !defined(__clang__)
    return QString("MSVC %1.%2.%3").arg(_MSC_VER / 100).arg(_MSC_VER % 100).arg(_MSC_FULL_VER % 100000);
#elif defined(__clang__)
    return QString("Clang %1.%2.%3").arg(__clang_major__).arg(__clang_minor__).arg(__clang_patchlevel__);
#elif defined(__GNUC__)
    return QString("GCC %1.%2.%3").arg(__GNUC__).arg(__GNUC_MINOR__).arg(__GNUC_PATCHLEVEL__);
#else
    return QString("an unknown compiler");
#endif
}

} // namespace

QVariantMap Backend::about() const {
    int yours = 0;
    for (const auto &preset : m_catalog.library().presets())
        yours += preset.builtin ? 0 : 1;
#ifdef Q_OS_WIN
    const QString sound = "WASAPI", titles = "Windows media controls";
#else
    const QString sound = "PipeWire", titles = "MPRIS";
#endif
    return {{"version", QCoreApplication::applicationVersion()},
            {"qt", QString::fromLatin1(qVersion())},
            {"qtBuilt", QString::fromLatin1(QT_VERSION_STR)},
            {"compiler", compiler()},
            {"system", QSysInfo::prettyProductName()},
            {"kernel", QSysInfo::kernelVersion()},
            {"architecture", QSysInfo::currentCpuArchitecture()},
            {"display", QGuiApplication::platformName()},
            {"sound", sound},
            {"titles", titles},
            {"builtinPresets", int(m_catalog.library().presets().size()) - yours},
            {"yourPresets", yours},
            // theme and accent are the desktop theme's, and counted apart.
            {"palettes", int(presets::paletteNames().size()) - 2},
            {"visitors", int(m_visitorPool.size())},
            {"presetsFolder", QDir::toNativeSeparators(m_catalog.library().userDirectory())},
            {"settingsFile", QDir::toNativeSeparators(m_settings.file().fileName())}};
}

void Backend::copyText(const QString &text) {
    if (auto *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

bool Backend::openFolder(const QString &which) {
    const QString folder = which == "presets"    ? m_catalog.library().userDirectory()
                           : which == "settings" ? QFileInfo(m_settings.file().fileName()).absolutePath()
                                                 : QString();
    if (folder.isEmpty() || !QDir().mkpath(folder))
        return false;
    return QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

bool Backend::toggleFavorite() { return toggleCurrentIn(Rotation::favorites()); }

bool Backend::toggleSkipped() {
    return toggleCurrentIn(Rotation::skipped()) && m_catalog.rotation().contains(Rotation::skipped(), m_editor.name());
}

bool Backend::toggleCurrentIn(const QString &list) {
    if (m_catalog.library().indexOf(m_editor.name()) < 0) {
        emit notice(tr("Save %1 first to put it in a list").arg(m_editor.name()));
        return false;
    }
    if (!m_catalog.toggleInList(list, m_editor.name()))
        return false;
    emit notice(m_catalog.rotation().contains(list, m_editor.name()) ? tr("Added %1 to %2").arg(m_editor.name(), list)
                                                         : tr("Took %1 out of %2").arg(m_editor.name(), list));
    return true;
}

void Backend::load(int index, double blend) {
    if (index < 0 || index >= m_catalog.library().presets().size())
        return;
    const PresetInfo info = m_catalog.library().presets()[index];
    QString error;
    QJsonObject json = m_catalog.library().load(index, &error);
    // A file that doesn't parse opens as its text, to be fixed in the
    // editor; the picture stays as it was until it is.
    if (json.isEmpty() && info.broken && !info.builtin) {
        m_catalog.rotation().shown(info.name);
        m_editor.openBroken(info.path, info.name);
        emit notice(tr("%1 has a mistake in it: open the editor to fix it").arg(info.name));
        return;
    }
    if (json.isEmpty()) {
        emit notice(tr("Could not open %1: %2").arg(info.name, error));
        return;
    }
    // A duplicate takes the name it is listed under, so saving it writes its
    // own file and settles the clash.
    if (info.duplicate || json.value("name").toString().trimmed().isEmpty())
        json["name"] = info.name;
    adopt(json, info.name, true, blend);
}

void Backend::adopt(const QJsonObject &json, const QString &name, bool saved, double blend, bool remember,
                    bool secret) {
    m_catalog.rotation().shown(name);
    m_opening = blend;
    m_editor.open(json, name, saved, secret);
    m_opening = -1;
    if (saved && remember)
        store("lastPreset", name);
}

void Backend::documentChanged(Editor::Kind kind) {
    if (kind == Editor::Replaced) {
        m_mashupParts.clear();
        m_sinceChange.restart();
    }
    // Only a version that compiled is drawn, and only that one's change is
    // set: an edit that doesn't compile leaves a fade under way as it was.
    if (m_editor.compiledRevision() != m_drawnRevision) {
        m_drawnRevision = m_editor.compiledRevision();
        m_blend = kind == Editor::Edited ? 0 : m_opening >= 0 ? m_opening : m_settings.blendSeconds();
    }
    emit paletteChanged();
}

bool Backend::open(const QString &nameOrPath, QString *error) {
    const int index = m_catalog.library().indexOf(nameOrPath);
    if (index >= 0) {
        load(index, 0);
        return true;
    }
    QString message;
    QJsonObject json = m_catalog.library().find(nameOrPath, &message);
    if (json.isEmpty()) {
        if (error)
            *error = message;
        return false;
    }
    if (json.value("name").toString().trimmed().isEmpty())
        json["name"] = QFileInfo(nameOrPath).completeBaseName();
    adopt(json, json.value("name").toString(), true, 0);
    return true;
}

// A change asked for by hand is quick; one that comes round by itself takes
// its time (G-Force keeps the same two speeds).
void Backend::next() { load(m_catalog.rotation().step(m_editor.name(), 1), quickBlend()); }

void Backend::previous() { load(m_catalog.rotation().step(m_editor.name(), -1), quickBlend()); }

void Backend::random() { load(m_catalog.rotation().random(m_editor.name()), quickBlend()); }

bool Backend::select(const QString &name) {
    const int index = m_catalog.library().indexOf(name);
    if (index < 0)
        return false;
    load(index, quickBlend());
    return true;
}

void Backend::showSecret() {
    QString error;
    const QJsonObject json = Library::readFile(":/secret/night-drive.json", &error);
    if (json.isEmpty()) {
        emit notice(error);
        return;
    }
    // Not remembered as the last preset, so a restart never opens on it.
    adopt(json, json.value("name").toString(), true, quickBlend(), false, true);
    emit notice(m_editor.name());
}

void Backend::advance(bool automatic) {
    const double blend = automatic ? m_settings.blendSeconds() : quickBlend();
    if (m_catalog.library().presets().isEmpty())
        return;
    if (m_settings.mashups() && QRandomGenerator::global()->bounded(100) < 40 && mashup(blend))
        return;
    load(m_settings.shuffle() ? m_catalog.rotation().random(m_editor.name()) : m_catalog.rotation().step(m_editor.name(), 1), blend);
}

bool Backend::mashup() { return mashup(quickBlend()); }

// MilkDrop's mash-up, with G-Force's idea that the parts of a picture are
// separate things: the motion comes from one preset, what is drawn from
// another, the colors and finish from a third, the background from a
// fourth. Parts that lean on each other's variables don't always fit, so a
// draw that doesn't compile is thrown back and another is tried.
bool Backend::mashup(double blend) {
    const auto &all = m_catalog.library().presets();
    // Kept to the filters, the parts come from the presets that match.
    const QList<int> from = m_catalog.rotation().pool();
    if (from.size() < 3)
        return false;
    auto *dice = QRandomGenerator::global();
    const auto draw = [&] { return from.at(dice->bounded(int(from.size()))); };
    for (int attempt = 0; attempt < 32; ++attempt) {
        const int motionIndex = draw(), layersIndex = draw();
        const int lookIndex = draw(), backIndex = draw();
        if (motionIndex == layersIndex)
            continue;
        const QJsonObject motion = m_catalog.library().load(motionIndex), drawn = m_catalog.library().load(layersIndex);
        const QJsonObject look = m_catalog.library().load(lookIndex), back = m_catalog.library().load(backIndex);
        if (motion.isEmpty() || drawn.isEmpty() || look.isEmpty())
            continue;
        // Some presets move only through their layers (a pendulum, a train
        // of gears) and have a still picture underneath. Lending that
        // stillness to another preset's layers leaves them standing there,
        // under a name that promises the lender.
        if (!presets::moves(motion))
            continue;
        // A preset with nothing to draw leaves a mash-up of its layers black.
        if (!presets::draws(drawn))
            continue;
        const QString name = all[motionIndex].name + " × " + all[layersIndex].name;
        QJsonObject json{{"name", name}, {"description", tr("A mash-up. Save it to keep it.")}};
        const auto take = [&json](const QJsonObject &from, const QStringList &keys) {
            for (const auto &key : keys)
                if (from.contains(key))
                    json[key] = from.value(key);
        };
        take(motion, {"feedback", "pixel"});
        take(drawn, {"layers", "init", "frame"});
        take(look, {"post", "shade", "palette"});
        take(back, {"background"});
        // How much light builds up, how bright it comes out and whether it
        // is colored by brightness go with what is drawn: each preset sets
        // these against its own layers. Dense layers made for a quick fade,
        // under a slow one, burn out, a strong glow made for faint layers
        // burns out dense ones, and layers drawn in white for colorize stay
        // white without it.
        for (const auto &[section, key] : presets::lightSettings()) {
            QJsonObject part = json.value(section).toObject();
            const QJsonValue value = drawn.value(section).toObject().value(key);
            if (value.isUndefined())
                part.remove(key);
            else
                part[key] = value;
            if (part.isEmpty())
                json.remove(section);
            else
                json[section] = part;
        }
        const CompiledPreset compiled = presets::compile(json);
        if (!compiled.ok())
            continue;
        // Pixel code that sets the decay itself would bring the lender's
        // fade back with its motion, so such a preset lends no motion.
        if (compiled.pixel.assigns(compiled.vars.find("decay")))
            continue;
        adopt(json, name, true, blend, false);
        m_mashupParts = {all[motionIndex].name, all[layersIndex].name, all[lookIndex].name, all[backIndex].name};
        return true;
    }
    return false;
}

QStringList Backend::paletteColors() const {
    const QString palette = effectivePalette();
    QStringList stops = palette.isEmpty() ? m_editor.compiled().palette : presets::paletteStops(palette);
    QStringList colors;
    for (const auto &stop : stops)
        colors << presets::resolveColor(stop, themeColors()).name();
    return colors;
}

// ---------------------------------------------------------------- settings













// The title as a picture: white letters on nothing, for the engine to tint
// and draw. Made here because fonts belong to the window's thread.
void Backend::setTrack(const QString &title, const QString &artist) {
    QImage image;
    if (!title.trimmed().isEmpty()) {
        QFont big = QGuiApplication::font();
        big.setPixelSize(120);
        big.setWeight(QFont::Bold);
        QFont small = QGuiApplication::font();
        small.setPixelSize(56);
        const int limit = 1900;
        const QFontMetrics bigMetrics(big), smallMetrics(small);
        const QString top = bigMetrics.elidedText(title.trimmed(), Qt::ElideRight, limit);
        const QString bottom = smallMetrics.elidedText(artist.trimmed(), Qt::ElideRight, limit);
        const int width = qMax(bigMetrics.horizontalAdvance(top), smallMetrics.horizontalAdvance(bottom)) + 48;
        const int height = bigMetrics.height() + (bottom.isEmpty() ? 0 : smallMetrics.height() + 8) + 32;
        image = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setPen(Qt::white);
        painter.setFont(big);
        painter.drawText(QRect(0, 16, width, bigMetrics.height()), Qt::AlignHCenter | Qt::AlignVCenter, top);
        if (!bottom.isEmpty()) {
            painter.setFont(small);
            painter.drawText(QRect(0, 16 + bigMetrics.height() + 8, width, smallMetrics.height()),
                             Qt::AlignHCenter | Qt::AlignVCenter, bottom);
        }
    }
    m_titleImage = image;
    ++m_titleRevision;
}









QVariantMap Backend::stats() const {
    const AudioFrame frame = m_audio.latest();
    // Why the preset isn't about to change, in the order tick() checks.
    QString waiting;
    if (m_settings.cycleSeconds() <= 0)
        waiting = "never";
    else if (m_settings.locked())
        waiting = "held";
    else if (m_editor.editing())
        waiting = "editing";
    else if (m_editor.dirty())
        waiting = "unsaved";
    else if (m_catalog.rotation().pool().size() < 2)
        waiting = "alone";
    QVariantList bands;
    for (int band = 0; band < AudioFrame::Bands; ++band)
        bands << QVariantMap{{"name", QString(bandInfo(band).name)}, {"level", frame.bandAtt[band]}};
    // What the preset is made of, kind by kind, with how each kind's light
    // meets what is under it: "wave ×6 add, bars over".
    QList<std::pair<QString, QString>> kinds;
    QList<int> counts;
    const QJsonObject json = m_editor.json();
    for (const auto &value : json.value("layers").toArray()) {
        const QJsonObject layer = value.toObject();
        const QString type = layer.value("type").toString();
        QString blend = layer.value("blend").toString();
        for (const Field &field : presets::fields(type))
            if (blend.isEmpty() && field.key == "blend")
                blend = field.text;
        const qsizetype at = kinds.indexOf(std::pair(type, blend));
        if (at < 0) {
            kinds.append({type, blend});
            counts.append(1);
        } else {
            ++counts[at];
        }
    }
    QStringList layerSummary;
    for (qsizetype i = 0; i < kinds.size(); ++i) {
        const QString many = counts[i] > 1 ? QString(" ×%1").arg(counts[i]) : QString();
        layerSummary << (kinds[i].first + many + " " + kinds[i].second).trimmed();
    }
    int errors = 0, warnings = 0;
    for (const auto &problem : m_editor.problemList())
        ++(problem.error ? errors : warnings);
    if (!m_editor.engineError().isEmpty())
        ++errors;
    const int index = m_catalog.library().indexOf(m_editor.name());
    const QString path = index >= 0 && !m_catalog.library().presets()[index].builtin ? m_catalog.library().presets()[index].path : QString();
    return {{"waiting", waiting},
            {"bands", bands},
            {"nextIn", qMax(0.0, m_settings.cycleSeconds() - m_sinceChange.elapsed() / 1000.0)},
            {"layers", int(json.value("layers").toArray().size())},
            {"sampleRate", m_audio.sampleRate()},
            {"bass", frame.bassAtt},
            {"mid", frame.midAtt},
            {"treb", frame.trebAtt},
            {"vol", frame.volAtt},
            {"beat", frame.beat},
            {"beats", frame.beats},
            {"tempo", m_audio.tempo()},
            {"layerSummary", layerSummary.join(", ")},
            {"parts", m_mashupParts},
            {"errors", errors},
            {"warnings", warnings},
            {"path", path},
            {"sensitivity", m_settings.sensitivity()},
            {"source", m_audio.sourceLabel()}};
}
