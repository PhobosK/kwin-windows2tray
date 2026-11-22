#pragma once

#include "sessiontermination.h"
#include <KConfig>
#include <KDirWatch>
#include <QDBusContext>
#include <QDBusServiceWatcher>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>
#include <functional>
#include <memory>

class QDialog;
class QProcess;
class QPluginLoader;
class SessionProcess;
class NativeTrayMonitor;

class ScriptConfig : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.phobosk.Windows2Tray")
    Q_PROPERTY(QVariantMap values READ values NOTIFY valuesChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)

  public:
    explicit ScriptConfig(QObject *parent = nullptr);
    ~ScriptConfig() override;
    QVariantMap values() const { return m_values; }
    bool ready() const { return m_ready; }
    Q_INVOKABLE void prepareRuntime();
    // Monotonic deadlines for bounded startup protection, unaffected by wall-clock changes.
    Q_INVOKABLE qint64 monotonicMilliseconds() const { return m_elapsed.elapsed(); }
    Q_INVOKABLE bool requestWindowClose(QObject *window);
    Q_INVOKABLE void logDiagnostic(const QString &operation, const QString &window = {});
    Q_INVOKABLE void showAbout();
    Q_INVOKABLE void configure();
    Q_INVOKABLE void addAutomaticRule();
    Q_INVOKABLE bool hasNativeTray(const QVariantMap &window) const;
    Q_INVOKABLE bool isProtected(const QVariantMap &window) const;
    Q_INVOKABLE QStringList matchingRules(const QVariantMap &window) const;
    Q_INVOKABLE void terminateSessionWindows(const QVariantList &windows);
    Q_INVOKABLE QVariantMap matchingBehavior(const QVariantMap &window) const;
    Q_INVOKABLE void traceDiagnostic(const QString &event, const QString &window);
    Q_INVOKABLE void setTrayCount(int count);
    Q_INVOKABLE void setWindows(const QVariantList &windows) {
        if (m_windowReply)
            *m_windowReply = windows;
    }

  public slots:
    Q_SCRIPTABLE QVariantMap featureAvailability();
    Q_SCRIPTABLE QVariantList windows();
    Q_SCRIPTABLE bool reserveWindowDetection(const QString &token);
    Q_SCRIPTABLE bool beginWindowDetection(const QString &token); // Older settings modules.
    Q_SCRIPTABLE void endWindowDetection(const QString &token);
    Q_SCRIPTABLE bool applyAutomaticRule(const QString &windowId, const QString &ruleId);

  signals:
    void readyChanged();
    Q_SCRIPTABLE void featureAvailabilityChanged();
    void sessionClosing();
    void valuesChanged();
    void reconciliationRequested();
    void nativeTrayChanged();
    void windowsRequested();
    void windowRequested(const QString &windowId);
    void windowDetectionChanged(bool active); // Retained for resident older QML. Never hides workspace windows.
    void automaticRuleCreated(const QString &windowId);

  private slots:
    void scheduleRuntimeCheck();
    void compositingChanged(bool active);

  private:
    void reload();
    bool eventFilter(QObject *object, QEvent *event) override;
    void checkLegacyScript(QString &busyLock);
    void setRuntimeReady(bool ready, const QString &error = {});
    QString logoutUnavailableReason();
    void updateSessionObservation();
    SessionProcess *loadProcessAdapter(QString &error);
    std::unique_ptr<QPluginLoader> m_processAdapter;
    void finishWindowDetection();
    void replyToConfiguration(std::function<QVariant(bool)> result);
    QVariantList configurationWindows();
    bool applySavedAutomaticRule(const QString &windowId, const QString &ruleId);
    int m_pendingConfigurationCalls = 0;
    struct PendingDetection {
        QString token;
        quint64 sequence = 0;
    };
    quint64 m_detectionSequence = 0;
    QHash<QString, PendingDetection> m_pendingDetections; // Keyed by the unique bus sender.
    void openConfiguration(bool automaticRule);
    void showDialog(QDialog *dialog, const QString &role);
    KConfig m_config;
    SessionTermination m_sessionTermination;
    std::unique_ptr<NativeTrayMonitor> m_nativeTray;
    QPointer<QProcess> m_recoveryProcess;
    QTimer m_recoveryTimer;
    int m_trayCount = 0;
    QString m_recoveryError;
    void recoverTrayInput();
    QPointer<QDialog> m_aboutDialog;
    QPointer<QDialog> m_configDialog; // Launch errors only; the editor runs in kcmshell6.
    QPointer<QProcess> m_configProcess;
    KDirWatch m_watch;
    QTimer m_reloadTimer;
    QTimer m_detectionTimer;
    QDBusServiceWatcher m_detectionWatcher;
    QString m_detectionToken;
    QString m_detectionOwner;
    QElapsedTimer m_elapsed;
    QVariantMap m_values;
    QVariantList windowSnapshot(const QString &windowId = {});
    QVariantList *m_windowReply = nullptr; // Valid only during synchronous delivery to QML.
    QString m_error;
    QString m_rulesSource;
    bool m_hasRulesSource = false;
    bool m_logoutRequested = false;
    bool m_ready = false;
    QPointer<QObject> m_scripting;
    QPointer<QObject> m_stoppingLegacy;
    QString m_runtimeError;
    QString m_busyLock;
    bool m_registered = false;
    bool m_configRequestPending = false;
};
