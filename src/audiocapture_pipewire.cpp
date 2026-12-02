// Listening on Linux: through PipeWire itself (libpipewire), on one thread
// of its own for as long as Trance runs, with pw-dump to say what there is
// to listen to. PipeWire lets a recorder tap a playing stream, which is how
// one application is heard without rerouting it. The demo track is played
// by a stream of Trance's own and tapped the same way.
//
// The sound goes from PipeWire's thread straight into the analyzer, which
// takes it behind a lock of its own. The window's thread hears from here
// only when something changes: sound arriving after a start, or a stream
// failing. A stream that is replaced is taken down under the loop's lock,
// so nothing it does arrives afterwards.
#include "audiocapture.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include "audio.h"

namespace {

// How Trance's own recorder is named in PipeWire, so it can be told apart
// from the things worth listening to.
const char *const OwnNode = "trance";
// And the stream the demo track plays in, which is not on the list either.
const char *const DemoNode = "trance-demo";
// Both streams at 20 ms, as Trance has always asked: one that joins asking
// for less makes PipeWire change the pace of the whole graph, which mangles
// a tenth of a second of what is playing.
const char *const Latency = "960/48000";
// Nothing arriving for this long, in ms, is silence: the analyzer holds on to
// the last sound it was given. PipeWire hands out 8192 frames at a time at
// the most, 186 ms at 44.1 kHz, so sound that does arrive has no silence put
// between it.
const qint64 Gap = 200;

// The stream to tap for an application: of those it has, one that is
// playing, and of several the newest. With onlyRunning, none unless one
// plays, and not besides. -1 for none.
qint64 streamOf(const QList<AudioCapture::Node> &nodes, const QString &application, bool onlyRunning,
                qint64 besides = -1) {
    qint64 best = -1;
    bool bestRunning = false;
    for (const AudioCapture::Node &node : nodes) {
        if (node.kind != AudioCapture::Node::Application || node.serial < 0 ||
            node.application.compare(application, Qt::CaseInsensitive) != 0 || (onlyRunning && !node.running) ||
            node.serial == besides)
            continue;
        if (best < 0 || (node.running && !bestRunning) || (node.running == bestRunning && node.serial > best)) {
            best = node.serial;
            bestRunning = node.running;
        }
    }
    return best;
}


qint64 now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// Raw stereo at the rate given, in the format given.
const spa_pod *rawFormat(spa_pod_builder *builder, spa_audio_format format, uint32_t rate) {
    spa_audio_info_raw info{};
    info.format = format;
    info.rate = rate;
    info.channels = 2;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    return spa_format_audio_raw_build(builder, SPA_PARAM_EnumFormat, &info);
}

} // namespace

struct AudioCapture::Platform {
    // One stream, and what its callbacks need on PipeWire's threads.
    struct Stream {
        Platform *p = nullptr;
        pw_stream *stream = nullptr;
        spa_hook listener{};
        quint64 id = 0;         // which stream, to know what arrives late
        quint64 generation = 0; // the analyzer's, for its sound
        // What the window has been told: that sound arrives, and that some
        // of it is more than silence. PipeWire's data thread only.
        bool told = false, toldSound = false;
    };

    explicit Platform(AudioCapture *capture);
    ~Platform();

    // The loop and the connection to PipeWire, made the first time they
    // are needed. False when PipeWire can't be reached.
    bool connect();
    void disconnect();
    // Records from the target: what kind of thing ("sink" for an output's
    // monitor, "source", "stream" for an application, or "demo" for the
    // demo track's stream) and, unless the default device is meant, which
    // one. Switching keeps an application's quiet, for lookAround.
    void capture(const QStringList &target, bool switching = false);
    // Starts the demo track, which open() has read, playing, unless it is.
    void play();
    // Takes a stream down, under the loop's lock.
    void drop(std::unique_ptr<Stream> &stream);
    void startDump();
    void dumped();
    // While an application is quiet, whether another of its streams plays.
    void lookAround();
    // Tells the analyzer it is quiet while nothing arrives.
    void fillGap();

    // From PipeWire's threads, handed on to the window's.
    static void captured(void *data);
    static void playing(void *data);
    static void stateChanged(void *data, pw_stream_state old, pw_stream_state state, const char *error);
    static void coreError(void *data, uint32_t id, int seq, int res, const char *message);
    static const pw_stream_events &recorderEvents();
    static const pw_stream_events &playerEvents();
    static const pw_core_events &coreEvents();
    // Queues that for the window's thread. Under a lock of Trance's own, and
    // Qt only told to look: what is queued through a stock Qt itself is
    // handed over out of ThreadSanitizer's sight, which reports it.
    void tell(std::function<void()> message);
    void takeMessages();
    // On the window's thread again.
    void heard(quint64 id, bool sound);
    void failed(quint64 id, const QString &why);

    AudioCapture *q;
    QString dumpProgram;
    QProcess dump;
    // A pw-dump that hangs, as on a PipeWire that has stopped answering, is
    // stopped after this long, rather than leaving the listening waiting.
    QTimer dumpWatch;
    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    spa_hook coreListener{};
    std::unique_ptr<Stream> recorder, player;
    quint64 lastId = 0;
    // Which listening is the current one, for the analyzer: what a stopped
    // one sends is dropped there.
    quint64 generation = 0;
    // The demo track, kept while it plays, and where its player is in it
    // (the player's thread only).
    QByteArray demo;
    qsizetype demoAt = 0;
    bool resolving = false;     // the listing in progress is to find the application to tap
    bool lookingAround = false; // it is to see whether another of the application's streams plays
    qint64 tapped = -1;         // the stream being tapped
    // When the tapped stream last sounded, and how often another is looked
    // for while it is quiet: less often the longer it lasts, as a paused
    // player can for hours.
    std::atomic<qint64> sounded{0};
    QTimer looking;
    // When the analyzer was last given anything, sound or silence. The timer
    // runs for as long as Trance listens, with or without a stream: without
    // one is when nothing arrives.
    std::atomic<qint64> arrived{0};
    QTimer gaps;
    std::mutex telling;
    std::vector<std::function<void()>> messages;
    QTimer toTake;
};


const pw_stream_events &AudioCapture::Platform::recorderEvents() {
    static const pw_stream_events events = [] {
        pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.state_changed = &stateChanged;
        e.process = &captured;
        return e;
    }();
    return events;
}

const pw_stream_events &AudioCapture::Platform::playerEvents() {
    static const pw_stream_events events = [] {
        pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.state_changed = &stateChanged;
        e.process = &playing;
        return e;
    }();
    return events;
}

const pw_core_events &AudioCapture::Platform::coreEvents() {
    static const pw_core_events events = [] {
        pw_core_events e{};
        e.version = PW_VERSION_CORE_EVENTS;
        e.error = &coreError;
        return e;
    }();
    return events;
}

AudioCapture::Platform::Platform(AudioCapture *capture)
    : q(capture), dumpProgram(QStandardPaths::findExecutable("pw-dump")) {
    pw_init(nullptr, nullptr);
}

AudioCapture::Platform::~Platform() {
    disconnect();
    if (loop) {
        pw_thread_loop_stop(loop);
        pw_context_destroy(context);
        pw_thread_loop_destroy(loop);
    }
}

bool AudioCapture::Platform::connect() {
    if (core)
        return true;
    if (!loop) {
        loop = pw_thread_loop_new("trance-audio", nullptr);
        context = loop ? pw_context_new(pw_thread_loop_get_loop(loop), nullptr, 0) : nullptr;
        if (!context || pw_thread_loop_start(loop) < 0) {
            if (context)
                pw_context_destroy(context);
            if (loop)
                pw_thread_loop_destroy(loop);
            loop = nullptr;
            context = nullptr;
            return false;
        }
    }
    pw_thread_loop_lock(loop);
    core = pw_context_connect(context, nullptr, 0);
    if (core)
        pw_core_add_listener(core, &coreListener, &coreEvents(), this);
    pw_thread_loop_unlock(loop);
    return core != nullptr;
}

void AudioCapture::Platform::disconnect() {
    if (!loop)
        return;
    pw_thread_loop_lock(loop);
    drop(recorder);
    drop(player);
    if (core) {
        spa_hook_remove(&coreListener);
        pw_core_disconnect(core);
        core = nullptr;
    }
    pw_thread_loop_unlock(loop);
}

void AudioCapture::Platform::drop(std::unique_ptr<Stream> &stream) {
    if (!stream)
        return;
    spa_hook_remove(&stream->listener);
    pw_stream_destroy(stream->stream);
    stream.reset();
}

void AudioCapture::setUp() {
    m_platform = new Platform(this);
    Platform *p = m_platform;
    connect(&p->dump, &QProcess::finished, this, [p] { p->dumped(); });
    p->dumpWatch.setSingleShot(true);
    p->dumpWatch.setInterval(5000);
    connect(&p->dumpWatch, &QTimer::timeout, this, [p] { p->dump.kill(); });
    p->looking.setSingleShot(true);
    connect(&p->looking, &QTimer::timeout, this, [p] { p->lookAround(); });
    p->toTake.setSingleShot(true);
    connect(&p->toTake, &QTimer::timeout, this, [p] { p->takeMessages(); });
    p->gaps.setInterval(int(Gap / 2));
    connect(&p->gaps, &QTimer::timeout, this, [p] { p->fillGap(); });
    connect(&p->dump, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && p->resolving) {
            p->resolving = false;
            setError(tr("pw-dump was not found, so Trance can't find %1.").arg(m_source.mid(4)));
        }
    });
}

void AudioCapture::tearDown() {
    // A listing cut short here has nobody left to tell.
    disconnect(&m_platform->dump, nullptr, this, nullptr);
    m_platform->dumpWatch.stop();
    if (m_platform->dump.state() != QProcess::NotRunning) {
        m_platform->dump.kill();
        m_platform->dump.waitForFinished(500);
    }
    // PipeWire's thread stops before the analyzer it feeds can go.
    delete m_platform;
    m_platform = nullptr;
}

void AudioCapture::open() {
    Platform &p = *m_platform;
    if (!p.gaps.isActive()) {
        p.arrived = now();
        p.gaps.start();
    }
    if (p.recorder || p.resolving)
        return;
    if (!p.connect()) {
        setError(tr("Could not reach PipeWire, which Trance listens through. Trying again…"));
        m_retry.start(2000);
        return;
    }
    if (m_source.startsWith("app:")) {
        // An application's stream comes and goes with its sound and gets a
        // new number each time, so it is looked up by name at the moment of
        // listening. dumped() carries on from here.
        p.resolving = true;
        p.startDump();
        return;
    }
    if (m_source == "demo") {
        if (p.demo.isEmpty())
            p.demo = demoTrack();
        // Not tried again: what is built in doesn't mend.
        if (p.demo.isEmpty()) {
            setError(tr("The demo track could not be read."));
            return;
        }
        p.play();
        p.capture({"demo", DemoNode});
        return;
    }
    if (m_source.startsWith("output:"))
        p.capture({"sink", m_source.mid(7)});
    else if (m_source.startsWith("input:"))
        p.capture({"source", m_source.mid(6)});
    else
        p.capture({m_source == "microphone" ? "source" : "sink"});
}

void AudioCapture::close() {
    Platform &p = *m_platform;
    p.resolving = false;
    p.lookingAround = false;
    p.looking.stop();
    p.gaps.stop();
    p.tapped = -1;
    if (p.loop) {
        pw_thread_loop_lock(p.loop);
        p.drop(p.recorder);
        p.drop(p.player);
        pw_thread_loop_unlock(p.loop);
    }
    p.demo.clear();
    ++p.generation;
    m_analyzer->setGeneration(p.generation);
}

void AudioCapture::Platform::capture(const QStringList &target, bool switching) {
    pw_thread_loop_lock(loop);
    drop(recorder);
    auto made = std::make_unique<Stream>();
    made->p = this;
    made->id = ++lastId;
    made->generation = generation;
    pw_properties *props =
        pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Music",
                          PW_KEY_NODE_NAME, OwnNode, PW_KEY_MEDIA_NAME, "Trance", PW_KEY_APP_NAME, "Trance",
                          PW_KEY_NODE_LATENCY, Latency, nullptr);
    // Recording a sink (rather than a source) is what makes this "what the
    // speakers play"; leaving the target unset lets PipeWire follow the
    // default device when it changes.
    if (target.first() == "sink")
        pw_properties_set(props, PW_KEY_STREAM_CAPTURE_SINK, "true");
    if (target.size() > 1) {
        pw_properties_set(props, PW_KEY_TARGET_OBJECT, target.at(1).toUtf8().constData());
        // If the chosen thing is not there, or goes away, stop rather than
        // quietly listen to the default instead: the retry finds it again
        // when it is back.
        pw_properties_set(props, PW_KEY_NODE_DONT_RECONNECT, "true");
        pw_properties_set(props, "node.dont-fallback", "true");
    }
    made->stream = pw_stream_new(core, "Trance", props);
    if (made->stream) {
        pw_stream_add_listener(made->stream, &made->listener, &recorderEvents(), made.get());
        uint8_t buffer[1024];
        spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
        const spa_pod *params[] = {rawFormat(&builder, SPA_AUDIO_FORMAT_F32, uint32_t(q->m_analyzer->sampleRate()))};
        pw_stream_connect(made->stream, PW_DIRECTION_INPUT, PW_ID_ANY,
                          pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS |
                                          PW_STREAM_FLAG_RT_PROCESS),
                          params, 1);
        recorder = std::move(made);
    }
    pw_thread_loop_unlock(loop);
    if (!recorder) {
        q->lost(tr("PipeWire would not make a stream."));
        return;
    }
    tapped = target.first() == "stream" ? target.at(1).toLongLong() : -1;
    if (tapped >= 0) {
        // A stream changed to while looking around keeps the quiet it was
        // found in, and how often to look again: two that run in silence
        // are then changed between ever less often.
        if (!switching) {
            sounded = now();
            looking.setInterval(2000);
        }
        looking.start();
    }
}

void AudioCapture::Platform::play() {
    if (player)
        return;
    demoAt = 0;
    pw_thread_loop_lock(loop);
    auto made = std::make_unique<Stream>();
    made->p = this;
    made->id = ++lastId;
    pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_ROLE, "Music", PW_KEY_NODE_NAME,
        DemoNode, PW_KEY_MEDIA_NAME, "Demo track", PW_KEY_APP_NAME, "Trance", PW_KEY_NODE_LATENCY, Latency, nullptr);
    made->stream = pw_stream_new(core, "Demo track", props);
    if (made->stream) {
        pw_stream_add_listener(made->stream, &made->listener, &playerEvents(), made.get());
        uint8_t buffer[1024];
        spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
        const spa_pod *params[] = {rawFormat(&builder, SPA_AUDIO_FORMAT_S16, uint32_t(DemoRate))};
        pw_stream_connect(made->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                          pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS |
                                          PW_STREAM_FLAG_RT_PROCESS),
                          params, 1);
        player = std::move(made);
    }
    pw_thread_loop_unlock(loop);
}

// PipeWire's data thread: what was recorded goes to the analyzer.
void AudioCapture::Platform::captured(void *data) {
    auto *stream = static_cast<Stream *>(data);
    Platform *p = stream->p;
    pw_buffer *buffer = pw_stream_dequeue_buffer(stream->stream);
    if (!buffer)
        return;
    const spa_data &block = buffer->buffer->datas[0];
    if (block.data && block.chunk) {
        const uint32_t offset = std::min(block.chunk->offset, block.maxsize);
        const uint32_t size = std::min(block.chunk->size, block.maxsize - offset);
        const auto *samples = reinterpret_cast<const float *>(static_cast<const uint8_t *>(block.data) + offset);
        const int frames = int(size / (2 * sizeof(float)));
        if (frames > 0) {
            p->q->m_analyzer->push(samples, frames, stream->generation);
            p->arrived = now();
            const bool sound = std::any_of(samples, samples + 2 * frames, [](float sample) { return sample != 0.f; });
            if (sound)
                p->sounded = now();
            if (!stream->told || (sound && !stream->toldSound)) {
                stream->told = true;
                stream->toldSound = stream->toldSound || sound;
                p->tell([p, id = stream->id, sound] { p->heard(id, sound); });
            }
        }
    }
    pw_stream_queue_buffer(stream->stream, buffer);
}

// PipeWire's data thread: the demo track, round and round.
void AudioCapture::Platform::playing(void *data) {
    auto *stream = static_cast<Stream *>(data);
    Platform *p = stream->p;
    pw_buffer *buffer = pw_stream_dequeue_buffer(stream->stream);
    if (!buffer)
        return;
    spa_data &block = buffer->buffer->datas[0];
    constexpr uint32_t Stride = 2 * sizeof(qint16);
    if (block.data && block.chunk && !p->demo.isEmpty()) {
        uint32_t frames = block.maxsize / Stride;
        if (buffer->requested)
            frames = std::min(frames, uint32_t(buffer->requested));
        auto *out = static_cast<char *>(block.data);
        const qsizetype wanted = qsizetype(frames) * Stride;
        for (qsizetype written = 0; written < wanted;) {
            const qsizetype run = std::min(wanted - written, p->demo.size() - p->demoAt);
            std::memcpy(out + written, p->demo.constData() + p->demoAt, size_t(run));
            written += run;
            p->demoAt = (p->demoAt + run) % p->demo.size();
        }
        block.chunk->offset = 0;
        block.chunk->stride = int32_t(Stride);
        block.chunk->size = uint32_t(wanted);
    }
    pw_stream_queue_buffer(stream->stream, buffer);
}

// PipeWire's loop thread: a stream that stopped working is reported to the
// window, which tries again.
void AudioCapture::Platform::stateChanged(void *data, pw_stream_state, pw_stream_state state, const char *error) {
    auto *stream = static_cast<Stream *>(data);
    if (state != PW_STREAM_STATE_ERROR && state != PW_STREAM_STATE_UNCONNECTED)
        return;
    Platform *p = stream->p;
    p->tell([p, id = stream->id, why = QString::fromUtf8(error ? error : "")] { p->failed(id, why); });
}

// PipeWire's loop thread: PipeWire itself went away (restarted, or stopped).
void AudioCapture::Platform::coreError(void *data, uint32_t id, int, int res, const char *message) {
    if (id != PW_ID_CORE || res != -EPIPE)
        return;
    auto *p = static_cast<Platform *>(data);
    p->tell([p, why = QString::fromUtf8(message ? message : "")] {
        p->disconnect();
        p->failed(0, why);
    });
}

void AudioCapture::Platform::tell(std::function<void()> message) {
    {
        std::lock_guard lock(telling);
        messages.push_back(std::move(message));
    }
    QMetaObject::invokeMethod(&toTake, "start", Qt::QueuedConnection);
}

void AudioCapture::Platform::takeMessages() {
    std::vector<std::function<void()>> taken;
    {
        std::lock_guard lock(telling);
        taken.swap(messages);
    }
    for (const auto &message : taken)
        message();
}

void AudioCapture::Platform::heard(quint64 id, bool sound) {
    if (!recorder || recorder->id != id)
        return;
    if (sound && tapped >= 0 && looking.interval() != 2000)
        looking.setInterval(2000);
    q->hearing(sound);
}

void AudioCapture::Platform::failed(quint64 id, const QString &why) {
    // From a stream that has been replaced since: nothing to do.
    const bool ours = id == 0 || (recorder && recorder->id == id) || (player && player->id == id);
    if (!ours)
        return;
    looking.stop();
    // The recorder is tried again. The demo track's player plays on through
    // that, as its stream may only not have been up yet when the recorder
    // looked for it; without the player, though, there is nothing to hear,
    // and both start over.
    const bool playerFailed = player && player->id == id;
    if (loop) {
        pw_thread_loop_lock(loop);
        drop(recorder);
        if (playerFailed)
            drop(player);
        pw_thread_loop_unlock(loop);
    }
    // A target that isn't there, as PipeWire says it. For the demo track
    // that is its player's stream, not a device.
    if (why.contains("target", Qt::CaseInsensitive) || why.contains("not found", Qt::CaseInsensitive))
        q->lost(q->m_source == "demo" ? tr("the demo track did not start playing.")
                                      : tr("the device is not connected."));
    else
        q->lost(why);
}

void AudioCapture::refreshSources() {
    Platform &p = *m_platform;
    if (!p.dumpProgram.isEmpty())
        p.startDump();
}

void AudioCapture::Platform::startDump() {
    if (dump.state() != QProcess::NotRunning)
        return;
    dump.start(dumpProgram.isEmpty() ? QString("pw-dump") : dumpProgram, {});
    dumpWatch.start();
}

void AudioCapture::Platform::lookAround() {
    if (tapped < 0 || !recorder)
        return;
    if (now() - sounded < 3000) {
        looking.start(2000);
        return;
    }
    lookingAround = true;
    startDump();
    looking.start(qMin(2 * looking.interval(), 10000));
}

void AudioCapture::Platform::fillGap() {
    const qint64 time = now(), quiet = time - arrived;
    if (quiet < Gap)
        return;
    arrived = time;
    // Not all of a long wait, such as the computer's sleep.
    const int frames = int(Gap * q->m_analyzer->sampleRate() / 1000);
    const std::vector<float> silence(size_t(frames) * 2, 0.f);
    q->m_analyzer->push(silence.data(), frames, generation);
}

void AudioCapture::Platform::dumped() {
    dumpWatch.stop();
    const bool around = lookingAround;
    lookingAround = false;
    // Stopped, failed or cut short, what it printed may be nothing or half
    // of the list, which is not to be taken for what there is.
    const QByteArray printed = dump.readAllStandardOutput();
    const bool answered = dump.exitStatus() == QProcess::NormalExit && dump.exitCode() == 0 && !printed.isEmpty();
    const QList<Node> nodes = answered ? parseNodes(printed) : QList<Node>();
    if (answered)
        q->listed(nodes);
    if (!q->m_wanted)
        return;
    if (around && answered && !resolving && tapped >= 0) {
        // Another of the application's streams is playing while the one
        // tapped is quiet: that one is listened to instead.
        const qint64 other = streamOf(nodes, q->m_source.mid(4), true, tapped);
        if (other >= 0 && core)
            capture({"stream", QString::number(other)}, true);
        return;
    }
    if (!resolving)
        return;
    resolving = false;
    const qint64 stream = answered ? streamOf(nodes, q->m_source.mid(4), false) : -1;
    if (stream >= 0 && core)
        capture({"stream", QString::number(stream)});
    else
        q->lost({});
}

bool AudioCapture::listNodes(QList<Node> *nodes, QString *error) {
    QProcess dump;
    dump.start("pw-dump", QStringList());
    if (!dump.waitForFinished(4000) || dump.exitStatus() != QProcess::NormalExit) {
        *error = "Could not ask PipeWire (pw-dump) what is playing.";
        return false;
    }
    *nodes = parseNodes(dump.readAllStandardOutput());
    return true;
}

QList<AudioCapture::Node> AudioCapture::parseNodes(const QByteArray &dump) {
    // A sound card, as far as naming and plugging go. One card shows up as
    // several nodes, one for each of its sockets.
    struct Route {
        QString direction;
        QList<int> sockets;
        bool unplugged = false;
    };
    struct Card {
        QString description;
        bool builtIn = false;
        QList<Route> routes;
    };
    QHash<int, Card> cards;
    QHash<int, int> cardOf, socketOf; // by position in the list of nodes

    QList<Node> nodes;
    const QJsonArray objects = QJsonDocument::fromJson(dump).array();
    for (const auto &value : objects) {
        const QJsonObject object = value.toObject();
        const QJsonObject info = object.value("info").toObject();
        const QJsonObject props = info.value("props").toObject();
        const QString type = object.value("type").toString();
        if (type == "PipeWire:Interface:Device") {
            Card card;
            card.description = props.value("device.description").toString();
            card.builtIn = props.value("device.bus").toString() == "pci" ||
                           props.value("device.form-factor").toString() == "internal";
            for (const auto &entry : info.value("params").toObject().value("EnumRoute").toArray()) {
                const QJsonObject route = entry.toObject();
                Route parsed;
                parsed.direction = route.value("direction").toString();
                parsed.unplugged = route.value("available").toString() == "no";
                for (const auto &socket : route.value("devices").toArray())
                    parsed.sockets << socket.toInt(-1);
                card.routes << parsed;
            }
            cards.insert(object.value("id").toInt(-1), card);
            continue;
        }
        if (type != "PipeWire:Interface:Node")
            continue;
        Node node;
        const QString mediaClass = props.value("media.class").toString();
        if (mediaClass == "Stream/Output/Audio")
            node.kind = Node::Application;
        else if (mediaClass == "Audio/Sink")
            node.kind = Node::Output;
        else if (mediaClass == "Audio/Source")
            node.kind = Node::Input;
        else
            continue;
        node.name = props.value("node.name").toString();
        if (node.name == OwnNode || node.name == DemoNode)
            continue;
        node.application = props.value("application.name").toString();
        if (node.application.isEmpty())
            node.application = props.value("application.process.binary").toString();
        if (node.application.isEmpty())
            node.application = node.name;
        node.description = props.value("node.description").toString();
        if (node.description.isEmpty())
            node.description = props.value("node.nick").toString();
        if (node.description.isEmpty())
            node.description = node.name;
        node.label = node.description;
        node.serial = qint64(props.value("object.serial").toDouble(-1));
        node.running = info.value("state").toString() == "running";
        if (props.contains("device.id")) {
            cardOf.insert(int(nodes.size()), props.value("device.id").toInt(-1));
            socketOf.insert(int(nodes.size()), props.value("card.profile.device").toInt(-1));
        }
        nodes.append(node);
    }

    // The cards may come after their nodes in the dump, so the two are put
    // together only now.
    for (int i = 0; i < nodes.size(); ++i) {
        Node &node = nodes[i];
        if (node.kind == Node::Application || !cards.contains(cardOf.value(i, -1)))
            continue;
        const Card &card = cards[cardOf[i]];
        // Unplugged when every way sound could get in or out of this socket
        // says so. A card that can't tell ("unknown") counts as plugged.
        const QString direction = node.kind == Node::Output ? "Output" : "Input";
        int ways = 0, unplugged = 0;
        for (const Route &route : card.routes) {
            if (route.direction != direction || !route.sockets.contains(socketOf.value(i, -1)))
                continue;
            ++ways;
            unplugged += route.unplugged;
        }
        node.available = ways == 0 || unplugged < ways;
        // PipeWire names a socket "<card> <socket>". For the computer's own
        // sound card the card's name is a chipset nobody knows it by, so the
        // socket is the name ("Speaker"). For anything plugged in it is the
        // other way round: the device's name says it, unless it has several
        // sockets of the kind.
        int siblings = 0;
        for (int j = 0; j < nodes.size(); ++j)
            siblings += cardOf.value(j, -2) == cardOf[i] && nodes[j].kind == node.kind;
        if (card.description.isEmpty())
            continue;
        if (card.builtIn) {
            if (node.description.startsWith(card.description + ' '))
                node.label = node.description.mid(card.description.size() + 1).trimmed();
        } else if (siblings == 1) {
            node.label = card.description;
        }
        if (node.label.isEmpty())
            node.label = node.description;
    }
    // Two devices that would be called the same keep their whole names.
    QStringList shortNames;
    for (const Node &node : nodes)
        shortNames << node.label;
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes[i].kind == Node::Application)
            continue;
        for (int j = 0; j < nodes.size(); ++j)
            if (j != i && nodes[j].kind == nodes[i].kind && shortNames[j] == shortNames[i])
                nodes[i].label = nodes[i].description;
    }
    return nodes;
}
