#pragma once
#include <QDBusConnection>
#include <QDBusServiceWatcher>
#include <QObject>
#include <QQueue>
#include <QSet>
#include <QTimer>
#include <QVariantMap>

// Observe the session's tray registry. Matching is advisory; it never controls another application.
class NativeTrayMonitor : public QObject {
    Q_OBJECT
  public:
    explicit NativeTrayMonitor(QObject *parent = nullptr);
    ~NativeTrayMonitor() override;
    bool hasNativeTray(const QVariantMap &window) const;
    QStringList proxyPids() const;
    bool available() const { return m_available; }
  signals:
    void changed();
  private slots:
    void requestRefresh();
    void registryItemRemoved(const QString &registration);
    void itemPropertiesChanged(const QString &, const QVariantMap &changed, const QStringList &invalidated);
    void itemStatusChanged(const QString &);

  private:
    struct Item {
        QString owner, id, desktop;
        uint pid = 0;
        bool active = false;
        bool verified = false; // Only a fresh successful item read can supply an input-recovery PID.
    };
    void refresh();
    void pump();
    void finishItem();
    void finishScan();
    void publishMatches();
    void setSubscription(const QString &endpoint, bool enable);
    void pruneSubscriptions();
    void readItem(const QString &registration, const QString &service, const QString &path);
    QDBusConnection m_bus;
    QDBusServiceWatcher m_watcher;
    QTimer m_refresh, m_deadline;
    QHash<QString, Item> m_items, m_next;
    QSet<QString> m_subscriptions;
    QQueue<QString> m_queue;
    quint64 m_generation = 0;
    QSet<uint> m_activePids;
    QSet<QString> m_activeIds;
    uint m_kwinPid = 0;
    bool m_haveRoster = false, m_needsRetry = false, m_retryAllowed = true;
    int m_pending = 0;
    bool m_busy = false, m_again = false, m_available = false, m_warnedUnavailable = false;
};
