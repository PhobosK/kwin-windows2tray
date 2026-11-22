#include "sessiontermination.h"
#include "logging.h"
#include "rules.h"
#include "sessionprocess.h"
#include <QUuid>
#include <algorithm>
#include <cerrno>
#include <cstring>

#include <QDBusConnection>
#include <QDebug>
#include <QFileInfo>
#include <QMetaEnum>
#include <QMetaProperty>
#include <QSet>
#include <QThread>
#include <dlfcn.h>
#if __has_include(<linux/pidfd.h>)
#include <linux/pidfd.h>
#endif
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
const char libraryAnchor = 0;

struct ProcessHandle {
    int fd;
    explicit ProcessHandle(int descriptor) : fd(descriptor) {}
    ~ProcessHandle() {
        if (fd >= 0)
            close(fd);
    }
    ProcessHandle(const ProcessHandle &) = delete;
    ProcessHandle &operator=(const ProcessHandle &) = delete;
};

// Kernel process credentials and pidfs inode identity are available together on
// Linux 6.13+. A missing ioctl or permission fails closed, without a PID fallback.
bool processIdentity(int descriptor, QByteArray &identity, qint64 &pid, QString *error = nullptr) {
    const auto fail = [error](const QString &detail) {
        if (error)
            *error = detail;
        return false;
    };
#if defined(PIDFD_GET_INFO) && defined(SYS_pidfd_send_signal)
    struct pidfd_info info{};
    info.mask = PIDFD_INFO_PID | PIDFD_INFO_CREDS | PIDFD_INFO_EXIT;
    struct stat status{};
    if (descriptor < 0)
        return fail(QStringLiteral("open peer pidfd: %1").arg(QString::fromLocal8Bit(strerror(errno))));
    if (ioctl(descriptor, PIDFD_GET_INFO, &info) != 0)
        return fail(QStringLiteral("PIDFD_GET_INFO: %1").arg(QString::fromLocal8Bit(strerror(errno))));
    if ((info.mask & (PIDFD_INFO_PID | PIDFD_INFO_CREDS)) != (PIDFD_INFO_PID | PIDFD_INFO_CREDS) ||
        (info.mask & PIDFD_INFO_EXIT) || info.pid <= 1 || info.pid != info.tgid || info.pid == uint(getpid()) ||
        info.pid == uint(getppid()) || info.ruid != geteuid() || info.euid != geteuid() || info.suid != geteuid())
        return fail(QStringLiteral("Peer is exited, protected, or has unverifiable process credentials"));
    if (fstat(descriptor, &status) != 0 || status.st_ino == 0)
        return fail(QStringLiteral("pidfd identity: %1").arg(QString::fromLocal8Bit(strerror(errno))));
    pid = info.pid;
    identity = QByteArray::number(qulonglong(status.st_dev)) + ':' + QByteArray::number(qulonglong(status.st_ino));
    return true;
#else
    Q_UNUSED(descriptor)
    Q_UNUSED(identity)
    Q_UNUSED(pid)
    return fail(QStringLiteral("Process-handle authentication is unavailable in this build"));
#endif
}
} // namespace

bool kernelSupportsProcessIdentity() {
#if defined(PIDFD_GET_INFO) && defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
    const ProcessHandle self(syscall(SYS_pidfd_open, getpid(), 0));
    struct pidfd_info info{};
    info.mask = PIDFD_INFO_PID | PIDFD_INFO_CREDS;
    return self.fd >= 0 && ioctl(self.fd, PIDFD_GET_INFO, &info) == 0 &&
           (info.mask & (PIDFD_INFO_PID | PIDFD_INFO_CREDS)) == (PIDFD_INFO_PID | PIDFD_INFO_CREDS);
#else
    return false;
#endif
}

QString sessionProcessPluginPath() {
    // Resolve beside this loaded library, including user-prefix and staged installs.
    Dl_info info{};
    if (!dladdr(&libraryAnchor, &info) || !info.dli_fname)
        return {};
    return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath() + QStringLiteral("/sessionprocess.so");
}

namespace {
QObject *effectsHandler() {
    auto source = QDBusConnection::sessionBus().objectRegisteredAt(QStringLiteral("/Effects"));
    if (!source || source->thread() != QThread::currentThread() || !source->inherits("KWin::EffectsHandler"))
        return nullptr;
    return source;
}

QMetaProperty sessionStateProperty(const QObject *source) {
    if (!source)
        return {};
    const auto meta = source->metaObject();
    const auto property = meta->property(meta->indexOfProperty("sessionState"));
    if (!property.isReadable() || !property.isEnumType() || !property.hasNotifySignal())
        return {};
    const auto states = property.enumerator();
    bool hasNormal = false;
    bool hasQuitting = false;
    states.keyToValue("Normal", &hasNormal);
    states.keyToValue("Quitting", &hasQuitting);
    return hasNormal && hasQuitting ? property : QMetaProperty{};
}
} // namespace

SessionTermination::SessionTermination(QObject *parent) : QObject(parent) {
    m_dispatch.setSingleShot(true);
    connect(&m_dispatch, &QTimer::timeout, this, [this]() {
        if (currentState() != State::Quitting)
            return;
        QPointer<SessionTermination> self(this);
        m_delivering = true;
        Q_EMIT closingRequested(); // The QML handler supplies Workspace.windows synchronously.
        if (self)
            self->m_delivering = false;
    });
}

bool SessionTermination::supported() {
    return sessionStateProperty(effectsHandler()).isValid();
}

void SessionTermination::observe(bool enabled) {
    auto source = enabled ? effectsHandler() : nullptr;
    if (source == m_source && (source || !m_property.isValid()))
        return;
    m_dispatch.stop();
    m_delivering = false;
    ++m_generation;
    disconnect(m_stateConnection);
    m_source.clear();
    m_property = sessionStateProperty(source);
    if (m_property.isValid()) {
        const auto slot = staticMetaObject.method(staticMetaObject.indexOfSlot("stateChanged()"));
        // KWin forwards SessionManager state changes on the same object that provides the value.
        // Read it at emission. A queued notification can otherwise survive disconnect and rebind.
        m_stateConnection = connect(source, m_property.notifySignal(), this, slot, Qt::DirectConnection);
        if (m_stateConnection)
            m_source = source;
    }
    // First observation establishes a baseline, including after compositor recreation.
    m_lastState = currentState();
}

SessionTermination::State SessionTermination::currentState() const {
    if (!m_source || m_source != effectsHandler())
        return State::Unknown;
    bool valid = false;
    const auto value = m_property.read(m_source).toInt(&valid);
    const auto name = valid ? m_property.enumerator().valueToKey(value) : nullptr;
    if (!name)
        return State::Unknown;
    if (qstrcmp(name, "Quitting") == 0)
        return State::Quitting;
    if (qstrcmp(name, "Normal") == 0 || qstrcmp(name, "Saving") == 0)
        return State::NotQuitting;
    return State::Unknown;
}

void SessionTermination::stateChanged() {
    // Session state belongs to KWin's main thread. Ignore foreign emissions before touching it.
    if (QThread::currentThread() != thread() || !m_source || sender() != m_source)
        return;
    const auto state = currentState();
    if (state == m_lastState)
        return;
    ++m_generation;
    m_delivering = false;
    m_dispatch.stop();
    if (m_lastState == State::NotQuitting && state == State::Quitting)
        m_dispatch.start(0);
    m_lastState = state;
}

bool SessionTermination::canTerminate() const {
    return m_delivering && currentState() == State::Quitting;
}

void SessionTermination::terminate(const QVariantList &windows, const QVariantList &rules,
                                   const SessionProcess &process) {
    if (!canTerminate())
        return;
    m_delivering = false; // Consume the request once, even if the same QML handler calls twice.
    const auto generation = m_generation;
    QVariantList activeRules;
    for (const auto &value : rules) {
        const auto rule = value.toMap();
        if (rule.value(QStringLiteral("enabled")).toBool() &&
            rule.value(QStringLiteral("behavior")).toMap().value(QStringLiteral("terminateOnLogout")).toBool())
            activeRules.append(value);
    }
    if (activeRules.isEmpty())
        return;
    QList<QPointer<QObject>> nativeWindows;
    QSet<QByteArray> blocked;
    QSet<qint64> unverifiedPids;
    for (const auto &value : windows) {
        if (generation != m_generation)
            return;
        auto window = value.value<QObject *>();
        if (!window || window->thread() != thread() || !window->inherits("KWin::Window") ||
            window->property("deleted").toBool())
            continue;
        nativeWindows.append(window);
        const auto info = Windows2Tray::windowProperties(window);
        const bool selected = std::any_of(activeRules.cbegin(), activeRules.cend(), [&](const auto &rule) {
            return Windows2Tray::matchFailure(rule.toMap(), info).isEmpty();
        });
        if (!selected) {
            const ProcessHandle handle(process.openProcess(window));
            QByteArray identity;
            qint64 pid = -1;
            if (processIdentity(handle.fd, identity, pid))
                blocked.insert(identity);
            else
                unverifiedPids.insert(
                    window->property("pid").toLongLong()); // Conservative exclusion, never authorization.
        }
    }
    QSet<QByteArray> attempted;
    QSet<qint64> reportedFailures;
    for (const auto &window : nativeWindows) {
        if (generation != m_generation || currentState() != State::Quitting)
            return;
        if (!window)
            continue;
        const auto closeable = window->property("closeable");
        if (closeable.metaType().id() != QMetaType::Bool || closeable.toBool() || window->property("deleted").toBool())
            continue;
        const auto info = Windows2Tray::windowProperties(window);
        bool selected = false;
        for (const auto &value : activeRules) {
            if (Windows2Tray::matchFailure(value.toMap(), info).isEmpty()) {
                selected = true;
                break;
            }
        }
        if (!selected)
            continue;
        const ProcessHandle handle(process.openProcess(window));
        QByteArray identity;
        qint64 pid = -1;
        QString failure;
        if (!processIdentity(handle.fd, identity, pid, &failure) || blocked.contains(identity) ||
            unverifiedPids.contains(pid) || pid != window->property("pid").toLongLong()) {
            const auto reportedPid = window->property("pid").toLongLong();
            if (reportedFailures.contains(reportedPid))
                continue;
            reportedFailures.insert(reportedPid);
            Windows2Tray::log(QtWarningMsg, "SessionTermination", "authenticate", "skipped",
                               window->property("internalId").toUuid().toString(QUuid::WithoutBraces), pid,
                               failure.isEmpty()
                                   ? QStringLiteral("PID mismatch or a protected/unmatched sibling shares this process")
                                   : failure);
            continue;
        }
        if (generation != m_generation || currentState() != State::Quitting)
            return;
        if (!window || window->property("deleted").toBool() || window->property("closeable").toBool())
            continue;
        if (attempted.contains(identity))
            continue;
        attempted.insert(identity);
#if defined(SYS_pidfd_send_signal)
        if (syscall(SYS_pidfd_send_signal, handle.fd, SIGTERM, nullptr, 0) != 0)
            Windows2Tray::log(QtWarningMsg, "SessionTermination", "SIGTERM", "failed", {}, pid,
                               QString::fromLocal8Bit(strerror(errno)));
        else
            Windows2Tray::log(QtInfoMsg, "SessionTermination", "SIGTERM", "sent", {}, pid);
#endif
    }
}
