#include "desktop.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QScreen>
#include <QSettings>
#include <QSocketNotifier>
#include <QStandardPaths>

#ifndef Q_OS_WIN
#include <cerrno>
#include <unistd.h>
#endif

#ifdef TRANCE_LAYER_SHELL
#include <LayerShellQt/Window>
#include <cstring>
#include <wayland-client.h>
#endif

#include "show.h"
#include "visualizeritem.h"

namespace desktop {

namespace {

#ifdef TRANCE_LAYER_SHELL
// Whether the compositor has a layer shell. Without one LayerShellQt would
// open an ordinary window instead. Asked on a queue of its own, so that
// nothing meant for Qt is taken.
bool hasLayerShell() {
    const auto *wayland = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    wl_display *display = wayland ? wayland->display() : nullptr;
    if (!display)
        return false;
    bool found = false;
    static const wl_registry_listener listener = {
        [](void *data, wl_registry *, uint32_t, const char *interface, uint32_t) {
            if (!std::strcmp(interface, "zwlr_layer_shell_v1"))
                *static_cast<bool *>(data) = true;
        },
        [](void *, wl_registry *, uint32_t) {}};
    wl_event_queue *queue = wl_display_create_queue(display);
    auto *asking = static_cast<wl_display *>(wl_proxy_create_wrapper(display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(asking), queue);
    wl_registry *registry = wl_display_get_registry(asking);
    wl_registry_add_listener(registry, &listener, &found);
    wl_display_roundtrip_queue(display, queue);
    wl_registry_destroy(registry);
    wl_proxy_wrapper_destroy(asking);
    wl_event_queue_destroy(queue);
    return found;
}
#endif

} // namespace

bool copyConfig(const QString &from, const QString &to, bool glass) {
    if (QFileInfo::exists(to) && !QDir(to).removeRecursively())
        return false;
    if (!QDir().mkpath(to))
        return false;
    QDirIterator files(from, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories | QDirIterator::FollowSymlinks);
    while (files.hasNext()) {
        const QString file = files.next();
        const QString copy = to + '/' + QDir(from).relativeFilePath(file);
        if (!QDir().mkpath(QFileInfo(copy).absolutePath()))
            return false;
        // One that can't be read is left out, as the window would.
        if (QFile::copy(file, copy))
            QFile::setPermissions(copy, QFile::ReadOwner | QFile::WriteOwner);
    }
    QSettings settings(to + "/settings.ini", QSettings::IniFormat);
    settings.setValue("glass", glass);
    // No overlay to show here, and with it on the sources are asked after
    // every 5 s.
    settings.setValue("debug", false);
    if (settings.value("source").toString() == "demo")
        settings.setValue("source", "system");
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool Dismissal::eventFilter(QObject *watched, QEvent *event) {
    switch (event->type()) {
    case QEvent::KeyPress:
        // A key still held from starting it is nobody coming back.
        if (!static_cast<QKeyEvent *>(event)->isAutoRepeat())
            emit dismissed();
        break;
    case QEvent::MouseButtonPress:
    case QEvent::Wheel:
    case QEvent::TouchBegin:
    case QEvent::TabletPress:
        emit dismissed();
        break;
    case QEvent::MouseMove: {
        const QPointF at = static_cast<QMouseEvent *>(event)->position();
        const auto seen = m_seen.constFind(watched);
        if (seen == m_seen.constEnd())
            m_seen.insert(watched, at);
        else if ((at - *seen).manhattanLength() > 10)
            emit dismissed();
        break;
    }
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

Orders::Orders(int file, QObject *parent) : QObject(parent), m_file(file) {
#ifndef Q_OS_WIN
    m_notifier = new QSocketNotifier(file, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &Orders::readable);
#endif
}

bool Orders::listening() const { return m_notifier && m_notifier->isEnabled(); }

void Orders::readable() {
#ifndef Q_OS_WIN
    char buffer[256];
    const ssize_t got = ::read(m_file, buffer, sizeof(buffer));
    if (got < 0 && (errno == EINTR || errno == EAGAIN))
        return;
    // The end, which would otherwise be read again and again for nothing.
    if (got <= 0) {
        m_notifier->setEnabled(false);
        return;
    }
    m_line.append(buffer, qsizetype(got));
    for (qsizetype end = m_line.indexOf('\n'); end >= 0; end = m_line.indexOf('\n')) {
        const QByteArray word = m_line.left(end).trimmed();
        m_line.remove(0, end + 1);
        if (word == "hide" || word == "show")
            emit hidden(word == "hide");
    }
    // A line that goes on and on is no word.
    if (m_line.size() > 64)
        m_line.clear();
#endif
}

Session::Session() = default;

Session::~Session() {
    hide();
    if (m_lock)
        QDir(m_folder).removeRecursively();
}

bool Session::begin(const QStringList &arguments, QString *error) {
    const QString command = arguments.value(0);
    m_screensaver = command == "screensaver";
    for (const QString &option : arguments.mid(1)) {
        if (option != "--glass" || m_screensaver) {
            *error = QString("Unknown option %1\n\nUsage: trance %2").arg(option, m_screensaver ? "screensaver" : "wallpaper [--glass]");
            return false;
        }
        m_glass = true;
    }
#ifdef TRANCE_LAYER_SHELL
    if (!hasLayerShell()) {
        *error = QString("trance %1 needs a Wayland compositor with a layer shell, such as Hyprland.").arg(command);
        return false;
    }
#else
    *error = QString("This Trance was built without trance %1, which is for Linux, with layer-shell-qt.").arg(command);
    return false;
#endif
    const QString place = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/trance-" + command;
    // Only one at a time: another would draw the same twice. One that is
    // just being stopped is waited for. The lock doesn't grow old, as this
    // runs for days, but one left by a killed Trance is taken over.
    auto lock = std::make_unique<QLockFile>(place + ".lock");
    lock->setStaleLockTime(0);
    if (!lock->tryLock(1000)) {
        *error = QString("trance %1 is already running.").arg(command);
        return false;
    }
    m_folder = place;
    m_lock = std::move(lock);
    if (!copyConfig(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/trance", m_folder, m_glass)) {
        *error = "Could not write " + m_folder;
        return false;
    }
    return true;
}

void Session::show(Show &show) {
    m_show = &show;
    // The copy always has the preset the window showed last. Another each
    // time, unless the window holds on to its own.
    if (!show.settings().locked())
        show.random();
    // A screen unplugged takes its window along; the next one gets a new one.
    QGuiApplication::setQuitOnLastWindowClosed(false);
    QObject::connect(&m_dismissal, &Dismissal::dismissed, qGuiApp, &QCoreApplication::quit);
    QObject::connect(qGuiApp, &QGuiApplication::screenAdded, &m_dismissal, [this](QScreen *screen) { cover(screen); });
    QObject::connect(qGuiApp, &QGuiApplication::screenRemoved, &m_dismissal,
                     [this](QScreen *screen) {
                         QQuickWindow *window = m_windows.take(screen);
                         m_dismissal.forget(window);
                         delete window;
                     });
    for (QScreen *screen : QGuiApplication::screens())
        cover(screen);
#ifndef Q_OS_WIN
    // Not from a terminal: its input is the person's, and reading it from
    // the background, as after `trance wallpaper &`, would stop Trance.
    if (!m_screensaver && !isatty(STDIN_FILENO)) {
        m_orders = std::make_unique<Orders>(STDIN_FILENO);
        QObject::connect(m_orders.get(), &Orders::hidden, m_orders.get(), [this](bool hidden) { setHidden(hidden); });
    }
#endif
}

// Hidden, its windows are taken off the desktop and draw nothing, but what
// they draw is kept, and so is what it hears: showing them again goes on
// from there in a frame, where starting over would take a tenth of a second
// and another preset. The timed change waits too, or the preset shown again
// would fade at once into one nobody saw coming.
void Session::setHidden(bool hidden) {
    m_hidden = hidden;
    if (m_show)
        m_show->setHeld(hidden);
    for (QQuickWindow *window : std::as_const(m_windows))
        window->setVisible(!hidden);
}

void Session::hide() {
    qDeleteAll(m_windows);
    m_windows.clear();
}

void Session::cover(QScreen *screen) {
#ifdef TRANCE_LAYER_SHELL
    // What Qt has in place of a screen while there is none.
    if (screen->geometry().isEmpty())
        return;
    auto *window = new QQuickWindow;
    m_windows.insert(screen, window);
    window->setScreen(screen);
    window->setColor(m_glass ? Qt::transparent : Qt::black);
    using Layer = LayerShellQt::Window;
    Layer *layer = Layer::get(window);
    layer->setAnchors(Layer::Anchors(Layer::AnchorTop | Layer::AnchorBottom | Layer::AnchorLeft | Layer::AnchorRight));
    // Under the bar too, rather than beside it.
    layer->setExclusiveZone(-1);
    layer->setScreen(screen);
    if (m_screensaver) {
        layer->setScope(ScreensaverScope);
        layer->setLayer(Layer::LayerOverlay);
        layer->setKeyboardInteractivity(Layer::KeyboardInteractivityExclusive);
        // Hidden on this window only, so that nothing has to bring it back.
        window->setCursor(Qt::BlankCursor);
        window->installEventFilter(&m_dismissal);
    } else {
        // Over the desktop's own wallpaper, which stays as it is for when
        // this one goes, and gets the clicks.
        layer->setScope(WallpaperScope);
        layer->setLayer(Layer::LayerBottom);
        layer->setKeyboardInteractivity(Layer::KeyboardInteractivityNone);
        window->setFlags(Qt::FramelessWindowHint | Qt::WindowTransparentForInput);
    }
    // Given its window once it is made, which it has to see happen to draw.
    // Made as the content's child, not only placed in it (a parent item
    // alone doesn't own it), so it goes with its window.
    auto *picture = new VisualizerItem(window->contentItem());
    const auto fit = [window, picture] { picture->setSize(window->size()); };
    QObject::connect(window, &QWindow::widthChanged, picture, fit);
    QObject::connect(window, &QWindow::heightChanged, picture, fit);
    window->setGeometry(screen->geometry());
    fit();
    window->setVisible(!m_hidden);
#else
    Q_UNUSED(screen)
#endif
}

} // namespace desktop
