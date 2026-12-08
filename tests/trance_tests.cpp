#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QMetaProperty>
#include <QLocalSocket>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QQmlApplicationEngine>
#include <QQmlEngineExtensionPlugin>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QPointer>
#include <QSignalSpy>
#include <QThread>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
#include <algorithm>
#include <atomic>
#include <functional>
#include <numeric>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

#include "audio.h"
#include "audiocapture.h"
#include "app.h"
#include "cli.h"
#include "desktop.h"
#include "editor.h"
#include "engine.h"
#include "expr.h"
#include "library.h"
#include "mesh.h"
#include "preset.h"
#include "remote.h"
#include "requirements.h"
#include "shaderworker.h"
#include "visualizeritem.h"
#include "nowplaying.h"
#include "settings.h"
#include "theme.h"

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <unknwn.h> // before C++/WinRT, which then takes COM's own interfaces too

#include <propsys.h>
#include <shellapi.h>
#include <systemmediatransportcontrolsinterop.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Media.h>

#include "nowplaying.h"

namespace {

// A media player as Windows sees one, for trying which titles Trance takes:
// a window that is never shown, saying what it plays to the system's media
// controls the way a browser does. Each has an application id of its own, as
// each real player has, which is what Windows tells them apart by.
class FakePlayer {
public:
    explicit FakePlayer(const wchar_t *id) {
        m_window = CreateWindowExW(0, L"STATIC", id, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr,
                                   GetModuleHandleW(nullptr), nullptr);
        // PKEY_AppUserModel_ID, as in propkey.h, which only declares it.
        static const PROPERTYKEY ApplicationId = {{0x9f4c2855, 0x9f79, 0x4b39, {0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3}}, 5};
        winrt::com_ptr<IPropertyStore> store;
        winrt::check_hresult(SHGetPropertyStoreForWindow(m_window, IID_PPV_ARGS(store.put())));
        PROPVARIANT value;
        PropVariantInit(&value);
        value.vt = VT_LPWSTR;
        value.pwszVal = const_cast<wchar_t *>(id);
        winrt::check_hresult(store->SetValue(ApplicationId, value));
        const auto controlsOf = winrt::get_activation_factory<winrt::Windows::Media::SystemMediaTransportControls,
                                                              ISystemMediaTransportControlsInterop>();
        winrt::check_hresult(controlsOf->GetForWindow(
            m_window, winrt::guid_of<winrt::Windows::Media::SystemMediaTransportControls>(), winrt::put_abi(m_controls)));
        m_controls.IsEnabled(true);
        m_controls.IsPlayEnabled(true);
        m_controls.IsPauseEnabled(true);
    }
    ~FakePlayer() {
        if (m_controls)
            m_controls.IsEnabled(false);
        m_controls = nullptr;
        DestroyWindow(m_window);
    }

    void announce(const wchar_t *title, const wchar_t *artist) {
        const auto display = m_controls.DisplayUpdater();
        display.Type(winrt::Windows::Media::MediaPlaybackType::Music);
        display.MusicProperties().Title(title);
        display.MusicProperties().Artist(artist);
        display.Update();
    }
    void play(bool on) {
        m_controls.PlaybackStatus(on ? winrt::Windows::Media::MediaPlaybackStatus::Playing
                                     : winrt::Windows::Media::MediaPlaybackStatus::Paused);
    }

private:
    HWND m_window = nullptr;
    winrt::Windows::Media::SystemMediaTransportControls m_controls{nullptr};
};

QString fromWindows(const winrt::hstring &string) {
    return QString::fromWCharArray(string.c_str(), int(string.size()));
}

// The players Windows lists, each with whether it plays (4) or is paused (5)
// and its track: what a failed test has to go on. Asked on a thread of its
// own, since the answers are waited for and the main thread may not wait.
QStringList playersWindowsLists() {
    QStringList players;
    std::thread([&players] {
        winrt::init_apartment();
        try {
            using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
            const auto manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
            const auto current = manager.GetCurrentSession();
            players << "current: " + (current ? fromWindows(current.SourceAppUserModelId()) : QString("none"));
            for (const auto &session : manager.GetSessions()) {
                const auto track = session.TryGetMediaPropertiesAsync().get();
                players << QString("%1: status %2, \"%3\" by \"%4\"")
                               .arg(fromWindows(session.SourceAppUserModelId()))
                               .arg(int(session.GetPlaybackInfo().PlaybackStatus()))
                               .arg(fromWindows(track.Title()), fromWindows(track.Artist()));
            }
        } catch (const winrt::hresult_error &error) {
            players << "Windows said: " + fromWindows(error.message());
        }
        winrt::uninit_apartment();
    }).join();
    return players;
}

} // namespace
#endif

// What the window reads of the track playing, without a media player to
// ask: the real one needs D-Bus on Linux, which the tests don't link.
// A player that says one track, for the window test, as QML's NowPlaying.
class Playing : public NowPlaying {
public:
    Playing() { take("A Track", "Someone"); }
};

// The window's QML module, which is in a static library (see CMakeLists.txt).
Q_IMPORT_QML_PLUGIN(TrancePlugin)

// The whole window, made as main() makes it, on a folder of its own: the
// objects QML is handed, the engine and Main.qml. ok() is false where there
// is no OpenGL to draw with.
struct TestWindow {
    QTemporaryDir dir;
    std::unique_ptr<Theme> theme;
    std::unique_ptr<App> app;
    Playing playing;
    QOffscreenSurface buildSurface;
    QStringList said;
    std::unique_ptr<QQmlApplicationEngine> engine;
    QQuickWindow *window = nullptr;

    // Whether there is OpenGL to draw with at all; with it, a window that
    // still isn't there failed to load, which is a failure, not a skip.
    bool hasOpenGL = false;
    bool ok() const { return window; }
    void open()
    {
        QOpenGLContext probe;
        if (!probe.create())
            return;
        hasOpenGL = true;
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setAlphaBufferSize(8);
        QSurfaceFormat::setDefaultFormat(format);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
        QQuickStyle::setStyle("Material");

        theme = std::make_unique<Theme>(dir.path(), nullptr, dir.path());
        app = std::make_unique<App>(dir.path(), false);
        app->setTheme(theme.get());
        VisualizerItem::setShow(&app->show());
        AudioInput::setShared(&app->audio());
        Settings::setShared(&app->settings());
        Catalog::setShared(&app->catalog());
        App::setShared(app.get());
        Show::setShared(&app->show());
        Editor::setShared(&app->editor());
        Theme::setShared(theme.get());
        NowPlaying::setShared(&playing);
        buildSurface.setFormat(format);
        buildSurface.create();
        VisualizerItem::setBuildSurface(&buildSurface);

        engine = std::make_unique<QQmlApplicationEngine>();
        engine->setOutputWarningsToStandardError(false);
        QObject::connect(engine.get(), &QQmlEngine::warnings, [this](const QList<QQmlError> &warnings) {
            for (const QQmlError &warning : warnings)
                said << warning.toString();
        });
        engine->loadFromModule("Trance", "Main");
        if (!engine->rootObjects().isEmpty())
            window = qobject_cast<QQuickWindow *>(engine->rootObjects().first());
    }
    // A QML expression in the window's scope, where win and the rest of
    // Main.qml's ids are known.
    QVariant evaluate(const QString &script, QString *error = nullptr)
    {
        QQmlExpression expression(qmlContext(window), window, script);
        const QVariant value = expression.evaluate();
        if (error)
            *error = expression.hasError() ? expression.error().toString() : QString();
        return value;
    }
    ~TestWindow()
    {
        // The window goes before what it was handed.
        engine.reset();
        VisualizerItem::setShow(nullptr);
    }
};

class TranceTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // The presets and the rest of resources.qrc are in a static library,
        // which the linker leaves out unless something asks for them.
        Q_INIT_RESOURCE(resources);
        // Whatever a test makes without a folder of its own writes under
        // ~/.qttest, never into the real ~/.config/trance.
        QStandardPaths::setTestModeEnabled(true);
    }

    // ------------------------------------------------------------ formulas

    void formulasFollowTheUsualRules()
    {
        QCOMPARE(evaluate("1 + 2 * 3"), 7.0);
        QCOMPARE(evaluate("(1 + 2) * 3"), 9.0);
        QCOMPARE(evaluate("-2 ^ 2"), -4.0);
        QCOMPARE(evaluate("2 ^ 3 ^ 2"), 512.0);
        QCOMPARE(evaluate("7 % 4"), 3.0);
        QCOMPARE(evaluate("3 > 2 ? 10 : 20"), 10.0);
        QCOMPARE(evaluate("1 < 2 && 2 < 1"), 0.0);
        QCOMPARE(evaluate("!0 + !5"), 1.0);
        QCOMPARE(evaluate("max(1, min(9, 4))"), 4.0);
        QCOMPARE(evaluate("if(above(3, 2), 5, 6)"), 5.0);
        QCOMPARE(evaluate("clamp(12, 0, 1) + mix(10, 20, 0.5)"), 16.0);
        QCOMPARE(evaluate("1e2 + .5"), 100.5);
        QVERIFY(std::abs(evaluate("sin(pi / 2) + cos(0)") - 2.0) < 1e-9);
    }

    void formulasNeverProduceInfinity()
    {
        QCOMPARE(evaluate("1 / 0"), 0.0);
        QCOMPARE(evaluate("5 % 0"), 0.0);
        QCOMPARE(evaluate("sqrt(-4)"), 2.0);
        QVERIFY(std::isfinite(evaluate("log(0) + exp(1000)")));
    }

    void statementsAssignAndCarryOver()
    {
        expr::Vars vars;
        expr::Program program;
        QString error;
        QVERIFY2(program.parse("a = 2; b = a * 3\n// a comment\nb += 1\nc = (a +\n  b)", vars, &error), qPrintable(error));
        program.run(vars.values);
        QCOMPARE(vars.get("b"), 7.0);
        QCOMPARE(vars.get("c"), 9.0);
        // The table keeps its values between runs, which is what lets a
        // preset count beats or ease toward a target.
        program.run(vars.values);
        QCOMPARE(vars.get("c"), 9.0);
        QVERIFY(vars.undefined().isEmpty());
        QVERIFY(program.assigns(vars.find("b")));
        expr::Program reader;
        QVERIFY(reader.parse("d = a + b", vars, nullptr));
        QVERIFY(reader.assigns(vars.find("d")));
        QVERIFY(!reader.assigns(vars.find("a")));
    }

    void formulaMistakesAreExplained()
    {
        QCOMPARE(parseError("1 +"), QString("Unfinished expression"));
        QCOMPARE(parseError("sine(2)"), QString("Unknown function 'sine'"));
        QCOMPARE(parseError("lerp(1, 2, 0.5)"), QString("Unknown function 'lerp'; mix(a, b, t) does the same"));
        QCOMPARE(parseError("min(1)"), QString("min() takes 2 argument(s), not 1"));
        QCOMPARE(parseError("(1 + 2"), QString("Missing ')'"));
        QCOMPARE(parseError("2 $ 3"), QString("Unexpected '$'"));
        QCOMPARE(parseError("sin = 3"), QString("'sin' is a function and can't be assigned"));
        // Names become names in the shaders, which take only plain letters,
        // so any other is turned away here and the mistake is shown at its
        // field rather than as the driver's message about a shader.
        QCOMPARE(parseError("café = 1"), QString("Names are written with a to z, 0 to 9 and _, not 'é'"));
        const CompiledPreset accented = presets::compile(fixture("{ 'name': 'Accent', 'pixel': 'zoom = 1; café = 2' }"));
        QVERIFY(!accented.ok());
        QCOMPARE(accented.problems.first().path, QString("pixel"));
        // However far a formula goes, it is turned away before it can run
        // the parser out of stack, which once took a few hundred brackets.
        const auto repeat = [](const QString &text, int times) {
            QString out;
            for (int i = 0; i < times; ++i)
                out += text;
            return out;
        };
        QCOMPARE(parseError(repeat("(", 20000) + "1" + repeat(")", 20000)), QString("Expression is nested too deeply"));
        QCOMPARE(parseError(repeat("-", 20000) + "1"), QString("Expression is nested too deeply"));
        QCOMPARE(parseError(repeat("2^", 20000) + "1"), QString("Expression is nested too deeply"));
        QCOMPARE(parseError("x = 1" + repeat(" + 1", 200000)),
                 QString("Expression is too long: at most 256 operations one after another"));
        // A chain of a ? b : c ? d : ... too, which the parser follows by
        // calling itself (E1): on a 1 MB stack, as Windows gives its main
        // thread, so a limit that only Linux's 8 MB would survive fails here.
        QString chained;
        std::unique_ptr<QThread> onWindowsStack(QThread::create([&] {
            chained = parseError(repeat("1 ? 1 : ", 100000) + "1");
        }));
        onWindowsStack->setStackSize(1 << 20);
        onWindowsStack->start();
        QVERIFY(onWindowsStack->wait(30000));
        QCOMPARE(chained, QString("Expression is too long: at most 256 operations one after another"));
        // However many statements a block holds, what it does each time it
        // runs is held too: a shorter one would have no ceiling on its cost.
        QCOMPARE(parseError(repeat("x = 1\n", 2048)), QString());
        QCOMPARE(parseError(repeat("x = 1\n", 2049)),
                 QString("Too much in one block: at most 2048 numbers, names and operations"));
        QCOMPARE(parseError(repeat("x = (1 + 1) + (1 + 1)\n", 300)),
                 QString("Too much in one block: at most 2048 numbers, names and operations"));
        // What the parser took before still parses; how far a chain may go
        // after that is the program's stack, as it was.
        QCOMPARE(parseError(repeat("1 ? 1 : ", 20) + "1"), QString());
        QCOMPARE(parseError(repeat("(", 60) + "1" + repeat(")", 60)), QString());
        expr::Vars vars;
        expr::Program chain;
        QVERIFY(chain.parse("x = 1" + repeat(" + 1", 255), vars, nullptr));
        std::vector<double> values(size_t(vars.size()));
        QCOMPARE(chain.run(values), 256.0);
        expr::Program program;
        QVERIFY(program.parse("x = speeed * 2", vars, nullptr));
        QCOMPARE(vars.undefined(), QStringList{"speeed"});
    }

    void formulasBecomeShaderCode()
    {
        expr::Vars vars;
        vars.declare("bass");
        vars.declare("zoom", 1);
        expr::Program program;
        QVERIFY(program.parse("zoom = zoom + 0.1 * sin(rad * 10) * bass; glow = zoom / 2", vars, nullptr));
        expr::GlslScope scope;
        scope.predeclare("rad");
        const QString code = program.glsl(scope, vars);
        // The first assignment reads the frame's zoom and makes a local of it...
        QVERIFY2(code.contains(QString("float l_zoom = (V[%1]+").arg(vars.find("zoom"))), qPrintable(code));
        QVERIFY2(code.contains("sin((l_rad*10.0))"), qPrintable(code));
        // ...which later statements, and the shader around them, then use.
        QVERIFY2(code.contains("float l_glow = f_div(l_zoom,2.0);"), qPrintable(code));
        QCOMPARE(scope.ref("zoom", vars), QString("l_zoom"));
        QCOMPARE(scope.ref("bass", vars), QString("V[%1]").arg(vars.find("bass")));
    }

    // --------------------------------------------------------------- music

    void analyzerHearsTheBeat()
    {
        Analyzer analyzer;
        const AudioFrame frame = play(analyzer, 8.0, [](float *out, int frames, qint64 start) {
            synthesize(out, frames, start, 48000);
        });
        QVERIFY(!frame.silent);
        // The test loop is 120 beats a minute: about 16 in 8 seconds.
        QVERIFY2(frame.beats >= 12 && frame.beats <= 20, qPrintable(QString::number(frame.beats)));
        QVERIFY(frame.bassAtt > 0.2f);
        float peak = 0;
        for (float sample : frame.wave[0])
            peak = std::max(peak, std::abs(sample));
        QVERIFY2(peak > 0.2f && peak < 1.6f, qPrintable(QString::number(peak)));
    }

    void analyzerLevelsQuietAndLoudAlike()
    {
        for (const float volume : {0.02f, 0.9f}) {
            Analyzer analyzer;
            std::vector<float> chunk(800 * 2);
            float peak = 0;
            int beats = 0;
            for (int i = 0; i < 4 * 60; ++i) {
                synthesize(chunk.data(), 800, qint64(i) * 800, 48000);
                for (float &sample : chunk)
                    sample *= volume;
                analyzer.push(chunk.data(), 800);
                const AudioFrame &frame = analyzer.analyze(1.0 / 60);
                beats = frame.beats;
                // The loudest the waveform gets over the last second.
                if (i >= 3 * 60)
                    for (float sample : frame.wave[0])
                        peak = std::max(peak, std::abs(sample));
            }
            QVERIFY2(peak > 0.4f && peak < 1.6f, qPrintable(QString("volume %1 peak %2").arg(volume).arg(peak)));
            QVERIFY(beats > 4);
        }
    }

    void analyzerPlacesATone()
    {
        Analyzer analyzer;
        const AudioFrame frame = play(analyzer, 1.0, [](float *out, int frames, qint64 start) {
            for (int i = 0; i < frames; ++i)
                out[i * 2] = out[i * 2 + 1] = float(0.5 * std::sin(2 * M_PI * 1000.0 * double(start + i) / 48000.0));
        });
        int loudest = 0;
        for (int band = 0; band < AudioFrame::SpectrumSize; ++band)
            if (frame.spectrum[band] > frame.spectrum[loudest])
                loudest = band;
        // Bands are log-spaced from 30 Hz to 16 kHz.
        const double expected = AudioFrame::SpectrumSize * std::log(1000.0 / 30.0) / std::log(16000.0 / 30.0);
        QVERIFY2(std::abs(loudest - expected) <= 3, qPrintable(QString::number(loudest)));
        QVERIFY(frame.spectrum[loudest] > 0.8f);
        QVERIFY(frame.spectrum[10] < 0.2f);
    }

    // The spectrum climbs as far in a 60th of a second at 240 fps as at 60
    // (audit 3): the sound stays the same, only the frames are more.
    void spectrumRisesAtAnyRate()
    {
        const auto risen = [](int fps) {
            Analyzer analyzer;
            std::vector<float> tone(48000 * 2);
            for (int i = 0; i < 48000; ++i)
                tone[size_t(i) * 2] = tone[size_t(i) * 2 + 1] = float(0.5 * std::sin(2 * M_PI * 1000.0 * i / 48000.0));
            analyzer.push(tone.data(), 48000);
            float shown = 0;
            for (int frame = 0; frame < fps / 60; ++frame) {
                const AudioFrame &now = analyzer.analyze(1.0 / fps);
                shown = *std::max_element(now.spectrum, now.spectrum + AudioFrame::SpectrumSize);
            }
            return shown;
        };
        const float slow = risen(60), fast = risen(240);
        QVERIFY2(slow > 0.3f && std::abs(slow - fast) < 0.02f, qPrintable(QString("%1 at 60 fps, %2 at 240").arg(slow).arg(fast)));
    }

    // Each narrow range hears its own part of the sound and little of the
    // rest, so layers tied to different ones move apart.
    void analyzerTellsTheBandsApart()
    {
        // A tone that comes and goes in each range in turn, over a quiet
        // bed of all of them so every range has an average to stand out from.
        const double tones[AudioFrame::Bands] = {40, 110, 350, 1100, 3500, 9000};
        for (int loud = 0; loud < AudioFrame::Bands; ++loud) {
            Analyzer analyzer;
            const AudioFrame frame = play(analyzer, 3.0, [&](float *out, int frames, qint64 start) {
                for (int i = 0; i < frames; ++i) {
                    const double t = double(start + i) / 48000.0;
                    double sample = 0;
                    for (int band = 0; band < AudioFrame::Bands; ++band)
                        sample += (band == loud && t > 2.8 ? 0.4 : 0.04) * std::sin(2 * M_PI * tones[band] * t);
                    out[i * 2] = out[i * 2 + 1] = float(sample);
                }
            });
            for (int band = 0; band < AudioFrame::Bands; ++band) {
                if (band == loud)
                    QVERIFY2(frame.band[band] > 2.0f, qPrintable(QString("%1 is quiet: %2").arg(bandInfo(band).name).arg(frame.band[band])));
                else
                    QVERIFY2(frame.band[band] < 1.6f, qPrintable(QString("%1 heard %2: %3").arg(bandInfo(band).name, bandInfo(loud).name).arg(frame.band[band])));
            }
        }
        // Formulas know them by name, plain and smoothed.
        const CompiledPreset preset = presets::compile(fixture(
            "{ 'name': 'Bands', 'feedback': { 'zoom': '1 + 0.01*(sub + low_att + lowmid + highmid_att + presence + air_att)' } }"));
        QVERIFY2(preset.ok(), qPrintable(preset.firstError()));
    }

    // The wireframe's reading of the spectrum is a different measurement
    // from the one bars and terrain share, so the two don't move alike.
    void binsReadTheSpectrumTheirOwnWay()
    {
        // Two tones, the higher at half the strength of the lower.
        const auto tones = [](float *out, int frames, qint64 start) {
            for (int i = 0; i < frames; ++i) {
                const double t = double(start + i) / 48000.0;
                out[i * 2] = out[i * 2 + 1] =
                    float(0.4 * std::sin(2 * M_PI * 1050.0 * t) + 0.2 * std::sin(2 * M_PI * 3050.0 * t));
            }
        };
        Analyzer analyzer;
        Bins bins;
        Bins::Settings settings;
        settings.count = 50;
        settings.low = 0;
        settings.high = 5000;
        settings.tilt = 0;
        settings.smooth = 0;
        std::vector<float> chunk(800 * 2), heard;
        qint64 position = 0;
        const auto step = [&](int frames, bool sound) {
            for (int i = 0; i < frames; ++i) {
                if (sound)
                    tones(chunk.data(), 800, position);
                else
                    std::fill(chunk.begin(), chunk.end(), 0.f);
                position += 800;
                analyzer.push(chunk.data(), 800);
                heard = bins.update(analyzer.analyze(1.0 / 60), settings, 1.0 / 60);
            }
        };
        step(120, true);
        const AudioFrame frame = analyzer.frame();

        // The transform is handed over as it is: even steps from 0 Hz.
        int loudest = 0;
        for (int i = 0; i < AudioFrame::RawSize; ++i)
            if (frame.raw[i] > frame.raw[loudest])
                loudest = i;
        QVERIFY2(std::abs(loudest * frame.rawStep - 1050) < frame.rawStep, qPrintable(QString::number(loudest)));

        // Bins are equal widths of it, 100 Hz each here, and the loudest is 1.
        QCOMPARE(int(heard.size()), 50);
        for (int bin = 0; bin < 50; ++bin)
            QVERIFY2(bin == 10 || bin == 30 || heard[size_t(bin)] < 0.1f,
                     qPrintable(QString("bin %1: %2").arg(bin).arg(heard[size_t(bin)])));
        QVERIFY2(std::abs(heard[10] - 1.f) < 0.1f, qPrintable(QString::number(heard[10])));
        // Half the strength stands half as tall. The spectrum the other
        // layers read is in decibels, where it is nearly as tall.
        QVERIFY2(std::abs(heard[30] / heard[10] - 0.5f) < 0.08f, qPrintable(QString::number(heard[30])));
        const auto band = [](double hz) {
            return int(AudioFrame::SpectrumSize * std::log(hz / 30.0) / std::log(16000.0 / 30.0));
        };
        float lower = 0, higher = 0;
        for (int k = -2; k <= 2; ++k) {
            lower = std::max(lower, frame.spectrum[band(1050) + k]);
            higher = std::max(higher, frame.spectrum[band(3050) + k]);
        }
        QVERIFY2(higher / lower > 0.8f, qPrintable(QString("%1 %2").arg(lower).arg(higher)));
        // And the two are laid out differently: evenly here, by octave there.
        QVERIFY(band(1050) > AudioFrame::SpectrumSize / 2);

        // The top of the stretch can be weighted up.
        settings.tilt = 10;
        step(60, true);
        QVERIFY2(heard[30] > heard[10], qPrintable(QString("%1 %2").arg(heard[10]).arg(heard[30])));
        settings.tilt = 0;
        step(300, true);

        // A bin sinks back over its fall time instead of dropping.
        settings.fade = 0.5;
        step(1, true);
        const float before = heard[10];
        step(30, false);
        QVERIFY2(heard[10] > before * 0.25f && heard[10] < before * 0.6f, qPrintable(QString::number(heard[10])));
        step(240, false);
        QVERIFY(heard[10] < 0.02f);

        // Quiet and loud sources fill it alike, and silence leaves it flat.
        for (const float volume : {0.02f, 0.9f}) {
            Analyzer other;
            Bins reading;
            float peak = 0;
            for (int i = 0; i < 4 * 60; ++i) {
                synthesize(chunk.data(), 800, qint64(i) * 800, 48000);
                for (float &sample : chunk)
                    sample *= volume;
                other.push(chunk.data(), 800);
                const std::vector<float> &values = reading.update(other.analyze(1.0 / 60), Bins::Settings(), 1.0 / 60);
                if (i >= 3 * 60)
                    peak = std::max(peak, *std::max_element(values.begin(), values.end()));
            }
            QVERIFY2(peak > 0.6f && peak <= 2.f, qPrintable(QString("volume %1 peak %2").arg(volume).arg(peak)));
        }
        Bins quiet;
        const std::vector<float> &nothing = quiet.update(AudioFrame(), Bins::Settings(), 1.0 / 60);
        QCOMPARE(*std::max_element(nothing.begin(), nothing.end()), 0.f);
    }

    void analyzerKnowsSilence()
    {
        Analyzer analyzer;
        const AudioFrame frame = play(analyzer, 2.0, [](float *out, int frames, qint64) {
            std::fill(out, out + frames * 2, 0.f);
        });
        QVERIFY(frame.silent);
        QCOMPARE(frame.bass, 0.f);
        QCOMPARE(frame.beats, 0);
    }

    // Music that starts after a long silence, as when a player is started
    // with Trance already open, is measured against itself straight away,
    // as at Trance's own start. The kick and the bass are there from the
    // first beat, so their ranges are off the ceiling within a quarter of a
    // second (the hats, which come in later, rightly jump when they do), and
    // the first kicks are found.
    void analyzerSettlesAfterSilence()
    {
        Analyzer analyzer;
        play(analyzer, 30.0, [](float *out, int frames, qint64) { std::fill(out, out + frames * 2, 0.f); });
        std::vector<float> chunk(800 * 2);
        float highest = 0;
        for (int i = 0; i < 66; ++i) {
            synthesize(chunk.data(), 800, qint64(i) * 800, 48000);
            analyzer.push(chunk.data(), 800);
            const AudioFrame &frame = analyzer.analyze(1.0 / 60);
            if (i >= 15)
                highest = std::max({highest, frame.bandAtt[0], frame.bandAtt[1], frame.bandAtt[2]});
        }
        QVERIFY2(highest < 4, qPrintable(QString::number(highest)));
        QVERIFY2(analyzer.frame().beats >= 2, qPrintable(QString::number(analyzer.frame().beats)));
    }

    // A listening that was stopped can't slip its sound in after the next
    // has begun: the analyzer drops what comes from an earlier one.
    void analyzerDropsAStoppedListening()
    {
        Analyzer analyzer;
        std::vector<float> loud(1600, 0.f);
        for (size_t i = 0; i < loud.size(); i += 2)
            loud[i] = loud[i + 1] = float(0.5 * std::sin(i * 0.05));
        analyzer.setGeneration(2);
        for (int frame = 0; frame < 120; ++frame) {
            analyzer.push(loud.data(), 800, 1);
            analyzer.analyze(1.0 / 60);
        }
        QVERIFY(analyzer.latest().silent);
        for (int frame = 0; frame < 120; ++frame) {
            analyzer.push(loud.data(), 800, 2);
            analyzer.analyze(1.0 / 60);
        }
        QVERIFY(!analyzer.latest().silent);
    }

    // A listening that ends, and an output with nothing playing, send nothing
    // at all: no silence either. The analyzer takes that for silence itself,
    // or it would show the last sound it was given for as long as it lasts.
    // Each platform used to fill the gap on its own; Windows stopped doing so
    // once a listening had ended, as when the application listened to quit.
    void analyzerFallsSilentWhenNothingArrives()
    {
        Analyzer analyzer;
        std::vector<float> chunk(800 * 2);
        for (int i = 0; i < 120; ++i) {
            synthesize(chunk.data(), 800, qint64(i) * 800, 48000);
            analyzer.push(chunk.data(), 800);
            analyzer.analyze(1.0 / 60);
        }
        QVERIFY(!analyzer.frame().silent);
        // Nothing for a whole second: silent, with the picture's sound gone.
        for (int i = 0; i < 60; ++i)
            analyzer.analyze(1.0 / 60);
        QVERIFY(analyzer.frame().silent);
        QCOMPARE(analyzer.frame().bass, 0.f);
        for (const float sample : analyzer.frame().wave[0])
            QCOMPARE(sample, 0.f);
        // Sound that arrives slower than frames are drawn is not silence.
        for (int i = 120; i < 240; ++i) {
            if (i % 8 == 0) {
                std::vector<float> longer(800 * 8 * 2);
                synthesize(longer.data(), 800 * 8, qint64(i) * 800, 48000);
                analyzer.push(longer.data(), 800 * 8);
            }
            analyzer.analyze(1.0 / 60);
            if (i >= 180)
                QVERIFY2(!analyzer.frame().silent, qPrintable(QString::number(i)));
        }
    }

    // The sound arrives on the capture's thread while the frames are made on
    // the one that draws and the window changes the sensitivity: under
    // ThreadSanitizer (bin/tsan) this is what shows the three don't race.
    void analyzerTakesSoundFromAnotherThread()
    {
        Analyzer analyzer;
        std::atomic<bool> done{false};
        std::thread capture([&] {
            std::vector<float> chunk(1600);
            for (qint64 at = 0; !done; at += 800) {
                synthesize(chunk.data(), 800, at, 48000);
                analyzer.push(chunk.data(), 800, 0);
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }
        });
        std::thread drawing([&] {
            for (int frame = 0; frame < 60; ++frame) {
                analyzer.analyze(1.0 / 60);
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }
        });
        for (int i = 0; i < 30; ++i) {
            analyzer.setSensitivity(i % 2 ? 1.5 : 0.8);
            QTest::qWait(30);
        }
        drawing.join();
        done = true;
        capture.join();
        QVERIFY(!analyzer.latest().silent);
    }

    // A picture on each of several screens means a thread drawing for each,
    // all asking for the music every frame while the window reads the
    // newest. Under ThreadSanitizer (bin/tsan) this is what shows they don't
    // race over the analysis (C9, audit 2). The frames fall 1 to 3 ms apart,
    // so some are analysed afresh and some share the one before.
    void windowsShareTheAnalysis()
    {
        AudioInput input(false);
        std::atomic<int> heard{0};
        auto drawing = [&] {
            for (int frame = 0; frame < 60; ++frame) {
                const AudioFrame audio = input.analyze();
                heard += audio.silent ? 1 : 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(1 + frame % 3));
            }
        };
        std::thread first(drawing), second(drawing);
        for (int i = 0; i < 30; ++i) {
            input.setSensitivity(i % 2 ? 1.5 : 0.8);
            QVERIFY(input.latest().silent);
            QTest::qWait(2);
        }
        first.join();
        second.join();
        // Nothing was listened to, so every frame of both is silence.
        QCOMPARE(heard.load(), 120);
    }

    // ------------------------------------------------------------- presets

    void everyBuiltinPresetIsClean()
    {
        const Library library(QDir::tempPath() + "/trance-tests-no-such-folder");
        QVERIFY(library.presets().size() >= 25);
        for (const auto &info : library.presets()) {
            QString error;
            const QJsonObject json = library.load(library.indexOf(info.name), &error);
            QVERIFY2(!json.isEmpty(), qPrintable(info.path + ": " + error));
            const CompiledPreset compiled = presets::compile(json);
            for (const auto &problem : compiled.problems)
                QFAIL(qPrintable(info.name + ": " + problem.path + ": " + problem.message));
            QVERIFY2(!json.value("description").toString().isEmpty(), qPrintable(info.name));
            QCOMPARE(Library::slug(info.name) + ".json", QFileInfo(info.path).fileName());
        }
    }

    // resources.qrc names each preset by hand: one left out there would be
    // missing from Trance, and every count would still agree with itself.
    void everyPresetFileIsBuiltIn()
    {
        for (const QString &folder : {QString("presets"), QString("visitors"), QString("secret")}) {
            const QStringList files =
                QDir(TRANCE_ROOT "/src/" + folder).entryList({"*.json"}, QDir::Files, QDir::Name);
            const QStringList built = QDir(":/" + folder).entryList({"*.json"}, QDir::Files, QDir::Name);
            QVERIFY2(!files.isEmpty(), qPrintable(folder));
            QCOMPARE(built, files);
        }
    }

    // The README's counts follow the presets and palettes as they are, and
    // it asks for what Trance needs, as CMakeLists.txt does.
    void readmeIsCurrent()
    {
        QFile file(TRANCE_ROOT "/README.md");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString readme = QString::fromUtf8(file.readAll()).simplified();
        for (const QString &needs : {QString("Qt %1 or newer").arg(requirements::qt),
                                     QString("OpenGL %1").arg(requirements::opengl),
                                     QString("Windows %1 or later").arg(requirements::windows)})
            QVERIFY2(readme.contains(needs), qPrintable("The README should say " + needs));
        QFile cmake(TRANCE_ROOT "/CMakeLists.txt");
        QVERIFY(cmake.open(QIODevice::ReadOnly));
        const QString lists = QString::fromUtf8(cmake.readAll());
        for (const QString &asks : {QString("REQUIRES %1)").arg(requirements::qt),
                                    QString("VERSION_LESS %1.0)").arg(requirements::qt)})
            QVERIFY2(lists.contains(asks), qPrintable("CMakeLists.txt should say " + asks));
        const Library library(QDir::tempPath() + "/trance-tests-no-such-folder");
        const qsizetype presetCount = library.presets().size();
        QVERIFY2(readme.contains(QString("**%1 presets**").arg(presetCount)),
                 qPrintable(QString("The README should say %1 presets").arg(presetCount)));
        // theme and accent are the desktop theme's, which the README names apart.
        const qsizetype paletteCount = presets::paletteNames().size() - 2;
        QVERIFY2(readme.contains(QString("one of %1 palettes").arg(paletteCount)),
                 qPrintable(QString("The README should say %1 palettes").arg(paletteCount)));
        int wireframes = 0;
        for (const auto &info : library.presets())
            for (const Block &layer : presets::compile(library.load(library.indexOf(info.name))).layers)
                if (layer.type == "wireframe") {
                    ++wireframes;
                    break;
                }
        static const QStringList words{"", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine",
                                       "Ten", "Eleven", "Twelve", "Thirteen", "Fourteen", "Fifteen", "Sixteen",
                                       "Seventeen", "Eighteen", "Nineteen", "Twenty", "Twenty-one", "Twenty-two",
                                       "Twenty-three", "Twenty-four", "Twenty-five", "Twenty-six", "Twenty-seven",
                                       "Twenty-eight", "Twenty-nine", "Thirty", "Thirty-one", "Thirty-two",
                                       "Thirty-three", "Thirty-four", "Thirty-five", "Thirty-six", "Thirty-seven",
                                       "Thirty-eight", "Thirty-nine", "Forty", "Forty-one", "Forty-two",
                                       "Forty-three", "Forty-four", "Forty-five", "Forty-six", "Forty-seven",
                                       "Forty-eight", "Forty-nine", "Fifty"};
        const QString said = wireframes < words.size() ? words[wireframes] : QString::number(wireframes);
        QVERIFY2(readme.contains(said + " presets are built on it"),
                 qPrintable(QString("The README should say %1 presets are built on the wireframe").arg(said)));
    }

    // docs/info.json is what `trance info --json` prints, for the website to
    // read at any ref. Compared as JSON, so line ends Git changes don't count.
    void infoFileIsCurrent()
    {
        QFile file(TRANCE_ROOT "/docs/info.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY2(QJsonDocument::fromJson(file.readAll()).object() == info(),
                 "docs/info.json is out of date: build/trance info --json > docs/info.json");
    }

    // The Arch package says the version CMakeLists.txt does. release.yml
    // checks it too, but only once a tag is pushed, after both runs passed.
    void packageVersionIsCurrent()
    {
        QFile file(TRANCE_ROOT "/pkgbuild/PKGBUILD");
        QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
        const QRegularExpressionMatch found =
            QRegularExpression("^pkgver=(.*)$", QRegularExpression::MultilineOption).match(file.readAll());
        QVERIFY(found.hasMatch());
        QCOMPARE(found.captured(1).trimmed(), QString(TRANCE_VERSION));
    }

    // Every setting has a name and an explanation for the editor, and the
    // manual covers every one of them by the name it has in the file.
    void everySettingIsExplained()
    {
        QFile file(":/manual.md");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString manual = QString::fromUtf8(file.readAll());
        QStringList sections{"feedback", "post", "background"};
        sections << presets::layerTypes();
        for (const auto &section : sections) {
            for (const Field &field : presets::fields(section)) {
                const QString key = QString::fromLatin1(field.key);
                const FieldDoc doc = presets::fieldDoc(section, key);
                QVERIFY2(doc.label != key && !doc.help.isEmpty(), qPrintable(section + "." + key + " has no name"));
                QVERIFY2(manual.contains("`" + key + "`"), qPrintable("The manual leaves out " + section + "." + key));
                QVERIFY2(manual.contains(doc.label), qPrintable("The manual doesn't use the name " + doc.label));
            }
        }
        for (const auto &type : presets::layerTypes())
            QVERIFY(!presets::fieldDoc("type", type).help.isEmpty());
        for (const auto &name : presets::variableNames())
            QVERIFY2(manual.contains("`" + name + "`") || name.endsWith("_att"), qPrintable("The manual leaves out " + name));
    }

    void presetProblemsPointAtTheField()
    {
        const QJsonObject json = fixture(
            "{ 'name': 'Broken', 'palette': 'nope', 'glitter': 3, 'feedback': { 'zoom': '1 + basss', "
            "'edge': 'soft', 'rot': 'rad' }, 'layers': [ { 'type': 'wave', 'color': 'chartreuse', "
            "'thicknes': 2 }, { 'type': 'laser' } ], 'post': { 'bloom': 'min(1)' } } ");
        const CompiledPreset compiled = presets::compile(json);
        QVERIFY(!compiled.ok());
        QHash<QString, Problem> byPath;
        for (const auto &problem : compiled.problems)
            byPath.insert(problem.path, problem);
        QCOMPARE(byPath.value("feedback.zoom").message, QString("Unknown variable 'basss'"));
        // rad only exists per pixel; a per-frame setting can't read it.
        QCOMPARE(byPath.value("feedback.rot").message, QString("Unknown variable 'rad'"));
        QVERIFY(byPath.value("feedback.edge").message.startsWith("'soft' is not one of"));
        QVERIFY(byPath.value("layers.0.color").message.startsWith("Unknown color 'chartreuse'"));
        QVERIFY(byPath.value("layers.1.type").message.startsWith("'laser' is not a layer type"));
        QVERIFY(byPath.value("palette").message.startsWith("Unknown palette 'nope'"));
        QCOMPARE(byPath.value("post.bloom").message, QString("min() takes 2 argument(s), not 1"));
        // Misspelled settings are warnings: the preset would still run.
        QCOMPARE(byPath.value("layers.0.thicknes").error, false);
        QCOMPARE(byPath.value("glitter").error, false);
        // So is a palette that isn't there (perhaps since dropped): the
        // preset runs in the theme's colors.
        QCOMPARE(byPath.value("palette").error, false);
        QVERIFY(presets::compile(fixture("{ 'name': 'Gone', 'palette': 'lichen', 'layers': [ { 'type': 'wave' } ] }"))
                    .ok());
    }

    // Outside a shape's copies, t, i and v reach only the color and the
    // point code; anywhere else in a layer they are 0, so check says so.
    void pointNamesInLayerSettingsAreWarned()
    {
        const CompiledPreset compiled = presets::compile(fixture(
            "{ 'name': 'Points', 'layers': [ { 'type': 'terrain', 'alpha': '1 - 0.7*i', "
            "'color': 'palette(t + i)' }, { 'type': 'particles', 'size': 'v*2' }, "
            "{ 'type': 'shape', 'instances': 4, 'radius': '0.1*t' } ] }"));
        QVERIFY(compiled.ok());
        QHash<QString, Problem> byPath;
        for (const auto &problem : compiled.problems)
            byPath.insert(problem.path, problem);
        QVERIFY(byPath.value("layers.0.alpha").message.startsWith("'i' is always 0 here"));
        QCOMPARE(byPath.value("layers.0.alpha").error, false);
        QVERIFY(byPath.value("layers.1.size").message.startsWith("'v' is always 0 here"));
        QVERIFY(!byPath.contains("layers.0.color"));
        QVERIFY(!byPath.contains("layers.2.radius"));
    }

    void presetCodeReachesTheShaders()
    {
        const QJsonObject json = fixture(
            "{ 'name': 'Shaded', 'frame': 'swing = sin(time)', 'pixel': 'zoom = zoom + swing * rad', "
            "'shade': 'r = r * (1 - rad); glow = lum * swing', 'feedback': { 'edge': 'black' }, "
            "'post': { 'mirror': 'x', 'echoFlip': 'y' } } ");
        const CompiledPreset compiled = presets::compile(json);
        QVERIFY2(compiled.ok(), qPrintable(compiled.firstError()));
        const QString swing = QString("V[%1]").arg(compiled.vars.find("swing"));
        QVERIFY(compiled.warpShader.contains("float l_zoom = (V["));
        QVERIFY(compiled.warpShader.contains(swing + "*l_rad"));
        QVERIFY(compiled.warpShader.contains("float zoom = l_zoom"));
        QVERIFY(compiled.warpShader.contains("step(0.0, uv.x)"));
        QVERIFY(compiled.compositeShader.contains("l_r = (l_r*(1.0-l_rad));"));
        QVERIFY(compiled.compositeShader.contains("p.x = -abs(p.x);"));
        QVERIFY(compiled.compositeShader.contains("e.y = -e.y;"));
        QVERIFY(!compiled.warpShader.contains('%') && !compiled.compositeShader.contains('%'));
    }

    void paletteTakesNamesListsAndThemeColors()
    {
        auto palette = [](const QJsonValue &value) {
            return presets::compile(QJsonObject{{"name", "P"}, {"palette", value}}).palette;
        };
        QCOMPARE(palette("fire"), presets::paletteStops("fire"));
        QCOMPARE(palette("#ff0000, accent"), (QStringList{"#ff0000", "accent"}));
        QCOMPARE(palette(QJsonArray{"#000000", "#ffffff", "red"}), (QStringList{"#000000", "#ffffff", "red"}));
        QCOMPARE(palette(QJsonValue::Undefined), presets::paletteStops("theme"));
        // Every name the docs and the T key offer is there, each named once,
        // and compiles without a problem.
        const QStringList names = presets::paletteNames();
        QCOMPARE(QSet<QString>(names.begin(), names.end()).size(), names.size());
        for (const QString &name : names) {
            QVERIFY2(presets::paletteStops(name).size() >= 2, qPrintable(name));
            const CompiledPreset compiled = presets::compile(QJsonObject{{"name", "P"}, {"palette", name}});
            QVERIFY2(compiled.problems.isEmpty(), qPrintable(name + ": " + compiled.firstError()));
        }
        QFile format(":/format.md");
        QVERIFY(format.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(format.readAll());
        for (const QString &name : names)
            QVERIFY2(text.contains("`" + name + "`"), qPrintable("The format leaves out the palette " + name));
        ThemeColors theme{{"accent", QColor("#123456")}};
        QCOMPARE(presets::resolveColor("accent", theme).name(), QString("#123456"));
        QCOMPARE(presets::resolveColor("red", theme), presets::defaultThemeColors().value("red"));
        QCOMPARE(presets::resolveColor("#abcdef", theme).name(), QString("#abcdef"));
    }

    // ------------------------------------------------------------- library

    void librarySavesBesideTheBuiltins()
    {
        QTemporaryDir dir;
        Library library(dir.path() + "/presets");
        const int builtins = library.presets().size();
        QString error;
        const QString path = library.save(presets::blank("My First"), &error);
        QCOMPARE(path, dir.path() + "/presets/my-first.json");
        QCOMPARE(library.presets().size(), builtins + 1);
        QVERIFY(!library.presets()[library.indexOf("my first")].builtin);

        // A changed built-in is saved as the user's copy and stands in for it.
        QJsonObject tunnel = library.find("Neon Tunnel", &error);
        tunnel["author"] = "Me";
        QVERIFY(!library.save(tunnel, &error).isEmpty());
        QCOMPARE(library.presets().size(), builtins + 1);
        const PresetInfo mine = library.presets()[library.indexOf("Neon Tunnel")];
        QVERIFY(!mine.builtin && mine.shadowsBuiltin);
        QCOMPARE(mine.author, QString("Me"));

        // Deleting it brings the built-in back; built-ins themselves stay.
        QVERIFY(library.remove("Neon Tunnel", &error));
        QVERIFY(library.presets()[library.indexOf("Neon Tunnel")].builtin);
        QVERIFY(!library.remove("Neon Tunnel", &error));
        QCOMPARE(error, QString("Built-in presets can't be deleted"));
    }

    // Names that come down to the same file name each get a file of their
    // own; saving the second never writes over the first.
    void librarySavesLookalikeNamesApart()
    {
        QTemporaryDir dir;
        Library library(dir.path());
        QString error;
        const QString first = library.save(fixture("{ 'name': 'Night!', 'layers': [] }"), &error);
        const QString second = library.save(fixture("{ 'name': 'Night?', 'layers': [] }"), &error);
        QVERIFY2(!first.isEmpty() && !second.isEmpty(), qPrintable(error));
        QVERIFY(first != second);
        QVERIFY(library.indexOf("Night!") >= 0 && library.indexOf("Night?") >= 0);
        // Saving one of them again goes back to its own file.
        QCOMPARE(library.save(fixture("{ 'name': 'Night?', 'layers': [], 'palette': 'fire' }"), &error), second);
        QCOMPARE(library.find("Night!", &error).value("palette").toString(), QString());
    }

    void libraryExplainsABrokenFile()
    {
        QTemporaryDir dir;
        write(dir.path() + "/bad.json", "{\n  \"name\": \"Bad\",\n  oops\n}");
        QString error;
        QVERIFY(Library::readFile(dir.path() + "/bad.json", &error).isEmpty());
        QVERIFY2(error.endsWith("(line 3)"), qPrintable(error));
        QCOMPARE(Library::slug("  Ça va? Très BIEN!  "), QString("ça-va-très-bien"));
    }

    // A file that doesn't parse sits in the list, but the changes step past
    // it: otherwise Next, which goes on from the preset showing, would land
    // on it every time.
    void rotationStepsPastABrokenFile()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/presets");
        write(dir.path() + "/presets/aurorb.json", "{ not json");
        App app(dir.path(), false);
        QSignalSpy notices(&app, &App::notice);
        QVERIFY(app.show().select("Aurora"));
        app.show().next();
        QVERIFY(app.editor().name() != "Aurora");
        QVERIFY(app.editor().name() != "aurorb");
        app.show().previous();
        QCOMPARE(app.editor().name(), QString("Aurora"));
        QCOMPARE(notices.count(), 0);
    }

    // A file that goes, or breaks, while Trance runs (B9, audit 2): the
    // change that reaches it says so once and steps past it, rather than
    // trying it again at every tick.
    void rotationStepsPastAFileThatChangedWhileRunning()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/presets");
        QJsonObject preset = Library::readFile(":/presets/aurora.json", nullptr);
        preset["name"] = "Aurorb";
        const QString path = dir.path() + "/presets/aurorb.json";
        write(path, QJsonDocument(preset).toJson());
        App app(dir.path(), false);
        QSignalSpy notices(&app, &App::notice);
        QVERIFY(app.show().select("Aurora"));
        QVERIFY(QFile::remove(path));
        app.show().next();
        QCOMPARE(notices.count(), 1);
        QVERIFY(notices.last().first().toString().startsWith("Could not open Aurorb"));
        QCOMPARE(app.library().indexOf("Aurorb"), -1);
        app.show().next();
        QVERIFY(app.editor().name() != "Aurora" && app.editor().name() != "Aurorb");
        QCOMPARE(notices.count(), 1);

        // Broken now, it is listed as broken, and the changes leave it out.
        write(path, QJsonDocument(preset).toJson());
        QVERIFY(app.show().select("Aurorb"));
        write(path, "{ broken");
        QVERIFY(app.show().select("Aurora"));
        app.show().next();
        QVERIFY(app.library().presets()[app.library().indexOf("aurorb")].broken);
        app.show().previous();
        app.show().next();
        QVERIFY(app.editor().name() != "aurorb");
    }

    // Timed, a change that lands on a file gone since the folder was read
    // says so once, and never again at every tick: that once trapped the
    // rotation, telling the same error twenty times a second.
    void timedChangeNeverSpinsOnAFailingFile()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/presets");
        QJsonObject preset = Library::readFile(":/presets/aurora.json", nullptr);
        preset["name"] = "Aurorb";
        const QString path = dir.path() + "/presets/aurorb.json";
        write(path, QJsonDocument(preset).toJson());
        App app(dir.path(), false);
        Catalog &catalog = app.catalog();
        QVERIFY(catalog.newList("Pair", "Aurora"));
        QVERIFY(catalog.toggleInList("Pair", "Aurorb"));
        catalog.setFilterList("Pair");
        catalog.setKeepToFilter(true);
        app.settings().setShuffle(false);
        QVERIFY(app.show().select("Aurora"));
        QSignalSpy notices(&app, &App::notice);
        app.settings().setCycleSeconds(1);
        QVERIFY(QFile::remove(path));
        QTRY_VERIFY_WITH_TIMEOUT(notices.count() >= 1, 5000);
        QTest::qWait(1500);
        QCOMPARE(notices.count(), 1);
        QCOMPARE(app.editor().name(), QString("Aurora"));
    }

    // One that reads but doesn't compile (B11): opened by hand it opens,
    // and says why the picture stayed; a timed change steps past it at
    // once, and the changes leave it out until the folder is read again.
    void presetThatDoesNotCompileIsToldAndLeftOut()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/presets");
        QJsonObject preset = Library::readFile(":/presets/aurora.json", nullptr);
        preset["name"] = "Aurorb";
        QJsonObject feedback = preset.value("feedback").toObject();
        feedback["zoom"] = "1 + basss";
        preset["feedback"] = feedback;
        write(dir.path() + "/presets/aurorb.json", QJsonDocument(preset).toJson());
        App app(dir.path(), false);
        QSignalSpy notices(&app, &App::notice);
        QVERIFY(app.show().select("Aurora"));
        const quint64 aurora = app.show().compiled().document;
        QVERIFY(!app.show().select("Aurorb"));
        QCOMPARE(app.editor().name(), QString("Aurorb"));
        QCOMPARE(app.show().compiled().document, aurora);
        QVERIFY(notices.last().first().toString().contains("basss"));
        QVERIFY(!app.catalog().rotation().pool().contains(app.library().indexOf("Aurorb")));

        // Timed, from the one before it, the change goes on past it.
        app.catalog().reload();
        QVERIFY(app.catalog().rotation().pool().contains(app.library().indexOf("Aurorb")));
        app.settings().setShuffle(false);
        QVERIFY(app.show().select("Aurora"));
        app.settings().setCycleSeconds(1);
        QTRY_VERIFY_WITH_TIMEOUT(app.editor().name() != "Aurora", 5000);
        QVERIFY(app.editor().name() != "Aurorb");
        QVERIFY(app.show().compiled().document != aurora);
    }

    // Only a preset from the library is yours (B10, audit 2): a file from
    // elsewhere, a mash-up or the secret preset named like one of yours is
    // not that preset, so Save meets "There is already a preset called",
    // and Delete, H and K never reach your file through it. Saved under a
    // name that is free, it is yours from then on.
    void onlyALibraryPresetIsYours()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Editor &editor = app.editor();
        QSignalSpy notices(&app, &App::notice);
        QVERIFY(editor.newPreset("Mine"));
        QVERIFY(editor.save());
        QVERIFY(editor.yours());
        const QString mine = dir.path() + "/presets/mine.json";
        const QByteArray saved = [&] {
            QFile f(mine);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        }();
        QVERIFY(!saved.isEmpty());

        // A file from elsewhere, named Mine.
        QJsonObject other = Library::readFile(":/presets/aurora.json", nullptr);
        other["name"] = "Mine";
        const QString elsewhere = dir.path() + "/elsewhere.json";
        write(elsewhere, QJsonDocument(other).toJson());
        QVERIFY(app.show().open(elsewhere));
        QCOMPARE(editor.name(), QString("Mine"));
        QVERIFY(!editor.yours());
        QVERIFY(!editor.inLibrary());
        editor.setParam("feedback.decay", 0.5);
        QVERIFY(!editor.save());
        QVERIFY(notices.last().first().toString().contains("There is already a preset called Mine"));
        QVERIFY(!app.show().toggleFavorite());
        QVERIFY(notices.last().first().toString().startsWith("Save Mine first"));
        QFile file(mine);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), saved);
        file.close();

        // A mash-up named like yours is opened the same way: not from the
        // library.
        editor.open(other, "Mine", true, false, false);
        QVERIFY(!editor.yours());
        QVERIFY(!editor.save());

        // The secret preset, after a preset of yours took its name.
        QVERIFY(editor.newPreset("Night Drive"));
        QVERIFY(editor.save());
        app.show().showSecret();
        QCOMPARE(editor.name(), QString("Night Drive"));
        QVERIFY(!editor.yours());
        QVERIFY(!app.show().toggleFavorite());
        QVERIFY(QFile::exists(dir.path() + "/presets/night-drive.json"));

        // Deleting your Mine from the browser while another document of
        // that name shows deletes the file, and leaves what shows alone.
        QVERIFY(app.show().open(elsewhere));
        QVERIFY(editor.deletePreset("Mine"));
        QVERIFY(!QFile::exists(mine));
        QCOMPARE(editor.name(), QString("Mine"));

        // Saved where the name is free now, it is in the library, and yours.
        QVERIFY(editor.save());
        QVERIFY(editor.yours());
        QVERIFY(editor.inLibrary());
        QVERIFY(QFile::exists(mine));
    }

    // A new preset thrown away goes back to the one shown before it, not
    // to the first of the library (Q2).
    void discardedNewPresetGoesBack()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        QVERIFY(app.show().select("Borehole"));
        QVERIFY(app.editor().newPreset("Unsaved"));
        app.editor().revert();
        QVERIFY(app.editor().dirty());
        app.show().showLast();
        QCOMPARE(app.editor().name(), QString("Borehole"));
    }

    // A save says nothing of a new name when the name stayed, and isn't
    // another preset, so the editor keeps its layer cards open (A9).
    void saveIsNotAnotherPreset()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Editor &editor = app.editor();
        QVERIFY(editor.newPreset("Mine"));
        QVERIFY(editor.save());
        QSignalSpy names(&editor, &Editor::nameChanged), yours(&editor, &Editor::yoursChanged),
            documents(&editor, &Editor::documentChanged);
        editor.setParam("feedback.decay", 0.5);
        documents.clear();
        QVERIFY(editor.save());
        QCOMPARE(names.count(), 0);
        QVERIFY(yours.count() >= 1);
        QCOMPARE(documents.count(), 0);
    }

    // A preset added since the folder was read is found when asked for by
    // name, as `trance new X` and then `trance preset X` do.
    void presetAddedWhileRunningIsFoundByName()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        QDir().mkpath(dir.path() + "/presets");
        QJsonObject preset = Library::readFile(":/presets/aurora.json", nullptr);
        preset["name"] = "Fresh";
        write(dir.path() + "/presets/fresh.json", QJsonDocument(preset).toJson());
        QVERIFY(app.show().select("Fresh"));
        QCOMPARE(app.editor().name(), QString("Fresh"));
        QVERIFY(!app.show().select("No Such Preset"));
    }

    // Two of the user's files with one name: the second is listed under its
    // file name, and saving or deleting either reaches its own file.
    void duplicateNamesKeepTheirOwnFiles()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/presets");
        QJsonObject preset = Library::readFile(":/presets/aurora.json", nullptr);
        preset["name"] = "Twin";
        const QByteArray text = QJsonDocument(preset).toJson();
        const QString one = dir.path() + "/presets/one.json", two = dir.path() + "/presets/two.json";
        write(one, text);
        write(two, text);
        App app(dir.path(), false);
        const auto entry = [&](const QString &name) {
            const PresetModel &rows = *app.catalog().presets();
            for (int row = 0; row < rows.rowCount(); ++row)
                if (rows.nameAt(row) == name)
                    return rows.data(rows.index(row), PresetModel::Duplicate);
            return QVariant();
        };
        QVERIFY(entry("Twin").isValid());
        QVERIFY(!entry("Twin").toBool());
        QVERIFY(entry("two").toBool());

        QVERIFY(app.show().select("two"));
        QCOMPARE(app.editor().json().value("name").toString(), QString("two"));
        QVERIFY(!app.editor().dirty());
        app.editor().setParam("feedback.decay", 0.9);
        QVERIFY(app.editor().save());
        QCOMPARE(Library::readFile(one, nullptr).value("name").toString(), QString("Twin"));
        QCOMPARE(Library::readFile(two, nullptr).value("name").toString(), QString("two"));
        QVERIFY(!entry("two").toBool());

        QVERIFY(app.editor().deletePreset("two"));
        QVERIFY(!QFile::exists(two));
        QVERIFY(QFile::exists(one));
        QVERIFY(entry("Twin").isValid());
    }

    // ------------------------------------------------------------- filters

    // The family comes from the colors themselves, so a palette added later,
    // or a preset's own list of colors, is sorted with no table to update.
    void colorFamiliesComeFromTheColors()
    {
        const QHash<QString, QString> expected = {
            {"crimson", "red"},     {"rose", "red"},      {"fire", "orange"}, {"gold", "orange"},
            {"phosphor", "green"},  {"jade", "green"},    {"ocean", "blue"},  {"cobalt", "blue"},
            {"amethyst", "violet"}, {"rainbow", "many"},  {"neon", "many"},   {"mono", "gray"},
            {"steel", "gray"},      {"theme", "theme"},   {"accent", "theme"}};
        for (auto it = expected.begin(); it != expected.end(); ++it)
            QCOMPARE(presets::colorFamily(presets::paletteStops(it.key())), it.value());
        for (const QString &name : presets::paletteNames())
            QVERIFY2(presets::colorFamilies().contains(presets::colorFamily(presets::paletteStops(name))),
                     qPrintable(name));

        QCOMPARE(presets::colorFamily({"#000000", "#003300", "#22aa44", "#ccffdd"}), QString("green"));
        QCOMPARE(presets::colorFamily({"#000000", "#ffffff"}), QString("gray"));
        QCOMPARE(presets::colorFamily({"#000000", "accent"}), QString("theme"));
        QCOMPARE(presets::colorFamily({}), QString());
        QCOMPARE(presets::colorFamily(presets::presetPalette(fixture("{ 'palette': '#ff0000, #800000' }"))),
                 QString("red"));
        QCOMPARE(presets::colorFamily(presets::presetPalette(fixture("{ 'palette': ['#2040ff', '#001060'] }"))),
                 QString("blue"));
        QCOMPARE(presets::colorFamily(presets::presetPalette(fixture("{ 'name': 'No palette' }"))), QString("theme"));
    }

    void featuresAreReadFromThePreset()
    {
        QCOMPARE(presets::features(fixture(
                     "{ 'layers': [ { 'type': 'wireframe' }, { 'type': 'wave' }, { 'type': 'wave' } ] }")),
                 QStringList({"wave", "wireframe"}));
        // A range counts only where a formula or code reads it, not in the
        // words around it.
        QCOMPARE(presets::features(fixture("{ 'description': 'Light as air', 'frame': ['// sub and low', 'x = 1'],"
                                           " 'layers': [ { 'type': 'bars', 'lowest': 'lowmidst' } ] }")),
                 QStringList({"bars"}));
        QCOMPARE(presets::features(fixture("{ 'feedback': { 'zoom': '1 + 0.1*presence_att' } }")),
                 QStringList({"ranges"}));
        QCOMPARE(presets::features(fixture("{ 'layers': [ { 'type': 'shape', 'radius': '0.2 + sub' } ] }")),
                 QStringList({"shape", "ranges"}));

        // A preset of the user's is sorted as soon as it is saved.
        QTemporaryDir dir;
        Library library(dir.path());
        QString error;
        QVERIFY(!library.save(fixture("{ 'name': 'Mine', 'palette': ['#003300', '#33ff66'],"
                                      " 'layers': [ { 'type': 'wireframe', 'yaw': 'air_att' } ] }"), &error)
                     .isEmpty());
        const PresetInfo mine = library.presets()[library.indexOf("Mine")];
        QCOMPARE(mine.family, QString("green"));
        QCOMPARE(mine.features, QStringList({"wireframe", "ranges"}));
        const PresetInfo terraces = library.presets()[library.indexOf("Terraces")];
        QVERIFY(terraces.features.contains("wireframe") && terraces.features.contains("ranges"));
    }

    // Lists of presets: Favorites always there, more of the user's own,
    // picked like a filter and kept to like one, by name, so a preset keeps
    // its places when it is renamed and leaves them when it is deleted.
    void listsGatherPresetsByName()
    {
        QTemporaryDir dir;
        {
            App app(dir.path(), false);
            QSignalSpy notices(&app, &App::notice);
            QCOMPARE(app.catalog().presetLists().size(), 2);
            QCOMPARE(app.catalog().presetLists().first().toMap().value("name").toString(), QString("Favorites"));
            QCOMPARE(app.catalog().presetLists().at(1).toMap().value("name").toString(), QString("Skipped"));

            QVERIFY(app.show().select("Aurora"));
            QVERIFY(app.show().toggleFavorite());
            QCOMPARE(notices.last().first().toString(), QString("Added Aurora to Favorites"));
            QVERIFY(app.catalog().toggleFavorite("skyline"));
            QCOMPARE(app.catalog().presetLists().first().toMap().value("count").toInt(), 2);
            QVERIFY(app.show().toggleFavorite());
            QCOMPARE(notices.last().first().toString(), QString("Took Aurora out of Favorites"));

            QVERIFY(app.catalog().newList("Late night", "Borehole"));
            QVERIFY(!app.catalog().newList("late NIGHT"));
            QCOMPARE(notices.last().first().toString(), QString("There is already a list called late NIGHT"));
            QVERIFY(app.catalog().toggleInList("Late night", "Corona"));
            app.catalog().setFilterList("late night");
            QCOMPARE(app.catalog().filterList(), QString("Late night"));
            QCOMPARE(app.catalog().matchCount(), 2);
            app.catalog().setKeepToFilter(true);
            QVERIFY(app.show().select("Borehole"));
            app.show().next();
            QCOMPARE(app.editor().name(), QString("Corona"));
            app.show().next();
            QCOMPARE(app.editor().name(), QString("Borehole"));

            // A preset of the user's, renamed, keeps its place; deleted,
            // it leaves.
            QVERIFY(app.editor().newPreset("Glow"));
            QVERIFY(app.editor().save());
            QVERIFY(app.catalog().toggleInList("Late night", "Glow"));
            app.editor().setParam("name", "Glow Two");
            QVERIFY(app.editor().save());
            const auto late = [&] {
                for (const QVariant &list : app.catalog().presetLists())
                    if (list.toMap().value("name") == "Late night")
                        return list.toMap().value("count").toInt();
                return -1;
            };
            QCOMPARE(late(), 3);
            QVERIFY(app.catalog().rotation().listsOf("Glow Two")
                        .contains("Late night"));
            QVERIFY(app.editor().deletePreset("Glow Two"));
            QCOMPARE(late(), 2);

            // Neither a mash-up nor Favorites' own name and place can be had.
            // (A mash-up kept to two presets has too few to draw from.)
            QVERIFY(!app.show().mashup());
            app.catalog().setKeepToFilter(false);
            QVERIFY(app.show().mashup());
            QVERIFY(!app.show().toggleFavorite());
            QCOMPARE(notices.last().first().toString(), QString("Save %1 first to put it in a list").arg(app.editor().name()));
            QVERIFY(!app.catalog().deleteList("Favorites"));
            QVERIFY(!app.catalog().renameList("Favorites", "Best"));
            QVERIFY(!app.catalog().deleteList("Skipped"));
            QVERIFY(!app.catalog().renameList("Skipped", "Never"));
            QVERIFY(app.catalog().renameList("Late night", "Late"));
            QCOMPARE(app.catalog().filterList(), QString("Late"));
        }
        {
            // All of it is there again on the next start.
            App app(dir.path(), false);
            QCOMPARE(app.catalog().filterList(), QString("Late"));
            QCOMPARE(app.catalog().matchCount(), 2);
            QVERIFY(app.catalog().rotation().contains(Catalog::favorites(), "Skyline"));
            QVERIFY(app.catalog().deleteList("Late"));
            QCOMPARE(app.catalog().filterList(), QString());
            QCOMPARE(app.catalog().presetLists().size(), 2);
        }
        // A file of lists that can't be read is left as it is, never
        // written over; nor is one that reads but isn't lists as Trance
        // writes them, whose rest the next star would lose (B13).
        for (const QByteArray &text : {QByteArray("{ broken"), QByteArray("[1, 2]"),
                                       QByteArray("{\"lists\": {\"Late\": [\"Aurora\"]}}"),
                                       QByteArray("{\"lists\": [\"Late\"]}"),
                                       QByteArray("{\"lists\": [{\"presets\": [\"Aurora\"]}]}"),
                                       QByteArray("{\"lists\": [{\"name\": \"Late\", \"presets\": \"Aurora\"}]}")}) {
            write(dir.path() + "/lists.json", text);
            App app(dir.path(), false);
            QSignalSpy notices(&app, &App::notice);
            QVERIFY2(!app.catalog().toggleFavorite("Aurora"), text.constData());
            QVERIFY(notices.last().first().toString().contains("could not be read"));
            QFile file(dir.path() + "/lists.json");
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), text);
        }
    }

    // Custom is a filter beside the layer types: the user's own presets, a
    // copy of a built-in included, offered only while there are any. A
    // filter, not a list, so nothing of it is kept in lists.json, and a
    // list may be called Custom like any other.
    void customFilterGathersTheUsersPresets()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Catalog &catalog = app.catalog();
        const auto written = [&] {
            QFile file(dir.path() + "/lists.json");
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QVariantMap chip;
        for (const QVariant &feature : catalog.featureList())
            if (feature.toMap().value("name") == "custom")
                chip = feature.toMap();
        QCOMPARE(chip.value("icon").toString(), QString("person"));
        QCOMPARE(chip.value("kind").toString(), QString("trait"));
        QCOMPARE(catalog.customCount(), 0);
        catalog.toggleFeature("custom");
        QVERIFY(catalog.filterFeatures().isEmpty());

        QSignalSpy library(&catalog, &Catalog::libraryChanged);
        QVERIFY(app.editor().newPreset("Glow"));
        QVERIFY(app.editor().save());
        QVERIFY(library.count() > 0);
        QCOMPARE(catalog.customCount(), 1);
        // A copy of a built-in is the user's too.
        QVERIFY(app.show().select("Aurora"));
        QVERIFY(app.editor().save());
        QCOMPARE(catalog.customCount(), 2);
        catalog.toggleFeature("custom");
        QCOMPARE(catalog.filterFeatures(), QStringList{"custom"});
        QCOMPARE(catalog.matchCount(), 2);
        PresetModel &rows = *catalog.presets();
        QCOMPARE(rows.rowCount(), 2);
        QSet<QString> shown;
        for (int row = 0; row < rows.rowCount(); ++row) {
            QVERIFY(!rows.data(rows.index(row), PresetModel::Builtin).toBool());
            shown << rows.nameAt(row);
        }
        QCOMPARE(shown, QSet<QString>({"Glow", "Aurora"}));
        // With a layer type too, both have to hold.
        catalog.toggleFeature("wave");
        QVERIFY(catalog.matchCount() <= 2);
        catalog.toggleFeature("wave");
        catalog.setKeepToFilter(true);
        for (int i = 0; i < 4; ++i) {
            app.show().next();
            QVERIFY2(shown.contains(app.editor().name()), qPrintable(app.editor().name()));
        }

        // A list may have the name, and nothing of the filter is written.
        QVERIFY(catalog.newList("Custom"));
        QVERIFY(catalog.toggleFavorite("Glow"));
        QVERIFY(!written().isEmpty());
        QVERIFY2(!written().contains("custom"), written().constData());

        // Deleting the copy brings the built-in back, out of Custom;
        // deleting the last takes the filter away.
        QVERIFY(app.editor().deletePreset("Aurora"));
        QCOMPARE(catalog.customCount(), 1);
        QCOMPARE(catalog.matchCount(), 1);
        QVERIFY(app.editor().deletePreset("Glow"));
        QCOMPARE(catalog.customCount(), 0);
        QVERIFY(catalog.filterFeatures().isEmpty());
        QCOMPARE(rows.rowCount(), catalog.count());

        // A file put in the folder by hand is found on the next read.
        write(app.library().userDirectory() + "/by-hand.json", "{\"name\": \"By hand\"}");
        catalog.reload();
        QCOMPARE(catalog.customCount(), 1);
    }

    // A skipped preset never comes by itself: not by Space, Backspace, R, a
    // mash-up's parts, nor a filter kept to, Favorites' included. Picked by
    // hand it still shows; kept to Skipped, the changes are among those;
    // with everything skipped, everything comes back rather than nothing.
    // The secret preset is as clean as a built-in, but no list has it, and
    // showing it never puts it in one: it can't be saved, so it never
    // becomes a file of the user's.
    void secretPresetStaysSecret()
    {
        QString error;
        const QJsonObject json = Library::readFile(":/secret/night-drive.json", &error);
        QVERIFY2(!json.isEmpty(), qPrintable(error));
        const CompiledPreset compiled = presets::compile(json);
        for (const auto &problem : compiled.problems)
            QFAIL(qPrintable(problem.path + ": " + problem.message));
        QVERIFY(!json.value("description").toString().isEmpty());

        QTemporaryDir dir;
        App app(dir.path(), false);
        const QString name = json.value("name").toString();
        QCOMPARE(app.library().indexOf(name), -1);
        app.settings().setPaletteOverride("fire");
        app.show().showSecret();
        QCOMPARE(app.editor().name(), name);
        // Its colors are its own, whatever T or the drift has picked.
        QCOMPARE(app.show().effectivePalette(), QString());
        QVERIFY(!app.editor().save());
        QVERIFY(!app.editor().saveAs("Mine now"));
        QCOMPARE(app.editor().name(), name);
        QVERIFY(QDir(app.library().userDirectory()).entryList({"*.json"}, QDir::Files).isEmpty());
        QCOMPARE(app.library().indexOf(name), -1);
        QCOMPARE(app.library().indexOf("Mine now"), -1);
        // Gone on to another, saving works again.
        QVERIFY(app.editor().newPreset("After"));
        QVERIFY(app.editor().save());
        QCOMPARE(app.show().effectivePalette(), QString("fire"));
    }

    void skippedPresetsNeverComeByThemselves()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        const auto &all = app.library().presets();
        QVERIFY(all.size() >= 8);
        QStringList skipped;
        for (int i = 0; i < all.size(); i += 2) {
            QVERIFY(app.catalog().toggleInList("Skipped", all[i].name));
            skipped << all[i].name;
        }
        QVERIFY(app.catalog().rotation().contains(Catalog::skipped(), all[0].name));
        QVERIFY(!app.catalog().rotation().contains(Catalog::skipped(), all[1].name));

        // K on the one showing: true when it is skipped now, so the window
        // moves on; false when let back in, or when it isn't saved.
        QSignalSpy notices(&app, &App::notice);
        QVERIFY(app.show().select(all[1].name));
        QVERIFY(app.show().toggleSkipped());
        QCOMPARE(notices.last().first().toString(), QString("Added %1 to Skipped").arg(all[1].name));
        QVERIFY(!app.show().toggleSkipped());
        QCOMPARE(notices.last().first().toString(), QString("Took %1 out of Skipped").arg(all[1].name));
        QVERIFY(!app.catalog().rotation().contains(Catalog::skipped(), all[1].name));
        QVERIFY(app.editor().newPreset("Unsaved"));
        QVERIFY(!app.show().toggleSkipped());
        QCOMPARE(notices.last().first().toString(), QString("Save Unsaved first to put it in a list"));

        QVERIFY(app.show().select(all[0].name));
        QCOMPARE(app.editor().name(), all[0].name);
        for (int i = 0; i < all.size(); ++i) {
            app.show().next();
            QVERIFY2(!skipped.contains(app.editor().name()), qPrintable(app.editor().name()));
        }
        for (int i = 0; i < all.size(); ++i) {
            app.show().previous();
            QVERIFY2(!skipped.contains(app.editor().name()), qPrintable(app.editor().name()));
        }
        for (int i = 0; i < 3 * all.size(); ++i) {
            app.show().random();
            QVERIFY2(!skipped.contains(app.editor().name()), qPrintable(app.editor().name()));
        }
        for (int i = 0; i < 10; ++i) {
            QVERIFY(app.show().mashup());
            for (const QString &part : app.show().stats().value("parts").toStringList())
                QVERIFY2(!skipped.contains(part), qPrintable(part));
        }

        // A favorite that is skipped stays out, even kept to Favorites.
        QVERIFY(app.catalog().toggleFavorite(all[0].name));
        QVERIFY(app.catalog().toggleFavorite(all[1].name));
        QVERIFY(app.catalog().toggleFavorite(all[3].name));
        app.catalog().setFilterList("Favorites");
        app.catalog().setKeepToFilter(true);
        QVERIFY(app.show().select(all[1].name));
        for (int i = 0; i < 4; ++i) {
            app.show().next();
            QVERIFY(app.editor().name() == all[1].name || app.editor().name() == all[3].name);
        }

        // Kept to Skipped itself, the changes are among the skipped.
        app.catalog().setFilterList("Skipped");
        for (int i = 0; i < 6; ++i) {
            app.show().next();
            QVERIFY2(skipped.contains(app.editor().name()), qPrintable(app.editor().name()));
        }

        // Everything skipped: the changes go on among all of them.
        app.catalog().setKeepToFilter(false);
        app.catalog().setFilterList("");
        for (int i = 1; i < all.size(); i += 2)
            QVERIFY(app.catalog().toggleInList("Skipped", all[i].name));
        QVERIFY(app.show().select(all[0].name));
        app.show().next();
        QCOMPARE(app.editor().name(), all[1].name);
    }

    void changesKeepToTheFilter()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        const auto &all = app.library().presets();
        const auto wireframes = [&] {
            QStringList names;
            for (const PresetInfo &preset : all)
                if (preset.features.contains("wireframe") && preset.features.contains("ranges"))
                    names << preset.name;
            return names;
        }();
        QVERIFY(wireframes.size() >= 3);

        app.catalog().setFilterFeatures({"ranges", "wireframe", "no such feature"});
        QCOMPARE(app.catalog().filterFeatures(), QStringList({"wireframe", "ranges"}));
        QCOMPARE(app.catalog().matchCount(), int(wireframes.size()));
        QCOMPARE(app.catalog().presets()->rowCount(), int(wireframes.size()));

        // Not kept to, the filters only narrow the list.
        QVERIFY(app.show().select("Aurora"));
        app.show().next();
        QCOMPARE(app.editor().name(), all[app.library().indexOf("Aurora") + 1].name);

        // Kept to, every way of moving on stays among those that match,
        // and comes back to them from one that doesn't.
        app.catalog().setKeepToFilter(true);
        QVERIFY(app.show().select("Aurora"));
        app.show().next();
        QVERIFY2(wireframes.contains(app.editor().name()), qPrintable(app.editor().name()));
        QStringList visited;
        for (int i = 0; i < int(wireframes.size()); ++i) {
            app.show().next();
            visited << app.editor().name();
        }
        visited.sort();
        QCOMPARE(visited, wireframes);
        for (int i = 0; i < 20; ++i) {
            const QString before = app.editor().name();
            i % 2 ? app.show().previous() : app.show().random();
            QVERIFY2(wireframes.contains(app.editor().name()), qPrintable(app.editor().name()));
            QVERIFY(app.editor().name() != before);
        }

        // The filters and keeping to them are remembered.
        app.catalog().setFilterColor("blue");
        app.catalog().setFilterColor("no such color");
        QCOMPARE(app.catalog().filterColor(), QString());
        app.catalog().setFilterColor("violet");
        {
            App again(dir.path(), false);
            QCOMPARE(again.catalog().filterColor(), QString("violet"));
            QCOMPARE(again.catalog().filterFeatures(), QStringList({"wireframe", "ranges"}));
            QVERIFY(again.catalog().keepToFilter());
        }

        // When nothing matches, the changes fall back to every preset.
        app.catalog().setFilterColor("gray");
        app.catalog().setFilterFeatures({"terrain", "wireframe", "vectors"});
        QCOMPARE(app.catalog().matchCount(), 0);
        QVERIFY(app.show().select("Aurora"));
        app.show().next();
        QVERIFY(app.editor().name() != "Aurora");
        app.catalog().clearFilter();
        QVERIFY(!app.catalog().filtering());
        QCOMPARE(app.catalog().matchCount(), int(all.size()));
    }

    // The editor shows the preset's own palette, so one picked there is
    // the one on screen; the Colors setting comes back when it closes.
    void editorShowsThePresetsOwnPalette()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        QVERIFY(app.show().select("Terraces"));
        app.settings().setPaletteOverride("fire");
        QCOMPARE(app.show().effectivePalette(), QString("fire"));
        QSignalSpy changed(&app.show(), &Show::paletteChanged);
        app.editor().setEditing(true);
        QCOMPARE(app.show().effectivePalette(), QString());
        QVERIFY(!changed.isEmpty());
        app.editor().setParam("palette", "cobalt");
        QCOMPARE(app.show().paletteColors(), presets::paletteStops("cobalt"));
        app.editor().setEditing(false);
        QCOMPARE(app.show().effectivePalette(), QString("fire"));
    }

    // ------------------------------------------------------------- backend

    void editorEditsUndoesAndSaves()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        QVERIFY(app.show().select("Skyline"));
        QVERIFY(!app.editor().dirty());
        QCOMPARE(app.editor().param("feedback.decay").toDouble(), 0.9);
        QCOMPARE(app.editor().param("feedback.zoom").toDouble(), 1.0); // the default, not set in the file
        QVERIFY(!app.editor().isSet("feedback.zoom"));

        const int compiledBefore = app.show().compiledRevision();
        app.editor().setParam("feedback.zoom", "1.02 + 0.1*bass");
        QVERIFY(app.editor().dirty());
        QCOMPARE(app.editor().param("feedback.zoom").toString(), QString("1.02 + 0.1*bass"));
        QVERIFY(app.show().compiledRevision() > compiledBefore);
        QVERIFY(app.editor().problems().isEmpty());

        // A formula with a mistake is kept and reported, while the picture
        // goes on showing the last version that worked.
        const int compiledGood = app.show().compiledRevision();
        app.editor().setParam("feedback.zoom", "1.02 + ");
        QCOMPARE(app.editor().problemAt("feedback.zoom"), QString("Unfinished expression"));
        QCOMPARE(app.show().compiledRevision(), compiledGood);

        app.editor().setParam("feedback.zoom", "1.5"); // typed numbers are stored as numbers
        QCOMPARE(app.editor().json().value("feedback").toObject().value("zoom"), QJsonValue(1.5));
        app.editor().setParam("layers.0.count", 31.6);
        QCOMPARE(app.editor().param("layers.0.count").toDouble(), 32.0);
        app.editor().setParam("layers.0.peaks", false);
        QCOMPARE(app.editor().param("layers.0.peaks").toBool(), false);

        app.editor().undo();
        QCOMPARE(app.editor().param("layers.0.peaks").toBool(), true);
        app.editor().redo();
        QCOMPARE(app.editor().param("layers.0.peaks").toBool(), false);

        app.editor().resetParam("feedback.zoom");
        QVERIFY(!app.editor().isSet("feedback.zoom"));

        QSignalSpy notices(&app, &App::notice);
        QVERIFY(app.editor().save());
        QVERIFY(!app.editor().dirty());
        QVERIFY(app.editor().yours());
        QVERIFY(QFile::exists(dir.path() + "/presets/skyline.json"));
        QCOMPARE(notices.last().first().toString(), QString("Saved Skyline"));

        // The saved copy is what a fresh start finds.
        App again(dir.path(), false);
        QCOMPARE(again.editor().name(), QString("Skyline"));
        QCOMPARE(again.editor().param("layers.0.count").toDouble(), 32.0);
    }

    // The editor marks what has been changed since the save, down to the
    // one setting, and stops marking it once it is saved or put back.
    void editorKnowsWhatWasEdited()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        QVERIFY(app.show().select("Neon Tunnel"));
        QVERIFY(!app.editor().isEdited("feedback.decay"));
        QVERIFY(!app.editor().isEdited("feedback"));
        QVERIFY(!app.editor().isEdited("layers"));

        app.editor().setParam("feedback.decay", 0.5);
        QVERIFY(app.editor().isEdited("feedback.decay"));
        QVERIFY(app.editor().isEdited("feedback"));
        QVERIFY(!app.editor().isEdited("feedback.zoom"));
        QVERIFY(!app.editor().isEdited("post"));

        app.editor().setParam("layers.0.thickness", 9);
        QVERIFY(app.editor().isEdited("layers.0.thickness"));
        QVERIFY(app.editor().isEdited("layers.0"));
        QVERIFY(app.editor().isEdited("layers"));
        QVERIFY(!app.editor().isEdited("layers.0.color"));

        app.editor().setParam("pixel", "rot = 0.01");
        QVERIFY(app.editor().isEdited("pixel"));

        app.editor().revert();
        QVERIFY(!app.editor().isEdited("feedback.decay"));
        QVERIFY(!app.editor().isEdited("layers.0"));
        QVERIFY(!app.editor().isEdited("pixel"));

        app.editor().setParam("post.bloom", 2);
        QVERIFY(app.editor().isEdited("post.bloom"));
        QVERIFY(app.editor().save());
        QVERIFY(!app.editor().isEdited("post.bloom"));

        // A preset that was never saved has nothing to differ from.
        QVERIFY(app.editor().newPreset("Blank Slate"));
        app.editor().setParam("feedback.decay", 0.7);
        QVERIFY(!app.editor().isEdited("feedback.decay"));
    }

    void editorManagesLayersAndText()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        QVERIFY(app.editor().newPreset("Scratch"));
        QVERIFY(app.editor().dirty());
        QCOMPARE(app.editor().layers().size(), 1);
        app.editor().addLayer("particles");
        app.editor().addLayer("bars");
        QCOMPARE(app.editor().layers().size(), 3);
        app.editor().moveLayer(2, -2);
        QCOMPARE(app.editor().layers().first().toMap().value("type").toString(), QString("bars"));
        app.editor().duplicateLayer(0);
        app.editor().removeLayer(3);
        QCOMPARE(app.editor().layers().size(), 3);
        QCOMPARE(app.editor().layers().at(1).toMap().value("type").toString(), QString("bars"));
        QVERIFY(app.editor().problems().isEmpty());

        QVERIFY(!app.editor().setPresetText("{ not json"));
        QVERIFY(!app.editor().problemAt("json").isEmpty());
        QCOMPARE(app.editor().layers().size(), 3);
        QVERIFY(app.editor().setPresetText(
            QString("{'name': 'Scratch', 'palette': '#000000, accent', 'layers': []}").replace('\'', '"')));
        QCOMPARE(app.editor().layers().size(), 0);
        QCOMPARE(app.editor().param("palette").toString(), QString("#000000, accent"));
        QCOMPARE(app.show().paletteColors().size(), 2);

        QVERIFY(app.editor().saveAs("Scratch Two"));
        QCOMPARE(app.editor().name(), QString("Scratch Two"));
        QVERIFY(app.editor().deletePreset(app.editor().name()));
        QVERIFY(app.library().indexOf("Scratch Two") < 0);
        QVERIFY(!app.editor().deletePreset(app.editor().name())); // back on a built-in
    }

    // Saving under a new name renames one of your presets, in place of
    // leaving a copy behind; save as copies. Neither writes over another of
    // yours, however its name is typed.
    void editorRenamesAndNeverWritesOverAnother()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        const QString folder = dir.path() + "/presets/";
        const auto zoomOf = [&](const QString &name) {
            return app.library().find(name, nullptr).value("feedback").toObject().value("zoom").toDouble();
        };
        QVERIFY(app.editor().newPreset("Glow"));
        app.editor().setParam("feedback.zoom", 1.07);
        QVERIFY(app.editor().save());

        QSignalSpy notices(&app, &App::notice);
        QVERIFY(app.show().select("Neon Tunnel"));
        app.editor().setParam("name", "glow");
        QVERIFY(!app.editor().save());
        QCOMPARE(notices.last().first().toString(), QString("There is already a preset called glow"));
        QCOMPARE(zoomOf("Glow"), 1.07);
        QVERIFY(!app.editor().saveAs("GLOW"));
        QCOMPARE(zoomOf("Glow"), 1.07);

        // A built-in under a new name becomes yours, and stays itself.
        app.editor().setParam("name", "Tunnel Two");
        QVERIFY(app.editor().save());
        QVERIFY(app.editor().yours());
        QVERIFY(app.library().presets()[app.library().indexOf("Neon Tunnel")].builtin);

        app.editor().setParam("name", "Tunnel Three");
        QVERIFY(app.editor().save());
        QCOMPARE(notices.last().first().toString(), QString("Renamed Tunnel Two to Tunnel Three"));
        QVERIFY(app.library().indexOf("Tunnel Two") < 0);
        QVERIFY(!QFile::exists(folder + "tunnel-two.json"));
        QCOMPARE(app.editor().name(), QString("Tunnel Three"));
        QVERIFY(!app.editor().dirty());

        // Only the case changing keeps the file.
        const int count = int(app.library().presets().size());
        app.editor().setParam("name", "tunnel three");
        QVERIFY(app.editor().save());
        QCOMPARE(int(app.library().presets().size()), count);
        QCOMPARE(app.library().presets()[app.library().indexOf("Tunnel Three")].name, QString("tunnel three"));

        QVERIFY(app.editor().saveAs("Tunnel Copy"));
        QVERIFY(app.library().indexOf("tunnel three") >= 0);

        // Your copy of a built-in, renamed, gives the built-in back.
        QVERIFY(app.show().select("Skyline"));
        app.editor().setParam("feedback.zoom", 1.01);
        QVERIFY(app.editor().save());
        QVERIFY(app.editor().shadowsBuiltin());
        app.editor().setParam("name", "My Skyline");
        QVERIFY(app.editor().save());
        QVERIFY(app.library().presets()[app.library().indexOf("Skyline")].builtin);
        QVERIFY(app.library().indexOf("My Skyline") >= 0);

        // Deleting goes by the name asked about, not whatever shows by then.
        QVERIFY(app.editor().deletePreset("Glow"));
        QVERIFY(app.library().indexOf("Glow") < 0);
        QCOMPARE(app.editor().name(), QString("My Skyline"));
        QVERIFY(app.show().mashup());
        QVERIFY(!app.editor().deletePreset(app.editor().name()));
        QCOMPARE(notices.last().first().toString(),
                 QString("%1 isn't one of your presets, so there is nothing to delete").arg(app.editor().name()));
    }

    void showMovesThroughPresets()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        const QString first = app.editor().name();
        app.show().next();
        const QString second = app.editor().name();
        QVERIFY(first != second);
        app.show().previous();
        QCOMPARE(app.editor().name(), first);
        app.show().random();
        QVERIFY(app.editor().name() != first);
        QVERIFY(!app.show().select("No Such Preset"));
        QCOMPARE(app.settings().cyclePalette(), QString("theme"));
        app.settings().setPaletteOverride("fire");
        QCOMPARE(app.show().paletteColors().first(), QString("#000000"));
    }

    // -------------------------------------------------------------- engine

    void engineDrawsEveryPreset()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        const Library library(QDir::tempPath() + "/trance-tests-no-such-folder");
        Analyzer analyzer;
        std::vector<float> chunk(1600 * 2);
        qint64 position = 0;
        QOpenGLFramebufferObject target(320, 200);
        Engine engine;
        engine.setTheme(presets::defaultThemeColors());
        // A second and a half of each at 30 fps, which the engine allows
        // for: at 60 the Windows runner's software GL took four minutes for
        // 132 presets, close to Qt Test's five.
        for (const auto &info : library.presets()) {
            engine.setPreset(presets::compile(library.load(library.indexOf(info.name))), 0.5);
            for (int frame = 0; frame < 45; ++frame) {
                synthesize(chunk.data(), 1600, position, 48000);
                position += 1600;
                analyzer.push(chunk.data(), 1600);
                engine.render(analyzer.analyze(1.0 / 30), 1.0 / 30, target.handle(), 320, 200);
            }
            QVERIFY2(engine.error().isEmpty(), qPrintable(info.name + ": " + engine.error()));
            // Every preset puts something on the screen within a second and a half.
            const QImage image = target.toImage();
            int lit = 0;
            for (int y = 0; y < image.height(); y += 2)
                for (int x = 0; x < image.width(); x += 2)
                    lit += qGray(image.pixel(x, y)) > 24;
            QVERIFY2(lit > 40, qPrintable(info.name + " is black"));
        }
    }

    // max keeps the brighter of the layer and what is under it, so a layer
    // drawn over and over on a picture that never fades stays its own
    // color, where add burns it to white. A dark color shows only on
    // darker ground.
    void maxBlendNeverGrowsPastTheLayer()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        const auto middle = [](const char *blend, const char *second) {
            const CompiledPreset preset = presets::compile(fixture(QString(
                "{ 'feedback': { 'decay': 1 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
                "{ 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '#808080', 'alpha': 0.5, 'blend': '%1' },"
                "{ 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '%2', 'alpha': 1, 'blend': '%1' } ] }")
                .arg(blend, second).toUtf8().constData()));
            QOpenGLFramebufferObject target(64, 64);
            Engine engine;
            engine.setPreset(preset, 0);
            for (int frame = 0; frame < 60; ++frame)
                engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            return qGray(target.toImage().pixel(32, 32));
        };
        // Half of mid grey, as alpha weighs it, and the darker second layer
        // shows nowhere.
        QVERIFY2(std::abs(middle("max", "#202020") - 64) <= 4, qPrintable(QString::number(middle("max", "#202020"))));
        QVERIFY(middle("add", "#202020") >= 250);
        // Over covers: the second layer is what is left.
        QVERIFY(std::abs(middle("over", "#202020") - 32) <= 4);
        // A brighter color under max takes over.
        QVERIFY(std::abs(middle("max", "#c0c0c0") - 192) <= 6);

        // Opacity past 1 is 1, on every card: it neither brightens a color
        // nor takes away what is under it.
        const CompiledPreset strong = presets::compile(fixture(
            "{ 'feedback': { 'decay': 1 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
            "{ 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '#404040', 'alpha': '3', 'blend': 'add' } ] }"));
        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setPreset(strong, 0);
        engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QVERIFY2(std::abs(qGray(target.toImage().pixel(32, 32)) - 64) <= 4,
                 qPrintable(QString::number(qGray(target.toImage().pixel(32, 32)))));
    }

    // A line's width held by check is held where it is drawn too, so a
    // formula that swings past the hold draws no wider than the hold.
    void engineHoldsLineWidths()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // How many pixels down the middle a layer lights.
        const auto lit = [](const QString &layer) {
            const CompiledPreset preset = presets::compile(fixture(
                ("{ 'feedback': { 'decay': 0 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': [ " + layer + " ] }")
                    .toUtf8().constData()));
            QOpenGLFramebufferObject target(256, 256);
            Engine engine;
            engine.setPreset(preset, 0);
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 256, 256);
            const QImage image = target.toImage();
            int count = 0;
            for (int y = 0; y < image.height(); ++y)
                count += qGray(image.pixel(128, y)) > 64;
            return count;
        };
        const auto wave = [&](const char *thickness) {
            return lit(QString("{ 'type': 'wave', 'color': '#ffffff', 'thickness': %1 }").arg(thickness));
        };
        QVERIFY2(wave("40") < wave("80"), qPrintable(QString("%1 %2").arg(wave("40")).arg(wave("80"))));
        QCOMPARE(wave("'500 + 0*time'"), wave("80"));
        const auto border = [&](const char *width) {
            return lit(QString("{ 'type': 'shape', 'alpha': 0, 'radius': 0.5, 'border': '#ffffff', "
                               "'borderAlpha': 1, 'borderWidth': %1 }").arg(width));
        };
        QVERIFY(border("20") < border("40"));
        QCOMPARE(border("'500 + 0*time'"), border("40"));
    }

    // A solid wireframe paints black under its lines, so what is behind it
    // (here a white layer drawn first) is hidden, in every style.
    void solidWireframeHidesWhatIsBehindIt()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // The sheet seen from above, flat, filling the middle of the screen.
        const auto middle = [](const QString &style, bool solid) {
            const CompiledPreset preset = presets::compile(fixture(QString(
                "{ 'feedback': { 'decay': 0 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
                "{ 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '#ffffff', 'alpha': 1, 'blend': 'over' },"
                "{ 'type': 'wireframe', 'style': '%1', 'solid': %2, 'blend': 'over', 'pitch': 1.5708, 'height': 0,"
                "  'bins': 8, 'rows': 4, 'thickness': 0.5, 'width': 1, 'depth': 1, 'size': 1, 'fog': 0,"
                "  'color': '#ff0000' } ] }")
                .arg(style, solid ? "true" : "false").toUtf8().constData()));
            QOpenGLFramebufferObject target(128, 128);
            Engine engine;
            engine.setPreset(preset, 0);
            for (int frame = 0; frame < 4; ++frame)
                engine.render(AudioFrame(), 1.0 / 60, target.handle(), 128, 128);
            // Blue, which neither the lines nor the black have.
            const QImage image = target.toImage();
            int blue = 0;
            for (int y = 48; y < 80; ++y)
                for (int x = 48; x < 80; ++x)
                    blue += qBlue(image.pixel(x, y));
            return blue / 1024;
        };
        for (const QString style : {"mesh", "lines", "strands", "dots"}) {
            const int clear = middle(style, false), solid = middle(style, true);
            QVERIFY2(clear > 150 && solid < 10, qPrintable(QString("%1: %2 without solid, %3 with").arg(style).arg(clear).arg(solid)));
        }
    }

    // Every mesh shape closes on itself: each edge lies between two faces,
    // and corners less edges plus faces is 2 for the solids, 0 for the torus.
    void meshShapesAreClosed()
    {
        for (const QString &shape : mesh::shapeNames())
            for (int detail = 1; detail <= 3; ++detail) {
                const mesh::Geometry g = mesh::build(shape, detail);
                const int edges = int(g.edges.size() / 2);
                QVERIFY2(g.count() - edges + g.faces() == (shape == "torus" ? 0 : 2),
                         qPrintable(QString("%1 at %2: %3 corners, %4 edges, %5 faces")
                                        .arg(shape).arg(detail).arg(g.count()).arg(edges).arg(g.faces())));
                for (int e = 0; e < edges; ++e)
                    QVERIFY(g.faceOf[size_t(e * 2)] >= 0 && g.faceOf[size_t(e * 2 + 1)] >= 0);
                for (int k = 0; k < g.count(); ++k)
                    QVERIFY(g.height[size_t(k)] >= 0 && g.height[size_t(k)] <= 1 && g.around[size_t(k)] >= 0 &&
                            g.around[size_t(k)] <= 1);
            }
        QCOMPARE(mesh::build("cube", 1).count(), 8);
        QCOMPARE(mesh::build("cube", 1).faces(), 6);
        QCOMPARE(mesh::build("octahedron", 1).faces(), 8);
        QCOMPARE(mesh::build("icosahedron", 1).faces(), 20);
        QCOMPARE(mesh::build("sphere", 3).count(), 642);
        // An unknown name is the cube, and detail is held to 1 to 3.
        QCOMPARE(mesh::build("blob", 9).count(), 8);
        QCOMPARE(mesh::build("torus", 9).count(), mesh::build("torus", 3).count());
    }

    // A solid cube seen face on hides the white behind it; see-through, the
    // white shows between its edges.
    void solidMeshHidesWhatIsBehindIt()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        const auto middle = [](const QString &style, bool solid) {
            const CompiledPreset preset = presets::compile(fixture(QString(
                "{ 'name': 'Mesh', 'feedback': { 'decay': 0 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
                "{ 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '#ffffff', 'alpha': 1, 'blend': 'over' },"
                "{ 'type': 'mesh', 'shape': 'cube', 'style': '%1', 'solid': %2, 'blend': 'over', 'pitch': 0,"
                "  'yaw': 0, 'height': 0, 'radius': 1, 'thickness': 0.5, 'fog': 0, 'color': '#ff0000' } ] }")
                .arg(style, solid ? "true" : "false").toUtf8().constData()));
            if (!preset.ok())
                return -1;
            QOpenGLFramebufferObject target(128, 128);
            Engine engine;
            engine.setPreset(preset, 0);
            for (int frame = 0; frame < 4; ++frame)
                engine.render(AudioFrame(), 1.0 / 60, target.handle(), 128, 128);
            // Blue, which neither the edges nor the black have.
            const QImage image = target.toImage();
            int blue = 0;
            for (int y = 52; y < 76; ++y)
                for (int x = 52; x < 76; ++x)
                    blue += qBlue(image.pixel(x, y));
            return blue / 576;
        };
        for (const QString style : {"edges", "dots"}) {
            const int clear = middle(style, false), solid = middle(style, true);
            QVERIFY2(clear > 150 && solid < 10, qPrintable(QString("%1: %2 without solid, %3 with").arg(style).arg(clear).arg(solid)));
        }
    }

    // A mesh is pushed out where it reads the sound: seen from the side,
    // with bass at the bottom, a low tone stretches it down and a high one up.
    void meshFollowsItsPitch()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        const CompiledPreset preset = presets::compile(fixture(
            "{ 'name': 'Mesh', 'feedback': { 'decay': 0 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
            "{ 'type': 'mesh', 'shape': 'sphere', 'map': 'height', 'pitch': 0, 'radius': 0.3, 'height': 0.5,"
            "  'fade': 3, 'thickness': 2, 'fog': 0, 'color': '#ff0000', 'blend': 'over' } ] }"));
        QVERIFY(preset.ok());
        // How far the mesh reaches above and below the middle, in rows.
        const auto reach = [&](double hz) {
            Analyzer analyzer;
            const AudioFrame frame = play(analyzer, 1.0, [hz](float *out, int frames, qint64 start) {
                for (int i = 0; i < frames; ++i)
                    out[i * 2] = out[i * 2 + 1] = float(0.5 * std::sin(2 * M_PI * hz * double(start + i) / 48000.0));
            });
            QOpenGLFramebufferObject target(256, 256);
            Engine engine;
            engine.setPreset(preset, 0);
            for (int k = 0; k < 30; ++k)
                engine.render(frame, 1.0 / 60, target.handle(), 256, 256);
            const QImage image = target.toImage();
            int top = 256, bottom = -1;
            for (int y = 0; y < 256; ++y)
                for (int x = 0; x < 256; ++x)
                    if (qRed(image.pixel(x, y)) > 60) {
                        top = std::min(top, y);
                        bottom = std::max(bottom, y);
                    }
            return std::pair<int, int>{128 - top, bottom - 128};
        };
        const auto [lowUp, lowDown] = reach(80);
        const auto [highUp, highDown] = reach(4000);
        QVERIFY2(lowDown > lowUp + 8 && highUp > highDown + 8,
                 qPrintable(QString("80 Hz reaches %1 up, %2 down; 4 kHz %3 up, %4 down")
                                .arg(lowUp).arg(lowDown).arg(highUp).arg(highDown)));
    }

    // time and frame count from when the preset started, not from when
    // Trance did, and an edit of the same preset carries them on.
    void clocksStartWithThePreset()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // A white square that shows while the formula holds.
        const auto preset = [](const char *shows, quint64 document) {
            CompiledPreset compiled = presets::compile(fixture(QString(
                "{ 'feedback': { 'decay': 0 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
                "{ 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '#ffffff', 'alpha': '%1', 'blend': 'over' } ] }")
                .arg(shows).toUtf8().constData()));
            compiled.document = document;
            return compiled;
        };
        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        const auto shown = [&](int frames) {
            for (int frame = 0; frame < frames; ++frame)
                engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            return qGray(target.toImage().pixel(32, 32)) > 128;
        };
        const char *early = "time < 1 && frame < 60";
        engine.setPreset(preset(early, 1), 0);
        QVERIFY(shown(1));
        QVERIFY(!shown(119));
        // Another preset starts at 0, two seconds into Trance.
        engine.setPreset(preset(early, 2), 0);
        QVERIFY(shown(1));
        QVERIFY(!shown(119));
        // The same one edited carries on from two seconds.
        engine.setPreset(preset("time > 1.5 && frame > 90", 2), 0);
        QVERIFY(shown(1));
    }

    // Solid paints black, which only blend over does: check says so, and
    // turning it on in the editor sets blend over in the same step.
    void solidNeedsBlendOver()
    {
        const auto blendWarnings = [](const char *layer) {
            QStringList paths;
            for (const auto &problem : presets::compile(fixture(
                     QString("{ 'name': 'Solid', 'layers': [ %1 ] }").arg(layer).toUtf8().constData())).problems)
                paths << problem.path + (problem.error ? " error" : "");
            return paths;
        };
        QCOMPARE(blendWarnings("{ 'type': 'wireframe', 'solid': true }"), QStringList{"layers.0.blend"});
        QCOMPARE(blendWarnings("{ 'type': 'wireframe', 'solid': true, 'blend': 'max' }"), QStringList{"layers.0.blend"});
        QCOMPARE(blendWarnings("{ 'type': 'wireframe', 'solid': 'above(bass, 1)' }"), QStringList{"layers.0.blend"});
        QVERIFY(blendWarnings("{ 'type': 'wireframe', 'solid': true, 'blend': 'over' }").isEmpty());
        QVERIFY(blendWarnings("{ 'type': 'wireframe', 'solid': false }").isEmpty());
        QCOMPARE(blendWarnings("{ 'type': 'mesh', 'solid': true }"), QStringList{"layers.0.blend"});
        QVERIFY(blendWarnings("{ 'type': 'mesh', 'solid': true, 'blend': 'over' }").isEmpty());

        QTemporaryDir dir;
        App app(dir.path(), false);
        QVERIFY(app.show().select("Whitecaps"));
        int index = -1;
        for (int k = 0; k < app.editor().layers().size() && index < 0; ++k)
            if (app.editor().layers()[k].toMap().value("type") == "wireframe")
                index = k;
        QVERIFY(index >= 0);
        const QString layer = QString("layers.%1.").arg(index);
        QCOMPARE(app.editor().param(layer + "blend").toString(), QString("add"));
        app.editor().setParam(layer + "solid", true);
        QCOMPARE(app.editor().param(layer + "blend").toString(), QString("over"));
        QVERIFY(app.editor().problems().isEmpty());
        // One step: undo takes back both.
        app.editor().undo();
        QCOMPARE(app.editor().param(layer + "solid").toBool(), false);
        QCOMPARE(app.editor().param(layer + "blend").toString(), QString("add"));
        // Turning it off leaves the blend alone, and blend away from over warns.
        app.editor().setParam(layer + "solid", true);
        app.editor().setParam(layer + "solid", false);
        QCOMPARE(app.editor().param(layer + "blend").toString(), QString("over"));
        app.editor().setParam(layer + "solid", true);
        app.editor().setParam(layer + "blend", "add");
        QCOMPARE(app.editor().problemAt(layer + "blend"), QString("Solid hides what is behind it only with blend over"));
    }

    // Three mistakes that ran without a word: a line that starts with an
    // operator, meant to go on from the one before, is a statement of its
    // own whose value is dropped; a name the pixel code sets is 0 in the
    // shade code, which runs in another shader; and a section of the wrong
    // kind was read as empty.
    void checkWarnsOfCodeThatDoesNothing()
    {
        const auto said = [](const char *text) {
            QStringList paths;
            for (const auto &problem : presets::compile(fixture(text)).problems)
                paths << problem.path + (problem.error ? " error" : "");
            return paths;
        };
        QCOMPARE(said("{ 'name': 'Wrap', 'frame': [ 'spin = 0.5', '  + 0.01*bass' ] }"), QStringList{"frame"});
        QCOMPARE(said("{ 'name': 'Wrap', 'frame': [ 'spin = 0.5 +', '  0.01*bass' ] }"), QStringList());
        QCOMPARE(said("{ 'name': 'Wrap', 'pixel': 'rot = 0.03*sin(rad*6)\\n - 0.01' }"), QStringList{"pixel"});
        // A formula's value is its last statement: only those before it drop theirs.
        QCOMPARE(said("{ 'name': 'Wrap', 'feedback': { 'zoom': 'a = 0.01; 1 + a' } }"), QStringList());
        QCOMPARE(said("{ 'name': 'Wrap', 'feedback': { 'zoom': 'bass; 1' } }"), QStringList{"feedback.zoom"});

        QCOMPARE(said("{ 'name': 'Glow', 'pixel': 'glow = 1', 'shade': 'r = r + glow' }"), QStringList{"shade"});
        QCOMPARE(said("{ 'name': 'Glow', 'frame': 'glow = 0', 'pixel': 'glow = 1', 'shade': 'r = r + glow' }"),
                 QStringList());
        // The engine's names and each shader's own are not the preset's.
        QCOMPARE(said("{ 'name': 'Glow', 'pixel': 'zoom = 1.01; rad = rad*0.5', 'shade': 'r = r*zoom*rad' }"),
                 QStringList());

        QCOMPARE(said("{ 'name': 'Kinds', 'feedback': [ { 'zoom': 1.5 } ], 'post': 'bloom', 'frame': { 'a': 1 },"
                      "  'init': 42, 'pixel': [ 'zoom = 1', 3 ] }"),
                 (QStringList{"feedback error", "post error", "init error", "frame error", "pixel error"}));

        // Particles born at the wave or the bars need one drawn before them.
        QCOMPARE(said("{ 'name': 'Sparks', 'layers': [ { 'type': 'particles', 'emit': 'wave' }, { 'type': 'wave' } ] }"),
                 QStringList{"layers.0.emit"});
        QCOMPARE(said("{ 'name': 'Sparks', 'layers': [ { 'type': 'wave' }, { 'type': 'particles', 'emit': 'bars' } ] }"),
                 QStringList{"layers.1.emit"});
        QCOMPARE(said("{ 'name': 'Sparks', 'layers': [ { 'type': 'wireframe' }, { 'type': 'particles', 'emit': 'wave' },"
                      "  { 'type': 'bars' }, { 'type': 'particles', 'emit': 'screen' } ] }"),
                 QStringList());
        QCOMPARE(said("{ 'name': 'Sparks', 'layers': [ { 'type': 'mesh' }, { 'type': 'particles', 'emit': 'wave' } ] }"),
                 QStringList());
    }

    // Where the engine holds a setting to a range, a number past it draws
    // as the end it passed, so check says so; a formula may swing past.
    // The editor's ranges are not such limits: a built-in may go past them.
    void checkWarnsWhereTheEngineHoldsAValue()
    {
        const CompiledPreset held = presets::compile(fixture(
            "{ 'name': 'Held', 'feedback': { 'decay': 1.2, 'zoom': 0, 'rot': 5 },"
            "  'layers': [ { 'type': 'wave', 'samples': 9999 }, { 'type': 'particles', 'y': 1.2, 'size': 61 },"
            "              { 'type': 'terrain', 'speed': -18 }, { 'type': 'wireframe', 'speed': -1 },"
            "              { 'type': 'shape', 'borderWidth': 40 }, { 'type': 'vectors', 'thickness': 25 } ] }"));
        QVERIFY(held.ok());
        QStringList paths;
        for (const auto &problem : held.problems) {
            QVERIFY(!problem.error);
            paths << problem.path;
        }
        // A speed that went back would bring rows from behind the camera.
        // A line's width and a dot's size past twice the editor's top would
        // have no ceiling on what they cost.
        QCOMPARE(paths, (QStringList{"feedback.decay", "feedback.zoom", "layers.0.samples", "layers.1.size",
                                     "layers.2.speed", "layers.3.speed", "layers.5.thickness"}));
        QCOMPARE(held.problems.first().message, QString("Held to 0 to 1, so 1.2 draws as 1"));
        QVERIFY(presets::compile(fixture("{ 'name': 'Swing', 'feedback': { 'decay': '0.9 + 0.2*beat' } }"))
                    .problems.isEmpty());

        // The built-ins keep to what the engine draws.
        const Library library(QDir::tempPath() + "/trance-tests-no-such-folder");
        for (const auto &info : library.presets()) {
            const CompiledPreset preset = presets::compile(library.load(library.indexOf(info.name)));
            for (const auto &problem : preset.problems)
                QVERIFY2(!problem.message.startsWith("Held"), qPrintable(info.name + ": " + problem.path));
        }
        for (const QJsonObject &visitor : Library::visitors())
            for (const auto &problem : presets::compile(visitor).problems)
                QVERIFY2(!problem.message.startsWith("Held"), qPrintable(problem.path));
    }

    // The overlay's live line: the settings as worked out for the last
    // frame, formulas included.
    void engineReportsTheSettingsInEffect()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");
        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setPreset(presets::compile(fixture("{ 'name': 'Live', 'frame': 'zoom = 1.05',"
                                                  " 'feedback': { 'decay': '0.5 + 0.25', 'rot': 0.01 },"
                                                  " 'post': { 'bloom': 1.5 } }")),
                         0);
        engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        const QVariantMap live = engine.liveSettings();
        QCOMPARE(live.value("decay").toDouble(), 0.75);
        QCOMPARE(live.value("zoom").toDouble(), 1.05);
        QCOMPARE(live.value("rot").toDouble(), 0.01);
        QCOMPARE(live.value("bloom").toDouble(), 1.5);
        QCOMPARE(live.value("pixelCode").toBool(), false);
    }

    // A count far past its top, typed or worked out by a formula, draws as
    // the most there can be, never as the fewest.
    void countsFarPastTheTopDrawTheMost()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");
        QOpenGLFramebufferObject target(64, 64);
        const auto vertices = [&](const QString &instances, const QString &count) {
            Engine engine;
            const QString preset = QString("{ 'name': 'Many', 'layers': [ { 'type': 'shape', 'sides': 8, "
                                           "'instances': %1, 'radius': 0.01 }, { 'type': 'bars', 'count': %2 } ] }")
                                       .arg(instances, count);
            engine.setPreset(presets::compile(fixture(qPrintable(preset))), 0);
            // What a frame drew is known by the next.
            for (int frame = 0; frame < 2; ++frame)
                engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            return engine.vertexCount();
        };
        const int most = vertices("512", "128");
        QVERIFY(most > 0);
        QCOMPARE(vertices("1e10", "1e10"), most);
        QCOMPARE(vertices("'512 + 1e12*(1 + bass)'", "'-1e12*bass + 1e12'"), most);
        QVERIFY(vertices("-1e10", "-1e10") < most / 100);
    }

    // The picture fades by the second and the layers are drawn every frame,
    // so a layer lays down the same light a second at any frame rate: at
    // 120 Hz each frame adds and covers less, and the picture settles where
    // it does at 60.
    void layersLayDownTheSameLightAtAnyFrameRate()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");
        const auto middle = [](const char *blend, const char *color, double alpha, int fps) {
            const CompiledPreset preset = presets::compile(fixture(QString(
                "{ 'name': 'Rate', 'feedback': { 'decay': 0.9 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
                "{ 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '%1', 'alpha': %2, 'blend': '%3' } ] }")
                .arg(color).arg(alpha).arg(blend).toUtf8().constData()));
            QOpenGLFramebufferObject target(64, 64);
            Engine engine;
            engine.setPreset(preset, 0);
            for (int frame = 0; frame < 3 * fps; ++frame)
                engine.render(AudioFrame(), 1.0 / fps, target.handle(), 64, 64);
            return qGray(target.toImage().pixel(32, 32));
        };
        // Added light settles at color/(1 - decay): 0.063/0.1, about 160.
        const int add60 = middle("add", "#101010", 1, 60), add120 = middle("add", "#101010", 1, 120);
        QVERIFY2(std::abs(add60 - 160) <= 8 && std::abs(add120 - add60) <= 6,
                 qPrintable(QString("%1 at 60, %2 at 120").arg(add60).arg(add120)));
        // White covering a fifth a frame settles at 0.2/(1 - 0.9*0.8), about 0.71.
        const int over60 = middle("over", "#ffffff", 0.2, 60), over120 = middle("over", "#ffffff", 0.2, 120);
        QVERIFY2(std::abs(over60 - 182) <= 8 && std::abs(over120 - over60) <= 8,
                 qPrintable(QString("%1 at 60, %2 at 120").arg(over60).arg(over120)));
    }

    // Light that piles up keeps its hue: held by its brightest channel, an
    // orange added over and over on a picture that never fades stays
    // orange at full strength. Held channel by channel it turned white.
    void lightThatPilesUpKeepsItsHue()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");
        const CompiledPreset preset = presets::compile(fixture(
            "{ 'name': 'Hue', 'feedback': { 'decay': 1 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
            "{ 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '#c06030', 'blend': 'add' } ] }"));
        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setPreset(preset, 0);
        for (int frame = 0; frame < 60; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        const QColor seen = target.toImage().pixelColor(32, 32);
        // Red at the top, green and blue in the same proportion as drawn
        // (0x60/0xc0 and 0x30/0xc0 of it), through the soft shoulder.
        QVERIFY2(seen.red() >= 240 && std::abs(seen.green() - seen.red() / 2) <= 12 &&
                     std::abs(seen.blue() - seen.red() / 4) <= 12,
                 qPrintable(seen.name()));
    }

    // Before blend, a layer said additive, true or false. Such a preset
    // still opens, and edits as if it said blend.
    void additiveBecomesBlend()
    {
        const QJsonObject old = fixture("{ 'name': 'Old', 'layers': [ { 'type': 'wave', 'additive': false },"
                                        "{ 'type': 'bars', 'additive': true },"
                                        "{ 'type': 'shape', 'additive': true, 'blend': 'max' } ] }");
        const QJsonArray layers = presets::upgrade(old).value("layers").toArray();
        QCOMPARE(layers[0].toObject().value("blend").toString(), QString("over"));
        QCOMPARE(layers[1].toObject().value("blend").toString(), QString("add"));
        QCOMPARE(layers[2].toObject().value("blend").toString(), QString("max"));
        for (const auto &layer : layers)
            QVERIFY(!layer.toObject().contains("additive"));
        // Compiling does the same, without a word.
        QVERIFY(presets::compile(old).problems.isEmpty());
        // blend takes no formula, so additive by formula is pointed at it.
        const CompiledPreset formula = presets::compile(
            fixture("{ 'name': 'Old', 'layers': [ { 'type': 'wave', 'additive': 'above(beat, 0.5)' } ] }"));
        QVERIFY(formula.ok());
        QCOMPARE(formula.problems.size(), qsizetype(1));
        QCOMPARE(formula.problems.first().path, QString("layers.0.additive"));
        // None of the built-in presets or visitors says additive any more.
        const QStringList folders{":/presets", ":/visitors"};
        for (const QString &folder : folders)
            for (const QString &file : QDir(folder).entryList({"*.json"})) {
                QFile in(folder + "/" + file);
                QVERIFY(in.open(QIODevice::ReadOnly));
                QVERIFY2(!in.readAll().contains("\"additive\""), qPrintable(file));
            }
    }

    void engineRunsThePresetsOwnCode()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setPreset(presets::compile(fixture(
            "{ 'name': 'Counter', 'init': 'count_frames = 100', 'frame': 'count_frames = count_frames "
            "+ 1', 'layers': [ { 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '#ff0000', "
            "'color2': '#ff0000', 'alpha2': 1 } ], 'post': { 'bloom': 0, 'vignette': 0 }, 'shade': 'g "
            "= r; r = 0' } ")), 0);
        for (int frame = 0; frame < 5; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
        QCOMPARE(engine.variable("count_frames"), 105.0);
        // A red square covers the screen, and the shade code turns it green.
        const QColor middle = target.toImage().pixelColor(32, 32);
        QVERIFY2(middle.green() > 200 && middle.red() < 30, qPrintable(middle.name()));

        // A preset that can't be compiled leaves the last one running.
        CompiledPreset broken = presets::compile(QJsonObject{{"name", "Broken"}});
        broken.warpShader = "this is not GLSL";
        engine.setPreset(broken, 0);
        engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QVERIFY(!engine.error().isEmpty());
        QCOMPARE(engine.variable("count_frames"), 106.0);
    }

    // A wireframe row keeps one travel from the moment its sample is taken
    // until it leaves the far end, however the speed changes, so scenery
    // drawn from it moves with the rows instead of sliding over them. The
    // third sample taken is always at 3/rows; the point code reports the age
    // of whichever point is there.
    void wireframeRowsKeepTheirTravel()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setPreset(presets::compile(fixture(
            "{ 'name': 'Travel', 'init': 'goal = 3/8', 'frame': 'found = -1', 'layers': [ { 'type': "
            "'wireframe', 'rows': 8, 'bins': 8, 'speed': '3 + 25*step(0.5, fract(time*1.7))', 'point': "
            "'found = if(below(abs(travel - goal), 0.000001), i, found)' } ] }")), 0);
        QList<double> ages;
        bool gone = false;
        for (int frame = 0; frame < 240; ++frame) {
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            const double age = engine.variable("found");
            if (age >= 0) {
                QVERIFY2(!gone, qPrintable(QString("Back at frame %1").arg(frame)));
                const double before = ages.isEmpty() ? -1 : ages.last();
                QVERIFY2(age > before, qPrintable(QString("Age %1 after %2 at frame %3").arg(age).arg(before).arg(frame)));
                ages << age;
            } else if (!ages.isEmpty()) {
                gone = true;
            }
        }
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
        // Seen all the way back, then gone off the far end.
        QVERIFY2(ages.size() > 10, qPrintable(QString::number(ages.size())));
        QVERIFY2(ages.last() > 0.85, qPrintable(QString::number(ages.last())));
        QVERIFY(gone);
    }

    // Ground on a sheet moves at speed/count lengths of the sheet a second,
    // so a speed of count*drive keeps its pace whatever the samples kept,
    // and travel carries on where it was when that number changes, rather
    // than every hill drawn from it jumping somewhere else.
    void wireframeGroundKeepsItsPaceAcrossRows()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setPreset(presets::compile(fixture(
            "{ 'name': 'Pace', 'frame': 'front = -1', 'layers': [ { 'type': 'wireframe', 'bins': 8, "
            "'rows': 'if(below(time, 1), 16, 48)', 'speed': 'count*0.5', 'point': 'front = max(front, travel)' } ] }")),
            0);
        const double step = 0.5 / 60;
        double before = -1;
        for (int frame = 0; frame < 150; ++frame) {
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            const double front = engine.variable("front");
            if (before >= 0)
                QVERIFY2(std::abs(front - before - step) < 1e-6,
                         qPrintable(QString("Moved %1 at frame %2, not %3").arg(front - before).arg(frame).arg(step)));
            before = front;
        }
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
    }

    // noise() is the same field on the CPU as in a shader, so particles and
    // motion vectors, which work the flow out on the CPU, follow the picture
    // when pixel code uses it.
    void noiseIsTheSameOnTheCpuAndTheGpu()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setPreset(presets::compile(fixture(
            "{ 'name': 'Noise', 'feedback': { 'decay': 0 }, 'shade': 'r = 0.6*noise(x*7 + 3.3, y*7 - 11.7); g = 0; b = 0', "
            "'post': { 'bloom': 0, 'vignette': 0 } }")), 0);
        engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
        const QImage image = target.toImage();
        double worst = 0;
        for (int row = 2; row < 64; row += 7) {
            for (int col = 3; col < 64; col += 7) {
                // The image's first row is the top of the picture.
                const double x = (col + 0.5) / 64 * 2 - 1, y = 1 - (row + 0.5) / 64 * 2;
                const double expected = 0.6 * expr::noise(x * 7 + 3.3, y * 7 - 11.7);
                worst = std::max(worst, std::abs(image.pixelColor(col, row).redF() - expected));
            }
        }
        QVERIFY2(worst < 3.0 / 255, qPrintable(QString::number(worst * 255) + " levels apart"));
    }

    // A motion vector's stroke is as long at 240 frames a second as at 60:
    // the flow it draws is one frame's, so it is drawn for a fixed time.
    void vectorsAreTheSameLengthAtAnyRate()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // A steady slide sideways, drawn afresh each frame with nothing kept.
        const CompiledPreset slide = presets::compile(fixture(
            "{ 'name': 'Slide', 'feedback': { 'decay': 0, 'dx': 0.004 }, 'layers': [ { 'type': 'vectors', 'cols': 4, "
            "'rows': 4, 'length': 2, 'thickness': 12, 'color': '#ffffff', 'alpha': 1 } ], "
            "'post': { 'bloom': 0, 'vignette': 0 } }"));
        auto lit = [&](int rate) {
            QOpenGLFramebufferObject target(256, 256);
            Engine engine;
            engine.setPreset(slide, 0);
            for (int frame = 0; frame < rate / 10; ++frame)
                engine.render(AudioFrame(), 1.0 / rate, target.handle(), 256, 256);
            const QImage image = target.toImage();
            // The strokes' light, which grows with their length.
            double light = 0;
            for (int row = 0; row < image.height(); ++row)
                for (int col = 0; col < image.width(); ++col)
                    light += image.pixelColor(col, row).redF();
            return light;
        };
        const double base = lit(60);
        QVERIFY2(base > 100, qPrintable(QString::number(base) + " of light at 60"));
        const double fast = lit(240);
        QVERIFY2(std::abs(fast / base - 1) < 0.1,
                 qPrintable(QString::number(fast / base) + " times as long at 240 frames a second"));
    }

    // Formulas in frame code run once a frame, so one that steps or decays a
    // value of its own by a fixed amount runs faster at 144 frames a second
    // than at 60. A built-in does it by dt, or by a value it worked out from
    // dt earlier in the frame. Holding a value, as if(hit, new, old) does,
    // is the same at any rate.
    void frameCodeKeepsTimeInBuiltins()
    {
        static const QRegularExpression assignment(R"(^\s*([A-Za-z_]\w*)\s*=(?!=)(.*)$)");
        static const QRegularExpression word("[A-Za-z_][A-Za-z0-9_]*");
        QStringList found;
        for (const QString &dir : {QString(":/presets"), QString(":/visitors"), QString(":/secret")}) {
            for (const QFileInfo &file : QDir(dir).entryInfoList({"*.json"}, QDir::Files)) {
                QFile in(file.filePath());
                QVERIFY(in.open(QIODevice::ReadOnly));
                const QJsonValue frame = QJsonDocument::fromJson(in.readAll()).object().value("frame");
                QString code = frame.toString();
                for (const auto &line : frame.toArray())
                    code += line.toString() + "\n";
                QSet<QString> timed{"dt"};
                for (const QString &statement : code.split(QRegularExpression("[\n;]"))) {
                    const auto match = assignment.match(statement);
                    if (!match.hasMatch())
                        continue;
                    const QString name = match.captured(1), right = match.captured(2);
                    bool keepsTime = false;
                    for (auto it = word.globalMatch(right); it.hasNext() && !keepsTime;)
                        keepsTime = timed.contains(it.next().captured());
                    if (keepsTime) {
                        timed << name;
                        continue;
                    }
                    const QString n = QRegularExpression::escape(name);
                    if (QRegularExpression("\\b" + n + "\\s*[-+*/]|[-+*/]\\s*" + n + "\\b").match(right).hasMatch())
                        found << file.fileName() + ": " + statement.trimmed();
                }
            }
        }
        QVERIFY2(found.isEmpty(), qPrintable("frame code that runs faster at a higher frame rate:\n" + found.join("\n")));
    }

    // pow(0, y) is the same on the CPU as in a shader, where the card's own
    // pow leaves it undefined for y of 0 or less: 1 for 0, and 0 below it,
    // as for any division by zero.
    void powerOfZeroIsTheSameOnTheCpuAndTheGpu()
    {
        QCOMPARE(evaluate("pow(0, 0)"), 1.0);
        QCOMPARE(evaluate("pow(0, -1) + 1"), 1.0);
        QCOMPARE(evaluate("0 ^ -2"), 0.0);
        QCOMPARE(evaluate("pow(0, 2)"), 0.0);

        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // The exponent comes from the preset's code, so the shader compiler
        // can't work it out for itself.
        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setPreset(presets::compile(fixture(
            "{ 'name': 'Zero', 'init': 'nothing = 0', 'feedback': { 'decay': 0 },"
            " 'shade': 'r = 0.5*pow(0, nothing); g = 0.5 + pow(0, nothing - 1); b = 0',"
            " 'post': { 'bloom': 0, 'vignette': 0 } }")), 0);
        engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
        const QColor middle = target.toImage().pixelColor(32, 32);
        QVERIFY2(std::abs(middle.redF() - 0.5) < 3.0 / 255 && std::abs(middle.greenF() - 0.5) < 3.0 / 255,
                 qPrintable(middle.name()));
    }

    // A number the CPU holds but a float can't, as a formula that keeps
    // adding can reach, comes to the shaders as one they can still work
    // with, not as infinity. And whatever such a number does to the picture
    // while it lasts, the picture comes back once it is gone.
    void hugeNumbersNeverSpoilThePicture()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        QOpenGLFramebufferObject target(64, 64);
        {
            Engine engine;
            engine.setPreset(presets::compile(fixture(
                "{ 'name': 'Huge', 'frame': 'huge = 1e39', 'feedback': { 'decay': 0 },"
                " 'shade': 'r = 0.5e-30*huge; g = 0; b = 0', 'post': { 'bloom': 0, 'vignette': 0 } }")), 0);
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
            QCOMPARE(engine.variable("huge"), 1e39);
            const QColor middle = target.toImage().pixelColor(32, 32);
            QVERIFY2(std::abs(middle.redF() - 0.5) < 3.0 / 255, qPrintable(middle.name()));
        }

        // A layer as bright as that for half a second, then as before.
        const auto picture = [&](const char *red) {
            Engine engine;
            engine.setPreset(presets::compile(fixture(qPrintable(QString(
                "{ 'name': 'Flash', 'frame': 'big = if(above(time, 0.5)*below(time, 1), 1e39, 0)',"
                " 'feedback': { 'decay': 0.9 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
                " { 'type': 'shape', 'sides': 4, 'radius': 0.3, 'color': 'rgb(%1, 0.3, 0.3)', 'alpha': 0.5,"
                " 'blend': 'add' } ] }").arg(red)))), 0);
            for (int frame = 0; frame < 150; ++frame)
                engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            return target.toImage();
        };
        const QImage plain = picture("0.3"), flashed = picture("0.3 + big");
        int worst = 0;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                worst = std::max(worst, std::abs(qGray(plain.pixel(x, y)) - qGray(flashed.pixel(x, y))));
        QVERIFY2(qGray(plain.pixel(32, 32)) > 100, qPrintable(QString::number(qGray(plain.pixel(32, 32)))));
        QVERIFY2(worst <= 3, qPrintable(QString::number(worst) + " levels apart"));
    }

    // In glass mode the desktop is the background, during a change of preset
    // too: the old preset's background is no more drawn while it hands over
    // than while it showed alone.
    void glassKeepsTheDesktopThroughAChange()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setGlass(true);
        engine.setTransitionStyle(1); // a dissolve: the old preset holds the same share everywhere
        const auto clear = [&] {
            const QImage image = target.toImage();
            int most = 0;
            for (int y = 0; y < 64; y += 3)
                for (int x = 0; x < 64; x += 3)
                    most = std::max(most, qAlpha(image.pixel(x, y)));
            return most;
        };
        engine.setPreset(presets::compile(fixture(
            "{ 'name': 'Backdrop', 'palette': ['#ffffff'], 'background': { 'style': 'gradient', 'intensity': 1 },"
            " 'post': { 'bloom': 0, 'vignette': 0 } }")), 0);
        for (int frame = 0; frame < 10; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QCOMPARE(clear(), 0);
        engine.setPreset(presets::compile(fixture("{ 'name': 'Bare', 'post': { 'bloom': 0, 'vignette': 0 } }")), 4);
        for (int frame = 0; frame < 30; ++frame) {
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            QVERIFY(engine.changing());
            QVERIFY2(clear() == 0, qPrintable(QString("frame %1: alpha %2").arg(frame).arg(clear())));
        }
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
    }

    // A palette picked in the editor fades in over its two and a half
    // seconds even while a slider is dragged straight after, which sends
    // the same preset with a number changed every frame.
    void aPaletteFadesOnWhileASliderIsDragged()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        // A version of one document, as the editor sends it: the screen is
        // covered in the palette's color.
        const auto edit = [](const char *color, double zoom) {
            CompiledPreset compiled = presets::compile(fixture(qPrintable(QString(
                "{ 'name': 'Swatch', 'palette': ['%1'], 'feedback': { 'decay': 0, 'zoom': %2 },"
                " 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': [ { 'type': 'shape', 'sides': 4,"
                " 'radius': 3, 'color': 'palette(0)', 'alpha': 1, 'blend': 'over' } ] }").arg(color).arg(zoom))));
            compiled.document = 7;
            return compiled;
        };
        const auto grey = [&] { return qGray(target.toImage().pixel(32, 32)); };
        engine.setPreset(edit("#000000", 1), 0);
        for (int frame = 0; frame < 5; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QVERIFY(grey() < 4);
        // White is picked, then a slider is dragged: halfway through the
        // fade the color is halfway to white, and at the end it is as white
        // as the picture's soft shoulder lets it be.
        for (int frame = 0; frame < 150; ++frame) {
            engine.setPreset(edit("#ffffff", 1 + frame * 1e-4), 0);
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            if (frame == 74)
                QVERIFY2(std::abs(grey() - 128) < 24, qPrintable(QString::number(grey())));
        }
        QVERIFY2(grey() > 230, qPrintable(QString::number(grey())));
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
    }

    // A window wider than the card's largest texture, as one across several
    // screens can be, is worked out smaller and still has a picture, where
    // buffers its own size could not be made and drew black.
    void aWindowWiderThanTheCardStillHasAPicture()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        GLint largest = 0;
        context.functions()->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &largest);
        // Only the window's left end is kept: a square near it, drawn into
        // the picture.
        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setPreset(presets::compile(fixture(
            "{ 'name': 'Wide', 'feedback': { 'decay': 0 }, 'post': { 'bloom': 0, 'vignette': 0 }, 'layers': ["
            " { 'type': 'shape', 'sides': 4, 'radius': 0.5, 'x': '0.2 - aspect', 'color': '#ffffff', 'alpha': 1,"
            " 'blend': 'over' } ] }")), 0);
        for (int frame = 0; frame < 3; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), largest + 4000, 64);
        QVERIFY(engine.pictureWidth() <= largest);
        const int lit = qGray(target.toImage().pixel(6, 32));
        QVERIFY2(lit > 100, qPrintable(QString::number(lit)));
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
    }

    // Blur softens an edge as much in three seconds at 144 frames a second
    // as at 60, and by as much of the screen in a small picture as in a large
    // one.
    void blurSpreadsTheSameAtAnyRateAndSize()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // A wide disc drawn on the first frame only, then left to the blur.
        const CompiledPreset disc = presets::compile(fixture(
            "{ 'name': 'Disc', 'feedback': { 'decay': 1, 'blur': 1 }, 'layers': [ { 'type': 'shape', 'sides': 64, "
            "'radius': 0.3, 'color': '#ffffff', 'color2': '#ffffff', 'alpha': 'below(frame, 1.5)', "
            "'alpha2': 'below(frame, 1.5)' } ], 'post': { 'bloom': 0, 'vignette': 0 } }"));
        // How wide the disc's rim has grown: the distance along the middle
        // row from where it is three quarters as bright as inside to where it
        // is a quarter. Where the rim sits, which a small picture draws a
        // fraction of a pixel off, and what the fade has taken from the whole
        // picture don't change it.
        auto rim = [&](int size, int rate) {
            QOpenGLFramebufferObject target(size, size);
            Engine engine;
            engine.setMaxLines(2160);
            engine.setPreset(disc, 0);
            for (int frame = 0; frame < 3 * rate; ++frame)
                engine.render(AudioFrame(), 1.0 / rate, target.handle(), size, size);
            const QImage image = target.toImage();
            // Read between pixels, so that pictures of any size are read at
            // the same places.
            auto at = [&](double x) {
                const double col = (x * 0.5 + 0.5) * size - 0.5, row = size * 0.5 - 0.5;
                const int c = int(col), r = int(row);
                const double fc = col - c, fr = row - r;
                auto pixel = [&](int cc, int rr) { return image.pixelColor(cc, rr).redF(); };
                return (pixel(c, r) * (1 - fc) + pixel(c + 1, r) * fc) * (1 - fr) +
                       (pixel(c, r + 1) * (1 - fc) + pixel(c + 1, r + 1) * fc) * fr;
            };
            const double inside = at(0.1);
            double high = 0, low = 0;
            for (double x = 0.15; x < 0.5 && !low; x += 0.0005) {
                if (!high && at(x) < 0.75 * inside)
                    high = x;
                if (at(x) < 0.25 * inside)
                    low = x;
            }
            return low - high;
        };

        // Before blur kept to the second and to the screen, the rim grew
        // half as wide again at 144 frames a second and nearly twice as wide
        // at 270 lines.
        const double base = rim(540, 60);
        QVERIFY2(base > 0.02, qPrintable("the rim is only " + QString::number(base) + " wide"));
        const double fast = rim(540, 144), halved = rim(270, 60);
        QVERIFY2(std::abs(fast / base - 1) < 0.1,
                 qPrintable(QString::number(fast / base) + " times as wide at 144 frames a second"));
        QVERIFY2(std::abs(halved / base - 1) < 0.1, qPrintable(QString::number(halved / base) + " times as wide at 270 lines"));
        const double large = rim(2160, 60);
        QVERIFY2(std::abs(large / base - 1) < 0.1, qPrintable(QString::number(large / base) + " times as wide at 2160 lines"));
    }

    // A shape's stretch widens it to the screen's own shape: a square of
    // radius 1.414 stretched all the way lies on the screen's edges, and
    // unstretched it leaves the sides of a wide screen dark.
    void stretchedSquareSitsOnTheScreensEdge()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        auto drawn = [&](double stretch) {
            const CompiledPreset square = presets::compile(fixture(qPrintable(
                QString("{ 'name': 'Square', 'feedback': { 'decay': 0 }, 'layers': [ { 'type': 'shape', 'sides': 4, "
                        "'radius': 1.41, 'stretch': %1, 'color': '#ffffff', 'color2': '#ffffff', 'alpha': 1, "
                        "'alpha2': 1 } ], 'post': { 'bloom': 0, 'vignette': 0 } }")
                    .arg(stretch))));
            QOpenGLFramebufferObject target(320, 180);
            Engine engine;
            engine.setPreset(square, 0);
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 320, 180);
            return target.toImage();
        };
        const QImage stretched = drawn(1), square = drawn(0);
        for (const QPoint &spot : {QPoint(3, 90), QPoint(316, 90), QPoint(160, 2), QPoint(160, 177), QPoint(4, 4)})
            QVERIFY2(stretched.pixelColor(spot).redF() > 0.9,
                     qPrintable(QString("stretched, dark at %1, %2").arg(spot.x()).arg(spot.y())));
        QVERIFY(square.pixelColor(160, 90).redF() > 0.9);
        QVERIFY2(square.pixelColor(3, 90).redF() < 0.1, "unstretched, the square reaches the side of a wide screen");
    }

    // Sharpen brings edges out, and leaves the same picture after a second
    // at 240 frames a second as at 60: the two differ far less than either
    // differs from the picture without it.
    void sharpenIsTheSameAtAnyRate()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // A grey disc, drawn for the first sixtieth of a second, which lays
        // it down the same at any rate, its soft rim included: one frame at
        // 60, four at 240, each covering what a quarter of a frame does.
        // Sharpen lights a ring inside its edge.
        auto after = [&](double sharpen, int rate) {
            const CompiledPreset disc = presets::compile(fixture(qPrintable(
                QString("{ 'name': 'Disc', 'feedback': { 'decay': 1, 'sharpen': %1 }, 'layers': [ { 'type': 'shape', "
                        "'sides': 64, 'radius': 0.3, 'color': '#808080', 'color2': '#808080', "
                        "'alpha': 'below(frame*dt, 0.017)', 'alpha2': 'below(frame*dt, 0.017)' } ], "
                        "'post': { 'bloom': 0, 'vignette': 0 } }")
                    .arg(sharpen))));
            QOpenGLFramebufferObject target(270, 270);
            Engine engine;
            engine.setPreset(disc, 0);
            for (int frame = 0; frame < rate; ++frame)
                engine.render(AudioFrame(), 1.0 / rate, target.handle(), 270, 270);
            return target.toImage();
        };
        // The light at each distance from the middle, averaged round the
        // circle, so that the grain the buffer's rounding leaves, which
        // sharpen brings out too and which differs from run to run, counts
        // for nothing and the ring counts in full.
        auto profile = [](const QImage &image) {
            std::vector<double> sum(136, 0), count(136, 0);
            for (int row = 0; row < image.height(); ++row)
                for (int col = 0; col < image.width(); ++col) {
                    const int r = int(std::hypot(col - 134.5, row - 134.5));
                    if (r < 136) {
                        sum[size_t(r)] += image.pixelColor(col, row).redF();
                        count[size_t(r)] += 1;
                    }
                }
            for (size_t r = 0; r < sum.size(); ++r)
                sum[r] /= std::max(1.0, count[r]);
            return sum;
        };
        auto apart = [](const std::vector<double> &a, const std::vector<double> &b) {
            double most = 0;
            for (size_t r = 0; r < a.size(); ++r)
                most = std::max(most, std::abs(a[r] - b[r]));
            return most;
        };
        const auto plain = profile(after(0, 60)), base = profile(after(0.02, 60)), fast = profile(after(0.02, 240));
        const double changed = apart(base, plain), drift = apart(base, fast);
        QVERIFY2(changed > 0.05, qPrintable(QString("sharpen changed the picture by only %1").arg(changed)));
        QVERIFY2(drift < 0.15 * changed,
                 qPrintable(QString("60 and 240 frames a second differ by %1, sharpen by %2").arg(drift).arg(changed)));
    }

    // Light flow turns the picture along the contours of its own light: a
    // mark on the side of a glow goes round it, as far at 240 frames a
    // second as at 60, and the glow keeps its light.
    void lightFlowRunsAlongTheLight()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        struct Seen {
            double angle, green;
        };
        auto after = [&](double flow, int rate) {
            const CompiledPreset glow = presets::compile(fixture(qPrintable(
                QString("{ 'name': 'Glow', 'feedback': { 'decay': 1, 'lightFlow': %1 }, 'layers': [ "
                        "{ 'type': 'shape', 'sides': 64, 'radius': 0.6, 'color': '#00ff00', 'color2': '#000000', "
                        "'alpha': 'below(frame, 1.5)', 'alpha2': 'below(frame, 1.5)' }, "
                        "{ 'type': 'shape', 'sides': 16, 'radius': 0.04, 'x': 0.25, 'color': '#ff0000', "
                        "'alpha': 'below(frame, 1.5)', 'alpha2': 'below(frame, 1.5)', 'color2': '#ff0000' } ], "
                        "'post': { 'bloom': 0, 'vignette': 0 } }")
                    .arg(flow))));
            QOpenGLFramebufferObject target(270, 270);
            Engine engine;
            engine.setPreset(glow, 0);
            for (int frame = 0; frame < rate; ++frame)
                engine.render(AudioFrame(), 1.0 / rate, target.handle(), 270, 270);
            const QImage image = target.toImage();
            double x = 0, y = 0, red = 0, green = 0;
            for (int row = 0; row < 270; ++row)
                for (int col = 0; col < 270; ++col) {
                    const QColor c = image.pixelColor(col, row);
                    x += c.redF() * (col - 134.5);
                    y += c.redF() * (134.5 - row);
                    red += c.redF();
                    green += c.greenF();
                }
            return Seen{std::atan2(y / red, x / red), green};
        };
        const Seen still = after(0, 60), base = after(0.002, 60), fast = after(0.002, 240);
        QVERIFY2(std::abs(base.angle) > 0.2, qPrintable(QString("the mark only went %1 round").arg(base.angle)));
        QVERIFY2(std::abs(fast.angle / base.angle - 1) < 0.15,
                 qPrintable(QString::number(fast.angle / base.angle) + " times as far round at 240 frames a second"));
        QVERIFY2(std::abs(base.green / still.green - 1) < 0.1,
                 qPrintable(QString::number(base.green / still.green) + " times the glow's light"));
    }

    // Relief, edges and solarize change the picture on its way to the
    // screen and never the trail: with them on for the first half second
    // and off after, the picture a second in is the one drawn without them.
    void postLooksStayOutOfTheTrail()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // A soft disc that moves and leaves a long trail, which a look that
        // got into the feedback would carry on past the half second.
        auto after = [&](const QString &post, double seconds) {
            const CompiledPreset trail = presets::compile(fixture(qPrintable(
                QString("{ 'name': 'Trail', 'feedback': { 'decay': 0.99 }, 'layers': [ { 'type': 'shape', "
                        "'sides': 32, 'radius': 0.25, 'x': '0.5*sin(time*3)', 'color': '#ff8040', "
                        "'color2': '#000000', 'alpha': 1, 'alpha2': 1 } ], "
                        "'post': { 'bloom': 0, 'vignette': 0%1 } }")
                    .arg(post))));
            QOpenGLFramebufferObject target(160, 90);
            Engine engine;
            engine.setPreset(trail, 0);
            for (int frame = 0; frame < int(seconds * 60); ++frame)
                engine.render(AudioFrame(), 1.0 / 60, target.handle(), 160, 90);
            return target.toImage();
        };
        auto apart = [](const QImage &a, const QImage &b) {
            double most = 0;
            for (int row = 0; row < a.height(); ++row)
                for (int col = 0; col < a.width(); ++col) {
                    const QColor x = a.pixelColor(col, row), y = b.pixelColor(col, row);
                    most = std::max<double>({most, std::abs(x.redF() - y.redF()), std::abs(x.greenF() - y.greenF()),
                                     std::abs(x.blueF() - y.blueF())});
                }
            return most;
        };
        const QString looks = ", 'relief': 'below(time, 0.5)', 'edges': '-below(time, 0.5)', "
                              "'solarize': 'below(time, 0.5)'";
        QVERIFY2(apart(after(looks, 0.4), after("", 0.4)) > 0.2, "the looks didn't change the picture while on");
        const double left = apart(after(looks, 1), after("", 1));
        QVERIFY2(left <= 1.0 / 255, qPrintable(QString("the trail differs by %1 after the looks went off").arg(left)));
    }

    // Relief's highlights and edges' lines take the color under them: a red
    // glow lit and outlined stays red, with no white shine.
    void reliefKeepsTheHue()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        auto drawn = [&](double relief) {
            const CompiledPreset glow = presets::compile(fixture(qPrintable(
                QString("{ 'name': 'Glow', 'feedback': { 'decay': 0 }, 'layers': [ { 'type': 'shape', 'sides': 64, "
                        "'radius': 0.6, 'color': '#ff0000', 'color2': '#400000', 'alpha': 1, 'alpha2': 1 } ], "
                        "'post': { 'bloom': 0, 'vignette': 0, 'relief': %1, 'edges': %1 } }")
                    .arg(relief))));
            QOpenGLFramebufferObject target(320, 180);
            Engine engine;
            engine.setPreset(glow, 0);
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 320, 180);
            return target.toImage();
        };
        const QImage lit = drawn(1), plain = drawn(0);
        double changed = 0, other = 0;
        for (int row = 0; row < 180; ++row)
            for (int col = 0; col < 320; ++col) {
                const QColor a = lit.pixelColor(col, row);
                changed = std::max<double>(changed, std::abs(a.redF() - plain.pixelColor(col, row).redF()));
                other = std::max<double>({other, a.greenF(), a.blueF()});
            }
        QVERIFY2(changed > 0.1, qPrintable(QString("relief changed the red by only %1").arg(changed)));
        QVERIFY2(other < 0.02, qPrintable(QString("green or blue reached %1 in a red glow").arg(other)));
    }

    // A picture left to fade loses as much in three seconds at 144 or 240
    // frames a second as at 60, whatever the card does with the digits its
    // buffers can't keep. With no decay only the small subtraction that
    // takes trails to black works on it, drain: 0.0012 every sixtieth of a
    // second unless the preset says otherwise.
    void fadeIsTheSameAtAnyRate()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // White everywhere on the first frame only, then left to fade.
        for (const double drain : {0.0012, 0.004})
        for (const int rate : {60, 144, 240}) {
            const CompiledPreset white = presets::compile(fixture(qPrintable(
                QString("{ 'name': 'White', 'feedback': { 'decay': 1, 'drain': %1 }, 'layers': [ { 'type': 'shape', "
                        "'sides': 4, 'radius': 3, 'color': '#ffffff', 'color2': '#ffffff', 'alpha': 'below(frame, 1.5)', "
                        "'alpha2': 'below(frame, 1.5)' } ], 'post': { 'bloom': 0, 'vignette': 0 } }")
                    .arg(drain))));
            QOpenGLFramebufferObject target(64, 64);
            Engine engine;
            engine.setPreset(white, 0);
            for (int frame = 0; frame < 3 * rate; ++frame)
                engine.render(AudioFrame(), 1.0 / rate, target.handle(), 64, 64);
            // The first frame is drawn after its own subtraction.
            const double expected = 1 - drain * 60 * (3 - 1.0 / rate);
            double mean = 0;
            const QImage image = target.toImage();
            for (int row = 0; row < 64; ++row)
                for (int col = 0; col < 64; ++col)
                    mean += image.pixelColor(col, row).redF() / (64 * 64);
            QVERIFY2(std::abs(mean - expected) < 0.01, qPrintable(QString::number(mean) + " left at " +
                                                                  QString::number(rate) + " frames a second, not " +
                                                                  QString::number(expected)));
        }
    }

    // Bloom reaches as far across the screen in a small picture as in a
    // large one, and far: past a bright edge it still shows a tenth of the
    // screen's height out, where the quarter-size blur it replaced was gone.
    void bloomReachesTheSameShareOfTheScreenAtAnySize()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        // A wide white disc on black, glowing everything it has.
        const CompiledPreset disc = presets::compile(fixture(
            "{ 'name': 'Disc', 'feedback': { 'decay': 0 }, 'layers': [ { 'type': 'shape', 'sides': 64, 'radius': 0.2, "
            "'color': '#ffffff', 'color2': '#ffffff', 'alpha': 1, 'alpha2': 1 } ], "
            "'post': { 'bloom': 1, 'bloomThreshold': 0, 'vignette': 0 } }"));
        // Where the glow along the middle row, going out from the disc's
        // middle, first falls below each level, as a share of the screen's
        // half height.
        auto reach = [&](int size, double level) {
            QOpenGLFramebufferObject target(size, size);
            Engine engine;
            engine.setMaxLines(2160);
            engine.setPreset(disc, 0);
            for (int frame = 0; frame < 3; ++frame)
                engine.render(AudioFrame(), 1.0 / 60, target.handle(), size, size);
            const QImage image = target.toImage();
            // Read between pixels, so that pictures of any size are read at
            // the same places.
            auto at = [&](double x) {
                const double col = (x * 0.5 + 0.5) * size - 0.5, row = size * 0.5 - 0.5;
                const int c = int(col), r = int(row);
                const double fc = col - c, fr = row - r;
                auto pixel = [&](int cc, int rr) { return image.pixelColor(cc, rr).redF(); };
                return (pixel(c, r) * (1 - fc) + pixel(c + 1, r) * fc) * (1 - fr) +
                       (pixel(c, r + 1) * (1 - fc) + pixel(c + 1, r + 1) * fc) * fr;
            };
            for (double x = 0.1; x < 1; x += 0.001)
                if (at(x) < level)
                    return x;
            return 1.0;
        };
        // From where the glow is a tenth as bright as the disc to where it is
        // a fiftieth: where the disc's edge falls, which a small picture
        // draws a fraction of a pixel off, doesn't change it.
        auto spread = [&](int size) { return reach(size, 0.02) - reach(size, 0.1); };

        const double base = spread(540);
        QVERIFY2(reach(540, 2.5 / 255) > 0.2 + 0.2,
                 qPrintable("the glow is gone " + QString::number(reach(540, 2.5 / 255) - 0.2) + " past the edge"));
        for (const int size : {270, 1080, 2160}) {
            const double other = spread(size);
            QVERIFY2(std::abs(other / base - 1) < 0.1,
                     qPrintable(QString::number(other / base) + " times as far at " + QString::number(size) + " lines"));
        }
    }

    // At 2160 lines the finest bloom level is a sixth of the picture's
    // size, and a spark two pixels wide glows as much wherever it falls
    // among the pixels under one of that level's. With the two by two taps
    // that do for 1440 lines, the glow below went from 42 to 83 of 255 as
    // the sparks moved.
    void bloomTakesInEverySparkOfALargePicture()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        const int size = 2160;
        QOpenGLFramebufferObject target(size, size);
        QString problem;
        // One spark's glow is too faint to read, so 484 of them, each lighting
        // 2 by 2 pixels, one pixel of that level apart, light the middle of
        // the screen together; they move along by whole pixels. The glow is
        // read halfway between them, where they hardly reach.
        auto glow = [&](int shift) {
            const CompiledPreset sparks = presets::compile(fixture(
                QString("{ 'name': 'Sparks', 'feedback': { 'decay': 0 }, 'layers': [ { 'type': 'shape', 'sides': 4, "
                        "'instances': 484, 'radius': 0.003, 'x': '%1 + (mod(n, 22) - 11) * %2', "
                        "'y': '(floor(n / 22) - 11) * %2', 'color': '#ffffff', 'color2': '#ffffff', 'alpha': 1, "
                        "'alpha2': 1 } ], 'post': { 'bloom': 1, 'bloomThreshold': 0, 'vignette': 0 } }")
                    .arg(2.0 * shift / size)
                    .arg(12.0 / size)
                    .toUtf8()
                    .constData()));
            Engine engine;
            engine.setMaxLines(size);
            engine.setPreset(sparks, 0);
            for (int frame = 0; frame < 3; ++frame)
                engine.render(AudioFrame(), 1.0 / 60, target.handle(), size, size);
            problem += engine.error();
            const QImage image = target.toImage();
            double sum = 0;
            int count = 0;
            for (int row = -5; row < 5; ++row) {
                for (int col = -5; col < 5; ++col) {
                    sum += image.pixelColor(size / 2 + shift + col * 6 + 3, size / 2 + row * 6 + 3).redF();
                    ++count;
                }
            }
            return sum / count;
        };
        double low = 1e9, high = 0;
        for (int shift = 0; shift < 6; ++shift) {
            const double g = glow(shift);
            low = std::min(low, g);
            high = std::max(high, g);
        }
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        QVERIFY2(high > 0, "the sparks don't glow");
        QVERIFY2(low / high > 0.8, qPrintable("the glow goes from " + QString::number(low) + " to " +
                                              QString::number(high) + " as the sparks move"));
    }

    // A picture is worked out at the window's size up to the line limit:
    // 1440 lines unless 2160 is asked for, and a smaller window at its own
    // size either way.
    void pictureKeepsToTheLineLimit()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        const CompiledPreset plain = presets::compile(fixture("{ 'name': 'Plain' }"));
        auto picture = [&](int width, int height, int lines) {
            QOpenGLFramebufferObject target(width, height);
            Engine engine;
            if (lines)
                engine.setMaxLines(lines);
            engine.setPreset(plain, 0);
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), width, height);
            return QSize(engine.pictureWidth(), engine.pictureHeight());
        };
        QCOMPARE(picture(3840, 2160, 0), QSize(2560, 1440));
        QCOMPARE(picture(3840, 2160, 2160), QSize(3840, 2160));
        QCOMPARE(picture(1280, 720, 2160), QSize(1280, 720));
        QCOMPARE(picture(1280, 720, 0), QSize(1280, 720));
        // Anything else asked for is held to 1440 to 2160.
        QCOMPARE(picture(3840, 2160, 4320), QSize(3840, 2160));
    }

    // --------------------------------------------------------------- theme

    // A change of preset runs both for its length: halfway through, the
    // picture holds some of each, and at the end only the new one is left.
    void engineChangesPresetsWithoutACut()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        const auto flood = [](const char *name, const char *color) {
            return presets::compile(fixture(QByteArray("{ 'name': '") + name +
                "', 'feedback': { 'decay': 0 }, 'layers': [ { 'type': 'shape', 'sides': 4, 'radius': 3, 'color': '" +
                color + "', 'color2': '" + color + "', 'alpha2': 1 }, { 'type': 'wave', 'shape': 'circle' }, "
                "{ 'type': 'particles', 'emit': 'wave', 'flow': 1, 'field': 1, 'streak': 0.05 }, "
                "{ 'type': 'vectors' } ], 'background': { 'style': 'nebula' }, 'post': { 'bloom': 0, "
                "'vignette': 0 } }"));
        };
        const CompiledPreset red = flood("Red", "#ff0000"), blue = flood("Blue", "#0000ff");
        QVERIFY2(red.ok(), qPrintable(red.firstError()));

        QOpenGLFramebufferObject target(64, 64);
        Engine engine;
        engine.setTransitionStyle(1); // an even dissolve, so every pixel is partway
        engine.setPreset(red, 0);
        for (int frame = 0; frame < 5; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
        QVERIFY(!engine.changing());
        QColor corner = target.toImage().pixelColor(4, 4);
        QVERIFY2(corner.red() > 200 && corner.blue() < 30, qPrintable(corner.name()));

        engine.setPreset(blue, 1.0);
        for (int frame = 0; frame < 30; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QVERIFY(engine.changing());
        corner = target.toImage().pixelColor(4, 4);
        QVERIFY2(corner.red() > 30 && corner.blue() > 30, qPrintable(corner.name()));
        for (int frame = 0; frame < 40; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QVERIFY(!engine.changing());
        corner = target.toImage().pixelColor(4, 4);
        QVERIFY2(corner.blue() > 200 && corner.red() < 30, qPrintable(corner.name()));

        // Visitors drop in over it, and a title is written into it.
        QList<CompiledPreset> pool;
        for (const QJsonObject &visitor : Library::visitors()) {
            const CompiledPreset compiled = presets::compile(visitor);
            QVERIFY2(compiled.ok(), qPrintable(compiled.name + ": " + compiled.firstError()));
            pool.append(compiled);
        }
        QVERIFY(pool.size() >= 5);
        engine.setVisitors(pool, 1000);
        QImage title(200, 40, QImage::Format_ARGB32_Premultiplied);
        title.fill(Qt::white);
        engine.showText(title);
        int most = 0;
        for (int frame = 0; frame < 400; ++frame) {
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
            most = qMax(most, engine.visitorCount());
        }
        QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
        QVERIFY(most >= 1);
        engine.setVisitors(pool, 0);
        engine.render(AudioFrame(), 1.0 / 60, target.handle(), 64, 64);
        QCOMPARE(engine.visitorCount(), 0);
    }

    // The wireframe layer: every form and style draws, a camera inside the
    // form is no trouble, and its code moves points in three dimensions.
    void engineDrawsWireframes()
    {
        const CompiledPreset starter = presets::compile(QJsonObject{
            {"name", "Starter"}, {"layers", QJsonArray{presets::starterLayer("wireframe")}}});
        QVERIFY2(starter.problems.isEmpty(), qPrintable(starter.firstError()));
        const CompiledPreset bad = presets::compile(fixture(
            "{ 'name': 'Bad', 'layers': [ { 'type': 'wireframe', 'form': 'cube', 'point': 'z = z + depthh' } ] }"));
        QStringList paths;
        for (const auto &problem : bad.problems)
            paths << problem.path;
        QVERIFY2(paths.contains("layers.0.form") && paths.contains("layers.0.point"), qPrintable(paths.join(' ')));

        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        QOpenGLFramebufferObject target(320, 200);
        const auto lit = [&] {
            const QImage image = target.toImage();
            int count = 0;
            for (int y = 0; y < image.height(); y += 2)
                for (int x = 0; x < image.width(); x += 2)
                    count += qGray(image.pixel(x, y)) > 24;
            return count;
        };
        const QStringList layers = {
            "{ 'type': 'wireframe', 'form': 'sheet', 'style': 'mesh', 'yaw': 'time' }",
            "{ 'type': 'wireframe', 'form': 'tube', 'style': 'lines', 'bins': 128, 'rows': 64 }",
            "{ 'type': 'wireframe', 'form': 'ring', 'style': 'strands', 'bins': 8, 'rows': 4 }",
            "{ 'type': 'wireframe', 'form': 'sphere', 'style': 'dots', 'thickness': 4 }",
            "{ 'type': 'wireframe', 'form': 'sheet', 'form2': 'sphere', 'morph': '0.5 + 0.5*sin(time*9)' }",
            // From inside: most of the tube is behind the camera.
            "{ 'type': 'wireframe', 'form': 'tube', 'depth': 4, 'radius': 1, 'pitch': 0, 'distance': 0.5 }",
            "{ 'type': 'wireframe', 'low': 9000, 'high': 100, 'speed': 60, 'point': 'z = z + 0.3*sin(x*4); a = a*(1 - i)' }",
        };
        Engine engine;
        engine.setTheme(presets::defaultThemeColors());
        for (const QString &layer : layers) {
            const CompiledPreset preset = presets::compile(fixture(
                ("{ 'name': 'Wire', 'feedback': { 'decay': 0 }, 'layers': [ " + layer +
                 ", { 'type': 'particles', 'emit': 'wave' } ], 'post': { 'bloom': 0 } }").toUtf8()));
            QVERIFY2(preset.problems.isEmpty(), qPrintable(layer + ": " + preset.firstError()));
            Analyzer analyzer;
            std::vector<float> chunk(800 * 2);
            engine.setPreset(preset, 0);
            for (int frame = 0; frame < 60; ++frame) {
                synthesize(chunk.data(), 800, qint64(frame) * 800, 48000);
                analyzer.push(chunk.data(), 800);
                engine.render(analyzer.analyze(1.0 / 60), 1.0 / 60, target.handle(), 320, 200);
            }
            QVERIFY2(engine.error().isEmpty(), qPrintable(engine.error()));
            QVERIFY2(lit() > 40, qPrintable(layer + " is black"));
        }

        // The form is there in silence too, lying flat, and its code can
        // lift it off the screen's plane: a sheet seen edge-on is one line
        // until z is turned into height.
        const auto edgeOn = [](const char *code) {
            return presets::compile(fixture(QByteArray(
                "{ 'name': 'Edge', 'feedback': { 'decay': 0 }, 'layers': [ { 'type': 'wireframe', 'pitch': 0, "
                "'fog': 0, 'color': 'white', 'point': '") + code + "' } ], 'post': { 'bloom': 0, 'vignette': 0 } }"));
        };
        engine.setPreset(edgeOn(""), 0);
        for (int frame = 0; frame < 3; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 320, 200);
        const int flat = lit();
        QVERIFY2(flat > 20 && flat < 600, qPrintable(QString::number(flat)));
        engine.setPreset(edgeOn("y = z*0.5"), 0);
        for (int frame = 0; frame < 3; ++frame)
            engine.render(AudioFrame(), 1.0 / 60, target.handle(), 320, 200);
        QVERIFY2(lit() > flat * 3, qPrintable(QString("%1 then %2").arg(flat).arg(lit())));
    }

    void presetsTakeBackgroundsAndInteractingLayers()
    {
        const CompiledPreset good = presets::compile(fixture(
            "{ 'name': 'Both', 'background': { 'style': 'stars', 'intensity': '0.3 + bass_att' }, 'feedback': { "
            "'darkenCenter': true }, 'layers': [ { 'type': 'bars' }, { 'type': 'particles', 'emit': 'bars', 'pull': "
            "'-2*beat', 'edge': 'wrap' }, { 'type': 'vectors', 'cols': 12 } ], 'post': { 'colorShift': 'time*0.1', "
            "'colorCurve': 2 } }"));
        QVERIFY2(good.ok(), qPrintable(good.firstError()));
        QVERIFY(good.compositeShader.contains("f_hash(cell"));
        QVERIFY(!good.compositeShader.contains("%bg_"));
        const CompiledPreset bad = presets::compile(fixture(
            "{ 'name': 'Bad', 'background': { 'style': 'lava' }, 'layers': [ { 'type': 'particles', 'emit': "
            "'nowhere' } ] }"));
        QStringList paths;
        for (const auto &problem : bad.problems)
            paths << problem.path;
        QVERIFY2(paths.contains("background.style") && paths.contains("layers.0.emit"), qPrintable(paths.join(' ')));
    }

    void mashupsHoldTogether()
    {
        QTemporaryDir directory;
        App app(directory.path(), false);
        QVERIFY(app.show().visitorPool().size() >= 5);
        for (int round = 0; round < 12; ++round) {
            QVERIFY(app.show().mashup());
            QVERIFY(app.editor().name().contains(" × "));
            QVERIFY2(app.editor().problems().isEmpty() || !app.editor().problems().first().toMap().value("error").toBool(),
                     qPrintable(app.editor().name()));
            QVERIFY(!app.editor().dirty());
        }
        // Next and previous go on from its first part, the row the list
        // lights for it, not from the top of the list.
        const QString first = app.show().mashupParts().first();
        const auto &presets = app.catalog().library().presets();
        app.show().next();
        QCOMPARE(app.editor().name(), presets[app.catalog().rotation().step(first, 1)].name);
        QVERIFY(app.show().mashupParts().isEmpty());
        QVERIFY(app.show().mashup());
        const QString again = app.show().mashupParts().first();
        app.show().previous();
        QCOMPARE(app.editor().name(), presets[app.catalog().rotation().step(again, -1)].name);
        QVERIFY(app.show().mashup());
        // A mash-up is nobody's until it is saved; saved, it is a preset of
        // its own, with its own row and no parts.
        QVERIFY(!app.editor().yours());
        QVERIFY(app.editor().save());
        QVERIFY(app.editor().yours());
        QVERIFY(app.show().mashupParts().isEmpty());
    }

    // A mash-up takes its motion from one preset and its layers from
    // another. A preset that only moves through its layers has no motion to
    // lend, and is never asked for it.
    void mashupsBorrowMotionOnlyFromPresetsThatMove()
    {
        QVERIFY(presets::moves(fixture("{ 'feedback': { 'zoom': 1.02 } }")));
        QVERIFY(presets::moves(fixture("{ 'feedback': { 'rot': '0.01*sin(time)' } }")));
        QVERIFY(presets::moves(fixture("{ 'feedback': { 'decay': 0.9 }, 'pixel': 'dx = 0.01' }")));
        QVERIFY(!presets::moves(fixture("{ 'feedback': { 'decay': 0.9, 'blur': 0.3, 'zoom': 1 } }")));
        QVERIFY(!presets::moves(fixture("{ 'layers': [] }")));

        QTemporaryDir dir;
        App app(dir.path(), false);
        QStringList still;
        for (int i = 0; i < app.library().presets().size(); ++i)
            if (!presets::moves(app.library().load(i)))
                still << app.library().presets()[i].name;
        QVERIFY(still.contains("Pendulum"));
        QVERIFY(still.contains("Clockwork"));
        for (int i = 0; i < 60; ++i) {
            if (!app.show().mashup())
                continue;
            const QString lender = app.editor().name().section(" × ", 0, 0);
            QVERIFY2(!still.contains(lender), qPrintable(app.editor().name()));
        }
    }

    // The decay, the glow, the brightness and the gamma are set against the
    // layers, so they come with them, not with the motion or the look:
    // Loom's dense threads under Deep Field's slow fade burned the screen
    // white.
    void mashupsTakeTheLightWithTheLayers()
    {
        QVERIFY(presets::lightSettings().contains(std::pair<QString, QString>("feedback", "decay")));
        QVERIFY(presets::lightSettings().contains(std::pair<QString, QString>("post", "bloom")));
        // Spillway draws in white for its colorize to color; under a look
        // without colorize its lines filled the screen white.
        QVERIFY(presets::lightSettings().contains(std::pair<QString, QString>("post", "colorize")));
        QTemporaryDir dir;
        App app(dir.path(), false);
        int checked = 0;
        for (int i = 0; i < 60; ++i) {
            if (!app.show().mashup())
                continue;
            const QString drawn = app.editor().name().section(" × ", 1);
            const int index = app.library().indexOf(drawn);
            QVERIFY2(index >= 0, qPrintable(drawn));
            const QJsonObject from = app.library().load(index);
            for (const auto &[section, key] : presets::lightSettings()) {
                const QJsonValue want = from.value(section).toObject().value(key);
                const QJsonValue got = app.editor().json().value(section).toObject().value(key);
                QVERIFY2(got == want, qPrintable(app.editor().name() + ": " + section + "." + key));
            }
            ++checked;
        }
        QVERIFY(checked > 0);
    }

    // The debug overlay names a mash-up's four sources, and each kind of
    // layer with its blend.
    void overlayNamesTheMashupsPartsAndBlends()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        QVERIFY(app.show().select("Loom"));
        QVERIFY(app.show().stats().value("parts").toStringList().isEmpty());
        QCOMPARE(app.show().stats().value("layerSummary").toString(), QString("wave ×6 add, particles add"));
        QVERIFY(app.show().mashup());
        const QStringList parts = app.show().stats().value("parts").toStringList();
        QCOMPARE(parts.size(), qsizetype(4));
        QCOMPARE(parts[0] + " × " + parts[1], app.editor().name());
        QVERIFY(app.show().select("Loom"));
        QVERIFY(app.show().stats().value("parts").toStringList().isEmpty());
    }

    // A preset that draws nothing would leave a mash-up of its layers
    // black, so it lends its motion but never its layers.
    void mashupsBorrowLayersOnlyFromPresetsThatDraw()
    {
        QVERIFY(presets::draws(fixture("{ 'layers': [ { 'type': 'wave' } ] }")));
        QVERIFY(presets::draws(fixture("{ 'layers': [ { 'type': 'wave', 'enabled': 'above(beat, 0.5)' } ] }")));
        QVERIFY(!presets::draws(fixture("{ 'layers': [] }")));
        QVERIFY(!presets::draws(fixture("{ 'feedback': { 'zoom': 1.02 } }")));
        QVERIFY(!presets::draws(fixture("{ 'layers': [ { 'type': 'wave', 'enabled': false }, "
                                        "{ 'type': 'bars', 'enabled': 0 } ] }")));

        QTemporaryDir dir;
        QVERIFY(QDir().mkpath(dir.path() + "/presets"));
        for (int i = 0; i < 50; ++i) {
            QFile file(dir.path() + QString("/presets/bare-%1.json").arg(i));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QString(R"({ "name": "Bare %1", "feedback": { "zoom": 1.02 }, "layers": [] })").arg(i).toUtf8());
        }
        App app(dir.path(), false);
        int lent = 0;
        for (int i = 0; i < 40; ++i) {
            if (!app.show().mashup())
                continue;
            const QString name = app.editor().name();
            QVERIFY2(!name.section(" × ", 1).startsWith("Bare"), qPrintable(name));
            lent += name.startsWith("Bare");
        }
        // Their motion is still taken.
        QVERIFY(lent > 0);
    }

    // Pixel code that sets the decay would bring the lender's fade back, so
    // such a preset lends its layers but never its motion.
    void mashupsBorrowNoMotionThatSetsItsOwnDecay()
    {
        QTemporaryDir dir;
        QVERIFY(QDir().mkpath(dir.path() + "/presets"));
        for (int i = 0; i < 50; ++i) {
            QFile file(dir.path() + QString("/presets/self-fade-%1.json").arg(i));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QString(R"({ "name": "Self Fade %1", "pixel": "rot = 0.01\ndecay = 0.99",)"
                               R"( "layers": [ { "type": "wave" } ] })")
                           .arg(i)
                           .toUtf8());
        }
        App app(dir.path(), false);
        QVERIFY(app.library().indexOf("Self Fade 0") >= 0);
        int lent = 0;
        for (int i = 0; i < 40; ++i) {
            if (!app.show().mashup())
                continue;
            const QString name = app.editor().name();
            QVERIFY2(!name.startsWith("Self Fade"), qPrintable(name));
            lent += name.section(" × ", 1).startsWith("Self Fade");
        }
        // Their layers are still taken.
        QVERIFY(lent > 0);
    }

    // How a picture comes out lit, as render --json reports it.
    void exposureIsMeasured()
    {
        QImage image(10, 10, QImage::Format_RGB32);
        image.fill(Qt::white);
        QCOMPARE(measureExposure(image).clipped, 1.0);
        QCOMPARE(measureExposure(image).mean, 1.0);
        image.fill(Qt::black);
        QCOMPARE(measureExposure(image).clipped, 0.0);
        QCOMPARE(measureExposure(image).mean, 0.0);
        // One channel at the top is enough to count.
        image.fill(QColor(255, 0, 0));
        QCOMPARE(measureExposure(image).clipped, 1.0);
        QVERIFY(std::abs(measureExposure(image).mean - 0.299) < 1e-9);
        image.fill(QColor(249, 249, 249));
        QCOMPARE(measureExposure(image).clipped, 0.0);
    }

    // Not a check but a tool, run when asked: TRANCE_AUDIT=N renders every
    // built-in preset and N mash-ups made the way the window makes them, to
    // the demo track, and lists those that come out burnt or dark. It reads
    // the picture at five moments, a second apart from the fourth second on,
    // so the trails have built up. Burnt is more than 15% of the picture at
    // the top, dark a mean under 3%. It never fails: the numbers depend on
    // the graphics card and on the draw.
    void mashupExposureAudit()
    {
        const int count = qEnvironmentVariableIntValue("TRANCE_AUDIT");
        if (count <= 0)
            QSKIP("A tool: set TRANCE_AUDIT to how many mash-ups to render");
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");

        const QByteArray track = AudioCapture::demoTrack();
        std::vector<float> demo(size_t(track.size() / 2));
        for (size_t i = 0; i < demo.size(); ++i)
            demo[i] = float(qFromLittleEndian<qint16>(track.constData() + i * 2)) / 32768.f;
        const auto measure = [&](const CompiledPreset &preset) {
            QOpenGLFramebufferObject target(640, 360);
            Engine engine;
            engine.setPreset(preset, 0);
            Analyzer analyzer;
            const int perFrame = analyzer.sampleRate() / 60;
            std::vector<float> chunk(size_t(perFrame) * 2);
            Exposure seen;
            for (int frame = 0; frame < 480; ++frame) {
                for (size_t i = 0; i < chunk.size(); ++i)
                    chunk[i] = demo[(size_t(frame) * chunk.size() + i) % demo.size()];
                analyzer.push(chunk.data(), perFrame);
                engine.render(analyzer.analyze(1.0 / 60), 1.0 / 60, target.handle(), 640, 360);
                if (frame >= 240 && (frame + 1) % 60 == 0) {
                    const Exposure now = measureExposure(target.toImage());
                    seen.clipped += now.clipped / 5;
                    seen.mean += now.mean / 5;
                }
            }
            return seen;
        };

        struct Seen {
            QString name;
            bool mashup;
            Exposure exposure;
        };
        QList<Seen> all;
        QTemporaryDir dir;
        App app(dir.path(), false);
        for (int i = 0; i < app.library().presets().size(); ++i) {
            const CompiledPreset preset = presets::compile(app.library().load(i));
            if (preset.ok())
                all.append({app.library().presets()[i].name, false, measure(preset)});
        }
        for (int i = 0; i < count; ++i) {
            if (!app.show().mashup())
                continue;
            const CompiledPreset preset = presets::compile(app.editor().json());
            if (preset.ok())
                all.append({app.editor().name(), true, measure(preset)});
        }
        std::sort(all.begin(), all.end(), [](const Seen &a, const Seen &b) {
            return a.exposure.clipped > b.exposure.clipped;
        });
        for (const bool mashups : {false, true}) {
            int seen = 0, burnt = 0, dark = 0;
            double clipped = 0;
            for (const Seen &one : all) {
                if (one.mashup != mashups)
                    continue;
                ++seen;
                clipped += one.exposure.clipped;
                const bool isBurnt = one.exposure.clipped > 0.15, isDark = one.exposure.mean < 0.03;
                burnt += isBurnt;
                dark += isDark;
                if (isBurnt || isDark)
                    qInfo("%-6s %5.1f%% at the top, mean %.3f  %s", isBurnt ? "burnt" : "dark",
                          one.exposure.clipped * 100, one.exposure.mean, qPrintable(one.name));
            }
            qInfo("%s: %d, %d burnt, %d dark, %.1f%% at the top on average", mashups ? "Mash-ups" : "Presets",
                  seen, burnt, dark, seen ? clipped / seen * 100 : 0.0);
        }
    }

    // With somewhere else to build shaders, a preset comes on when they are
    // ready and the one showing carries on until then; one overtaken before
    // it was ready never shows.
    void engineWaitsForShadersBuiltElsewhere()
    {
        QOffscreenSurface surface;
        surface.create();
        QOpenGLContext context;
        QVERIFY(context.create());
        QVERIFY(context.makeCurrent(&surface));
        struct Slow : ProgramBuilder, QOpenGLExtraFunctions {
            struct Asked { int id; QString warp, composite; };
            QList<Asked> asked;
            QList<int> ready;
            void request(int id, const QString &warp, const QString &composite) override { asked.append({id, warp, composite}); }
            bool take(Result *result) override {
                if (ready.isEmpty())
                    return false;
                const int id = ready.takeFirst();
                for (const Asked &job : asked) {
                    if (job.id != id)
                        continue;
                    result->id = id;
                    result->warp = Engine::buildProgram(this, false, Engine::screenVertexShader(), job.warp, &result->error);
                    result->composite = Engine::buildProgram(this, false, Engine::screenVertexShader(), job.composite, &result->error);
                }
                return true;
            }
        } builder;
        builder.initializeOpenGLFunctions();
        {
            Engine engine;
            engine.setProgramBuilder(&builder);
            QOpenGLFramebufferObject target(160, 90);
            Analyzer analyzer;
            auto draw = [&] { engine.render(analyzer.analyze(1.0 / 60), 1.0 / 60, target.handle(), 160, 90); };
            // Each compiled as the editor would, as a version of a document:
            // its edits share its number, another preset has its own.
            const auto of = [](quint64 document, CompiledPreset compiled) {
                compiled.document = document;
                return compiled;
            };
            const auto preset = [&](const char *name, const char *init, quint64 document) {
                return of(document, presets::compile(fixture(QByteArray("{ 'name': '") + name + "', 'init': '" + init +
                                                             "', 'layers': [ { 'type': 'wave' } ] }")));
            };
            engine.setPreset(preset("First", "mark = 1", 1), 0);
            draw();
            draw();
            QCOMPARE(builder.asked.size(), 1);
            QCOMPARE(engine.variable("mark"), 0.0); // nothing showing yet
            builder.ready << builder.asked[0].id;
            draw();
            QCOMPARE(engine.variable("mark"), 1.0);

            // The same preset with only a number changed needs no shaders
            // built: it is there on the next frame, and what its code had
            // built up carries over.
            engine.setPreset(of(1, presets::compile(fixture(
                "{ 'name': 'First', 'init': 'mark = 1', 'feedback': { 'zoom': 1.05 }, 'layers': [ { 'type': 'wave' } ] }"))), 0);
            draw();
            QCOMPARE(builder.asked.size(), 1);
            QCOMPARE(engine.variable("zoom"), 1.05);
            QCOMPARE(engine.variable("mark"), 1.0);

            // Two more in quick succession with different shaders: only the
            // later one arrives.
            engine.setPreset(preset("Second", "mark = 2", 2), 0);
            draw();
            engine.setPreset(of(3, presets::compile(fixture(
                "{ 'name': 'Third', 'init': 'mark = 3', 'pixel': 'dx = 0.01', 'layers': [ { 'type': 'wave' } ] }"))), 0);
            draw();
            QCOMPARE(builder.asked.size(), 3);
            QCOMPARE(engine.variable("mark"), 1.0);
            builder.ready << builder.asked[1].id << builder.asked[2].id;
            draw();
            QCOMPARE(engine.variable("mark"), 3.0);
            QVERIFY(engine.error().isEmpty());

            // A slider dragged while a change is being built: each tick
            // joins the build under way instead of starting another, and
            // the change still fades in rather than cutting.
            engine.setPreset(preset("Fourth", "mark = 4", 4), 4);
            draw();
            QCOMPARE(builder.asked.size(), 4);
            for (const char *zoom : {"1.01", "1.02", "1.03"}) {
                engine.setPreset(of(4, presets::compile(fixture(QByteArray("{ 'name': 'Fourth', 'init': 'mark = 4', "
                                                                            "'feedback': { 'zoom': ") + zoom +
                                                                 " }, 'layers': [ { 'type': 'wave' } ] }"))), 0);
                draw();
            }
            QCOMPARE(builder.asked.size(), 4);
            QCOMPARE(engine.variable("mark"), 3.0);
            builder.ready << builder.asked[3].id;
            draw();
            QCOMPARE(engine.variable("mark"), 4.0);
            QCOMPARE(engine.variable("zoom"), 1.03);
            QVERIFY(engine.changing());

            // What carries over goes by the document, not the name (A3). A
            // rename is still the same preset, and carries on.
            const auto counting = [&](const char *name, quint64 document) {
                return of(document, presets::compile(fixture(QByteArray("{ 'name': '") + name +
                                                             "', 'init': 'count = 0', 'frame': 'count = count + 1', "
                                                             "'layers': [ { 'type': 'wave' } ] }")));
            };
            engine.setPreset(counting("Twin", 5), 0);
            draw();
            builder.ready << builder.asked.last().id;
            for (int i = 0; i < 10; ++i)
                draw();
            const double counted = engine.variable("count");
            QVERIFY(counted >= 5);
            engine.setPreset(counting("Twin renamed", 5), 0);
            draw();
            QVERIFY(engine.variable("count") > counted);
            // Another preset of the same name starts from nothing, as does
            // one with no document at all, like a render's.
            engine.setPreset(counting("Twin", 6), 0);
            draw();
            builder.ready << builder.asked.last().id;
            for (int i = 0; i < 3; ++i)
                draw();
            QVERIFY2(engine.variable("count") < 5, qPrintable(QString::number(engine.variable("count"))));
            for (int i = 0; i < 10; ++i)
                draw();
            engine.setPreset(counting("Twin", 0), 0);
            draw();
            builder.ready << builder.asked.last().id;
            for (int i = 0; i < 3; ++i)
                draw();
            QVERIFY2(engine.variable("count") < 5, qPrintable(QString::number(engine.variable("count"))));
        }
        context.doneCurrent();
    }

    // The worker the window uses: its own thread, with a context of its own
    // that shares with the one drawing, so what it builds draws here.
    void workerBuildsShadersOnItsOwnThread()
    {
        QSurfaceFormat format;
        format.setVersion(3, 3);
        format.setProfile(QSurfaceFormat::CoreProfile);
        QOpenGLContext context;
        context.setFormat(format);
        QOffscreenSurface surface, buildSurface;
        if (!context.create())
            QSKIP("No OpenGL context here");
        surface.setFormat(context.format());
        surface.create();
        buildSurface.setFormat(context.format());
        buildSurface.create();
        if (!context.makeCurrent(&surface))
            QSKIP("No OpenGL context here");
        {
            ShaderWorker worker(&buildSurface);
            if (!worker.usable())
                QSKIP("No second context to share with here");
            Engine engine;
            engine.setProgramBuilder(&worker);
            QOpenGLFramebufferObject target(160, 90);
            Analyzer analyzer;
            const auto draw = [&] { engine.render(analyzer.analyze(1.0 / 60), 1.0 / 60, target.handle(), 160, 90); };
            // Drawing goes on while the worker builds; what it built comes
            // on at the first frame after.
            const auto drawUntil = [&](double mark) {
                QElapsedTimer waited;
                waited.start();
                while (engine.variable("mark") != mark && waited.elapsed() < 10000) {
                    draw();
                    QThread::msleep(5);
                }
                return engine.variable("mark") == mark;
            };
            const auto preset = [](const char *name, const char *init, const char *pixel) {
                return presets::compile(fixture(QByteArray("{ 'name': '") + name + "', 'init': '" + init +
                                                "', 'pixel': '" + pixel +
                                                "', 'layers': [ { 'type': 'wave', 'color': 'white' } ] }"));
            };
            engine.setPreset(preset("First", "mark = 1", "dx = 0.001"), 0);
            QVERIFY(drawUntil(1));
            QVERIFY(engine.error().isEmpty());
            // Asked for twice before either is ready, only the later comes on.
            engine.setPreset(preset("Second", "mark = 2", "dx = 0.002"), 0);
            draw();
            engine.setPreset(preset("Third", "mark = 3", "dy = 0.003"), 2);
            QVERIFY(drawUntil(3));
            for (int frame = 0; frame < 10; ++frame)
                draw();
            QVERIFY(engine.error().isEmpty());
            const QImage picture = target.toImage();
            int lit = 0;
            for (int y = 0; y < picture.height(); ++y)
                for (int x = 0; x < picture.width(); ++x)
                    lit += qGray(picture.pixel(x, y)) > 40;
            QVERIFY2(lit > 50, "What the worker built draws nothing");
        }
        context.doneCurrent();
    }

    void captureListsWhatThereIsToHear()
    {
#ifdef Q_OS_UNIX
        const QByteArray dump = QByteArray(
            "[ { 'id': 80, 'type': 'PipeWire:Interface:Node', 'info': { 'state': 'running', 'props': { 'media.class': "
            "'Stream/Output/Audio', 'application.name': 'Spotify', 'node.name': 'spotify', 'object.serial': 292 } } "
            "}, { 'id': 81, 'type': 'PipeWire:Interface:Node', 'info': { 'props': { 'media.class': "
            "'Stream/Input/Audio', 'node.name': 'trance' } } }, { 'id': 58, 'type': 'PipeWire:Interface:Node', "
            "'info': { 'props': { 'media.class': 'Audio/Sink', 'node.name': 'alsa_output.speaker', "
            "'node.description': 'Speaker', 'object.serial': 58 } } }, { 'id': 60, 'type': "
            "'PipeWire:Interface:Node', 'info': { 'props': { 'media.class': 'Audio/Source', 'node.name': "
            "'alsa_input.mic', 'node.description': 'Digital Microphone' } } }, { 'id': 3, 'type': "
            "'PipeWire:Interface:Link', 'info': {} } ]").replace('\'', '"');
        const auto nodes = AudioCapture::parseNodes(dump);
        QCOMPARE(nodes.size(), 3);
        QCOMPARE(nodes.first().application, QString("Spotify"));
        QCOMPARE(nodes.first().serial, 292);
        // A stream that is playing is told from one paused or idle.
        QVERIFY(nodes.first().running);
        QVERIFY(!nodes.at(1).running);
        QStringList ids;
        for (const auto &entry : AudioCapture::describe(nodes, "app:Firefox"))
            ids << entry.toMap().value("id").toString();
        // One output and one input are what "system" and "microphone" already
        // mean, so neither is listed a second time.
        QCOMPARE(ids, (QStringList{"system", "demo", "app:Spotify", "app:Firefox", "microphone"}));
        QVERIFY(AudioCapture::isSource("app:Spotify"));
        QVERIFY(AudioCapture::isSource("output:alsa_output.speaker"));
        QVERIFY(!AudioCapture::isSource("app:"));
        QVERIFY(!AudioCapture::isSource("speakers"));
        // An empty answer from PipeWire still leaves the three that always work.
        QCOMPARE(AudioCapture::describe(AudioCapture::parseNodes("not json"), "system").size(), 3);
#else
        QSKIP("What PipeWire says is only read where PipeWire is");
#endif
    }

    // A laptop's sound card as PipeWire reports it: a node for every socket,
    // most with nothing plugged in, all named after the chipset.
    void captureLeavesOutWhatIsNotPluggedIn()
    {
#ifdef Q_OS_UNIX
        const auto node = [](int id, const char *mediaClass, const char *name, const char *description, int socket) {
            return QString("{ 'id': %1, 'type': 'PipeWire:Interface:Node', 'info': { 'props': { 'media.class': '%2', "
                           "'node.name': '%3', 'node.description': 'Alder Lake Audio Controller %4', 'device.id': 48, "
                           "'card.profile.device': %5 } } }")
                .arg(id).arg(mediaClass, name, description).arg(socket);
        };
        const auto route = [](const char *direction, const char *available, int socket) {
            return QString("{ 'direction': '%1', 'available': '%2', 'devices': [ %3 ] }").arg(direction, available).arg(socket);
        };
        const QString card = QString("{ 'id': 48, 'type': 'PipeWire:Interface:Device', 'info': { 'props': { "
                                     "'device.description': 'Alder Lake Audio Controller', 'device.bus': 'pci' }, "
                                     "'params': { 'EnumRoute': [ %1 ] } } }")
                                 .arg(QStringList{route("Output", "no", 0), route("Output", "no", 1),
                                                  route("Output", "unknown", 3), route("Input", "no", 4),
                                                  route("Input", "unknown", 5), route("Output", "no", 6)}
                                          .join(", "));
        const QStringList laptop{node(55, "Audio/Sink", "hdmi2", "HDMI / DisplayPort 2 Output", 1),
                                 node(56, "Audio/Sink", "hdmi1", "HDMI / DisplayPort 1 Output", 0),
                                 node(58, "Audio/Sink", "speaker", "Speaker", 3),
                                 node(59, "Audio/Source", "mic2", "Stereo Microphone", 4),
                                 node(60, "Audio/Source", "mic1", "Digital Microphone", 5), card};
        const auto parse = [](const QStringList &objects) {
            return AudioCapture::parseNodes(("[ " + objects.join(", ") + " ]").replace('\'', '"').toUtf8());
        };
        const auto listed = [](const QVariantList &list) {
            QStringList lines;
            for (const auto &entry : list)
                lines << entry.toMap().value("id").toString() + "=" + entry.toMap().value("label").toString();
            return lines;
        };

        // Nothing plugged in: the speaker and the built-in microphone are
        // the only things there, and they need no entries of their own.
        auto nodes = parse(laptop);
        QCOMPARE(nodes.size(), 5);
        QVERIFY(!nodes[0].available);
        QVERIFY(nodes[2].available);
        QCOMPARE(nodes[2].label, QString("Speaker"));
        QCOMPARE(listed(AudioCapture::describe(nodes, "system")),
                 (QStringList{"system=Everything that's playing", "demo=Demo track", "microphone=Microphone"}));

        // A device that was chosen stays on the list, by its short name, and
        // says so when it has been unplugged.
        QCOMPARE(listed(AudioCapture::describe(nodes, "output:speaker")),
                 (QStringList{"system=Everything that's playing", "demo=Demo track", "output:speaker=Speaker",
                              "microphone=Microphone"}));
        QCOMPARE(listed(AudioCapture::describe(nodes, "output:hdmi1")).at(2),
                 QString("output:hdmi1=HDMI / DisplayPort 1 Output (not connected)"));
        QCOMPARE(listed(AudioCapture::describe(nodes, "input:gone")).last(), QString("input:gone=gone (not connected)"));

        // A screen on HDMI 1 and a USB microphone make both a real choice.
        QStringList docked = laptop;
        docked.last().replace("'direction': 'Output', 'available': 'no', 'devices': [ 0 ]",
                              "'direction': 'Output', 'available': 'yes', 'devices': [ 0 ]");
        docked << QString("{ 'id': 70, 'type': 'PipeWire:Interface:Device', 'info': { 'props': { 'device.description': "
                          "'Yeti Nano', 'device.bus': 'usb' } } }")
               << QString("{ 'id': 71, 'type': 'PipeWire:Interface:Node', 'info': { 'props': { 'media.class': "
                          "'Audio/Source', 'node.name': 'yeti', 'node.description': 'Yeti Nano Analog Stereo', "
                          "'device.id': 70, 'card.profile.device': 0 } } }");
        nodes = parse(docked);
        const QVariantList choice = AudioCapture::describe(nodes, "system");
        QCOMPARE(listed(choice),
                 (QStringList{"system=Everything that's playing", "demo=Demo track", "output:hdmi1=HDMI / DisplayPort 1 Output",
                              "output:speaker=Speaker", "microphone=Default microphone",
                              "input:mic1=Digital Microphone", "input:yeti=Yeti Nano"}));
        QCOMPARE(choice.at(2).toMap().value("section").toString(), QString("Outputs"));
        QCOMPARE(choice.at(4).toMap().value("section").toString(), QString("Inputs"));
        QVERIFY(choice.at(0).toMap().value("section").toString().isEmpty());
#else
        QSKIP("What PipeWire says is only read where PipeWire is");
#endif
    }

    // The listening is threads of the sound system's own (PipeWire's on
    // Linux, one a listening on Windows). Without a sound card to hear, what
    // can be checked is that each kind of source starts, says what is wrong
    // when something is, and stops without waiting or falling over, however
    // quickly it is asked to. On Linux it needs a PipeWire to talk to, as
    // tests/pipewire-sandbox gives.
    void captureStartsAndStops()
    {
#ifndef Q_OS_WIN
        if (!qEnvironmentVariableIsSet("TRANCE_TEST_HEARS"))
            QSKIP("Needs PipeWire: run it in tests/pipewire-sandbox with TRANCE_TEST_HEARS set");
#endif
        Analyzer analyzer;
        {
            AudioCapture capture(&analyzer);
            capture.start("app:no-such-application");
            QTRY_COMPARE_WITH_TIMEOUT(capture.error(), QString("Waiting for no-such-application to play something."),
                                      8000);
        }
        for (const QString &source : {QString("output:no-such-device"), QString("input:no-such-device")}) {
            AudioCapture capture(&analyzer);
            capture.start(source);
            QTRY_COMPARE_WITH_TIMEOUT(capture.error(), QString("Audio capture stopped: the device is not connected."),
                                      8000);
        }
        // Whether these can be heard depends on the computer, so what
        // happened is only noted. The demo track also plays.
        for (const QString &source : {QString("system"), QString("microphone"), QString("demo")}) {
            AudioCapture capture(&analyzer);
            capture.start(source);
            QTest::qWait(1500);
            qInfo().noquote() << source << "gives:"
                              << (capture.error().isEmpty() ? QString("sound, or silence") : capture.error());
            for (int i = 0; i < 20; ++i) {
                capture.start(source);
                QTest::qWait(i * 5);
            }
            capture.stop();
        }
        // The list always has everything and the microphone on it.
        AudioCapture capture(&analyzer);
        QSignalSpy listed(&capture, &AudioCapture::sourcesChanged);
        capture.refreshSources();
        capture.refreshSources();
        QTRY_COMPARE_WITH_TIMEOUT(listed.count(), 1, 8000);
        QVERIFY(capture.sources().size() >= 2);
        QList<AudioCapture::Node> nodes;
        QString error;
        QVERIFY2(AudioCapture::listNodes(&nodes, &error), qPrintable(error));
        for (const auto &entry : AudioCapture::describe(nodes, {}))
            qInfo().noquote() << "source:" << entry.toMap().value("id").toString() << "="
                              << entry.toMap().value("label").toString();
    }

    // With a sound card, and a tone that comes and goes playing on it, each
    // kind of source has to hear the tone, hear it stop, and hear it come
    // back. Hearing it stop is the part that depends on silence being passed
    // on: the analyzer holds on to the last sound it was given. GitHub runs
    // this with a virtual cable for a sound card and tests/tone.ps1 for the
    // tone; TRANCE_TEST_HEARS names the application that plays it.
    void captureHearsWhatPlays()
    {
#ifdef Q_OS_WIN
        const QString player = qEnvironmentVariable("TRANCE_TEST_HEARS");
        if (player.isEmpty())
            QSKIP("Needs a sound card and a tone playing on it: see tests/tone.ps1");
        // The player is on the list while its tone sounds, and the devices are.
        QStringList sources;
        QElapsedTimer waited;
        waited.start();
        for (bool found = false; !found;) {
            QList<AudioCapture::Node> nodes;
            QString error;
            QVERIFY2(AudioCapture::listNodes(&nodes, &error), qPrintable(error));
            sources = {"system", "app:" + player, "microphone"};
            for (const AudioCapture::Node &node : nodes) {
                if (node.kind == AudioCapture::Node::Application)
                    found = found || node.application.compare(player, Qt::CaseInsensitive) == 0;
                else if (node.available)
                    sources << (node.kind == AudioCapture::Node::Output ? "output:" : "input:") + node.name;
            }
            QVERIFY2(found || waited.elapsed() < 20000, "The application playing the tone never got on the list");
            if (!found)
                QTest::qWait(200);
        }
        QVERIFY2(sources.size() >= 5, "No output and input to hear the tone through");

        for (const QString &source : sources) {
            Analyzer analyzer;
            AudioCapture capture(&analyzer);
            capture.start(source);
            QElapsedTimer since;
            since.start();
            const auto silent = [&] { return analyzer.analyze(since.restart() / 1000.0).silent; };
            QTRY_VERIFY2_WITH_TIMEOUT(!silent(), qPrintable(source + " was not heard. " + capture.error()), 20000);
            QTRY_VERIFY2_WITH_TIMEOUT(silent(), qPrintable(source + " was not heard to stop"), 20000);
            QTRY_VERIFY2_WITH_TIMEOUT(!silent(), qPrintable(source + " was not heard again. " + capture.error()), 20000);
            QVERIFY2(capture.error().isEmpty(), qPrintable(capture.error()));
            qInfo().noquote() << "heard, heard to stop, and heard again:" << source;
        }
#else
        QSKIP("How Windows is listened to is only tried on Windows");
#endif
    }

    // The demo track is what scripts/demo.mjs of the website wrote: one whole
    // cycle of the beat, sixteen seconds of it. Played, it has to be heard,
    // beats and all, through the listening every other source has.
    // TRANCE_TEST_HEARS asks for that, as it plays out loud.
    void demoTrackIsHeard()
    {
        QCOMPARE(AudioCapture::demoTrack().size(), qsizetype(16 * AudioCapture::DemoRate * 2 * 2));
        QVERIFY(AudioCapture::isSource("demo"));
        if (!qEnvironmentVariableIsSet("TRANCE_TEST_HEARS"))
            QSKIP("Plays the demo track out loud: set TRANCE_TEST_HEARS");
        Analyzer analyzer;
        AudioCapture capture(&analyzer);
        capture.start("demo");
        QElapsedTimer since;
        since.start();
        // Looked at as often as a picture is drawn: a beat is a rise in the
        // bass, which a slower look can step over.
        const auto heard = [&] {
            QTest::qWait(16);
            return analyzer.analyze(since.restart() / 1000.0);
        };
        for (QElapsedTimer waited; heard().silent;) {
            if (!waited.isValid())
                waited.start();
            QVERIFY2(waited.elapsed() < 10000, qPrintable("The demo track was not heard. " + capture.error()));
        }
        const int before = analyzer.frame().beats;
        for (QElapsedTimer waited; heard().beats < before + 4;) {
            if (!waited.isValid())
                waited.start();
            QVERIFY2(waited.elapsed() < 10000, "The demo track's kicks were not heard");
        }
        QVERIFY2(capture.error().isEmpty(), qPrintable(capture.error()));
    }

    // When a player quits, nothing may arrive any more: an application's
    // stream is gone, and an output with nothing playing can go to sleep.
    // The analyzer holds on to the last sound it was given, so it has to be
    // told that it is quiet. pw-cat plays the demo track here and is
    // stopped in the middle of it.
    void aPlayerThatQuitsIsHeardToStop_data()
    {
        QTest::addColumn<QString>("source");
        QTest::newRow("everything") << "system";
        QTest::newRow("the application") << "app:pw-cat";
    }
    void aPlayerThatQuitsIsHeardToStop()
    {
#ifdef Q_OS_WIN
        QSKIP("pw-cat is PipeWire's; analyzerFallsSilentWhenNothingArrives covers what a player that quits leaves");
#else
        if (!qEnvironmentVariableIsSet("TRANCE_TEST_HEARS"))
            QSKIP("Plays the demo track out loud: set TRANCE_TEST_HEARS");
        QFETCH(QString, source);
        // The demo track as a WAV file, which pw-cat knows how to read.
        QTemporaryDir folder;
        QFile file(folder.filePath("demo.wav"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray track = AudioCapture::demoTrack();
        {
            QDataStream out(&file);
            out.setByteOrder(QDataStream::LittleEndian);
            out.writeRawData("RIFF", 4);
            out << quint32(36 + track.size());
            out.writeRawData("WAVEfmt ", 8);
            out << quint32(16) << quint16(1) << quint16(2) << quint32(AudioCapture::DemoRate)
                << quint32(AudioCapture::DemoRate * 4) << quint16(4) << quint16(16);
            out.writeRawData("data", 4);
            out << quint32(track.size());
            out.writeRawData(track.constData(), int(track.size()));
        }
        file.close();
        QProcess player;
        player.start("pw-cat", {"-p", file.fileName()});
        QVERIFY(player.waitForStarted());

        Analyzer analyzer;
        AudioCapture capture(&analyzer);
        capture.start(source);
        QElapsedTimer since;
        since.start();
        const auto silent = [&] { return analyzer.analyze(since.restart() / 1000.0).silent; };
        QTRY_VERIFY2_WITH_TIMEOUT(!silent(), qPrintable("pw-cat was not heard. " + capture.error()), 10000);
        QTest::qWait(1000);
        QVERIFY(!silent());

        player.kill();
        QVERIFY(player.waitForFinished());
        QElapsedTimer quit;
        quit.start();
        QTRY_VERIFY2_WITH_TIMEOUT(silent(), "It was not heard to stop", 3000);
        qInfo() << "heard to stop after" << quit.elapsed() << "ms";
#endif
    }

    // Titles on Windows come from its media controls. The test is the media
    // players itself: two of them, saying what they play as a browser does.
    // Trance has to take the track of one already playing when it starts,
    // follow it to the next, leave a paused player's title be, and stay with
    // the player it shows while that one plays, whatever another starts.
    // TRANCE_TEST_TITLES asks for it, since a real player playing at the same
    // time would be taken instead; GitHub's runner has none.
    void titlesFollowWhatWindowsSaysIsPlaying()
    {
#ifdef Q_OS_WIN
        if (!qEnvironmentVariableIsSet("TRANCE_TEST_TITLES"))
            QSKIP("Plays the media player to Windows, with no real one playing: set TRANCE_TEST_TITLES");
        const auto told = qScopeGuard([] {
            if (QTest::currentTestFailed())
                for (const QString &player : playersWindowsLists())
                    qInfo().noquote() << "player:" << player;
        });
        try {
            FakePlayer first(L"Trance.Tests.First");
            first.announce(L"One", L"Somebody");
            first.play(true);

            // A player already playing when Trance starts.
            NowPlaying nowPlaying;
            QSignalSpy changed(&nowPlaying, &NowPlaying::changed);
            QTRY_COMPARE_WITH_TIMEOUT(nowPlaying.title(), QString("One"), 10000);
            QCOMPARE(nowPlaying.artist(), QString("Somebody"));
            QCOMPARE(changed.count(), 1);

            // Its next track.
            first.announce(L" Two ", L"Somebody else");
            QTRY_COMPARE(nowPlaying.title(), QString("Two"));
            QCOMPARE(nowPlaying.artist(), QString("Somebody else"));

            // Paused, it keeps the title it had, whatever it moves on to...
            first.play(false);
            QTest::qWait(300);
            first.announce(L"Three", L"Somebody");
            QTest::qWait(1500);
            QCOMPARE(nowPlaying.title(), QString("Two"));
            // ...until it plays again.
            first.play(true);
            QTRY_COMPARE(nowPlaying.title(), QString("Three"));

            // Another player starting does not take over from the one shown.
            auto second = std::make_unique<FakePlayer>(L"Trance.Tests.Second");
            second->announce(L"Elsewhere", L"Nobody");
            second->play(true);
            QTest::qWait(1500);
            // Windows lists the two apart, by the ids they gave.
            const QStringList both = playersWindowsLists();
            for (const QString &player : both)
                qInfo().noquote() << "player:" << player;
            QCOMPARE(both.filter(QRegularExpression("^Trance\\.Tests\\.(First|Second): status 4,")).size(), 2);
            QCOMPARE(nowPlaying.title(), QString("Three"));
            // It does once the one shown is paused...
            first.play(false);
            QTRY_COMPARE(nowPlaying.title(), QString("Elsewhere"));
            // ...and is then the one stayed with.
            first.announce(L"Four", L"Somebody");
            first.play(true);
            QTest::qWait(1500);
            QCOMPARE(nowPlaying.title(), QString("Elsewhere"));
            // When it closes, the one still playing is taken.
            second.reset();
            QTRY_COMPARE(nowPlaying.title(), QString("Four"));
            QCOMPARE(changed.count(), 5);
        } catch (const winrt::hresult_error &error) {
            QFAIL(qPrintable("Windows said: " + fromWindows(error.message())));
        }
#else
        QSKIP("Windows' media controls are only asked on Windows");
#endif
    }

    // Shuffled, every preset is shown once before any comes round again,
    // and one shown at the end of a round is not back at the start of the
    // next: two showings are at least a quarter of the list apart.
    void shuffleShowsEveryPresetOnceARound()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        const int count = app.catalog().count();
        QVERIFY(count > 8);
        QStringList shown{app.editor().name()};
        for (int i = 1; i < 4 * count; ++i) {
            app.show().random();
            shown << app.editor().name();
        }
        for (int round = 0; round < 4; ++round) {
            const QStringList one = shown.mid(round * count, count);
            QCOMPARE(QSet<QString>(one.begin(), one.end()).size(), count);
        }
        int closest = int(shown.size());
        for (int i = 0; i < shown.size(); ++i)
            for (int j = i + 1; j < shown.size(); ++j)
                if (shown[j] == shown[i]) {
                    closest = qMin(closest, j - i);
                    break;
                }
        QVERIFY2(closest >= count / 4, qPrintable(QString("%1 of %2").arg(closest).arg(count)));
    }

    // A mash-up is none of the library's presets, so the rounds go on round
    // it as if it hadn't been shown: once each, a quarter of the list apart.
    void shuffleRoundsLeaveMashupsOut()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        const int count = app.catalog().count();
        QStringList shown{app.editor().name()};
        for (int i = 1; i < 3 * count; ++i) {
            if (i % 2)
                app.show().mashup();
            app.show().random();
            shown << app.editor().name();
        }
        for (int round = 0; round < 3; ++round) {
            const QStringList one = shown.mid(round * count, count);
            QCOMPARE(QSet<QString>(one.begin(), one.end()).size(), count);
        }
        for (int i = 0; i < shown.size(); ++i)
            for (int j = i + 1; j < shown.size(); ++j)
                if (shown[j] == shown[i]) {
                    QVERIFY2(j - i >= count / 4, qPrintable(QString("%1 at %2 and %3").arg(shown[i]).arg(i).arg(j)));
                    break;
                }
    }

    // Kept to a filter, the rounds are of the presets that match, and going
    // through them doesn't start the whole library's round over: once the
    // filter is let go of, what was shown before it is still left out.
    void shuffleRoundOutlastsAFilter()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        const QList<PresetInfo> &all = app.library().presets();
        const int count = int(all.size());
        QHash<QString, QStringList> families;
        for (const PresetInfo &preset : all)
            families[preset.family] << preset.name;
        QString family;
        for (auto it = families.constBegin(); it != families.constEnd(); ++it)
            if (!it.key().isEmpty() && it->size() >= 3 && it->size() <= count / 6 &&
                (family.isEmpty() || it->size() > families[family].size()))
                family = it.key();
        QVERIFY(!family.isEmpty());
        const QStringList matching = families[family];

        QStringList before{app.editor().name()};
        for (int i = 0; i < count / 2; ++i) {
            app.show().random();
            before << app.editor().name();
        }
        app.catalog().setFilterColor(family);
        app.catalog().setKeepToFilter(true);
        for (int i = 0; i < 2 * matching.size(); ++i) {
            app.show().random();
            QVERIFY(matching.contains(app.editor().name()));
        }
        app.catalog().setKeepToFilter(false);
        for (const QString &name : matching)
            before.removeAll(name);
        for (int i = 0; i < 12; ++i) {
            app.show().random();
            QVERIFY2(!before.contains(app.editor().name()), qPrintable(app.editor().name()));
        }
    }

    // What shows over the picture is the user's to ask for: nothing does
    // until they have, and what they choose is remembered.
    void showKeepsThePictureClearUnlessAsked()
    {
        QTemporaryDir dir;
        {
            App app(dir.path(), false);
            QVERIFY(!app.settings().showNames());
            QVERIFY(!app.settings().debug());
            app.settings().setShowNames(true);
            app.settings().setDebug(true);

            const QVariantMap stats = app.show().stats();
            QCOMPARE(stats.value("waiting").toString(), QString());
            QVERIFY(stats.value("nextIn").toDouble() > 0 && stats.value("nextIn").toDouble() <= app.settings().cycleSeconds());
            QVERIFY(stats.value("layers").toInt() > 0);
            QCOMPARE(stats.value("sampleRate").toInt(), 48000);
            app.settings().setLocked(true);
            QCOMPARE(app.show().stats().value("waiting").toString(), QString("held"));
            app.settings().setLocked(false);
            app.editor().setEditing(true);
            QCOMPARE(app.show().stats().value("waiting").toString(), QString("editing"));
            app.editor().setEditing(false);
            app.settings().setCycleSeconds(0);
            QCOMPARE(app.show().stats().value("waiting").toString(), QString("never"));

            // What is being listened to goes by its plain name until
            // PipeWire has said whether it is there.
            AudioInput &audio = app.audio();
            QCOMPARE(audio.sourceLabel(), QString("Everything that's playing"));
            app.settings().setSource("app:Spotify");
            QCOMPARE(audio.sourceLabel(), QString("Spotify"));
            app.settings().setSource("output:alsa_output.speaker");
            QCOMPARE(audio.sourceLabel(), QString("alsa_output.speaker"));
            // The window is told when that name may have changed.
            QSignalSpy relabelled(&audio, &AudioInput::sourcesChanged);
            app.settings().setSource("system");
            QCOMPARE(relabelled.count(), 1);
            const QMetaProperty label = audio.metaObject()->property(audio.metaObject()->indexOfProperty("sourceLabel"));
            QCOMPARE(label.notifySignal().name(), QByteArray("sourcesChanged"));
            QCOMPARE(label.read(&audio).toString(), QString("Everything that's playing"));
            app.settings().setSource("demo");
            QCOMPARE(audio.sourceLabel(), QString("Demo track"));

            // The levels are announced only while something is showing them.
            QSignalSpy levels(&audio, &AudioInput::levelsChanged);
            QTest::qWait(160);
            QCOMPARE(levels.count(), 0);
            audio.setMetering(true);
            QTRY_VERIFY(levels.count() > 0);
        }
        App again(dir.path(), false);
        QVERIFY(again.settings().showNames());
        QVERIFY(again.settings().debug());
        // The demo track was a try: the next start is on what's playing.
        QCOMPARE(again.settings().source(), QString("system"));

        // How dark the glass is: clear unless asked, kept, and held in range.
        QCOMPARE(again.settings().glassOpacity(), 0.0);
        again.settings().setGlassOpacity(0.35);
        again.settings().setGlassOpacity(7);
        QCOMPARE(again.settings().glassOpacity(), 1.0);
        again.settings().setGlassOpacity(0.35);
        App third(dir.path(), false);
        QCOMPARE(third.settings().glassOpacity(), 0.35);

        // Settings from before there were title styles: titles turned off
        // stay off.
        QTemporaryDir older;
        write(older.path() + "/settings.ini", "[General]\nshowTitles=false\n");
        QCOMPARE(App(older.path(), false).settings().titleStyle(), QString("off"));
    }

    // Each setting says it changed, and nothing else does: no one setting
    // asks everything that depends on any setting again. The few that set
    // off something more say that too, and only that.
    void eachSettingSaysOnlyItsOwnChange()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Settings &settings = app.settings();
        // What else changing each one is expected to say, besides its own.
        const QHash<QString, QStringList> alsoSaid{{"paletteOverride", {"Show::paletteChanged"}},
                                                   {"colorDrift", {"Show::paletteChanged"}},
                                                   {"source", {"AudioInput::sourcesChanged"}}};
        QList<std::pair<QString, QSignalSpy *>> spies;
        const auto watch = [&](QObject *object, const QString &owner) {
            const QMetaObject *meta = object->metaObject();
            for (int i = meta->methodOffset(); i < meta->methodCount(); ++i)
                if (meta->method(i).methodType() == QMetaMethod::Signal)
                    spies.append({owner + "::" + meta->method(i).name(), new QSignalSpy(object, meta->method(i))});
        };
        watch(&settings, "Settings");
        watch(&app, "App");
        watch(&app.show(), "Show");
        watch(&app.audio(), "AudioInput");
        const QMetaObject *meta = settings.metaObject();
        int checked = 0;
        for (int i = meta->propertyOffset(); i < meta->propertyCount(); ++i) {
            const QMetaProperty property = meta->property(i);
            const QVariant was = property.read(&settings);
            QVariant other;
            switch (was.typeId()) {
            case QMetaType::Bool: other = !was.toBool(); break;
            case QMetaType::Int: other = property.name() == QByteArray("maxLines") ? 2160 : was.toInt() + 7; break;
            case QMetaType::Double: other = was.toDouble() > 0.5 ? 0.4 : 0.6; break;
            default:
                other = QHash<QString, QString>{{"source", "microphone"}, {"transition", "wipe"},
                                                {"paletteOverride", "fire"}, {"titleStyle", "off"}}
                            .value(property.name());
            }
            for (auto &[name, spy] : spies)
                spy->clear();
            QVERIFY2(property.write(&settings, other), property.name());
            QStringList said;
            for (auto &[name, spy] : spies)
                if (!spy->isEmpty())
                    said << name;
            QStringList expected{"Settings::" + QString(property.name()) + "Changed"};
            expected += alsoSaid.value(property.name());
            said.sort();
            expected.sort();
            QCOMPARE(said, expected);
            ++checked;
        }
        QCOMPARE(checked, 18);
        // Nor does anything else make the settings speak: a favorite, say.
        for (auto &[name, spy] : spies)
            spy->clear();
        QVERIFY(app.catalog().toggleFavorite("Aurora"));
        for (auto &[name, spy] : spies)
            QVERIFY2(!name.startsWith("Settings::") || spy->isEmpty(), qPrintable(name));
        for (auto &[name, spy] : spies)
            delete spy;
    }

    // settings.ini as 0.3.5 left it reads the same: the same keys, the same
    // limits, and reading it writes nothing back.
    void settingsReadAsBefore()
    {
        QTemporaryDir dir;
        const QByteArray saved = "[General]\nblendSeconds=25\ncolorDrift=true\ncycleSeconds=-5\ndebug=true\n"
                                 "glass=true\nglassOpacity=1.7\nlastPreset=Wisteria\nlocked=true\nmashups=true\n"
                                 "maxLines=1800\npaletteOverride=no-such-palette\nquality=0.1\nsensitivity=9\n"
                                 "showNames=true\nshuffle=false\nsource=demo\ntitleStyle=sideways\n"
                                 "transition=no-such-transition\nvisitors=false\n";
        write(dir.path() + "/settings.ini", saved);
        {
            App app(dir.path(), false);
            const Settings &settings = app.settings();
            QCOMPARE(settings.blendSeconds(), 20.0);
            QVERIFY(settings.colorDrift());
            QCOMPARE(settings.cycleSeconds(), 0);
            QVERIFY(settings.debug());
            QVERIFY(settings.glass());
            QCOMPARE(settings.glassOpacity(), 1.0);
            QVERIFY(settings.locked());
            QVERIFY(settings.mashups());
            QCOMPARE(settings.maxLines(), 1440);
            QCOMPARE(settings.paletteOverride(), QString());
            QCOMPARE(settings.quality(), 0.25);
            QCOMPARE(settings.sensitivity(), 4.0);
            QVERIFY(settings.showNames());
            QVERIFY(!settings.shuffle());
            // The demo track is a try, not where Trance starts.
            QCOMPARE(settings.source(), QString("system"));
            QCOMPARE(settings.titleStyle(), QString("corner"));
            QCOMPARE(settings.transition(), QString("mixed"));
            QVERIFY(!settings.visitors());
            QCOMPARE(app.editor().name(), QString("Wisteria"));
        }
        QFile file(dir.path() + "/settings.ini");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), saved);
    }

    // What a setting's change sets off elsewhere still happens.
    void settingsReachWhatTheyDrive()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Settings &settings = app.settings();
        // The sensitivity reaches the analysis, the source the listening.
        settings.setSensitivity(2.5);
        QCOMPARE(app.audio().analyze().sensitivity, 2.5f);
        settings.setSource("microphone");
        QCOMPARE(app.audio().source(), QString("microphone"));
        // Locking, or a new pace, starts the time to the next change over.
        settings.setCycleSeconds(60);
        QTest::qWait(1100);
        QVERIFY(app.show().stats().value("nextIn").toDouble() < 59.5);
        settings.setLocked(true);
        QVERIFY(app.show().stats().value("nextIn").toDouble() > 59.5);
        QTest::qWait(1100);
        settings.setCycleSeconds(90);
        QVERIFY(app.show().stats().value("nextIn").toDouble() > 89.5);
    }

    // Every chip in the browser's filters has an icon drawn for it, and
    // says whether it is a kind of layer or a trait of the preset; the
    // lists' chips use the icons the preset rows already show.
    // The accent means one thing, on or chosen (see Ui.qml). Every use is
    // counted, so a new one is a choice someone makes, not a habit.
    void accentMeansOnlyOnOrChosen()
    {
        const QHash<QString, int> allowed{
            // A field's focus, and the colours of its selected text.
            {"CompactField.qml", 3}, {"CodeField.qml", 3},
            // The tab showing; the JSON box's focus and selected text.
            {"EditorPanel.qml", 4},
            // Material's own controls, for their checked and focused states.
            {"Main.qml", 1},
            // A ticked entry.
            {"Picker.qml", 1}, {"PopupMenu.qml", 1},
            // Chosen chips and their text, the preset showing (for a
            // mash-up, its second part's name too), and a star, skip or
            // list a preset is in.
            {"PresetBrowser.qml", 12},
            // A switch that is on.
            {"Toggle.qml", 2}};
        QHash<QString, int> found;
        QDirIterator files(TRANCE_ROOT "/src", {"*.qml"}, QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            if (const int uses = int(file.readAll().count("Theme.accent")))
                found.insert(QFileInfo(file).fileName(), uses);
        }
        for (auto it = found.cbegin(); it != found.cend(); ++it)
            QVERIFY2(allowed.value(it.key()) == it.value(),
                     qPrintable(QString("%1 uses the accent %2 times, where %3 are counted for on or chosen")
                                    .arg(it.key()).arg(it.value()).arg(allowed.value(it.key()))));
        for (auto it = allowed.cbegin(); it != allowed.cend(); ++it)
            QVERIFY2(found.contains(it.key()), qPrintable(it.key() + " no longer uses the accent: take it off the count"));
    }

    void everyFilterHasAnIcon()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        QFile file(":/qt/qml/Trance/Glyph.qml");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString glyphs = QString::fromUtf8(file.readAll());
        const auto drawn = [&](const QString &name) { return glyphs.contains("\"" + name + "\": \""); };

        // The preset's features, and Custom.
        const QVariantList features = app.catalog().featureList();
        QCOMPARE(features.size(), presets::featureNames().size() + 1);
        int traits = 0;
        for (const QVariant &item : features) {
            const QVariantMap feature = item.toMap();
            const QString name = feature.value("name").toString();
            QVERIFY2(drawn(feature.value("icon").toString()), qPrintable("No icon for the filter " + name));
            const bool layer = presets::layerTypes().contains(name);
            QCOMPARE(feature.value("kind").toString(), QString(layer ? "layer" : "trait"));
            traits += layer ? 0 : 1;
        }
        QCOMPARE(traits, 2); // Six ranges and Custom
        for (const char *name : {"star", "skip", "list", "person"})
            QVERIFY2(drawn(name), name);
    }

    // A star, a skip or a list changes the one row it is on, or takes it
    // out or puts it in when the rows are picked out by that list. Only a
    // new search, filter or library starts the rows over.
    void catalogChangesOneRow()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Catalog &catalog = app.catalog();
        PresetModel &rows = *catalog.presets();
        QCOMPARE(rows.rowCount(), catalog.count());
        const int aurora = catalog.library().indexOf("Aurora");
        QCOMPARE(rows.nameAt(aurora), QString("Aurora"));
        QCOMPARE(rows.nameAt(rows.rowCount()), QString());

        QSignalSpy reset(&rows, &QAbstractItemModel::modelReset), data(&rows, &QAbstractItemModel::dataChanged),
            removed(&rows, &QAbstractItemModel::rowsRemoved), inserted(&rows, &QAbstractItemModel::rowsInserted);
        QVERIFY(catalog.toggleFavorite("Aurora"));
        QCOMPARE(reset.size(), 0);
        QCOMPARE(data.size(), 1);
        QCOMPARE(data.first().at(0).toModelIndex().row(), aurora);
        QCOMPARE(data.first().at(1).toModelIndex().row(), aurora);
        QVERIFY(rows.data(rows.index(aurora), PresetModel::Favorite).toBool());
        QVERIFY(catalog.toggleInList(Catalog::skipped(), "Aurora"));
        QVERIFY(rows.data(rows.index(aurora), PresetModel::Skipped).toBool());
        QCOMPARE(rows.data(rows.index(aurora), PresetModel::Lists).toStringList(),
                 QStringList({Catalog::favorites(), Catalog::skipped()}));
        QCOMPARE(reset.size(), 0);

        // Picked out by Favorites, a star taken off is a row taken out, and
        // one put on a row put in, in its place.
        catalog.setFilterList(Catalog::favorites());
        QCOMPARE(reset.size(), 1);
        QCOMPARE(rows.rowCount(), 1);
        QVERIFY(catalog.toggleFavorite("Borehole"));
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(rows.rowCount(), 2);
        QCOMPARE(rows.nameAt(0), QString("Aurora"));
        QCOMPARE(rows.nameAt(1), QString("Borehole"));
        QVERIFY(catalog.toggleFavorite("Aurora"));
        QCOMPARE(removed.size(), 1);
        QCOMPARE(rows.rowCount(), 1);
        QCOMPARE(rows.nameAt(0), QString("Borehole"));
        QCOMPARE(catalog.matchCount(), 1);
        QCOMPARE(reset.size(), 1);

        // A delete starts the rows over before the library changes, so no
        // row ever stands for the library as it was.
        catalog.setFilterList({});
        QVERIFY(app.editor().newPreset("Zzz Last"));
        QVERIFY(app.editor().save());
        int countAtReset = -1;
        const auto watch = connect(&rows, &QAbstractItemModel::modelAboutToBeReset, this,
                                   [&] { countAtReset = catalog.count(); });
        const int before = catalog.count();
        QString error;
        QVERIFY(catalog.remove("Zzz Last", &error));
        disconnect(watch);
        QCOMPARE(countAtReset, before);
        QCOMPARE(rows.rowCount(), before - 1);

        // The search narrows the rows, not what the changes keep to.
        catalog.setSearch("  AUR ");
        QVERIFY(rows.rowCount() >= 1);
        for (int row = 0; row < rows.rowCount(); ++row)
            QVERIFY(rows.nameAt(row).contains("aur", Qt::CaseInsensitive));
        QCOMPARE(catalog.matchCount(), catalog.count());

        // And should anything change it behind the rows' back, a row past
        // the library's end gives nothing rather than reading past it.
        catalog.setSearch({});
        QVERIFY(app.editor().newPreset("Zzz Last"));
        QVERIFY(app.editor().save());
        const int last = rows.rowCount() - 1;
        QCOMPARE(rows.nameAt(last), QString("Zzz Last"));
        QVERIFY(catalog.library().remove("Zzz Last", &error));
        QCOMPARE(rows.nameAt(last), QString());
        QVERIFY(!rows.data(rows.index(last), PresetModel::Name).isValid());
        rows.refill();
        QCOMPARE(rows.rowCount(), last);
    }

    // Each of the Catalog's changes says so with its own signal, and only
    // what it changes: the bindings on the others aren't asked again.
    void eachCatalogChangeSaysOnlyItsOwn()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Catalog &catalog = app.catalog();
        const QStringList signalNames{"libraryChanged", "searchChanged", "filtersChanged", "matchCountChanged",
                                      "listsChanged", "colorFamiliesChanged"};
        std::map<QString, std::unique_ptr<QSignalSpy>> spies;
        for (const QString &name : signalNames)
            spies[name] = std::make_unique<QSignalSpy>(
                &catalog, QByteArray("2" + name.toLatin1() + "()").constData());
        const auto said = [&] {
            QStringList names;
            for (auto &[name, spy] : spies) {
                if (!spy->isEmpty())
                    names << name;
                spy->clear();
            }
            return names;
        };
        const std::vector<std::pair<std::function<void()>, QStringList>> changes{
            {[&] { catalog.setSearch("aur"); }, {"searchChanged"}},
            {[&] { catalog.setFilterColor("blue"); }, {"filtersChanged", "matchCountChanged"}},
            {[&] { catalog.setKeepToFilter(true); }, {"filtersChanged"}},
            {[&] { catalog.clearFilter(); }, {"filtersChanged", "matchCountChanged"}},
            {[&] { catalog.toggleFavorite("Aurora"); }, {"listsChanged"}},
            {[&] { catalog.newList("Late night"); }, {"listsChanged"}},
            {[&] { catalog.setFilterList("Late night"); }, {"filtersChanged", "matchCountChanged"}},
            {[&] { catalog.toggleInList("Late night", "Aurora"); }, {"listsChanged", "matchCountChanged"}},
            {[&] { catalog.renameList("Late night", "Late"); }, {"filtersChanged", "listsChanged"}},
            {[&] { catalog.deleteList("Late"); }, {"filtersChanged", "listsChanged", "matchCountChanged"}},
            // A preset more: with no filter, one more matches too.
            {[&] { QVERIFY(app.editor().newPreset("Mine")); QVERIFY(app.editor().save()); }, {"libraryChanged", "listsChanged", "matchCountChanged"}},
        };
        for (int i = 0; i < int(changes.size()); ++i) {
            changes[i].first();
            QStringList got = said(), wanted = changes[i].second;
            got.sort();
            wanted.sort();
            QVERIFY2(got == wanted, qPrintable(QString("change %1 said %2").arg(i).arg(got.join(", "))));
        }
    }

    // What the Show and the App show QML: what is on screen (a mash-up's
    // parts among it) and its colors, and the About screen. A property put back on either, or one gone
    // that wasn't meant to, fails it.
    void showAndAppShowQmlOnlyTheirOwn()
    {
        const auto names = [](const QMetaObject &meta) {
            QStringList list;
            for (int i = meta.propertyOffset(); i < meta.propertyCount(); ++i)
                list << meta.property(i).name();
            list.sort();
            return list;
        };
        QCOMPARE(names(Show::staticMetaObject), QStringList({"activePalette", "glassHeld", "mashupParts", "paletteColors"}));
        QCOMPARE(names(App::staticMetaObject), QStringList({"about"}));
    }

    // Who uses whom, one way only. The Show uses the others, the Editor
    // the Catalog, the Catalog neither; the renderer and the remote are
    // given the Show (and the settings and the editor), never the App,
    // which only main() knows. A file that includes what it shouldn't
    // fails it, so the arrows can't turn round unnoticed.
    void partsUseEachOtherOneWay()
    {
        const QDir src(TRANCE_ROOT "/src");
        QVERIFY(!src.exists("backend.h"));
        const QHash<QString, QStringList> mayNot{
            {"settings", {"catalog.h", "editor.h", "show.h", "app.h"}},
            {"library", {"catalog.h", "editor.h", "show.h", "app.h"}},
            {"rotation", {"catalog.h", "editor.h", "show.h", "app.h"}},
            {"catalog", {"editor.h", "show.h", "app.h"}},
            {"editor", {"show.h", "app.h"}},
            {"audioinput", {"settings.h", "show.h", "app.h"}},
            {"show", {"app.h"}},
            {"visualizeritem", {"app.h"}},
            {"remote", {"app.h"}},
        };
        int files = 0;
        for (const QFileInfo &file : src.entryInfoList({"*.h", "*.cpp"}, QDir::Files)) {
            QFile source(file.filePath());
            QVERIFY(source.open(QIODevice::ReadOnly));
            const QString text = QString::fromUtf8(source.readAll());
            const QString part = file.completeBaseName();
            QStringList forbidden = mayNot.value(part);
            // Only main() and the App itself know the App.
            if (part != "main" && part != "app")
                forbidden << "app.h";
            for (const QString &header : forbidden)
                QVERIFY2(!text.contains("#include \"" + header + "\""),
                         qPrintable(file.fileName() + " includes " + header));
            ++files;
        }
        QVERIFY(files > 20);
    }

    // B4: your copy of a built-in, deleted with the change-over at 0, makes
    // way for the built-in as another document, so nothing of your copy's
    // (its particles, the values it built up) carries over into it.
    void deletedCopyMakesWayForAnotherDocument()
    {
        QTemporaryDir dir;
        QString builtin;
        {
            App app(dir.path(), false);
            for (const PresetInfo &info : app.library().presets())
                if (info.builtin && info.features.contains("particles")) {
                    builtin = info.name;
                    break;
                }
        }
        QVERIFY(!builtin.isEmpty());
        App app(dir.path(), false);
        app.settings().setBlendSeconds(0);
        QVERIFY(app.show().select(builtin));
        app.editor().setParam("feedback.decay", 0.9);
        QVERIFY(app.editor().save());
        QVERIFY(app.editor().shadowsBuiltin());
        const quint64 copy = app.show().compiled().document;
        QVERIFY(app.editor().deletePreset(builtin));
        QCOMPARE(app.editor().name(), builtin);
        QVERIFY(!app.editor().yours());
        QVERIFY(app.show().compiled().document != copy);
        QVERIFY(!app.show().compiled().sameDocument(CompiledPreset()));
    }

    // Each of the Show's changes says so once, and the rest of the time,
    // when nothing changes, it says nothing.
    void eachShowChangeSaysOnlyItsOwn()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Show &show = app.show();
        std::map<QString, std::unique_ptr<QSignalSpy>> spies;
        for (QObject *object : std::initializer_list<QObject *>{&show, &app, &app.settings(), &app.catalog()}) {
            const QMetaObject *meta = object->metaObject();
            for (int i = meta->methodOffset(); i < meta->methodCount(); ++i)
                if (meta->method(i).methodType() == QMetaMethod::Signal)
                    spies[QString(meta->className()) + "::" + meta->method(i).name()] =
                        std::make_unique<QSignalSpy>(object, meta->method(i));
        }
        const auto said = [&] {
            QStringList names;
            for (auto &[name, spy] : spies) {
                if (!spy->isEmpty())
                    names << name;
                spy->clear();
            }
            names.sort();
            return names;
        };
        said();
        QTest::qWait(300);
        QCOMPARE(said(), QStringList());
        const std::vector<std::tuple<const char *, std::function<void()>, QStringList>> changes{
            {"another preset", [&] { QVERIFY(show.select("Borehole")); }, {"Show::paletteChanged"}},
            {"a palette picked", [&] { app.settings().setPaletteOverride("fire"); },
             {"Settings::paletteOverrideChanged", "Show::paletteChanged"}},
            {"the title", [&] { show.setTrack("A Track", "Someone"); }, {}},
            {"a star by H", [&] { QVERIFY(show.toggleFavorite()); }, {"App::notice", "Catalog::listsChanged", "Show::notice"}},
        };
        for (const auto &[what, change, expected] : changes) {
            change();
            QStringList wanted = expected;
            wanted.sort();
            const QStringList got = said();
            QVERIFY2(got == wanted, qPrintable(QString("%1 said %2").arg(what, got.join(", "))));
        }
        QCOMPARE(show.titleRevision() > 0, true);
    }

    // Each change to the document says so once, as an edit or as another
    // preset, and nothing from the catalog or the settings; a star says
    // nothing from the editor.
    void eachDocumentChangeSaysOnlyItsOwn()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Editor &editor = app.editor();
        std::map<QString, std::unique_ptr<QSignalSpy>> spies;
        for (QObject *object : std::initializer_list<QObject *>{&editor, &app.catalog(), &app.settings()}) {
            const QMetaObject *meta = object->metaObject();
            for (int i = meta->methodOffset(); i < meta->methodCount(); ++i)
                if (meta->method(i).methodType() == QMetaMethod::Signal)
                    spies[QString(meta->className()) + "::" + meta->method(i).name()] =
                        std::make_unique<QSignalSpy>(object, meta->method(i));
        }
        const auto said = [&] {
            QStringList names;
            for (auto &[name, spy] : spies) {
                if (!spy->isEmpty())
                    names << name;
                spy->clear();
            }
            names.sort();
            return names;
        };
        QSignalSpy kinds(&editor, &Editor::documentChanged);
        const std::vector<std::tuple<const char *, std::function<void()>, QStringList>> changes{
            {"a slider", [&] { editor.setParam("feedback.zoom", 1.07); }, {"Editor::documentChanged", "Editor::problemsChanged", "Editor::revisionChanged"}},
            {"a layer", [&] { editor.addLayer("bars"); }, {"Editor::documentChanged", "Editor::layersChanged", "Editor::problemsChanged", "Editor::revisionChanged"}},
            // Not the list of layers: that would rebuild every card, and take
            // the keyboard from a code box in another.
            {"a layer off", [&] { editor.setParam("layers.0.enabled", false); }, {"Editor::documentChanged", "Editor::problemsChanged", "Editor::revisionChanged"}},
            {"an undo", [&] { editor.undo(); }, {"Editor::documentChanged", "Editor::layersChanged", "Editor::problemsChanged", "Editor::revisionChanged"}},
            {"editing", [&] { editor.setEditing(true); }, {"Editor::editingChanged"}},
            {"a star", [&] { app.catalog().toggleFavorite("Borehole"); }, {"Catalog::listsChanged"}},
            {"another preset", [&] { QVERIFY(app.show().select("Borehole")); },
             {"Editor::documentChanged", "Editor::layersChanged", "Editor::nameChanged", "Editor::problemsChanged",
              "Editor::revisionChanged", "Editor::yoursChanged"}},
        };
        said();
        kinds.clear();
        QList<Editor::Kind> expectedKinds{Editor::Edited, Editor::Edited, Editor::Edited, Editor::Edited, Editor::Replaced};
        for (const auto &[what, change, expected] : changes) {
            change();
            QStringList wanted = expected;
            wanted.sort();
            const QStringList got = said();
            QVERIFY2(got == wanted, qPrintable(QString("%1 said %2").arg(what, got.join(", "))));
        }
        QCOMPARE(kinds.size(), expectedKinds.size());
        for (int i = 0; i < kinds.size(); ++i)
            QCOMPARE(kinds[i].first().value<Editor::Kind>(), expectedKinds[i]);
    }

    // The editor's rows each hold one of the Editor's fields, which says
    // only what changed: a slider tick moves its own row, and the marks of
    // its layer and section, and nothing else.
    void fieldsSayOnlyWhatChanged()
    {
        QTemporaryDir dir;
        Theme theme(dir.path(), nullptr, dir.path());
        App app(dir.path(), false);
        app.setTheme(&theme);
        Editor &editor = app.editor();
        QVERIFY(editor.newPreset("Two"));
        editor.addLayer("wave");
        editor.addLayer("bars");
        editor.setParam("layers.0.color", "#ff0000");
        editor.setParam("layers.1.color", "#00ff00");
        QVERIFY(editor.save());

        EditorField *zoom = editor.field("feedback.zoom"), *decay = editor.field("feedback.decay");
        EditorField *feedback = editor.field("feedback"), *first = editor.field("layers.0.color");
        EditorField *layer = editor.field("layers.0");
        QCOMPARE(editor.field("feedback.zoom"), zoom);
        QCOMPARE(first->value().toString(), QString("#ff0000"));
        QVERIFY(!zoom->edited() && !feedback->edited());
        const auto spy = [](EditorField *field) {
            return std::array<std::unique_ptr<QSignalSpy>, 4>{
                std::make_unique<QSignalSpy>(field, &EditorField::valueChanged),
                std::make_unique<QSignalSpy>(field, &EditorField::setChanged),
                std::make_unique<QSignalSpy>(field, &EditorField::editedChanged),
                std::make_unique<QSignalSpy>(field, &EditorField::problemChanged)};
        };
        const auto counts = [](const std::array<std::unique_ptr<QSignalSpy>, 4> &spies) {
            QList<int> list;
            for (const auto &one : spies) {
                list << int(one->size());
                one->clear();
            }
            return list;
        };
        auto zoomSpies = spy(zoom), decaySpies = spy(decay), feedbackSpies = spy(feedback), firstSpies = spy(first);
        // A tick: its value, that it differs from the save, and that it is
        // set, if the preset left it to its default before.
        const int wasSet = zoom->isSet() ? 0 : 1;
        editor.setParam("feedback.zoom", 1.07);
        QCOMPARE(counts(zoomSpies), QList<int>({1, wasSet, 1, 0}));
        QCOMPARE(counts(feedbackSpies), QList<int>({0, 0, 1, 0}));
        QCOMPARE(counts(decaySpies), QList<int>({0, 0, 0, 0}));
        QCOMPARE(counts(firstSpies), QList<int>({0, 0, 0, 0}));
        // The next tick of the drag: only the value.
        editor.setParam("feedback.zoom", 1.08);
        QCOMPARE(counts(zoomSpies), QList<int>({1, 0, 0, 0}));
        QCOMPARE(counts(feedbackSpies), QList<int>({0, 0, 0, 0}));
        QCOMPARE(zoom->value().toDouble(), 1.08);
        // A mistake, then fixed: the problem comes and goes, on that row.
        editor.setParam("feedback.zoom", "1 +");
        QVERIFY(!zoom->problem().isEmpty());
        QCOMPARE(counts(decaySpies), QList<int>({0, 0, 0, 0}));
        editor.setParam("feedback.zoom", 1.08);
        QVERIFY(zoom->problem().isEmpty());
        counts(zoomSpies);
        // A layer's setting marks its layer.
        editor.setParam("layers.0.color", "#0000ff");
        QVERIFY(layer->edited());
        QVERIFY(!editor.field("layers.1")->edited());
        // Undone, each shows the document as it was, and what didn't
        // change says nothing.
        editor.undo();
        QCOMPARE(first->value().toString(), QString("#ff0000"));
        QCOMPARE(counts(decaySpies), QList<int>({0, 0, 0, 0}));
        // Layers renumber: the second layer's color is the first's now.
        editor.removeLayer(0);
        QCOMPARE(first->value().toString(), QString("#00ff00"));
        // Another preset: every field shows it.
        QVERIFY(app.show().select("Aurora"));
        QVERIFY(!zoom->edited());
        QCOMPARE(zoom->value(), editor.param("feedback.zoom"));
        // The desktop's colors change the previews, not the values.
        counts(zoomSpies);
        QSignalSpy themes(&editor, &Editor::themeRevisionChanged);
        emit theme.changed();
        QCOMPARE(themes.size(), 1);
        QCOMPARE(counts(zoomSpies), QList<int>({0, 0, 0, 0}));
    }

    // A field handed to QML stays the Editor's: a garbage collection leaves
    // it, and the next ask gets the same one.
    void fieldsOutliveGarbageCollection()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Editor::setShared(&app.editor());
        QPointer<EditorField> zoom;
        {
            QQmlEngine engine;
            QQmlComponent component(&engine);
            component.setData("import QtQml\nimport Trance\nQtObject { property QtObject held: Editor.field('feedback.zoom') }",
                              QUrl());
            std::unique_ptr<QObject> object(component.create());
            QVERIFY2(object, qPrintable(component.errorString()));
            zoom = qobject_cast<EditorField *>(object->property("held").value<QObject *>());
            QVERIFY(zoom);
            object.reset();
            engine.collectGarbage();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        QVERIFY(zoom);
        QCOMPARE(app.editor().field("feedback.zoom"), zoom.data());
        Editor::setShared(nullptr);
    }

    // The editor's document numbers, which tell the renderer what carries
    // over: one each preset opened, kept through edits and a rename.
    void editsKeepTheirDocument()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Editor &editor = app.editor();
        QVERIFY(app.show().select("Aurora"));
        const quint64 aurora = editor.compiled().document;
        QVERIFY(aurora != 0);
        editor.setParam("feedback.zoom", 1.07);
        editor.setParam("name", "Aurora Mine");
        QCOMPARE(editor.compiled().document, aurora);
        QVERIFY(editor.compiled().sameDocument(editor.compiled()));
        QVERIFY(app.show().select("Borehole"));
        QVERIFY(editor.compiled().document != aurora);
        // Two mash-ups of one pair share a name, never a document.
        CompiledPreset a, b;
        a.name = b.name = "One × Two";
        QVERIFY(!a.sameDocument(b));
    }

    // A file of yours that doesn't parse opens as its text, to be fixed:
    // the picture stays as it was, the changes wait once it is typed into,
    // it can't be saved broken, and fixed, it is a preset again.
    void brokenFileOpensAsText()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/presets");
        const QString path = dir.path() + "/presets/cracked.json";
        write(path, "{ \"name\": \"Cracked\", ");
        App app(dir.path(), false);
        Editor &editor = app.editor();
        QSignalSpy notices(&app, &App::notice);
        QVERIFY(app.show().select("Aurora"));
        const int drawn = editor.compiledRevision();
        QVERIFY(app.show().select("cracked"));
        QCOMPARE(editor.name(), QString("cracked"));
        QVERIFY(editor.broken());
        QCOMPARE(editor.compiledRevision(), drawn);
        QCOMPARE(editor.presetText(), QString("{ \"name\": \"Cracked\", "));
        QVERIFY(!editor.problemAt("json").isEmpty());
        QVERIFY(notices.last().first().toString().contains("mistake"));
        QVERIFY(!editor.dirty());
        QVERIFY(!editor.setPresetText("{ \"name\": \"Cracked\", \"layers\": "));
        QVERIFY(editor.dirty());
        QCOMPARE(app.show().stats().value("waiting").toString(), QString("unsaved"));
        QVERIFY(!editor.save());
        QVERIFY(notices.last().first().toString().contains("Fix the mistake"));
        QCOMPARE(QString::fromUtf8(Library::readFile(path, nullptr).isEmpty() ? "broken" : "fixed"), QString("broken"));

        QVERIFY(editor.setPresetText("{ \"name\": \"Cracked\", \"layers\": [ { \"type\": \"wave\" } ] }"));
        QVERIFY(!editor.broken());
        QVERIFY(editor.compiledRevision() > drawn);
        QVERIFY(editor.dirty());
        QVERIFY(editor.save());
        QCOMPARE(Library::readFile(path, nullptr).value("name").toString(), QString("Cracked"));
        QCOMPARE(app.library().indexOf("cracked"), app.library().indexOf("Cracked"));
        QVERIFY(!app.library().presets()[app.library().indexOf("Cracked")].broken);
        QCOMPARE(QDir(dir.path() + "/presets").entryList({"*.json"}).size(), 1);
    }

    // Saved under a new name, a preset is the one the next start opens on.
    void renamedIsWhatOpensNextTime()
    {
        QTemporaryDir dir;
        {
            App app(dir.path(), false);
            QVERIFY(app.editor().newPreset("Mine"));
            QVERIFY(app.editor().save());
            app.editor().setParam("name", "Mine Renamed");
            QVERIFY(app.editor().save());
        }
        App again(dir.path(), false);
        QCOMPARE(again.editor().name(), QString("Mine Renamed"));
    }

    // A palette picked while the colors drift shows, and the drift goes on
    // from it. (The first drift comes 12 seconds after drifting is turned on.)
    void pickedPaletteShowsWhileDrifting()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        Settings &settings = app.settings();
        QSignalSpy changes(&app.show(), &Show::paletteChanged);
        settings.setColorDrift(true);
        // Its first step, which may land on each preset's own colors: no name.
        QTRY_COMPARE_WITH_TIMEOUT(changes.size(), 2, 15000);
        const QString drifted = app.show().effectivePalette();
        const QString picked = drifted == "fire" ? "ocean" : "fire";
        settings.setPaletteOverride(picked);
        QCOMPARE(app.show().effectivePalette(), picked);
        // Each preset's own colors, until the drift moves on again.
        settings.setPaletteOverride({});
        QCOMPARE(app.show().effectivePalette(), QString());
    }

    // `trance wallpaper` and `trance screensaver` show what the window is set
    // to, and change nothing of it: they run on a copy of its folder.
    void desktopRunsOnACopy()
    {
        QTemporaryDir folder;
        const QString from = folder.filePath("trance"), to = folder.filePath("run/trance-wallpaper");
        const auto write = [](const QString &path, const QByteArray &text) {
            QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text);
        };
        write(from + "/settings.ini", "[General]\nlastPreset=Aurora\nglass=true\nsource=demo\ncycleSeconds=45\n");
        write(from + "/lists.json", "{}");
        write(from + "/presets/mine.json", "{\"name\": \"Mine\"}");
        const auto contents = [&] {
            QMap<QString, QByteArray> all;
            QDirIterator files(from, QDir::Files, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                QFile file(files.next());
                if (file.open(QIODevice::ReadOnly))
                    all.insert(file.fileName(), file.readAll());
            }
            return all;
        };
        const auto before = contents();
        QCOMPARE(before.size(), 3);

        // What an earlier run left is gone.
        write(to + "/presets/old.json", "{}");
        QVERIFY(desktop::copyConfig(from, to, false));
        QVERIFY(!QFile::exists(to + "/presets/old.json"));
        QVERIFY(QFile::exists(to + "/presets/mine.json"));
        {
            App trance(to, false);
            QCOMPARE(trance.settings().cycleSeconds(), 45);
            // The window's glass is not the wallpaper's, and the demo track
            // would play out loud.
            QVERIFY(!trance.settings().glass());
            QCOMPARE(trance.settings().source(), QString("system"));
            QCOMPARE(trance.editor().name(), QString("Aurora"));
            // A show that goes on, and everything it keeps.
            trance.show().random();
            QVERIFY(trance.editor().name() != "Aurora");
            trance.show().toggleFavorite();
            trance.settings().setLocked(true);
            trance.settings().setCycleSeconds(10);
        }
        QCOMPARE(contents(), before);
        QVERIFY(desktop::copyConfig(from, to, true));
        QVERIFY(QSettings(to + "/settings.ini", QSettings::IniFormat).value("glass").toBool());
        // Before the window was ever opened there is nothing to copy.
        QVERIFY(desktop::copyConfig(folder.filePath("none"), to, false));
    }

    void screensaverSeesSomebodyComeBack()
    {
        desktop::Dismissal dismissal;
        QSignalSpy dismissed(&dismissal, &desktop::Dismissal::dismissed);
        QObject window, other;
        const auto moved = [&](QObject *to, double x, double y) {
            QMouseEvent event(QEvent::MouseMove, QPointF(x, y), QPointF(x, y), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            dismissal.eventFilter(to, &event);
            const int count = int(dismissed.count());
            dismissed.clear();
            return count;
        };
        // Coming up under the pointer is no movement, nor is a nudge, on
        // each screen; what adds up to more is.
        QCOMPARE(moved(&window, 500, 400), 0);
        QCOMPARE(moved(&window, 504, 403), 0);
        QCOMPARE(moved(&other, 10, 10), 0);
        QCOMPARE(moved(&window, 508, 406), 1);

        const auto sent = [&](QEvent &&event) {
            dismissal.eventFilter(&window, &event);
            const int count = int(dismissed.count());
            dismissed.clear();
            return count;
        };
        QCOMPARE(sent(QKeyEvent(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier)), 1);
        QCOMPARE(sent(QKeyEvent(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "a")), 1);
        // The key it was started with, still held or let go.
        QCOMPARE(sent(QKeyEvent(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "a", true)), 0);
        QCOMPARE(sent(QKeyEvent(QEvent::KeyRelease, Qt::Key_A, Qt::NoModifier)), 0);
        QCOMPARE(sent(QMouseEvent(QEvent::MouseButtonPress, QPointF(), QPointF(), Qt::LeftButton, Qt::LeftButton,
                                  Qt::NoModifier)), 1);
        QCOMPARE(sent(QWheelEvent(QPointF(), QPointF(), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                                  Qt::NoScrollPhase, false)), 1);
        QCOMPARE(sent(QTouchEvent(QEvent::TouchBegin)), 1);
        QCOMPARE(sent(QEvent(QEvent::Expose)), 0);
    }

    // Neither is an ordinary window in a compositor without a layer shell,
    // nor here, where there is no compositor.
    void desktopCommandsSayWhyTheyCant()
    {
        QString error;
        QVERIFY(desktop::Session::isCommand("wallpaper") && desktop::Session::isCommand("screensaver"));
        QVERIFY(!desktop::Session::isCommand("Neon Tunnel"));
        desktop::Session session;
        QVERIFY(!session.begin({"wallpaper"}, &error));
        QVERIFY2(error.startsWith("trance wallpaper needs") || error.startsWith("This Trance was built without"),
                 qPrintable(error));
        QVERIFY(!session.begin({"screensaver", "--glass"}, &error));
        QVERIFY2(error.startsWith("Unknown option --glass"), qPrintable(error));
    }

    // What starts the wallpaper hides and shows it with a word a line on its
    // input, which can come in pieces or run on, and which ends one day.
    void wallpaperHearsHideAndShow()
    {
#ifdef Q_OS_WIN
        QSKIP("There is no wallpaper on Windows");
#else
        int ends[2];
        QVERIFY(::pipe(ends) == 0);
        const auto say = [&](const QByteArray &text) { return ::write(ends[1], text.constData(), size_t(text.size())) == text.size(); };
        auto orders = std::make_unique<desktop::Orders>(ends[0]);
        QSignalSpy hidden(orders.get(), &desktop::Orders::hidden);
        // What it has said since last asked, once that many words are in.
        const auto heard = [&](int count) {
            if (!QTest::qWaitFor([&] { return hidden.count() >= count; }, 2000))
                return QList<bool>{};
            QTest::qWait(20);
            QList<bool> words;
            for (const QList<QVariant> &call : std::as_const(hidden))
                words.append(call.at(0).toBool());
            hidden.clear();
            return words;
        };
        QVERIFY(say("hide\n"));
        QCOMPARE(heard(1), QList<bool>{true});
        // Half a word is waited out, and the rest heard with what follows.
        QVERIFY(say("sh"));
        QTest::qWait(50);
        QCOMPARE(hidden.count(), 0);
        QVERIFY(say("ow\nwave\n  hide \r\nshow\n"));
        QCOMPARE(heard(3), (QList<bool>{false, true, false}));
        // A line that runs on is no word, nor is its end.
        QVERIFY(say(QByteArray(300, 'x') + "hide\nshow\n"));
        QCOMPARE(heard(1), QList<bool>{false});
        QVERIFY(orders->listening());
        // The end: nothing more, and nothing read again and again.
        ::close(ends[1]);
        QTRY_VERIFY(!orders->listening());
        QCOMPARE(hidden.count(), 0);
        orders.reset();
        ::close(ends[0]);
#endif
    }

    // `trance next` and friends, as the window hears them. The command waits
    // for its answer, so it is given a thread of its own to wait on.
    void remoteSteersTheWindow()
    {
        QTemporaryDir dir;
        App app(dir.path(), false);
        const QString name = dir.filePath("remote.sock");
        const auto ask = [&](const QString &request) {
            QString answer;
            std::atomic<bool> done{false};
            std::thread asking([&] {
                if (remote::send(request, &answer, name, 1000) != remote::Sent::Answered)
                    answer = "nobody";
                done = true;
            });
            while (!done)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            asking.join();
            return answer;
        };
        // State, as one line of JSON after "ok ".
        const auto state = [&] {
            const QString answer = ask("State");
            if (!answer.startsWith("ok "))
                return QJsonObject{{"answer", answer}};
            return QJsonDocument::fromJson(answer.mid(3).toUtf8()).object();
        };
        QCOMPARE(ask("Current"), QString("nobody"));

        // What a window that crashed left in the way doesn't keep this one out.
        write(name, "left behind");
        auto server = std::make_unique<remote::Server>(app.show(), app.settings(), app.editor(), nullptr, name);
        QVERIFY(server->isListening());
        QCOMPARE(ask("Current"), "ok " + app.editor().name());
        QCOMPARE(ask("Select Whitecaps"), QString("ok"));
        QCOMPARE(app.editor().name(), QString("Whitecaps"));
        QCOMPARE(ask("Select Nothing By This Name"), QString("no"));
        QCOMPARE(app.editor().name(), QString("Whitecaps"));
        // One that is listed but can't be shown says so (B16, audit 2), and
        // isn't the one the next start opens on.
        QJsonObject cracked = Library::readFile(":/presets/aurora.json", nullptr);
        cracked["name"] = "Cracked";
        QJsonObject feedback = cracked.value("feedback").toObject();
        feedback["zoom"] = "1 + basss";
        cracked["feedback"] = feedback;
        QDir().mkpath(dir.filePath("presets"));
        write(dir.filePath("presets/cracked.json"), QJsonDocument(cracked).toJson());
        QCOMPARE(ask("Select Cracked"), QString("broken"));
        QCOMPARE(app.settings().file().value("lastPreset").toString(), QString("Whitecaps"));
        QVERIFY(app.show().select("Whitecaps"));
        const bool locked = app.settings().locked();
        QCOMPARE(state(), (QJsonObject{{"preset", "Whitecaps"}, {"source", app.settings().source()},
                                       {"locked", locked}}));
        QCOMPARE(ask("ToggleLock"), QString("ok"));
        QCOMPARE(app.settings().locked(), !locked);
        QCOMPARE(state().value("locked").toBool(), !locked);
        QCOMPARE(ask("ToggleLock"), QString("ok"));
        QCOMPARE(state().value("locked").toBool(), locked);
        QCOMPARE(ask("Next"), QString("ok"));
        // Unsaved changes are not thrown away from a key binding: the preset
        // stays, edits and all, and the command is told why.
        const QString editing = app.editor().name();
        app.editor().setParam("feedback.zoom", "1.05");
        QVERIFY(app.editor().dirty());
        for (const QString &change : QStringList{"Next", "Previous", "Random", "Select Whitecaps", "Mashup"})
            QCOMPARE(ask(change), QString("unsaved"));
        QCOMPARE(app.editor().name(), editing);
        QVERIFY(app.editor().dirty());
        QCOMPARE(ask("Current"), "ok " + editing);
        app.editor().revert();
        QCOMPARE(ask("Next"), QString("ok"));
        // An application goes by its name alone; anything else by its id.
        QCOMPARE(ask("Source Spotify"), QString("ok"));
        QCOMPARE(app.settings().source(), QString("app:Spotify"));
        QCOMPARE(state().value("source").toString(), QString("app:Spotify"));
        QCOMPARE(ask("Source microphone"), QString("ok"));
        QCOMPARE(app.settings().source(), QString("microphone"));
        QCOMPARE(state().value("source").toString(), QString("microphone"));
        QCOMPARE(state().value("preset").toString(), app.editor().name());
        // A name with a space and quotes in it stays one line, and comes back whole.
        QJsonObject quoted = Library::readFile(":/presets/aurora.json", nullptr);
        quoted["name"] = "Say \"Hi\" Now";
        write(dir.filePath("presets/quoted.json"), QJsonDocument(quoted).toJson());
        QCOMPARE(ask("Select Say \"Hi\" Now"), QString("ok"));
        QVERIFY(!ask("State").contains('\n'));
        QCOMPARE(state().value("preset").toString(), QString("Say \"Hi\" Now"));
        QCOMPARE(ask("Source"), QString("no"));
        // A word it doesn't know is told apart from one that failed, so a
        // newer command can say the window is older than it.
        QCOMPARE(ask("Dance"), QString("unknown"));
        QCoreApplication::setApplicationVersion("9.9.9");
        QCOMPARE(ask("Version"), QString("ok 9.9.9"));
        QCoreApplication::setApplicationVersion(QString());
        // Quit answers first and then goes; not with unsaved changes.
        int quits = 0;
        server->setQuit([&] { ++quits; });
        app.editor().setParam("feedback.zoom", "1.05");
        QCOMPARE(ask("Quit"), QString("unsaved"));
        QCoreApplication::processEvents();
        QCOMPARE(quits, 0);
        app.editor().revert();
        QCOMPARE(ask("Quit"), QString("ok"));
        QTRY_COMPARE(quits, 1);

        // A request longer than any word and its argument, with no end to
        // its line, is let go rather than kept in memory.
        QLocalSocket flood;
        flood.connectToServer(name);
        QVERIFY(flood.waitForConnected(1000));
        flood.write(QByteArray(64 * 1024, 'x'));
        QTRY_COMPARE(flood.state(), QLocalSocket::UnconnectedState);

        // The first window keeps the place; one opened beside it is left
        // out, and takes it once the first has gone.
        remote::Server second(app.show(), app.settings(), app.editor(), nullptr, name);
        QVERIFY(!second.isListening());
        QCOMPARE(ask("Current"), "ok " + app.editor().name());
        server.reset();
        QTRY_VERIFY_WITH_TIMEOUT(second.isListening(), 5000);
        QCOMPARE(ask("Current"), "ok " + app.editor().name());
    }

    // trance quit and trance version as a script sees them: against no
    // window, this version's window, and one from before 0.4.3, which
    // answers "no" to every word it doesn't know. The place the window
    // listens is the test's own, so a Trance that is open here is left alone.
    void cliTalksToTheWindow()
    {
        QTemporaryDir dir;
        const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR"), user = qgetenv("USERNAME");
        qputenv("XDG_RUNTIME_DIR", dir.path().toUtf8());
        qputenv("USERNAME", QFileInfo(dir.path()).fileName().toUtf8());
        QVERIFY(remote::defaultName().contains(QFileInfo(dir.path()).fileName()));
        // The command waits for its answer, so it runs on a thread of its
        // own while this one answers.
        const auto run = [](const QStringList &arguments, int *code) {
            QByteArray out;
            std::atomic<bool> done{false};
            std::thread running([&] {
                out = printed(arguments, code);
                done = true;
            });
            while (!done)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            running.join();
            return QString::fromUtf8(out).trimmed();
        };
        int code = -1;
        QCoreApplication::setApplicationVersion("9.9.9");

        // No window: quitting has nothing to do, and that's not a failure.
        QCOMPARE(run({"trance", "quit"}, &code), QString("Trance isn't running."));
        QCOMPARE(code, 0);
        QCOMPARE(run({"trance", "version"}, &code), QString("trance 9.9.9, window not running"));
        // What it can do comes as words, the same with a window or without;
        // what this one was built with decides the wallpaper's.
        const auto versionJson = [&] {
            QJsonObject object = QJsonDocument::fromJson(run({"trance", "version", "--json"}, &code).toUtf8()).object();
            const QJsonArray can = object.take("capabilities").toArray();
            QStringList words;
            for (const QJsonValue &word : can)
                words.append(word.toString());
            for (const QString &word : words)
                if (!QStringList{"lists", "wallpaper", "wallpaper-hide", "screensaver"}.contains(word))
                    object.insert("unknown capability", word);
            if (words.contains("wallpaper") != words.contains("wallpaper-hide") || !words.contains("lists"))
                object.insert("capabilities", can);
            return object;
        };
        QCOMPARE(versionJson(), (QJsonObject{{"version", "9.9.9"}, {"running", false}, {"window", ""}}));
        QCOMPARE(code, 0);
        QCOMPARE(run({"trance", "current", "--json"}, &code), QString());
        QCOMPARE(code, 1);

        {
            App app(dir.filePath("config"), false);
            remote::Server server(app.show(), app.settings(), app.editor());
            QVERIFY(server.isListening());
            int quits = 0;
            server.setQuit([&] { ++quits; });
            QCOMPARE(run({"trance", "version"}, &code), QString("trance 9.9.9, window 9.9.9"));
            QCOMPARE(versionJson(), (QJsonObject{{"version", "9.9.9"}, {"running", true}, {"window", "9.9.9"}}));
            // current as it always was, and with --json the three things a bar shows.
            QCOMPARE(run({"trance", "current"}, &code), app.editor().name());
            QCOMPARE(code, 0);
            const QString printedState = run({"trance", "current", "--json"}, &code);
            QCOMPARE(code, 0);
            QCOMPARE(QJsonDocument::fromJson(printedState.toUtf8()).object(),
                     (QJsonObject{{"preset", app.editor().name()}, {"source", app.settings().source()},
                                  {"locked", app.settings().locked()}}));
            QVERIFY(printedState.contains('\n'));
            app.editor().setParam("feedback.zoom", "1.05");
            run({"trance", "quit"}, &code);
            QCOMPARE(code, 1);
            app.editor().revert();
            run({"trance", "quit"}, &code);
            QCOMPARE(code, 0);
            QTRY_COMPARE(quits, 1);
        }

        {
            // A 0.4.2 window, as far as the command can tell.
            QLocalServer old;
            QVERIFY(old.listen(remote::defaultName()));
            connect(&old, &QLocalServer::newConnection, &old, [&old] {
                QLocalSocket *client = old.nextPendingConnection();
                connect(client, &QLocalSocket::readyRead, client, [client] {
                    client->readAll();
                    client->write("no\n");
                    client->flush();
                    client->disconnectFromServer();
                });
            });
            QCOMPARE(run({"trance", "version"}, &code), QString("trance 9.9.9, window older than 0.4.3; restart it to update"));
            QCOMPARE(code, 0);
            run({"trance", "quit"}, &code);
            QCOMPARE(code, 1);
            QCOMPARE(run({"trance", "current", "--json"}, &code), QString());
            QCOMPARE(code, 1);
        }

        {
            // A window that takes the request and is too busy to answer:
            // not "isn't running", and quitting it hasn't been done.
            QLocalServer frozen;
            QVERIFY(frozen.listen(remote::defaultName()));
            QCOMPARE(run({"trance", "quit"}, &code), QString());
            QCOMPARE(code, 1);
        }

        QCoreApplication::setApplicationVersion(QString());
        qputenv("XDG_RUNTIME_DIR", runtime);
        qputenv("USERNAME", user);
    }

    // render --frames: every frame from --start on, numbered from one, for
    // ffmpeg to make a video of.
    void renderWritesFrames()
    {
        QOpenGLContext context; // only to know whether there is OpenGL here
        if (!context.create())
            QSKIP("No OpenGL context here");
        QTemporaryDir dir;
        const QString frames = dir.filePath("frames");
        const QStringList render{"trance", "render", "Whitecaps", "--size", "64x36", "--fps", "10", "--seconds", "2"};
        QCOMPARE(runCli(render + QStringList{"--frames", frames, "--start", "1.5", "--then", "Starwake", "--drift"}),
                 0);
        QCOMPARE(QDir(frames).entryList(QDir::Files),
                 (QStringList{"00001.png", "00002.png", "00003.png", "00004.png", "00005.png"}));
        QCOMPARE(QImage(frames + "/00005.png").size(), QSize(64, 36));
        // One picture or every frame, not both; and a start within the run.
        QCOMPARE(runCli(render + QStringList{"--frames", frames, "--sheet", "4"}), 1);
        QCOMPARE(runCli(render + QStringList{"--frames", frames, "-o", dir.filePath("one.png")}), 1);
        QCOMPARE(runCli(render + QStringList{"--start", "1", "-o", dir.filePath("one.png")}), 1);
        QCOMPARE(runCli(render + QStringList{"--frames", frames, "--start", "2"}), 1);
        QVERIFY(!QFile::exists(dir.filePath("one.png")));
        // A sheet takes a frame for each picture, and has a size it can be
        // written at, rather than coming out black, or not at all (B12).
        const QString sheet = dir.filePath("sheet.png");
        QCOMPARE(runCli(render + QStringList{"--sheet", "30", "-o", sheet}), 1);
        QCOMPARE(runCli(QStringList{"trance", "render", "Whitecaps", "--size", "8192x8192", "--sheet", "9", "-o", sheet}), 1);
        QVERIFY(!QFile::exists(sheet));
        QCOMPARE(runCli(render + QStringList{"--sheet", "4", "-o", sheet}), 0);
        QCOMPARE(QImage(sheet).size(), QSize(128, 72));
        // Against a file, which may be shorter than the render.
        write(dir.filePath("song.f32"), QByteArray(48000 * 2 * sizeof(float), 0));
        QCOMPARE(runCli(render + QStringList{"--audio", dir.filePath("song.f32"), "-o", sheet}), 0);
        QCOMPARE(runCli(render + QStringList{"--audio", dir.filePath("none.f32"), "-o", sheet}), 1);
    }

    // render --audio decodes only the frames it plays, not the whole file,
    // which for an hour of music was 2.8 GB and could run past the time
    // limit (B8).
    void renderDecodesOnlyWhatItPlays()
    {
        QTemporaryDir dir;
        std::vector<float> counting(3 * 48000 * 2);
        std::iota(counting.begin(), counting.end(), 0.f);
        write(dir.filePath("song.f32"), QByteArray(reinterpret_cast<const char *>(counting.data()),
                                                   qsizetype(counting.size() * sizeof(float))));
        std::vector<float> samples;
        QString error;
        QVERIFY(decodeAudio(dir.filePath("song.f32"), 48000, &samples, &error));
        QCOMPARE(samples.size(), size_t(96000));
        QCOMPARE(samples.back(), 95999.f);
        // A file shorter than the render gives what it has.
        QVERIFY(decodeAudio(dir.filePath("song.f32"), 10 * 48000, &samples, &error));
        QCOMPARE(samples.size(), counting.size());
        QVERIFY(!decodeAudio(dir.filePath("none.f32"), 48000, &samples, &error));
        QVERIFY2(error.contains("none.f32"), qPrintable(error));

#ifdef Q_OS_UNIX
        // An ffmpeg of the test's own, first on the path: it notes what it
        // was asked, and answers with 100 frames, or with an error. CI has
        // no real ffmpeg, and this checks what Trance asks of it.
        QDir(dir.path()).mkpath("bin");
        const QString script = dir.filePath("bin/ffmpeg");
        write(script, QString("#!/bin/sh\n"
                              "echo \"$@\" > '%1'\n"
                              "case \"$*\" in *broken*) echo 'Invalid data found' >&2; exit 1;; esac\n"
                              "head -c 800 /dev/zero\n")
                          .arg(dir.filePath("asked"))
                          .toUtf8());
        QFile(script).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray path = qgetenv("PATH");
        qputenv("PATH", dir.filePath("bin").toUtf8() + ":" + path);
        const bool decoded = decodeAudio(dir.filePath("song.mp3"), 48000, &samples, &error);
        const size_t answered = samples.size();
        QFile file(dir.filePath("asked"));
        const QString asked = file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
        const bool broken = decodeAudio(dir.filePath("broken.mp3"), 48000, &samples, &error);
        qputenv("PATH", path);
        QVERIFY2(decoded, qPrintable(error));
        QVERIFY2(asked.contains(" -t 1.100 "), qPrintable(asked));
        QCOMPARE(answered, size_t(200));
        QVERIFY(!broken);
        QVERIFY2(error.contains("could not read") && error.contains("Invalid data found"), qPrintable(error));
#endif
    }

    // Small things the second audit found, each told apart here: an empty
    // preset says so (B15); a save ends the undo step it was in, so undo
    // comes back to what was saved (B14); and skill install keeps what was
    // there, and links by the folder's whole path (X4).
    void smallThingsHoldUp()
    {
        QTemporaryDir dir;
        write(dir.filePath("empty.json"), "{}");
        QString error;
        QVERIFY(Library::readFile(dir.filePath("empty.json"), &error).isEmpty());
        QVERIFY2(error.contains("empty"), qPrintable(error));

        App app(dir.path(), false);
        Editor &editor = app.editor();
        QVERIFY(editor.newPreset("Mine"));
        editor.setParam("feedback.decay", 0.5);
        QVERIFY(editor.save());
        editor.setParam("feedback.decay", 0.6);
        editor.undo();
        QCOMPARE(editor.param("feedback.decay").toDouble(), 0.5);
        QVERIFY(!editor.dirty());

#ifndef Q_OS_WIN
        const QByteArray home = qgetenv("HOME");
        qputenv("HOME", dir.filePath("home").toUtf8());
        QDir().mkpath(dir.filePath("home/.claude"));
        QCOMPARE(runCli({"trance", "skill", "install"}), 0);
        const QString skill = dir.filePath("home/.agents/skills/trance/SKILL.md");
        const QFileInfo link(dir.filePath("home/.claude/skills/trance"));
        QVERIFY(link.isSymLink());
        QVERIFY(QFileInfo(link.symLinkTarget()).isAbsolute());
        write(skill, "mine");
        QCOMPARE(runCli({"trance", "skill", "install"}), 0);
        QFile kept(skill + ".bak");
        QVERIFY(kept.open(QIODevice::ReadOnly));
        QCOMPARE(kept.readAll(), QByteArray("mine"));
        QVERIFY(QFile::remove(link.filePath()));
        QVERIFY(QFile::link(dir.path(), link.filePath()));
        QCOMPARE(runCli({"trance", "skill", "install"}), 1);
        QCOMPARE(QFileInfo(link.filePath()).symLinkTarget(), dir.path());
        qputenv("HOME", home);
#endif
    }

    // The commands that need no display: what each exits with, failing
    // included, and what it prints where a script reads that (T9).
    void commandsDoWhatTheySay()
    {
        QTemporaryDir dir;
        const QString broken = dir.filePath("broken.json");
        write(broken, "{ not json");
        int code = -1;

        // help about help, --help or -h is the summary: it used to hand
        // --help back to itself until the stack ran out.
        for (const char *topic : {"help", "--help", "-h"}) {
            QVERIFY2(printed({"trance", "help", topic}, &code).startsWith("Usage: trance"), topic);
            QCOMPARE(code, 0);
        }

        // The summary is written by hand, so it is held to the words there are.
        for (const QString &word : steeringWords()) {
            QVERIFY2(isCliCommand(word), qPrintable(word));
            QVERIFY2(cliSummary().contains(QRegularExpression("\\b" + word + "\\b")), qPrintable(word));
        }

        // check: 1 when any preset given has an error, or can't be found.
        QVERIFY(printed({"trance", "check", "Aurora"}, &code).contains("Aurora: ok"));
        QCOMPARE(code, 0);
        QCOMPARE(runCli({"trance", "check", "Aurora", broken}), 1);
        QCOMPARE(runCli({"trance", "check", "No Such Preset"}), 1);
        QCOMPARE(runCli({"trance", "check"}), 1);
        const QJsonObject checked = QJsonDocument::fromJson(printed({"trance", "check", "--json", broken}, &code)).object();
        QCOMPARE(code, 1);
        QCOMPARE(checked["ok"].toBool(true), false);

        // show: the preset's JSON, to start another from.
        const QJsonObject shown = QJsonDocument::fromJson(printed({"trance", "show", "Aurora"}, &code)).object();
        QCOMPARE(code, 0);
        QCOMPARE(shown["name"].toString(), QString("Aurora"));
        QCOMPARE(runCli({"trance", "show", "No Such Preset"}), 1);
        QCOMPARE(runCli({"trance", "show", broken}), 1);

        // info --json is what the website reads, so it is info() whole.
        QVERIFY(printed({"trance", "info"}, &code).startsWith("Trance "));
        QCOMPARE(code, 0);
        QCOMPARE(QJsonDocument::fromJson(printed({"trance", "info", "--json"}, &code)).object(), info());
        QCOMPARE(code, 0);

#ifndef Q_OS_WIN
        // new writes into the user's presets, which in test mode are under
        // ~/.qttest; a home of the test's own keeps them from piling up
        // there between runs. (Windows' test folder can't be moved.)
        const QByteArray home = qgetenv("HOME");
        qputenv("HOME", dir.filePath("home").toUtf8());
        const QString mine = QString::fromUtf8(printed({"trance", "new", "Mine"}, &code)).trimmed();
        QCOMPARE(code, 0);
        QVERIFY2(mine.startsWith(dir.filePath("home/")) && QFile::exists(mine), qPrintable(mine));
        QCOMPARE(runCli({"trance", "new", "Mine"}), 1);
        QCOMPARE(runCli({"trance", "new", "Aurora"}), 1);
        QCOMPARE(runCli({"trance", "new", " "}), 1);
        QCOMPARE(runCli({"trance", "new", "Copy", "--from", "No Such Preset"}), 1);
        const QJsonObject copied =
            QJsonDocument::fromJson(printed({"trance", "new", "Copy", "--from", "Aurora", "--json"}, &code)).object();
        QCOMPARE(code, 0);
        QCOMPARE(Library::readFile(copied["path"].toString(), nullptr)["name"].toString(), QString("Copy"));
#endif

#ifndef Q_OS_WIN
        // Lists beside the presets folder, as the window keeps them: one of
        // the user's own first, a preset that is gone, and a name in another case.
        write(QFileInfo(QFileInfo(mine).path()).path() + "/lists.json",
              R"({"lists": [{"name": "Mood", "presets": ["Aurora", "Gone", "mine"]},
                            {"name": "Favorites", "presets": ["Mine"]}]})");
#endif

        // list --json: every preset, saying which are built in, and where
        // the user's own are; and the user's lists, Favorites and Skipped
        // first, of the presets there are by the names they have.
        const QJsonObject listed = QJsonDocument::fromJson(printed({"trance", "list", "--json"}, &code)).object();
        QCOMPARE(code, 0);
        QHash<QString, bool> builtin;
        for (const QJsonValue &preset : listed["presets"].toArray())
            builtin.insert(preset["name"].toString(), preset["builtin"].toBool());
        QVERIFY(builtin.value("Aurora"));
        const QJsonArray lists = listed["lists"].toArray();
        QVERIFY(lists.size() >= 2);
        QCOMPARE(lists[0]["name"].toString(), QString("Favorites"));
        QCOMPARE(lists[1]["name"].toString(), QString("Skipped"));
#ifndef Q_OS_WIN
        QCOMPARE(listed["directory"].toString(), QFileInfo(mine).path());
        QVERIFY(builtin.contains("Mine") && !builtin.value("Mine"));
        QCOMPARE(lists.size(), 3);
        QCOMPARE(lists[0]["presets"].toArray(), QJsonArray{"Mine"});
        QCOMPARE(lists[1]["presets"].toArray(), QJsonArray{});
        QCOMPARE(lists[2]["name"].toString(), QString("Mood"));
        QCOMPARE(lists[2]["presets"].toArray(), (QJsonArray{"Aurora", "Mine"}));
        qputenv("HOME", home);
#endif
    }

    // Colors drifting on their own always go somewhere new, never to mono,
    // and stay in a family of colors when given one.
    void colorsDriftSomewhereElse()
    {
        for (int i = 0; i < 200; ++i) {
            const QString next = presets::driftPalette("ocean");
            QVERIFY(next != "ocean" && next != "mono");
            QVERIFY(next.isEmpty() || presets::paletteNames().contains(next));
            const QString blue = presets::driftPalette("ocean", "blue");
            QVERIFY(blue != "ocean");
            QVERIFY(blue.isEmpty() || presets::colorFamily(presets::paletteStops(blue)) == "blue");
        }
    }

    void themeFallsBack()
    {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QString("black"));
        QVERIFY(theme.colors().isEmpty());
    }

    void themeReadsEveryColor()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("theme");
        write(dir.path() + "/theme/colors.toml", "mode = \"dark\"\naccent = \"#112233\"\nbright_red = '#FF7A93'\n");

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#112233"));
        QCOMPARE(theme.accentForeground(), QString("white"));
        QCOMPARE(theme.colors().value("bright_red").name(), QString("#ff7a93"));
        QCOMPARE(theme.colors().size(), 2);
    }

    void themeFollowsHyprlandRounding()
    {
#ifdef Q_OS_UNIX
        // A stand-in Hyprland: one socket answers questions and hangs up,
        // the other announces what happens.
        QTemporaryDir dir;
        QByteArray answer = R"({"option": "decoration:rounding", "int": 0, "set": true })";
        int asked = 0, closed = 0, late = 0;
        bool answering = true;
        QLocalServer requests, events;
        QVERIFY(requests.listen(dir.filePath(".socket.sock")));
        QVERIFY(events.listen(dir.filePath(".socket2.sock")));
        connect(&requests, &QLocalServer::newConnection, &requests, [&] {
            QLocalSocket *client = requests.nextPendingConnection();
            connect(client, &QLocalSocket::disconnected, client, [&] { ++closed; });
            // Hyprland waits for the question the moment it takes the
            // connection, and the whole desktop with it. So does this, on
            // the thread Trance's own window code runs on: a question that
            // needs that thread to be sent can't arrive, and is late.
            if (!client->bytesAvailable() && !client->waitForReadyRead(1000)) {
                ++late;
                return;
            }
            QCOMPARE(client->readAll(), QByteArray("j/getoption decoration:rounding"));
            ++asked;
            if (!answering)
                return;
            client->write(answer);
            client->disconnectFromServer();
        });

        Theme theme(dir.path(), nullptr, dir.path());
        QSignalSpy changed(&theme, &Theme::changed);
        QTRY_COMPARE(asked, 1);
        QCOMPARE(theme.radius(), 0);

        // It asks again only when Hyprland says its config was reloaded.
        answer.replace("\"int\": 0", "\"int\": 6");
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *listener = events.nextPendingConnection();
        listener->write("activewindow>>kitty,zsh\n");
        QTest::qWait(100);
        QCOMPARE(asked, 1);
        listener->write("configreloaded>>\n");
        QTRY_COMPARE(theme.radius(), 6);
        QCOMPARE(asked, 2);
        QCOMPARE(changed.count(), 1);

        // A change made at runtime sends no event, so it is also asked when
        // the window becomes active.
        answer.replace("\"int\": 6", "\"int\": 8");
        emit qGuiApp->applicationStateChanged(Qt::ApplicationInactive);
        QTest::qWait(100);
        QCOMPARE(asked, 2);
        emit qGuiApp->applicationStateChanged(Qt::ApplicationActive);
        QTRY_COMPARE(theme.radius(), 8);
        QCOMPARE(asked, 3);
        QTRY_COMPARE(closed, 3);

        // A dropped event connection is made again, and the rounding asked
        // for once more, since a reload may have gone unheard meanwhile.
        answer.replace("\"int\": 8", "\"int\": 12");
        delete listener;
        QTRY_COMPARE(theme.radius(), 12);
        QCOMPARE(asked, 4);
        QTRY_COMPARE(closed, 4);

        // A question Hyprland takes but never answers is given up on.
        answering = false;
        QTRY_VERIFY(events.hasPendingConnections());
        events.nextPendingConnection()->write("configreloaded>>\n");
        QTRY_COMPARE(asked, 5);
        QCOMPARE(closed, 4);
        QTRY_COMPARE(closed, 5);
        QCOMPARE(theme.radius(), 12);
        QCOMPARE(late, 0);
#else
        QSKIP("Hyprland is not on this system");
#endif
    }

    // ----------------------------------------------------------- the window

    // Every QML file builds, and the window opens every panel and overlay
    // without a word from QML. Panels load only when opened, so starting
    // the window alone says nothing about them; and a property newer than
    // the Qt Trance asks for fails here, on the oldest Qt CI builds with.
    void windowLoadsEveryPanel()
    {
        TestWindow test;
        test.open();
        if (!test.hasOpenGL)
            QSKIP("No OpenGL context here");
        QVERIFY2(test.ok(), qPrintable("The window didn't load: " + test.said.join('\n')));
        QQuickWindow *window = test.window;
        App &app = *test.app;
        Catalog &catalog = app.catalog();
        QStringList &said = test.said;
        QQmlApplicationEngine &engine = *test.engine;

        const QStringList files = QDir(":/qt/qml/Trance").entryList({"*.qml"}, QDir::Files);
        QVERIFY(files.contains("Main.qml") && files.contains("PresetBrowser.qml"));
        for (const QString &file : files) {
            QQmlComponent component(&engine, QUrl("qrc:/qt/qml/Trance/" + file));
            QVERIFY2(!component.isError(), qPrintable(component.errorString()));
        }

        QCOMPARE(engine.rootObjects().size(), 1);
        // QML's singletons are the objects made here, not new ones of its own,
        // which would read the real settings and listen to the music.
        for (const auto &[name, object] : std::initializer_list<std::pair<const char *, QObject *>>{
                 {"App", &app}, {"Show", &app.show()}, {"Settings", &app.settings()}, {"Catalog", &catalog}, {"Editor", &app.editor()},
                 {"Theme", test.theme.get()},
                 {"NowPlaying", &test.playing}, {"Audio", &app.audio()}}) {
            QQmlExpression expression(qmlContext(window), window, name);
            QCOMPARE(qvariant_cast<QObject *>(expression.evaluate()), object);
        }
        const auto run = [&](const QString &script) {
            QQmlExpression expression(qmlContext(window), window, script);
            expression.evaluate();
            QVERIFY2(!expression.hasError(), qPrintable(script + ": " + expression.error().toString()));
            QTest::qWait(150);
        };
        QTest::qWait(300);
        catalog.newList("Late night", "Aurora");
        // A preset of the user's and a copy of a built-in, for Custom and
        // the mark on their rows.
        QVERIFY(app.editor().newPreset("Glow") && app.editor().save());
        QVERIFY(app.show().select("Aurora") && app.editor().save());
        // The mark on a row of the user's opens that preset in the editor;
        // on the one showing, with what was changed in it kept.
        const auto read = [&](const QString &script) {
            QQmlExpression expression(qmlContext(window), window, script);
            return expression.evaluate();
        };
        run("browser.edit('Glow', false)");
        QCOMPARE(app.editor().name(), QString("Glow"));
        QCOMPARE(read("win.sidePanel").toString(), QString("editor"));
        run("win.sidePanel = ''");
        app.editor().setParam("feedback.decay", 0.5);
        run("browser.edit('Glow', true)");
        QCOMPARE(read("win.sidePanel").toString(), QString("editor"));
        QCOMPARE(read("discardDialog.visible").toBool(), false);
        QVERIFY(app.editor().dirty());
        app.editor().undo();
        run("win.sidePanel = ''");
        for (const char *script : {"win.toggleBrowser()", "Catalog.toggleFeature('custom')", "Catalog.filterList = 'Late night'",
                                   "win.toggleBrowser()",
                                   "win.toggleSide('editor')", "win.editorTab = 1", "win.editorTab = 2",
                                   "win.editorTab = 3", "win.toggleSide('settings')", "win.toggleSide('settings')",
                                   "win.toggleHelp()", "win.toggleHelp()", "win.toggleAbout()", "win.toggleAbout()",
                                   "Settings.debug = true",
                                   "win.confirm('Delete list', 'Sure?', 'Delete', function () {})",
                                   "win.askName('New list', '', function (name) {})"})
            run(script);

        // Esc closes only what is on top, and no shortcut reaches past a
        // question that is up.
        const auto value = [&](const QString &script) {
            QQmlExpression expression(qmlContext(window), window, script);
            return expression.evaluate();
        };
        run("nameDialog.close(); confirmDialog.close(); win.sidePanel = 'settings'");
        if (QTest::qWaitForWindowActive(window)) {
            run("win.confirm('Delete list', 'Sure?', 'Delete', function () {})");
            QTest::keyClick(window, Qt::Key_E);
            QTest::keyClick(window, Qt::Key_Escape);
            QTest::qWait(300);
            QCOMPARE(value("confirmDialog.visible").toBool(), false);
            QCOMPARE(value("win.sidePanel").toString(), QString("settings"));
            run("win.askName('New list', '', function (name) {})");
            QTest::keyClick(window, '?');
            QTest::keyClick(window, Qt::Key_Escape);
            QTest::qWait(300);
            QCOMPARE(value("nameDialog.visible").toBool(), false);
            QCOMPARE(value("win.helpVisible").toBool(), false);
            QTest::keyClick(window, Qt::Key_Escape);
            QTest::qWait(150);
            QCOMPARE(value("win.sidePanel").toString(), QString());

            // The Konami code on the picture shows the secret preset, and a
            // wrong key on the way starts it over.
            for (const Qt::Key key : {Qt::Key_Up, Qt::Key_Up, Qt::Key_Down, Qt::Key_Left})
                QTest::keyClick(window, key);
            for (const Qt::Key key : {Qt::Key_Up, Qt::Key_Up, Qt::Key_Up, Qt::Key_Down, Qt::Key_Down, Qt::Key_Left,
                                      Qt::Key_Right, Qt::Key_Left, Qt::Key_Right, Qt::Key_B, Qt::Key_A})
                QTest::keyClick(window, key);
            QTest::qWait(150);
            QCOMPARE(value("Editor.name").toString(), QString("Night Drive"));
            QCOMPARE(value("win.aboutVisible").toBool(), false);
        } else {
            qWarning("The window never had the keyboard here, so its keys were not tried");
        }

        // The editor's rows follow the preset: each holds the Editor's field,
        // which is what makes it look again after an edit or an undo.
        run("win.sidePanel = 'editor'; win.editorTab = 0");
        QQuickItem *decay = nullptr;
        QStringList paths;
        const std::function<void(QQuickItem *)> look = [&](QQuickItem *item) {
            const QString path = item->property("path").toString();
            if (!path.isEmpty())
                paths << path;
            if (path == "feedback.decay")
                decay = item;
            for (QQuickItem *child : item->childItems())
                look(child);
        };
        QTRY_VERIFY2((paths.clear(), look(window->contentItem()), decay != nullptr), qPrintable(paths.join(", ")));
        const double before = decay->property("current").toDouble();
        const double edited = before > 0.5 ? 0.5 : 0.9;
        QVERIFY(!decay->property("edited").toBool());
        app.editor().setParam("feedback.decay", edited);
        QTRY_COMPARE(decay->property("current").toDouble(), edited);
        QTRY_VERIFY(decay->property("edited").toBool());
        app.editor().undo();
        QTRY_COMPARE(decay->property("current").toDouble(), before);
        QTRY_VERIFY(!decay->property("edited").toBool());

        // A time to change preset that isn't one of the steps shows as
        // Custom, its seconds in a box beside it; a step hides the box.
        run("win.sidePanel = 'settings'; Settings.cycleSeconds = 45");
        QPointer<QQuickItem> seconds;
        const std::function<void(QQuickItem *)> findSeconds = [&](QQuickItem *item) {
            if (item->property("placeholder").toString() == "seconds")
                seconds = item;
            for (QQuickItem *child : item->childItems())
                findSeconds(child);
        };
        QTRY_VERIFY((findSeconds(window->contentItem()), seconds));
        QTRY_VERIFY(seconds->isVisible());
        QCOMPARE(seconds->property("text").toString(), QString("45"));
        // Typed in and Enter pressed, the time is the one typed.
        if (QTest::qWaitForWindowActive(window)) {
            QPointer<QQuickItem> input;
            for (QQuickItem *child : seconds->childItems())
                if (QByteArray(child->metaObject()->className()) == "QQuickTextInput")
                    input = child;
            QVERIFY(input);
            input->forceActiveFocus();
            QTRY_VERIFY(input->hasActiveFocus());
            input->setProperty("text", "");
            QTest::keyClick(window, Qt::Key_7);
            QTRY_COMPARE(input->property("text").toString(), QString("7"));
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_COMPARE(app.settings().cycleSeconds(), 7);
            QTRY_VERIFY(!input->hasActiveFocus());
            // Tab leaves the box too, with what was typed applied.
            input->forceActiveFocus();
            QTRY_VERIFY(input->hasActiveFocus());
            input->setProperty("text", "");
            for (const Qt::Key key : {Qt::Key_1, Qt::Key_2})
                QTest::keyClick(window, key);
            QTest::keyClick(window, Qt::Key_Tab);
            QTRY_COMPARE(app.settings().cycleSeconds(), 12);
            QTRY_VERIFY(!input->hasActiveFocus());
        }
        run("Settings.cycleSeconds = 30");
        QTRY_VERIFY(!seconds->isVisible());
        run("win.sidePanel = ''");

        // Opened, the list scrolls to the preset on screen, here far down it.
        run("Catalog.clearFilter(); win.browserVisible = false");
        QVERIFY(app.show().select("Wisteria"));
        run("win.toggleBrowser()");
        auto *presetList = window->findChild<QQuickItem *>("presetList");
        QVERIFY(presetList);
        int wisteria = 0;
        while (catalog.presets()->nameAt(wisteria) != "Wisteria") {
            QVERIFY(wisteria < 1000);
            ++wisteria;
        }
        const double rowTop = wisteria * presetList->property("rowHeight").toDouble();
        QTRY_VERIFY(presetList->property("contentY").toDouble() <= rowTop &&
                    rowTop + presetList->property("rowHeight").toDouble() <=
                        presetList->property("contentY").toDouble() + presetList->height());
        // Up, it follows the preset on screen to a row out of sight...
        const auto shows = [&](const QString &name) {
            int row = 0;
            while (catalog.presets()->nameAt(row) != name && row < 1000)
                ++row;
            const double top = row * presetList->property("rowHeight").toDouble();
            const double y = presetList->property("contentY").toDouble();
            return y <= top && top + presetList->property("rowHeight").toDouble() <= y + presetList->height();
        };
        QVERIFY(app.show().select("Aurora"));
        QTRY_VERIFY(shows("Aurora"));
        // ...but not once it has been scrolled away from that row.
        presetList->setProperty("contentY", rowTop);
        QVERIFY(!shows("Aurora"));
        QVERIFY(app.show().select("Borehole"));
        QTest::qWait(50);
        QCOMPARE(presetList->property("contentY").toDouble(), rowTop);
        // A filter starts the list at the top. Cleared, the list is back at
        // the preset on screen, far down it, as when opened, and follows the
        // next change from there.
        QVERIFY(app.show().select("Wisteria"));
        run("Catalog.filterColor = Catalog.colorFamilies[0].name");
        QTRY_COMPARE(presetList->property("contentY").toDouble(), 0.0);
        run("Catalog.clearFilter()");
        QTRY_VERIFY(shows("Wisteria"));
        QVERIFY(app.show().select("Aurora"));
        QTRY_VERIFY(shows("Aurora"));
        // A mash-up is lit on the row of its first part, naming the second,
        // and followed there like any other preset.
        presetList->setProperty("contentY", 0);
        QVERIFY(app.show().select("Aurora"));
        QVERIFY(app.show().mashup());
        const QStringList parts = app.show().mashupParts();
        QCOMPARE(parts.size(), 4);
        QCOMPARE(app.editor().name(), parts[0] + " × " + parts[1]);
        QTRY_COMPARE(read("browser.shownName").toString(), parts[0]);
        QTRY_VERIFY(shows(parts[0]));
        // Any other preset is lit on its own row. (A preset of yours with a
        // × in its name is no mash-up: mashupsHoldTogether saves one.)
        QVERIFY(app.show().select("Borehole"));
        QVERIFY(app.show().mashupParts().isEmpty());
        QTRY_COMPARE(read("browser.shownName").toString(), QString("Borehole"));
        // Deleting one of your own, from its row's menu, asks about that one,
        // whichever is showing.
        run("win.askDelete('Glow', false)");
        QCOMPARE(read("deleteDialog.name").toString(), QString("Glow"));
        run("deleteDialog.close(); win.toggleBrowser()");
        // A popup gives focus back when its closing ends, so wait for that.
        QTRY_VERIFY(!read("deleteDialog.visible").toBool());

        // The browser's search picks out its rows, and Enter shows the one
        // at the top: the one place a row is read by its number.
        if (QTest::qWaitForWindowActive(window)) {
            run("Catalog.clearFilter(); win.sidePanel = ''; win.searchPresets()");
            for (const char letter : {'t', 'i', 'd', 'e'})
                QTest::keyClick(window, letter);
            QTRY_COMPARE(catalog.search(), QString("tide"));
            const QString top = catalog.presets()->nameAt(0);
            QVERIFY2(top.contains("tide", Qt::CaseInsensitive), qPrintable(top));
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_COMPARE(app.editor().name(), top);

            // The editor's code box for frame code, and the text box in it.
            run("win.sidePanel = 'editor'; win.editorTab = 0");
            QPointer<QQuickItem> box;
            const std::function<void(QQuickItem *, bool)> find = [&](QQuickItem *item, bool inFrame) {
                inFrame = inFrame || item->property("path").toString() == "frame";
                if (inFrame && QByteArray(item->metaObject()->className()) == "QQuickTextEdit")
                    box = item;
                for (QQuickItem *child : item->childItems())
                    find(child, inFrame);
            };
            QTRY_VERIFY((find(window->contentItem(), false), box));
            const QString was = box->property("text").toString();
            const QString shown = app.editor().name();
            // Esc in it puts back what was there, and applies nothing (Q3).
            box->forceActiveFocus();
            QTRY_VERIFY(box && box->hasActiveFocus());
            box->setProperty("text", "x = 1");
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_COMPARE(box->property("text").toString(), was);
            QTest::qWait(600);
            QVERIFY(!app.editor().dirty());
            // Typed and not yet applied, it counts before another preset
            // comes, rather than landing in that one (Q1): it is applied,
            // and the window asks what to do with the change.
            box->forceActiveFocus();
            QTRY_VERIFY(box && box->hasActiveFocus());
            box->setProperty("text", "x = 2");
            run("win.guarded(function () { Show.next() })");
            QCOMPARE(app.editor().name(), shown);
            QVERIFY(app.editor().dirty());
            QVERIFY(value("discardDialog.visible").toBool());
            run("discardDialog.close(); Editor.revert()");
            QVERIFY(!app.editor().dirty());
        }
        QVERIFY2(said.isEmpty(), qPrintable(said.join('\n')));
    }

    // Not a check but a tool, run when asked: TRANCE_BENCH=N stars a preset
    // N times with the browser open, and says how much longer a frame takes
    // for it, everything the window does for the change included (the
    // bindings, the browser's rows, drawing it).
    void browserStarCost()
    {
        const int count = qEnvironmentVariableIntValue("TRANCE_BENCH");
        if (count <= 0)
            QSKIP("A tool: set TRANCE_BENCH to how many stars to time");
        TestWindow test;
        test.open();
        if (!test.hasOpenGL)
            QSKIP("No OpenGL context here");
        QVERIFY2(test.ok(), qPrintable("The window didn't load: " + test.said.join('\n')));
        test.evaluate("win.toggleBrowser()");
        QTest::qWait(1000);
        test.window->grabWindow();
        QList<double> plain, starred;
        QElapsedTimer timer;
        for (int i = 0; i < count; ++i) {
            timer.start();
            test.window->grabWindow();
            plain << timer.nsecsElapsed() / 1e6;
            timer.start();
            test.app->catalog().toggleFavorite("Aurora");
            test.window->grabWindow();
            starred << timer.nsecsElapsed() / 1e6;
            QTest::qWait(20);
        }
        std::sort(plain.begin(), plain.end());
        std::sort(starred.begin(), starred.end());
        qInfo("A frame: median %.2f ms, worst %.2f. With a star: median %.2f ms, worst %.2f", plain[count / 2],
              plain.last(), starred[count / 2], starred.last());
        QVERIFY2(test.said.isEmpty(), qPrintable(test.said.join('\n')));
    }

    // Not a check but a tool, run when asked: TRANCE_BENCH=N moves a slider
    // N times with the editor open, and says how much longer a frame takes
    // for each tick, all the window does for it included: the rows asking
    // again, the recompile, drawing the frame.
    void editorTickCost()
    {
        const int count = qEnvironmentVariableIntValue("TRANCE_BENCH");
        if (count <= 0)
            QSKIP("A tool: set TRANCE_BENCH to how many slider ticks to time");
        TestWindow test;
        test.open();
        if (!test.hasOpenGL)
            QSKIP("No OpenGL context here");
        QVERIFY2(test.ok(), qPrintable("The window didn't load: " + test.said.join('\n')));
        // Aurora, unless another is named: TRANCE_BENCH_PRESET=Prism has nine layers.
        const QString preset = qEnvironmentVariable("TRANCE_BENCH_PRESET", "Aurora");
        QVERIFY(test.app->show().select(preset));
        test.evaluate("win.sidePanel = 'editor'; win.editorTab = 0");
        QTest::qWait(1000);
        test.window->grabWindow();
        QList<double> plain, ticked;
        QElapsedTimer timer;
        for (int i = 0; i < count; ++i) {
            timer.start();
            test.window->grabWindow();
            plain << timer.nsecsElapsed() / 1e6;
            timer.start();
            test.app->editor().setParam("feedback.zoom", 1.0 + 0.001 * (i % 50));
            test.window->grabWindow();
            ticked << timer.nsecsElapsed() / 1e6;
            QTest::qWait(20);
        }
        std::sort(plain.begin(), plain.end());
        std::sort(ticked.begin(), ticked.end());
        qInfo("%s: a frame: median %.2f ms, worst %.2f. With a tick: median %.2f ms, worst %.2f", qPrintable(preset),
              plain[count / 2], plain.last(), ticked[count / 2], ticked.last());
        QVERIFY2(test.said.isEmpty(), qPrintable(test.said.join('\n')));
    }

private:
    // Test presets are written with single quotes, to stay readable in C++.
    static QJsonObject fixture(const char *text)
    {
        return QJsonDocument::fromJson(QByteArray(text).replace('\'', '"')).object();
    }

    static double evaluate(const QString &source)
    {
        expr::Vars vars;
        vars.declare("pi", M_PI);
        expr::Program program;
        QString error;
        if (!program.parse(source, vars, &error))
            qFatal("%s: %s", qPrintable(source), qPrintable(error));
        return program.run(vars.values);
    }

    static QString parseError(const QString &source)
    {
        expr::Vars vars;
        expr::Program program;
        QString error;
        return program.parse(source, vars, &error) ? QString() : error;
    }

    // Feeds the analyzer sixty frames a second and returns the last one.
    template <typename Source>
    static AudioFrame play(Analyzer &analyzer, double seconds, Source source)
    {
        std::vector<float> chunk(800 * 2);
        AudioFrame frame;
        for (int i = 0; i < int(seconds * 60); ++i) {
            source(chunk.data(), 800, qint64(i) * 800);
            analyzer.push(chunk.data(), 800);
            frame = analyzer.analyze(1.0 / 60);
        }
        return frame;
    }

    static void write(const QString &path, const QByteArray &contents)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(contents);
    }

    // A command's exit code, and what it printed, which goes to a file for
    // the call rather than into the tests' own output.
    static QByteArray printed(const QStringList &arguments, int *code)
    {
#ifdef Q_OS_WIN
        // The same as tmpfile, by the name Microsoft's library doesn't warn of.
        FILE *file = nullptr;
        tmpfile_s(&file);
#else
        FILE *file = std::tmpfile();
#endif
        if (!file)
            qFatal("No temporary file to print into");
        fflush(stdout);
#ifdef Q_OS_WIN
        const int out = _dup(_fileno(stdout));
        _dup2(_fileno(file), _fileno(stdout));
#else
        const int out = dup(fileno(stdout));
        dup2(fileno(file), fileno(stdout));
#endif
        *code = runCli(arguments);
        fflush(stdout);
#ifdef Q_OS_WIN
        _dup2(out, _fileno(stdout));
        _close(out);
#else
        dup2(out, fileno(stdout));
        close(out);
#endif
        QByteArray text;
        rewind(file);
        char buffer[4096];
        while (const size_t read = fread(buffer, 1, sizeof buffer, file))
            text.append(buffer, qsizetype(read));
        fclose(file);
        return text;
    }
};

QTEST_MAIN(TranceTests)
#include "trance_tests.moc"
