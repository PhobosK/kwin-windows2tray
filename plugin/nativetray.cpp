#include "nativetray.h"
#include "applicationidentity.h"
#include "diagnostics.h"
#include "rules.h"
#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QFileInfo>
#include <QRegularExpression>
#include <utility>

namespace {
constexpr int RefreshDelay = 100;
constexpr auto Watcher = "org.kde.StatusNotifierWatcher";
QDBusMessage call(const QString &service, const QString &path, const QString &interface, const QString &method,
                  const QVariantList &arguments = {}) {
    auto message = QDBusMessage::createMethodCall(service, path, interface, method);
    message.setArguments(arguments);
    return message;
}
template <typename T, typename Done>
void query(const QDBusConnection &bus, const QDBusMessage &message, QObject *context, Done done) {
    auto watcher = new QDBusPendingCallWatcher(bus.asyncCall(message, 2000), context);
    const auto finish = [watcher, done]() {
        QDBusPendingReply<T> reply = *watcher;
        watcher->deleteLater();
        done(reply);
    };
    if (watcher->isFinished())
        QTimer::singleShot(0, context, finish);
    else
        QObject::connect(watcher, &QDBusPendingCallWatcher::finished, context, finish);
}
QDBusMessage daemon(const QString &method, const QString &name) {
    return call(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                QStringLiteral("org.freedesktop.DBus"), method, {name});
}
} // namespace

NativeTrayMonitor::NativeTrayMonitor(QObject *parent)
    : QObject(parent), m_bus(QDBusConnection::sessionBus()),
      m_watcher(QString::fromLatin1(Watcher), m_bus, QDBusServiceWatcher::WatchForOwnerChange, this) {
    // Reading the registry also depends on identifying KWin's own tray items.
    m_watcher.addWatchedService(QStringLiteral("org.kde.KWin"));
    m_refresh.setSingleShot(true);
    connect(&m_refresh, &QTimer::timeout, this, &NativeTrayMonitor::refresh);
    connect(&m_watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString &service, const QString &, const QString &newOwner) {
        ++m_generation;
        m_deadline.stop();
        m_next.clear();
        m_queue.clear();
        m_busy = false;
        m_pending = 0;
        m_available = false;
        if (newOwner.isEmpty() || service == QLatin1String("org.kde.KWin"))
            m_items.clear();
        pruneSubscriptions();
        requestRefresh();
        publishMatches();
    });
    m_bus.connect(QString::fromLatin1(Watcher), QStringLiteral("/StatusNotifierWatcher"), QString::fromLatin1(Watcher),
                  QStringLiteral("StatusNotifierItemRegistered"), this, SLOT(requestRefresh()));
    m_bus.connect(QString::fromLatin1(Watcher), QStringLiteral("/StatusNotifierWatcher"), QString::fromLatin1(Watcher),
                  QStringLiteral("StatusNotifierItemUnregistered"), this, SLOT(registryItemRemoved(QString)));
    m_deadline.setSingleShot(true);
    m_deadline.setInterval(3500);
    connect(&m_deadline, &QTimer::timeout, this, [this]() {
        // Publish what is known at the deadline. Each outstanding call has its
        // own timeout, so a slow item or a long queue can still finish later.
        if (m_again)
            finishScan();
        else if (m_haveRoster) {
            m_items = m_next;
            publishMatches();
        }
    });
    QTimer::singleShot(0, this, &NativeTrayMonitor::requestRefresh);
}

NativeTrayMonitor::~NativeTrayMonitor() {
    m_bus.disconnect(QString::fromLatin1(Watcher), QStringLiteral("/StatusNotifierWatcher"),
                     QString::fromLatin1(Watcher), QStringLiteral("StatusNotifierItemRegistered"), this,
                     SLOT(requestRefresh()));
    m_bus.disconnect(QString::fromLatin1(Watcher), QStringLiteral("/StatusNotifierWatcher"),
                     QString::fromLatin1(Watcher), QStringLiteral("StatusNotifierItemUnregistered"), this,
                     SLOT(registryItemRemoved(QString)));
    m_items.clear();
    pruneSubscriptions();
}

void NativeTrayMonitor::setSubscription(const QString &endpoint, bool enable) {
    const auto slash = endpoint.indexOf(QLatin1Char('/'));
    const auto owner = endpoint.left(slash), path = endpoint.mid(slash);
    const auto properties = QStringLiteral("org.freedesktop.DBus.Properties");
    const auto item = QStringLiteral("org.kde.StatusNotifierItem");
    if (enable) {
        if (m_subscriptions.contains(endpoint))
            return;
        const bool propertiesConnected = m_bus.connect(owner, path, properties, QStringLiteral("PropertiesChanged"),
                                                       this, SLOT(itemPropertiesChanged(QString, QVariantMap, QStringList)));
        const bool statusConnected = m_bus.connect(owner, path, item, QStringLiteral("NewStatus"),
                                                   this, SLOT(itemStatusChanged(QString)));
        if (propertiesConnected && statusConnected) {
            m_subscriptions.insert(endpoint);
            return;
        }
        m_needsRetry = true;
    }
    m_subscriptions.remove(endpoint);
    m_bus.disconnect(owner, path, properties, QStringLiteral("PropertiesChanged"), this,
                     SLOT(itemPropertiesChanged(QString, QVariantMap, QStringList)));
    m_bus.disconnect(owner, path, item, QStringLiteral("NewStatus"), this, SLOT(itemStatusChanged(QString)));
}

void NativeTrayMonitor::pruneSubscriptions() {
    auto obsolete = m_subscriptions;
    for (auto it = m_items.cbegin(); it != m_items.cend(); ++it) {
        const auto slash = it.key().indexOf(QLatin1Char('/'));
        obsolete.remove(it->owner + (slash < 0 ? QStringLiteral("/StatusNotifierItem") : it.key().mid(slash)));
    }
    for (const auto &endpoint : obsolete)
        setSubscription(endpoint, false);
}

void NativeTrayMonitor::publishMatches() {
    QSet<uint> pids;
    QSet<QString> ids;
    for (const auto &item : std::as_const(m_items)) {
        if (item.active) {
            pids.insert(item.pid);
            ids.insert(item.id);
            ids.insert(Windows2Tray::desktopIdentity(item.desktop));
        }
    }
    ids.remove(QString());
    if (pids == m_activePids && ids == m_activeIds)
        return;
    m_activePids.swap(pids);
    m_activeIds.swap(ids);
    Q_EMIT changed();
}

void NativeTrayMonitor::registryItemRemoved(const QString &registration) {
    requestRefresh();
    m_next.remove(registration);
    if (m_items.remove(registration))
        publishMatches();
}

void NativeTrayMonitor::requestRefresh() {
    m_retryAllowed = true;
    if (m_busy) {
        m_again = true;
        if (!m_deadline.isActive())
            finishScan();
    } else if (!m_refresh.isActive() || m_refresh.remainingTime() > RefreshDelay) {
        m_refresh.start(RefreshDelay);
    }
}

void NativeTrayMonitor::itemPropertiesChanged(const QString &interface, const QVariantMap &changed,
                                              const QStringList &invalidated) {
    if (interface != QLatin1String("org.kde.StatusNotifierItem"))
        return;
    for (const auto *key : {"Id", "DesktopEntry", "Status"})
        if (changed.contains(QLatin1String(key)) || invalidated.contains(QLatin1String(key))) {
            requestRefresh();
            return;
        }
}
void NativeTrayMonitor::itemStatusChanged(const QString &) { requestRefresh(); }

void NativeTrayMonitor::refresh() {
    m_deadline.start();
    m_busy = true;
    m_again = false;
    m_haveRoster = false;
    m_needsRetry = false;
    m_pending = 0;
    m_next.clear();
    m_queue.clear();
    const auto generation = ++m_generation;
    query<uint>(m_bus, daemon(QStringLiteral("GetConnectionUnixProcessID"), QStringLiteral("org.kde.KWin")), this,
                [this, generation](const auto &pid) {
        if (generation != m_generation)
            return;
        if (pid.isError() || !pid.value()) {
            m_available = false;
            m_needsRetry = true;
            finishScan();
            return;
        }
        m_kwinPid = pid.value();
        query<QDBusVariant>(m_bus, call(QString::fromLatin1(Watcher), QStringLiteral("/StatusNotifierWatcher"),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"),
            {QString::fromLatin1(Watcher), QStringLiteral("RegisteredStatusNotifierItems")}), this,
            [this, generation](const auto &reply) {
                if (generation != m_generation)
                    return;
                const QVariant data = reply.isError() ? QVariant{} : reply.value().variant();
                const bool wrapped = data.metaType() == QMetaType::fromType<QDBusArgument>() &&
                                     data.value<QDBusArgument>().currentSignature() == QLatin1String("as");
                m_available = wrapped || data.metaType() == QMetaType::fromType<QStringList>();
                if (!m_available) {
                    if (!m_warnedUnavailable)
                        Windows2Tray::log(QtWarningMsg, "NativeTrayMonitor", "query-watcher", "unavailable", {}, 0,
                            reply.isError() ? reply.error().message() : QStringLiteral("Expected a string array of tray registrations"));
                    m_warnedUnavailable = true;
                    m_needsRetry = true;
                    finishScan();
                    return;
                }
                m_warnedUnavailable = false;
                m_haveRoster = true;
                const auto entries = wrapped ? qdbus_cast<QStringList>(data) : data.toStringList();
                QSet<QString> seen;
                for (const auto &registration : entries.mid(0, 256)) {
                    if (registration.size() > 512 || seen.contains(registration))
                        continue;
                    seen.insert(registration);
                    m_queue.enqueue(registration);
                    const auto previous = m_items.constFind(registration);
                    if (previous != m_items.cend()) {
                        auto item = previous.value();
                        item.verified = false;
                        m_next.insert(registration, item);
                    }
                }
                pump();
            });
    });
}

void NativeTrayMonitor::pump() {
    while (m_pending < 4 && !m_queue.isEmpty()) {
        const auto registration = m_queue.dequeue();
        const auto slash = registration.indexOf(QLatin1Char('/'));
        const auto service = slash < 0 ? registration : registration.left(slash);
        const auto path = slash < 0 ? QStringLiteral("/StatusNotifierItem") : registration.mid(slash);
        static const QRegularExpression name(
            QStringLiteral("^(?::[0-9]+\\.[0-9]+|[A-Za-z_][A-Za-z0-9_-]*(?:\\.[A-Za-z0-9_-]+)+)$"));
        static const QRegularExpression object(QStringLiteral("^/(?:[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*)?$"));
        if (service.size() <= 255 && name.match(service).hasMatch() && object.match(path).hasMatch()) {
            ++m_pending;
            readItem(registration, service, path);
        }
    }
    if (!m_pending)
        finishScan();
}

void NativeTrayMonitor::readItem(const QString &registration, const QString &service, const QString &path) {
    const auto generation = m_generation;
    query<QString>(m_bus, daemon(QStringLiteral("GetNameOwner"), service), this,
                   [this, generation, registration, path](const auto &reply) {
        if (generation != m_generation)
            return;
        if (reply.isError()) {
            if (reply.error().name() == QLatin1String("org.freedesktop.DBus.Error.NameHasNoOwner") ||
                reply.error().type() == QDBusError::ServiceUnknown)
                m_next.remove(registration);
            else
                m_needsRetry = true;
            finishItem();
            return;
        }
        const auto owner = reply.value();
        if (m_next.value(registration).owner != owner)
            m_next.remove(registration);
        query<uint>(m_bus, daemon(QStringLiteral("GetConnectionUnixProcessID"), owner), this,
                    [this, generation, registration, path, owner](const auto &pidReply) {
            if (generation != m_generation)
                return;
            if (pidReply.isError()) {
                m_needsRetry = true;
                finishItem();
                return;
            }
            const uint pid = pidReply.value();
            if (!pid || pid == uint(QCoreApplication::applicationPid()) || pid == m_kwinPid) {
                m_next.remove(registration);
                finishItem();
                return;
            }
            auto &item = m_next[registration];
            item.owner = owner;
            item.pid = pid;
            setSubscription(owner + path, true);
            query<QVariantMap>(m_bus, call(owner, path, QStringLiteral("org.freedesktop.DBus.Properties"),
                QStringLiteral("GetAll"), {QStringLiteral("org.kde.StatusNotifierItem")}), this,
                [this, generation, registration](const auto &properties) {
                    if (generation != m_generation)
                        return;
                    const auto map = properties.isError() ? QVariantMap{} : properties.value();
                    const auto status = map.value(QStringLiteral("Status")).toString();
                    if (status == QLatin1String("Active") || status == QLatin1String("NeedsAttention") ||
                        status == QLatin1String("Passive")) {
                        auto &item = m_next[registration];
                        item.id = map.value(QStringLiteral("Id")).toString().left(1024);
                        item.desktop = map.value(QStringLiteral("DesktopEntry")).toString().left(1024);
                        item.active = status != QLatin1String("Passive");
                        item.verified = true;
                    } else if (properties.error().type() == QDBusError::UnknownObject ||
                               properties.error().type() == QDBusError::UnknownInterface) {
                        // The owner is still on the bus but no longer exports this item.
                        m_next.remove(registration);
                    } else {
                        m_needsRetry = true;
                    }
                    finishItem();
                });
        });
    });
}

void NativeTrayMonitor::finishItem() {
    --m_pending;
    pump();
}

void NativeTrayMonitor::finishScan() {
    ++m_generation;
    m_deadline.stop();
    m_busy = false;
    m_pending = 0;
    m_queue.clear();
    if (m_haveRoster && !m_again)
        m_items = std::move(m_next);
    pruneSubscriptions();
    if (m_needsRetry)
        Windows2Tray::log(QtDebugMsg, "NativeTrayMonitor", "read-registry", "incomplete", {}, 0,
                          QStringLiteral("Some tray data could not be verified"));
    if (m_again)
        m_refresh.start(RefreshDelay);
    else if (m_needsRetry && m_retryAllowed) {
        m_retryAllowed = false;
        m_refresh.start(1000);
    }
    publishMatches();
}

bool NativeTrayMonitor::hasNativeTray(const QVariantMap &window) const {
    if (m_activePids.isEmpty())
        return false;
    const auto pid = window.value(QStringLiteral("pid")).toUInt();
    if (pid > 1 && m_activePids.contains(pid))
        return true;
    if (m_activeIds.contains(Windows2Tray::desktopIdentity(window.value(QStringLiteral("desktopFile")).toString())) ||
        m_activeIds.contains(window.value(QStringLiteral("resourceClass")).toString()) ||
        m_activeIds.contains(window.value(QStringLiteral("resourceName")).toString()))
        return true;
    const auto app = Windows2Tray::applicationService(window);
    return app && m_activeIds.contains(app->desktopEntryName());
}

QStringList NativeTrayMonitor::proxyPids() const {
    QStringList pids;
    if (m_busy || !m_available || m_again)
        return pids;
    for (const auto &item : m_items) {
        if (!item.verified)
            continue;
        const auto executable = QFileInfo(QStringLiteral("/proc/%1/exe").arg(item.pid)).symLinkTarget();
        if (QFileInfo(executable).fileName() == QLatin1String("xembedsniproxy"))
            pids.append(QString::number(item.pid));
    }
    pids.removeDuplicates();
    return pids;
}
