#include "scriptconfig.h"
#include "applicationidentity.h"
#include "diagnostics.h"
#include "kwinruntime.h"
#include "logging.h"
#include "nativetray.h"
#include "rules.h"
#include "configmigration.h"
#include "sessionprocess.h"
#include "translation.h"
#include <KSycoca>

#include <KAboutApplicationDialog>
#include <KAboutData>
#include <KPluginMetaData>
#include <KConfigGroup>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QJsonObject>
#include <QPluginLoader>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QEvent>
#include <QMetaClassInfo>
#include <QSet>
#include <QQmlComponent>
#include <QDir>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDebug>
#include <QDialog>
#include <QMessageBox>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <optional>
#include <utility>

// Resolve the executable in the loaded QML module's directory, including staged/user installs.
static QString recoveryHelperPath() {
    const auto adapter = sessionProcessPluginPath();
    if (adapter.isEmpty())
        return {};
    return QFileInfo(adapter).dir().filePath(QStringLiteral("windows2tray-tray-recovery"));
}

static QString recoveryUnavailableReason() {
    if (!WINDOWS2TRAY_HAS_TRAY_RECOVERY)
        return ScriptConfig::tr("This build does not include tray input recovery.");
    if (!Windows2Tray::internalKWinPlatform() || qEnvironmentVariable("XDG_SESSION_TYPE") != QLatin1String("wayland"))
        return ScriptConfig::tr("Tray input recovery requires a Plasma Wayland session.");
    const QFileInfo helper(recoveryHelperPath());
    if (!helper.isFile() || !helper.isExecutable())
        return ScriptConfig::tr("The installed tray input recovery helper is missing or cannot be executed.");
    return {};
}

ScriptConfig::ScriptConfig(QObject *parent) : QObject(parent), m_config(QStringLiteral("kwinrc")) {
    Windows2Tray::loadTranslations();
    m_elapsed.start();
    m_recoveryTimer.setInterval(5000);
    connect(&m_recoveryTimer, &QTimer::timeout, this, &ScriptConfig::recoverTrayInput);
    connect(Windows2Tray::applicationIndexNotifier(), SIGNAL(changed()), this, SIGNAL(reconciliationRequested()));
    connect(&m_sessionTermination, &SessionTermination::closingRequested, this, &ScriptConfig::sessionClosing);
    m_detectionTimer.setSingleShot(true);
    m_detectionTimer.setInterval(150000);
    connect(&m_detectionTimer, &QTimer::timeout, this, &ScriptConfig::finishWindowDetection);
    m_detectionWatcher.setConnection(QDBusConnection::sessionBus());
    m_detectionWatcher.setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    connect(&m_detectionWatcher, &QDBusServiceWatcher::serviceUnregistered, this, [this](const QString &owner) {
        m_pendingDetections.remove(owner);
        m_detectionWatcher.removeWatchedService(owner);
        if (owner == m_detectionOwner)
            finishWindowDetection();
    });
    connect(KSycoca::self(), &KSycoca::databaseChanged, this, &ScriptConfig::reconciliationRequested);
    m_reloadTimer.setSingleShot(true);
    connect(&m_reloadTimer, &QTimer::timeout, this, &ScriptConfig::reload);
    const auto scheduleReload = [this]() {
        if (!m_reloadTimer.isActive()) m_reloadTimer.start(50);
    };
    connect(&m_watch, &KDirWatch::dirty, this, scheduleReload);
    connect(&m_watch, &KDirWatch::created, this, scheduleReload);
    connect(&m_watch, &KDirWatch::deleted, this, scheduleReload);
    for (const auto &path : QStandardPaths::standardLocations(QStandardPaths::GenericConfigLocation)) {
        m_watch.addFile(path + QStringLiteral("/kwinrc"));
    }
    // Watch installed files for permission changes and their directory for
    // package replacement. QFileSystemWatcher drops a file when it is removed.
    const auto adapter = sessionProcessPluginPath();
    if (Windows2Tray::internalKWinPlatform() && !adapter.isEmpty() &&
        (WINDOWS2TRAY_HAS_TRAY_RECOVERY || WINDOWS2TRAY_HAS_SESSION_PROCESS)) {
        auto files = new QFileSystemWatcher(this);
        QStringList paths;
        if (WINDOWS2TRAY_HAS_TRAY_RECOVERY)
            paths.append(recoveryHelperPath());
        if (WINDOWS2TRAY_HAS_SESSION_PROCESS)
            paths.append(adapter);
        const auto watchFiles = [files, paths]() {
            for (const auto &path : paths)
                if (QFileInfo(path).isFile() && !files->files().contains(path))
                    files->addPath(path);
        };
        files->addPath(QFileInfo(adapter).absolutePath());
        watchFiles();
        const auto refresh = [this, watchFiles, scheduleReload]() {
            watchFiles();
            scheduleReload();
            Q_EMIT featureAvailabilityChanged();
        };
        connect(files, &QFileSystemWatcher::directoryChanged, this, refresh);
        connect(files, &QFileSystemWatcher::fileChanged, this, refresh);
    }
    m_registered = QDBusConnection::sessionBus().registerObject(QStringLiteral("/Windows2Tray"), this,
                                                                QDBusConnection::ExportScriptableSlots | QDBusConnection::ExportScriptableSignals);
    if (!m_registered)
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "register-dbus", "failed", {}, 0,
                           QDBusConnection::sessionBus().lastError().message());
    reload();
}

// The old ID was shared with upstream. Identify the actual fork instance in this
// compositor before asking that particular script to stop, even after a package swap.
static QObject *residentFork(QObject *scripting, const QString &entryPoint) {
    auto config = QDBusConnection::sessionBus().objectRegisteredAt(QStringLiteral("/Minimize2Tray"));
    if (!config || config->thread() != scripting->thread() || !config->inherits("ScriptConfig"))
        return nullptr;
    const auto meta = config->metaObject();
    const int interfaceIndex = meta->indexOfClassInfo("D-Bus Interface");
    if (interfaceIndex < 0 ||
        qstrcmp(meta->classInfo(interfaceIndex).value(), "com.github.luisbocanegra.Minimize2Tray") != 0)
        return nullptr;

    auto script = config->parent();
    while (script && script->parent() != scripting)
        script = script->parent();
    if (!script || !script->inherits("KWin::DeclarativeScript"))
        return nullptr;
    const auto component = script->findChild<QQmlComponent *>(QString(), Qt::FindDirectChildrenOnly);
    return component && component->url() == QUrl::fromLocalFile(entryPoint) ? script : nullptr;
}

void ScriptConfig::prepareRuntime() {
    auto scripting = QDBusConnection::sessionBus().objectRegisteredAt(QStringLiteral("/Scripting"));
    if (!Windows2Tray::internalKWinHost(scripting)) {
        setRuntimeReady(false, QStringLiteral("Window management is available only inside KWin"));
        return;
    }
    if (!m_scripting) {
        m_scripting = scripting;
        scripting->installEventFilter(this);
        if (WINDOWS2TRAY_HAS_SESSION_PROCESS && Windows2Tray::internalKWinPlatform()) {
            // KWin creates this control before Workspace. Each renderer restart replaces /Effects.
            auto bus = QDBusConnection::sessionBus();
            auto compositor = bus.objectRegisteredAt(QStringLiteral("/Compositor"));
            const bool connected = compositor && compositor->thread() == thread() &&
                compositor->inherits("KWin::CompositorDBusInterface") &&
                connect(compositor, SIGNAL(compositingToggled(bool)), this, SLOT(compositingChanged(bool)));
            if (!connected && !bus.connect(QStringLiteral("org.kde.KWin"), QStringLiteral("/Compositor"),
                                           QStringLiteral("org.kde.kwin.Compositing"), QStringLiteral("compositingToggled"),
                                           this, SLOT(compositingChanged(bool))))
                Windows2Tray::log(QtWarningMsg, "ScriptConfig", "watch-compositor", "unavailable", {}, 0,
                                   bus.lastError().message());
        }
    }
    // Let KWin finish creating and parenting scripts before examining the resident ones.
    scheduleRuntimeCheck();
}

void ScriptConfig::scheduleRuntimeCheck() {
    if (m_reloadTimer.remainingTime() != 0)
        m_reloadTimer.start(0);
}

bool ScriptConfig::eventFilter(QObject *object, QEvent *event) {
    if (object == m_scripting && (event->type() == QEvent::ChildAdded || event->type() == QEvent::ChildRemoved))
        scheduleRuntimeCheck();
    return QObject::eventFilter(object, event);
}

void ScriptConfig::setRuntimeReady(bool ready, const QString &error) {
    if (m_runtimeError != error) {
        m_runtimeError = error;
        if (!error.isEmpty())
            Windows2Tray::log(QtWarningMsg, "ScriptConfig", "identity-migration", "inactive", {}, 0, error);
    }
    if (m_ready != ready) {
        m_ready = ready;
        if (!ready) {
            for (auto it = m_pendingDetections.cbegin(); it != m_pendingDetections.cend(); ++it)
                m_detectionWatcher.removeWatchedService(it.key());
            m_pendingDetections.clear();
            finishWindowDetection();
        }
        Q_EMIT readyChanged();
        Q_EMIT featureAvailabilityChanged();
    }
}

void ScriptConfig::checkLegacyScript(QString &busyLock) {
    bool loaded = false;
    const auto id = QString::fromLatin1(Windows2Tray::LegacyScriptId);
    if (!QMetaObject::invokeMethod(m_scripting, "isScriptLoaded", Qt::DirectConnection, Q_RETURN_ARG(bool, loaded),
                                   Q_ARG(QString, id))) {
        setRuntimeReady(false, QStringLiteral("KWin could not confirm whether Minimize2Tray is loaded"));
        return;
    }
    const bool enabled = KConfigGroup(&m_config, "Plugins").readEntry(id + QStringLiteral("Enabled"), false);
    if (!loaded && !enabled) {
        setRuntimeReady(true);
        return;
    }
    QString entryPoint;
    const auto installation = Windows2Tray::legacyInstallation(&entryPoint);
    QPointer<QObject> previous;
    if (loaded) {
        if (installation == Windows2Tray::LegacyInstallation::PhobosK)
            previous = residentFork(m_scripting, entryPoint);
        if (!previous) {
            // A declarative script can still be loading asynchronously.
            for (auto child : m_scripting->children()) {
                if (child->inherits("KWin::DeclarativeScript"))
                    connect(child, SIGNAL(runningChanged(bool)), this, SLOT(scheduleRuntimeCheck()), Qt::UniqueConnection);
            }
            setRuntimeReady(false, QStringLiteral("Minimize2Tray is loaded and its running copy could not be verified "
                                                  "as the installed PhobosK fork. Disable it in KWin Scripts or start a fresh session"));
            return;
        }
    }
    if (installation == Windows2Tray::LegacyInstallation::PhobosK) {
        // Preserve a working previous installation and its enabled flag if the data could not be saved.
        // With no resident manager, manual shortcuts and any validated read-only rules can still work.
        if (!m_error.isEmpty()) {
            const auto detail = loaded ? QStringLiteral("Resolve the configuration error before retiring the running Minimize2Tray fork")
                                       : QString();
            setRuntimeReady(!loaded, detail);
            return;
        }
        QString error;
        if (!Windows2Tray::retireLegacyConfiguration(m_config, entryPoint, error, busyLock)) {
            setRuntimeReady(false, error);
            return;
        }
    }
    if (!loaded) {
        setRuntimeReady(true);
        return;
    }
    setRuntimeReady(false);
    if (previous && previous != m_stoppingLegacy) {
        m_stoppingLegacy = previous;
        if (!QMetaObject::invokeMethod(previous, "stop", Qt::DirectConnection)) {
            m_stoppingLegacy.clear();
            setRuntimeReady(false, QStringLiteral("KWin could not stop the verified Minimize2Tray fork. Disable it in KWin Scripts"));
            return;
        }
        Windows2Tray::log(QtInfoMsg, "ScriptConfig", "stop-legacy-script", "requested");
    }
    // ChildRemoved schedules a fresh isScriptLoaded check after KWin processes deferred deletion.
}

ScriptConfig::~ScriptConfig() {
    if (m_scripting)
        m_scripting->removeEventFilter(this);
    finishWindowDetection();
    if (m_recoveryProcess) {
        m_recoveryProcess->setProperty("cancelled", true);
        m_recoveryProcess->kill();
    }
    // QProcess belongs to the application until it exits: never wait for a child
    // process on KWin's event loop, and never terminate an independently opened host.
    if (m_configProcess)
        m_configProcess->terminate();
    delete m_configDialog.data();
    delete m_aboutDialog.data();
    if (m_registered) {
        Q_EMIT featureAvailabilityChanged();
        QDBusConnection::sessionBus().unregisterObject(QStringLiteral("/Windows2Tray"));
    }
}

QString ScriptConfig::logoutUnavailableReason() {
    if (!WINDOWS2TRAY_HAS_SESSION_PROCESS)
        return tr("This build does not include the native Wayland adapter.");
    if (!Windows2Tray::internalKWinPlatform())
        return tr("Quit on logout requires a Plasma Wayland session.");
    if (!kernelSupportsProcessIdentity())
        return tr("The running kernel cannot verify process handles for logout.");
    QString error;
    if (!loadProcessAdapter(error))
        return tr("The native adapter could not be loaded for the running KWin version.");
    return {};
}

QVariantMap ScriptConfig::featureAvailability() {
    const auto logoutKey = QStringLiteral("terminateOnLogout");
    const auto recoveryKey = QStringLiteral("recoverTrayInput");
    if (!m_ready) {
        const auto inactive = tr("Enable Windows2Tray in KWin Scripts to use this feature.");
        return {{logoutKey, inactive}, {recoveryKey, inactive}};
    }
    auto logout = logoutUnavailableReason();
    if (logout.isEmpty()) {
        // The settings query can arrive before a queued compositor restart notification.
        if (m_logoutRequested)
            m_sessionTermination.observe(true);
        const bool available = m_logoutRequested ? m_sessionTermination.observing() : SessionTermination::supported();
        if (!available)
            logout = tr("KWin session notifications are unavailable.");
    }
    return {{logoutKey, logout}, {recoveryKey, recoveryUnavailableReason()}};
}

void ScriptConfig::reload() {
    m_config.reparseConfiguration();
    auto rules = m_values.value(QStringLiteral("rules")).toList();
    QString error = m_error;
    QString busyLock;
    const char *settingsGroup = Windows2Tray::ConfigGroup;
    const KConfigGroup group(&m_config, Windows2Tray::ConfigGroup);
    Windows2Tray::setDebugLogging(group.readEntry("debugEnabled", false));
    Windows2Tray::setStartupTiming(group.readEntry("debugEnabled", false) && group.readEntry("startupDiagnostics", false));
    Windows2Tray::StartupSpan timing("initial configuration load");
    // Geometry and other KWin settings share this file. Decode rules only when
    // their document changed; preserve the last valid rules on malformed edits.
    if (!m_hasRulesSource || !group.hasKey("rules") ||
        group.readEntry("rules", QString()) != m_rulesSource) {
        const auto result = Windows2Tray::readRules(m_config);
        error = result.error;
        busyLock = result.busyLock;
        settingsGroup = result.sourceGroup;
        if (result.rules)
            rules = *result.rules;
        m_logoutRequested =
            WINDOWS2TRAY_HAS_SESSION_PROCESS && error.isEmpty() &&
            std::any_of(rules.cbegin(), rules.cend(), [](const auto &value) {
                const auto rule = value.toMap();
                const auto behavior = rule.value(QStringLiteral("behavior")).toMap();
                return rule.value(QStringLiteral("enabled")).toBool() &&
                       behavior.value(QStringLiteral("terminateOnLogout")).toBool();
            });
        m_hasRulesSource = group.hasKey("rules");
        m_rulesSource = group.readEntry("rules", QString());
    }
    auto values = Windows2Tray::readSettings(m_config, settingsGroup);
    // Import can create the group during readRules; apply its debug preference immediately.
    Windows2Tray::setDebugLogging(values.value(QStringLiteral("debugEnabled")).toBool());
    Windows2Tray::setStartupTiming(values.value(QStringLiteral("startupDiagnostics")).toBool());
    if (error != m_error) {
        m_error = error;
        if (!error.isEmpty()) {
            Windows2Tray::log(QtWarningMsg, "ScriptConfig", "reload", "invalid-rules", {}, 0, error);
        }
    }
    const bool recoverInput = values.value(QStringLiteral("recoverTrayInput")).toBool() && recoveryUnavailableReason().isEmpty();
    values.insert(QStringLiteral("recoverTrayInput"), recoverInput);
    values.insert(QStringLiteral("rules"), rules);
    const bool changed = values != m_values;
    m_values = values;
    if (m_scripting)
        checkLegacyScript(busyLock);
    const bool observeNative = recoverInput ||
        std::any_of(rules.cbegin(), rules.cend(), [](const auto &entry) {
            const auto rule = entry.toMap();
            return rule.value(QStringLiteral("enabled")).toBool() &&
                rule.value(QStringLiteral("behavior")).toMap().value(QStringLiteral("skipNativeTray")).toBool();
        });
    if (m_ready && observeNative && !m_nativeTray) {
        m_nativeTray = std::make_unique<NativeTrayMonitor>(this);
        connect(m_nativeTray.get(), &NativeTrayMonitor::changed, this, [this] {
            if (isSignalConnected(QMetaMethod::fromSignal(&ScriptConfig::nativeTrayChanged)))
                Q_EMIT nativeTrayChanged();
            else
                Q_EMIT reconciliationRequested(); // A resident older WindowManager.
        });
    } else if (!m_ready || !observeNative) m_nativeTray.reset();
    if (m_ready && recoverInput && m_trayCount > 0) m_recoveryTimer.start();
    else {
        m_recoveryTimer.stop();
        if (m_recoveryProcess) {
            m_recoveryProcess->setProperty("cancelled", true);
            m_recoveryProcess->kill();
        }
    }
    updateSessionObservation();
    if (changed)
        Q_EMIT valuesChanged();
    // Listen only for the lock actually held by another writer. Watching our own
    // acquisitions would feed every migration attempt back into this reload timer.
    if (m_busyLock != busyLock) {
        if (!m_busyLock.isEmpty())
            m_watch.removeFile(m_busyLock);
        m_busyLock = busyLock;
        if (!m_busyLock.isEmpty())
            m_watch.addFile(m_busyLock);
    }
    if (!m_busyLock.isEmpty() && !QFileInfo::exists(m_busyLock) && !m_reloadTimer.isActive())
        m_reloadTimer.start(0); // The writer finished between tryLock and addFile.
}

void ScriptConfig::compositingChanged(bool) {
    updateSessionObservation();
    Q_EMIT featureAvailabilityChanged();
}

void ScriptConfig::updateSessionObservation() {
    m_sessionTermination.observe(m_ready && m_logoutRequested &&
                                 (m_sessionTermination.observing() || logoutUnavailableReason().isEmpty()));
}

void ScriptConfig::terminateSessionWindows(const QVariantList &windows) {
    // A source upgrade can leave an older adapter beside this plugin. Only a
    // build that includes its own adapter may use logout termination.
    if (!m_ready || !m_error.isEmpty() || !WINDOWS2TRAY_HAS_SESSION_PROCESS ||
        !m_sessionTermination.canTerminate())
        return;
    // Recheck persisted intent at the last possible moment, including a pending
    // watcher reload. Malformed rules never authorize process termination.
    KConfig config(QStringLiteral("kwinrc"));
    QString error;
    const KConfigGroup group(&config, Windows2Tray::ConfigGroup);
    if (!group.hasKey("rules"))
        return;
    QVariantList rules;
    if (!Windows2Tray::decodeRules(group.readEntry("rules", QString()), rules, error)) {
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "logout", "invalid-rules", {}, 0, error);
        return;
    }
    auto process = loadProcessAdapter(error);
    if (!process) {
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "load-adapter", "failed", {}, 0, error);
        return;
    }
    m_sessionTermination.terminate(windows, rules, *process);
}

SessionProcess *ScriptConfig::loadProcessAdapter(QString &error) {
    if (!WINDOWS2TRAY_HAS_SESSION_PROCESS || !Windows2Tray::internalKWinPlatform()) {
        error = QStringLiteral("Native adapter unavailable in this build or outside KWin");
        return nullptr;
    }
    if (m_processAdapter)
        return qobject_cast<SessionProcess *>(m_processAdapter->instance());
    const auto path = sessionProcessPluginPath();
    if (path.isEmpty()) {
        error = QStringLiteral("Cannot resolve the adapter beside the loaded plugin");
        return nullptr;
    }
    auto loader = std::make_unique<QPluginLoader>(path);
    const auto metadata = loader->metaData();
    if (metadata.value(QStringLiteral("IID")) != QJsonValue(QStringLiteral(SessionProcess_iid)) ||
        metadata.value(QStringLiteral("MetaData")).toObject().value(QStringLiteral("KWinVersion")) !=
            QJsonValue(QCoreApplication::applicationVersion())) {
        error = QStringLiteral("Adapter interface/KWin version mismatch; rebuild for the running KWin");
        return nullptr;
    }
    auto adapter = qobject_cast<SessionProcess *>(loader->instance());
    if (!adapter) {
        error = loader->errorString();
        return nullptr;
    }
    m_processAdapter = std::move(loader);
    return adapter;
}

bool ScriptConfig::requestWindowClose(QObject *window) {
    if (!window || window->thread() != thread() || !window->inherits("KWin::Window") ||
        window->property("deleted").toBool())
        return false;
    const auto info = Windows2Tray::windowProperties(window);
    const auto id = window->property("internalId").toUuid().toString(QUuid::WithoutBraces);
    if (Windows2Tray::protectedWindow(info)) {
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "close", "protected", id);
        return false;
    }
    const auto closeable = window->property("closeable");
    if (closeable.metaType().id() != QMetaType::Bool) {
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "close", "failed", id, 0,
                           QStringLiteral("Missing closeable property"));
        return false;
    }
    if (closeable.toBool()) {
        const bool sent = QMetaObject::invokeMethod(window, "closeWindow", Qt::DirectConnection);
        Windows2Tray::log(sent ? QtDebugMsg : QtWarningMsg, "ScriptConfig", "close", sent ? "requested" : "failed",
                           id);
        return sent;
    }
    if (info.value(QStringLiteral("modal")).toBool() || info.value(QStringLiteral("specialWindow")).toBool() ||
        !QStringList{QStringLiteral("normal"), QStringLiteral("dialog"), QStringLiteral("utility")}.contains(
            info.value(QStringLiteral("type")).toString())) {
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "native-close", "protected", id);
        return false;
    }
    QString error;
    auto adapter = loadProcessAdapter(error);
    const bool sent = adapter && adapter->requestClose(window);
    if (!sent && error.isEmpty())
        error = QStringLiteral("Native toplevel close request: %1").arg(QString::fromLocal8Bit(strerror(errno)));
    Windows2Tray::log(sent ? QtDebugMsg : QtWarningMsg, "ScriptConfig", "native-close", sent ? "requested" : "failed",
                       id, 0, error);
    return sent;
}

void ScriptConfig::logDiagnostic(const QString &operation, const QString &window) {
    Windows2Tray::log(QtDebugMsg, "WindowLifecycle", qPrintable(operation.left(96)), "observed", window);
}

bool ScriptConfig::isProtected(const QVariantMap &window) const { return Windows2Tray::protectedWindow(window); }

QStringList ScriptConfig::matchingRules(const QVariantMap &window) const {
    QStringList matches;
    for (const auto &value : m_values.value(QStringLiteral("rules")).toList()) {
        const auto rule = value.toMap();
        if (Windows2Tray::matchFailure(rule, window).isEmpty()) {
            matches.append(rule.value(QStringLiteral("id")).toString());
        }
    }
    return matches;
}

bool ScriptConfig::hasNativeTray(const QVariantMap &window) const {
    return m_nativeTray && m_nativeTray->hasNativeTray(window);
}

QVariantMap ScriptConfig::matchingBehavior(const QVariantMap &window) const {
    Windows2Tray::StartupSpan timing("initial rule processing", window.value(QStringLiteral("uuid")).toString());
    bool matched = false;
    bool effectiveMatch = false;
    std::optional<bool> nativeTray; // Reuse the result for overlapping skip rules.
    bool autoPin = false;
    bool startInTray = false;
    bool startupProtection = false;
    bool closeToTray = false;
    bool minimizeEnabled = false;
    bool minimizeDisabled = false;
    QString iconOverride;
    for (const auto &value : m_values.value(QStringLiteral("rules")).toList()) {
        const auto rule = value.toMap();
        if (!Windows2Tray::matchFailure(rule, window).isEmpty())
            continue;
        matched = true;
        const auto behavior = rule.value(QStringLiteral("behavior")).toMap();
        if (behavior.value(QStringLiteral("skipNativeTray")).toBool()) {
            if (!nativeTray.has_value())
                nativeTray = hasNativeTray(window);
            if (*nativeTray)
                continue;
        }
        effectiveMatch = true;
        const bool inherit = behavior.value(QStringLiteral("inheritStartup")).toBool();
        const auto global = m_values.value(QStringLiteral("startupAction")).toString();
        autoPin =
            autoPin || (inherit ? global == QLatin1String("pin") : behavior.value(QStringLiteral("autoPin")).toBool());
        const bool start =
            inherit ? global == QLatin1String("hide") : behavior.value(QStringLiteral("startInTray")).toBool();
        const auto icon = rule.value(QStringLiteral("iconOverride")).toMap();
        // Stored order provides a deterministic choice for overlapping overrides.
        if (iconOverride.isEmpty() && icon.value(QStringLiteral("enabled")).toBool())
            iconOverride = icon.value(QStringLiteral("path")).toString();
        startInTray = startInTray || start;
        startupProtection = startupProtection || (start && behavior.value(QStringLiteral("startupProtection")).toBool());
        closeToTray = closeToTray || behavior.value(QStringLiteral("closeToTray")).toBool();
        const QString minimize = behavior.value(QStringLiteral("minimizeToTray")).toString();
        minimizeEnabled = minimizeEnabled || minimize == QLatin1String("enabled");
        minimizeDisabled = minimizeDisabled || minimize == QLatin1String("disabled");
    }
    // Explicit enable wins across matching rules; explicit disable overrides inherited defaults.
    const bool minimizeToTray = minimizeEnabled ||
        (!minimizeDisabled && (!matched || effectiveMatch) && m_values.value(QStringLiteral("hideOnMinimize")).toBool());
    QVariantMap result{{QStringLiteral("matched"), matched},
                       {QStringLiteral("autoPin"), autoPin},
                       {QStringLiteral("startInTray"), startInTray},
                       {QStringLiteral("minimizeToTray"), minimizeToTray},
                       {QStringLiteral("iconOverride"), iconOverride},
                       {QStringLiteral("closeToTray"), closeToTray},
                       {QStringLiteral("startupProtection"), startupProtection}};
    if (nativeTray.has_value())
        result.insert(QStringLiteral("hasNativeTray"), *nativeTray);
    return result;
}

// Check the broker's current configuration-name queue for each request. A KCM
// can be a waiting activation host while another settings window owns the name.
void ScriptConfig::replyToConfiguration(std::function<QVariant(bool)> result) {
    const auto request = message();
    const auto bus = connection();
    setDelayedReply(true);
    if (m_pendingConfigurationCalls >= 16 || !request.service().startsWith(QLatin1Char(':'))) {
        result(false);
        bus.send(request.createErrorReply(QDBusError::LimitsExceeded, QStringLiteral("Configuration request unavailable")));
        return;
    }
    auto check = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                                                QStringLiteral("org.freedesktop.DBus"), QStringLiteral("ListQueuedOwners"));
    check.setArguments({QString::fromLatin1(Windows2Tray::ConfigService)});
    ++m_pendingConfigurationCalls;
    auto watcher = new QDBusPendingCallWatcher(bus.asyncCall(check, 1000), this);
    auto finish = [this, watcher, bus, request, result = std::move(result)] {
        --m_pendingConfigurationCalls;
        const QDBusPendingReply<QStringList> owners = *watcher;
        watcher->deleteLater();
        const bool allowed = !owners.isError() && owners.value().contains(request.service());
        const auto value = result(allowed);
        const auto reply = allowed ? request.createReply(QList<QVariant>{value})
                                   : request.createErrorReply(QDBusError::AccessDenied,
                                         QStringLiteral("A registered Windows2Tray configuration host is required"));
        bus.send(reply);
    };
    if (watcher->isFinished())
        QTimer::singleShot(0, this, finish);
    else
        connect(watcher, &QDBusPendingCallWatcher::finished, this, finish);
}

bool ScriptConfig::beginWindowDetection(const QString &token) {
    return reserveWindowDetection(token);
}

bool ScriptConfig::reserveWindowDetection(const QString &token) {
    if (calledFromDBus() && !m_ready) {
        sendErrorReply(QDBusError::NotSupported, QStringLiteral("Window management is inactive"));
        return false;
    }
    if (!calledFromDBus() || token.size() != 36 || QUuid(token).isNull() || !m_detectionToken.isEmpty())
        return false;
    const auto owner = message().service();
    if (m_pendingDetections.contains(owner))
        return false;
    const auto sequence = ++m_detectionSequence;
    m_pendingDetections.insert(owner, {token, sequence});
    m_detectionWatcher.addWatchedService(owner);
    replyToConfiguration([this, owner, token, sequence](bool allowed) {
        // An editor can cancel or disconnect before the broker replies.
        if (m_pendingDetections.value(owner).sequence != sequence)
            return false;
        m_pendingDetections.remove(owner);
        if (!allowed || !m_ready || !m_detectionToken.isEmpty()) {
            m_detectionWatcher.removeWatchedService(owner);
            return false;
        }
        m_detectionToken = token;
        m_detectionOwner = owner;
        m_detectionTimer.start();
        return true;
    });
    return false; // QtDBus delivers the delayed reply.
}

void ScriptConfig::endWindowDetection(const QString &token) {
    if (!calledFromDBus() || token.isEmpty())
        return;
    const auto owner = message().service();
    if (m_pendingDetections.value(owner).token == token) {
        m_pendingDetections.remove(owner);
        m_detectionWatcher.removeWatchedService(owner);
    }
    if (token == m_detectionToken && owner == m_detectionOwner)
        finishWindowDetection();
}

void ScriptConfig::finishWindowDetection() {
    if (m_detectionToken.isEmpty())
        return;
    m_detectionTimer.stop();
    m_detectionWatcher.removeWatchedService(m_detectionOwner);
    m_detectionToken.clear();
    m_detectionOwner.clear();
}

QVariantList ScriptConfig::windowSnapshot(const QString &windowId) {
    QVariantList result;
    if (!m_ready)
        return result;
    QPointer<ScriptConfig> self(this);
    auto *previous = std::exchange(m_windowReply, &result);
    if (!windowId.isEmpty() && isSignalConnected(QMetaMethod::fromSignal(&ScriptConfig::windowRequested)))
        Q_EMIT windowRequested(windowId);
    else
        Q_EMIT windowsRequested(); // A resident older WindowManager supplies the complete list.
    if (!self)
        return {};
    m_windowReply = previous;
    return m_ready ? result : QVariantList{};
}

QVariantList ScriptConfig::windows() {
    if (!calledFromDBus())
        return configurationWindows();
    replyToConfiguration([this](bool allowed) { return allowed ? configurationWindows() : QVariantList{}; });
    return {};
}

QVariantList ScriptConfig::configurationWindows() {
    // Only these matching, preview and overlap fields are part of the KCM reply.
    static const QSet<QString> fields{QStringLiteral("uuid"), QStringLiteral("resourceClass"),
        QStringLiteral("resourceName"), QStringLiteral("desktopFile"), QStringLiteral("role"),
        QStringLiteral("caption"), QStringLiteral("type"), QStringLiteral("hasTransientParent"),
        QStringLiteral("modal"), QStringLiteral("specialWindow"), QStringLiteral("minimizable"), QStringLiteral("pid")};
    auto windows = windowSnapshot();
    for (auto &entry : windows) {
        auto window = entry.toMap();
        window.removeIf([](auto it) { return !fields.contains(it.key()); });
        // The editor uses the PID only to warn about a matching application's native tray icon.
        if (Windows2Tray::protectedWindow(window) || Windows2Tray::eligibleWindowType(window).isEmpty())
            window.remove(QStringLiteral("pid"));
        entry = window;
    }
    return windows;
}

void ScriptConfig::traceDiagnostic(const QString &event, const QString &window) {
    Windows2Tray::startupEvent(qPrintable(event), window);
}
void ScriptConfig::setTrayCount(int count) {
    m_trayCount = std::max(0, count);
    if (m_ready && m_trayCount && m_values.value(QStringLiteral("recoverTrayInput")).toBool()) {
        if (!m_recoveryTimer.isActive()) m_recoveryTimer.start();
    } else {
        m_recoveryTimer.stop();
        if (m_recoveryProcess) {
            m_recoveryProcess->setProperty("cancelled", true);
            m_recoveryProcess->kill();
        }
    }
}
void ScriptConfig::recoverTrayInput() {
    if (!m_trayCount || !m_nativeTray || m_recoveryProcess)
        return;
    const auto executable = recoveryHelperPath();
    const QFileInfo helper(executable);
    if (!helper.isFile() || !helper.isExecutable()) {
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "input-recovery", "unavailable", {}, 0,
                           tr("The installed tray input recovery helper is missing or cannot be executed."));
        reload();
        return;
    }
    const auto pids = m_nativeTray->proxyPids();
    if (pids.isEmpty()) return;
    auto process = new QProcess(QCoreApplication::instance());
    m_recoveryProcess = process;
    process->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            if (m_recoveryError != process->errorString())
                Windows2Tray::log(QtWarningMsg, "ScriptConfig", "input-recovery", "start-failed", {}, 0,
                                   process->errorString());
            m_recoveryError = process->errorString();
            process->deleteLater();
        }
    });
    // A stalled X server must never stall the compositor or leave a worker running.
    QTimer::singleShot(4000, process, [process]() { if (process->state() != QProcess::NotRunning) process->kill(); });
    connect(process, &QProcess::finished, this, [this, process]() {
        const auto output = process->readAllStandardOutput();
        if (!output.isEmpty())
            Windows2Tray::log(QtDebugMsg, "ScriptConfig", "input-recovery", "completed", {}, 0,
                               QString::fromLocal8Bit(output.trimmed()));
        if (!process->property("cancelled").toBool() &&
            (process->exitStatus() == QProcess::CrashExit || process->exitCode() != 0)) {
            const auto detail = QStringLiteral("exit_code=%1; %2").arg(process->exitCode()).arg(
                process->exitStatus() == QProcess::CrashExit ? process->errorString() :
                QStringLiteral("helper rejected its preconditions or could not query the X11 backend"));
            if (m_recoveryError != detail)
                Windows2Tray::log(QtWarningMsg, "ScriptConfig", "input-recovery", "failed", {}, 0, detail);
            m_recoveryError = detail;
        } else
            m_recoveryError.clear();
    });
    process->start(executable, pids.mid(0,32));
}

void ScriptConfig::showDialog(QDialog *dialog, const QString &role) {
    dialog->setWindowIcon(QIcon::fromTheme(QString::fromLatin1(Windows2Tray::ApplicationId)));
    dialog->setAttribute(Qt::WA_QuitOnClose, false);
    dialog->setWindowRole(QStringLiteral("windows2tray-") + role);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void ScriptConfig::showAbout() {
    if (!m_aboutDialog) {
        const auto path =
            QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                                   QStringLiteral("kwin/scripts/") + QString::fromLatin1(Windows2Tray::ScriptId) +
                                       QStringLiteral("/metadata.json"));
        const auto metadata = KPluginMetaData::fromJsonFile(path);
        if (metadata.isValid() && metadata.pluginId() == QLatin1String(Windows2Tray::ScriptId)) {
            KAboutData aboutData(
                metadata.pluginId(), metadata.name(), metadata.version(), metadata.description(),
                KAboutLicense::byKeyword(metadata.license()).key(), metadata.copyrightText(),
                tr("Developed and maintained by PhobosK. Based on <a href=\"https://github.com/luisbocanegra/kwin-minimize2tray\">"
                   "KWin Minimize2Tray by Luis Bocanegra</a>."),
                metadata.website(), metadata.bugReportUrl());
            aboutData.setDesktopFileName(QString::fromLatin1(Windows2Tray::ApplicationId));
            aboutData.setProgramLogo(QIcon::fromTheme(metadata.iconName()));
            for (const auto &author : metadata.authors())
                aboutData.addAuthor(author);
            for (const auto &contributor : metadata.otherContributors())
                aboutData.addCredit(contributor);
            QStringList translatorNames, translatorEmails;
            for (const auto &translator : metadata.translators()) {
                translatorNames.append(translator.name());
                translatorEmails.append(translator.emailAddress());
            }
            aboutData.setTranslator(translatorNames.join(QLatin1Char(',')), translatorEmails.join(QLatin1Char(',')));
            m_aboutDialog = new KAboutApplicationDialog(aboutData, KAboutApplicationDialog::HideLibraries);
        } else {
            m_aboutDialog =
                new QMessageBox(QMessageBox::Warning, tr("KWin Windows2Tray"),
                                tr("The installed Windows2Tray metadata could not be loaded."), QMessageBox::Close);
        }
        m_aboutDialog->setAttribute(Qt::WA_DeleteOnClose);
    }
    showDialog(m_aboutDialog.data(), QStringLiteral("about"));
}

bool ScriptConfig::applyAutomaticRule(const QString &windowId, const QString &ruleId) {
    if (!calledFromDBus())
        return applySavedAutomaticRule(windowId, ruleId);
    replyToConfiguration([this, windowId, ruleId](bool allowed) {
        return allowed && applySavedAutomaticRule(windowId, ruleId);
    });
    return false;
}

bool ScriptConfig::applySavedAutomaticRule(const QString &windowId, const QString &ruleId) {
    if (QUuid(windowId).isNull() || QUuid(ruleId).isNull())
        return false;
    reload();
    if (!m_ready || !m_error.isEmpty())
        return false;
    const auto rules = m_values.value(QStringLiteral("rules")).toList();
    const bool automatic = std::any_of(rules.cbegin(), rules.cend(), [&ruleId](const auto &entry) {
        const auto rule = entry.toMap();
        const auto behavior = rule.value(QStringLiteral("behavior")).toMap();
        return rule.value(QStringLiteral("id")).toString() == ruleId && rule.value(QStringLiteral("autoCreated")).toBool() &&
               behavior.value(QStringLiteral("startInTray")).toBool() &&
               behavior.value(QStringLiteral("minimizeToTray")) == QLatin1String("enabled");
    });
    if (!automatic)
        return false;
    for (const auto &entry : windowSnapshot(windowId)) {
        const auto window = entry.toMap();
        if (window.value(QStringLiteral("uuid")).toString() == windowId && matchingRules(window).contains(ruleId)) {
            QPointer<ScriptConfig> self(this);
            Q_EMIT automaticRuleCreated(windowId);
            if (!self)
                return false;
            // QML runs on this thread; read back the actual KWin state before
            // reporting success to the configuration host.
            for (const auto &updated : windowSnapshot(windowId)) {
                const auto state = updated.toMap();
                if (state.value(QStringLiteral("uuid")).toString() == windowId)
                    return state.value(QStringLiteral("minimized")).toBool();
            }
            return false;
        }
    }
    return false;
}

void ScriptConfig::configure() { openConfiguration(false); }

void ScriptConfig::addAutomaticRule() { openConfiguration(true); }

void ScriptConfig::openConfiguration(bool automaticRule) {
    if (m_configRequestPending)
        return;
    m_configRequestPending = true;
    const auto request = QDBusMessage::createMethodCall(
        QString::fromLatin1(Windows2Tray::ConfigService), QStringLiteral("/Windows2Tray/Configuration"),
        QString::fromLatin1(Windows2Tray::ConfigService),
        automaticRule ? QStringLiteral("addAutomaticRule") : QStringLiteral("activate"));
    auto watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(request), this);
    const auto finished = [this, watcher, automaticRule]() {
        m_configRequestPending = false;
        const QDBusPendingReply<> reply = *watcher;
        watcher->deleteLater();
        if (!reply.isError() || (m_configProcess && m_configProcess->state() != QProcess::NotRunning))
            return;
        const auto showError = [this](const QString &detail) {
            if (!m_configDialog) {
                m_configDialog = new QMessageBox(QMessageBox::Warning, tr("KWin Windows2Tray"),
                                                 tr("Could not open configuration: %1").arg(detail), QMessageBox::Close);
                m_configDialog->setAttribute(Qt::WA_DeleteOnClose);
            }
            showDialog(m_configDialog.data(), QStringLiteral("configuration-error"));
        };
        const auto metadata = KPluginMetaData::findPluginById(QStringLiteral("kwin/effects/configs"),
                                                              QStringLiteral("kcm_windows2tray"));
        const auto executable = QStandardPaths::findExecutable(QStringLiteral("kcmshell6"));
        if (!metadata.isValid() || executable.isEmpty()) {
            showError(tr("Check that kcmshell6 and the Windows2Tray configuration module are installed."));
            return;
        }
        // In-process widgets use KWin's internal QPA and its overlay layer. The
        // standard KDE host provides normal Wayland/X11 window management instead.
        auto process = new QProcess(QCoreApplication::instance());
        m_configProcess = process;
        auto environment = QProcessEnvironment::systemEnvironment();
        if (environment.value(QStringLiteral("QT_QPA_PLATFORM")).contains(QLatin1String("org.kde.kwin.qpa")))
            environment.remove(QStringLiteral("QT_QPA_PLATFORM"));
        process->setProcessEnvironment(environment);
        process->setProcessChannelMode(QProcess::ForwardedChannels);
        connect(process, &QProcess::started, process, [owner = QPointer<ScriptConfig>(this), process]() {
            if (!owner)
                process->terminate();
        });
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        connect(process, &QProcess::errorOccurred, process,
                [owner = QPointer<ScriptConfig>(this), process, showError](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                if (owner)
                    showError(process->errorString());
                process->deleteLater();
            }
        });
        process->start(executable,
                       {QStringLiteral("--desktopfile"), QString::fromLatin1(Windows2Tray::ApplicationId),
                        QStringLiteral("--caption"), tr("Configure KWin Windows2Tray"), QStringLiteral("--args"),
                        QString::fromLatin1(Windows2Tray::ScriptId) + QStringLiteral(" KWin/Script") +
                            (automaticRule ? QStringLiteral(" automatic-rule") : QString()),
                        QStringLiteral("--"), metadata.fileName()});
    };
    // A disconnected bus can complete before the watcher signal is connected.
    if (watcher->isFinished())
        QTimer::singleShot(0, this, finished);
    else
        connect(watcher, &QDBusPendingCallWatcher::finished, this, finished);
}
