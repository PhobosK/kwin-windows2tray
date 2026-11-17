#include "scriptconfig.h"
#include "applicationidentity.h"
#include "diagnostics.h"
#include "kwinruntime.h"
#include "logging.h"
#include "nativetray.h"
#include "rules.h"
#include "configmigration.h"
#include "sessionprocess.h"
#include "sessiontermination.h"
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

ScriptConfig::ScriptConfig(QObject *parent) : QObject(parent), m_config(QStringLiteral("kwinrc")) {
    Windows2Tray::loadTranslations();
    m_elapsed.start();
    m_recoveryTimer.setInterval(5000);
    connect(&m_recoveryTimer, &QTimer::timeout, this, &ScriptConfig::recoverTrayInput);
    connect(Windows2Tray::applicationIndexNotifier(), SIGNAL(changed()), this, SIGNAL(reconciliationRequested()));
    m_detectionTimer.setSingleShot(true);
    m_detectionTimer.setInterval(150000);
    connect(&m_detectionTimer, &QTimer::timeout, this, &ScriptConfig::finishWindowDetection);
    m_detectionWatcher.setConnection(QDBusConnection::sessionBus());
    m_detectionWatcher.setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    connect(&m_detectionWatcher, &QDBusServiceWatcher::serviceUnregistered, this, [this](const QString &owner) {
        if (owner == m_detectionOwner)
            finishWindowDetection();
    });
    connect(KSycoca::self(), &KSycoca::databaseChanged, this, &ScriptConfig::reconciliationRequested);
    m_reloadTimer.setSingleShot(true);
    m_reloadTimer.setInterval(50);
    connect(&m_reloadTimer, &QTimer::timeout, this, &ScriptConfig::reload);
    const auto scheduleReload = [this]() {
        if (!m_reloadTimer.isActive()) m_reloadTimer.start();
    };
    connect(&m_watch, &KDirWatch::dirty, this, scheduleReload);
    connect(&m_watch, &KDirWatch::created, this, scheduleReload);
    connect(&m_watch, &KDirWatch::deleted, this, scheduleReload);
    for (const auto &path : QStandardPaths::standardLocations(QStandardPaths::GenericConfigLocation)) {
        m_watch.addFile(path + QStringLiteral("/kwinrc"));
    }
    m_registered = QDBusConnection::sessionBus().registerObject(QStringLiteral("/Windows2Tray"), this,
                                                                QDBusConnection::ExportScriptableSlots);
    if (!m_registered)
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "register-dbus", "failed", {}, 0,
                           QDBusConnection::sessionBus().lastError().message());
    reload();
}

void ScriptConfig::prepareRuntime() {
    m_runtimeRequested = true;
    if (m_preparing || m_ready)
        return;
    if (!Windows2Tray::internalKWinHost(QDBusConnection::sessionBus().objectRegisteredAt(QStringLiteral("/Scripting")))) {
        finishPreparation(QStringLiteral("Window management is available only inside KWin"));
        return;
    }
    const auto legacy = Windows2Tray::legacyInstallation();
    if (legacy != Windows2Tray::LegacyInstallation::PhobosK) {
        // Original/ambiguous installations are never disabled, unloaded or removed.
        if (legacy != Windows2Tray::LegacyInstallation::None)
            Windows2Tray::log(QtWarningMsg, "ScriptConfig", "identity-migration", "conflict-warning", {}, 0,
                QStringLiteral("An original or unidentified Minimize2Tray installation remains unchanged; running both scripts can conflict"));
        if (m_error.isEmpty()) finishPreparation();
        else finishPreparation(m_error);
        return;
    }
    QString error;
    if (!m_error.isEmpty() || !Windows2Tray::retireLegacyConfiguration(m_config, error)) {
        finishPreparation(m_error.isEmpty() ? error : m_error);
        return;
    }
    m_preparing = true;
    checkLegacyScript(3);
}

void ScriptConfig::finishPreparation(const QString &error) {
    m_preparing = false;
    if (!error.isEmpty()) {
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "identity-migration", "inactive", {}, 0, error);
        return;
    }
    m_ready = true;
    Q_EMIT readyChanged();
}

void ScriptConfig::checkLegacyScript(int attempts) {
    auto query = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting"), QStringLiteral("org.kde.kwin.Scripting"),
        QStringLiteral("isScriptLoaded"));
    query.setArguments({QString::fromLatin1(Windows2Tray::LegacyScriptId)});
    auto watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(query, 2000), this);
    const auto finished = [this, watcher, attempts]() {
        const QDBusPendingReply<bool> reply = *watcher;
        watcher->deleteLater();
        if (reply.isError()) {
            finishPreparation(reply.error().message());
            return;
        }
        if (!reply.value()) {
            finishPreparation();
            return;
        }
        if (!attempts) {
            finishPreparation(QStringLiteral("The previous script did not stop; disable it and retry"));
            return;
        }
        auto stop = QDBusMessage::createMethodCall(
            QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting"), QStringLiteral("org.kde.kwin.Scripting"),
            QStringLiteral("unloadScript"));
        stop.setArguments({QString::fromLatin1(Windows2Tray::LegacyScriptId)});
        auto pending = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(stop, 2000), this);
        const auto stopped = [this, pending, attempts]() {
            const QDBusPendingReply<bool> reply = *pending;
            pending->deleteLater();
            if (reply.isError()) {
                finishPreparation(reply.error().message());
                return;
            }
            // KWin schedules deletion. Confirm completion before creating shortcuts or tray items.
            QTimer::singleShot(25, this, [this, attempts]() { checkLegacyScript(attempts - 1); });
        };
        if (pending->isFinished()) QTimer::singleShot(0, this, stopped);
        else connect(pending, &QDBusPendingCallWatcher::finished, this, stopped);
    };
    if (watcher->isFinished()) QTimer::singleShot(0, this, finished);
    else connect(watcher, &QDBusPendingCallWatcher::finished, this, finished);
}

ScriptConfig::~ScriptConfig() {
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
        QDBusConnection::sessionBus().unregisterObject(QStringLiteral("/Windows2Tray"));
    }
}

void ScriptConfig::reload() {
    m_config.reparseConfiguration();
    auto rules = m_values.value(QStringLiteral("rules")).toList();
    QString error = m_error;
    const KConfigGroup group(&m_config, Windows2Tray::ConfigGroup);
    Windows2Tray::setDebugLogging(group.readEntry("debugEnabled", false));
    Windows2Tray::setStartupTiming(group.readEntry("debugEnabled", false) && group.readEntry("startupDiagnostics", false));
    Windows2Tray::StartupSpan timing("initial configuration load");
    // Geometry and other KWin settings share this file. Decode rules only when
    // their document changed; preserve the last valid rules on malformed edits.
    if (!m_hasRulesSource || !group.hasKey("rules") ||
        group.readEntry("rules", QString()) != m_rulesSource) {
        const auto decoded = Windows2Tray::readRules(m_config, error);
        if (error.isEmpty() || !m_values.contains(QStringLiteral("rules")))
            rules = decoded;
        const bool terminationEnabled =
            WINDOWS2TRAY_HAS_SESSION_PROCESS && error.isEmpty() &&
            std::any_of(rules.cbegin(), rules.cend(), [](const auto &value) {
                const auto rule = value.toMap();
                const auto behavior = rule.value(QStringLiteral("behavior")).toMap();
                return rule.value(QStringLiteral("enabled")).toBool() &&
                       behavior.value(QStringLiteral("terminateOnLogout")).toBool();
            });
        if (!terminationEnabled) {
            m_sessionTermination.reset();
        } else if (!m_sessionTermination && Windows2Tray::internalKWinPlatform()) {
            const auto bus = QDBusConnection::sessionBus();
            auto source = bus.objectRegisteredAt(QStringLiteral("/Effects"));
            auto notifications = bus.objectRegisteredAt(QStringLiteral("/Session"));
            m_sessionTermination = std::make_unique<SessionTermination>(source, notifications, this);
            connect(m_sessionTermination.get(), &SessionTermination::closingRequested, this,
                    &ScriptConfig::sessionClosing);
            if (!m_sessionTermination->available())
                Windows2Tray::log(QtWarningMsg, "ScriptConfig", "session-watcher", "unavailable", {}, 0,
                                   QStringLiteral("KWin session objects are not available yet"));
        }
        m_hasRulesSource = group.hasKey("rules");
        m_rulesSource = group.readEntry("rules", QString());
    }
    auto values = Windows2Tray::readSettings(m_config);
    // Import can create the group during readRules; apply its debug preference immediately.
    Windows2Tray::setDebugLogging(values.value(QStringLiteral("debugEnabled")).toBool());
    Windows2Tray::setStartupTiming(values.value(QStringLiteral("startupDiagnostics")).toBool());
    const bool recoverInput = WINDOWS2TRAY_HAS_TRAY_RECOVERY && values.value(QStringLiteral("recoverTrayInput")).toBool();
    const bool observeNative = recoverInput ||
        std::any_of(rules.cbegin(), rules.cend(), [](const auto &entry) {
            const auto rule = entry.toMap();
            return rule.value(QStringLiteral("enabled")).toBool() &&
                rule.value(QStringLiteral("behavior")).toMap().value(QStringLiteral("skipNativeTray")).toBool();
        });
    if (observeNative && !m_nativeTray) {
        m_nativeTray = std::make_unique<NativeTrayMonitor>(this);
        connect(m_nativeTray.get(), &NativeTrayMonitor::changed, this, &ScriptConfig::reconciliationRequested);
    } else if (!observeNative) m_nativeTray.reset();
    if (recoverInput && m_trayCount > 0) m_recoveryTimer.start();
    else {
        m_recoveryTimer.stop();
        if (m_recoveryProcess) {
            m_recoveryProcess->setProperty("cancelled", true);
            m_recoveryProcess->kill();
        }
    }
    values.insert(QStringLiteral("rules"), rules);
    const bool configChanged = values != m_values || error != m_error;
    if (error != m_error) {
        m_error = error;
        if (!error.isEmpty()) {
            Windows2Tray::log(QtWarningMsg, "ScriptConfig", "reload", "invalid-rules", {}, 0, error);
        }
    }
    if (values != m_values) {
        m_values = values;
        Q_EMIT valuesChanged();
    }
    const KConfigGroup plugins(&m_config, "Plugins");
    const bool legacyEnabled = plugins.readEntry(QString::fromLatin1(Windows2Tray::LegacyScriptId) +
                                                 QStringLiteral("Enabled"), false);
    if (m_runtimeRequested && ((!m_ready && configChanged) ||
        (legacyEnabled && Windows2Tray::legacyInstallation() == Windows2Tray::LegacyInstallation::PhobosK))) {
        if (m_ready) {
            m_ready = false;
            Q_EMIT readyChanged();
        }
        prepareRuntime();
    }
}

void ScriptConfig::terminateSessionWindows(const QVariantList &windows) {
    // A source upgrade can leave an older adapter beside this plugin. Only a
    // build that includes its own adapter may use logout termination.
    if (!WINDOWS2TRAY_HAS_SESSION_PROCESS || !m_sessionTermination || !m_sessionTermination->closing())
        return;
    // Recheck persisted intent at the last possible moment, including a pending
    // watcher reload. Malformed rules never authorize process termination.
    KConfig config(QStringLiteral("kwinrc"));
    QString error;
    const auto rules = Windows2Tray::readRules(config, error);
    if (!error.isEmpty()) {
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "logout", "invalid-rules", {}, 0, error);
        return;
    }
    auto process = loadProcessAdapter(error);
    if (!process) {
        Windows2Tray::log(QtWarningMsg, "ScriptConfig", "load-adapter", "failed", {}, 0, error);
        return;
    }
    m_sessionTermination->terminate(windows, rules, *process);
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

QVariantMap ScriptConfig::matchingBehavior(const QVariantMap &window) const {
    Windows2Tray::StartupSpan timing("initial rule processing", window.value(QStringLiteral("uuid")).toString());
    bool matched = false;
    bool effectiveMatch = false;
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
        if (behavior.value(QStringLiteral("skipNativeTray")).toBool() && m_nativeTray && m_nativeTray->hasNativeTray(window)) continue;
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
    return {{QStringLiteral("matched"), matched},
            {QStringLiteral("autoPin"), autoPin},
            {QStringLiteral("startInTray"), startInTray},
            {QStringLiteral("minimizeToTray"), minimizeToTray},
            {QStringLiteral("iconOverride"), iconOverride},
            {QStringLiteral("closeToTray"), closeToTray},
            {QStringLiteral("startupProtection"), startupProtection}};
}

bool ScriptConfig::beginWindowDetection(const QString &token) {
    if (!calledFromDBus() || token.size() != 36 || QUuid(token).isNull() || !m_detectionToken.isEmpty())
        return false;
    m_detectionToken = token;
    m_detectionOwner = message().service();
    m_detectionWatcher.addWatchedService(m_detectionOwner);
    m_detectionTimer.start();
    Q_EMIT windowDetectionChanged(true);
    return true;
}

void ScriptConfig::endWindowDetection(const QString &token) {
    if (token == m_detectionToken && calledFromDBus() && message().service() == m_detectionOwner)
        finishWindowDetection();
}

void ScriptConfig::finishWindowDetection() {
    if (m_detectionToken.isEmpty())
        return;
    m_detectionTimer.stop();
    m_detectionWatcher.removeWatchedService(m_detectionOwner);
    m_detectionToken.clear();
    m_detectionOwner.clear();
    Q_EMIT windowDetectionChanged(false);
}

QVariantList ScriptConfig::windows() {
    Q_EMIT windowsRequested();
    return m_windows;
}

void ScriptConfig::traceDiagnostic(const QString &event, const QString &window) {
    Windows2Tray::startupEvent(qPrintable(event), window);
}
void ScriptConfig::setTrayCount(int count) {
    m_trayCount = std::max(0, count);
    if (WINDOWS2TRAY_HAS_TRAY_RECOVERY && m_trayCount && m_values.value(QStringLiteral("recoverTrayInput")).toBool()) {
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
    if (!WINDOWS2TRAY_HAS_TRAY_RECOVERY || !m_trayCount || !m_nativeTray || m_recoveryProcess || qEnvironmentVariable("XDG_SESSION_TYPE") != QLatin1String("wayland")) return;
    const auto pids = m_nativeTray->proxyPids();
    if (pids.isEmpty()) return;
    const auto adapter = sessionProcessPluginPath();
    if (adapter.isEmpty()) return; // Never search the working directory or PATH.
    const auto executable = QFileInfo(adapter).dir().filePath(QStringLiteral("windows2tray-tray-recovery"));
    const QFileInfo helper(executable);
    if (!helper.isFile() || !helper.isExecutable()) {
        const auto detail = QStringLiteral("Installed recovery helper is missing or not executable");
        if (m_recoveryError != detail)
            Windows2Tray::log(QtWarningMsg, "ScriptConfig", "input-recovery", "unavailable", {}, 0, detail);
        m_recoveryError = detail;
        return;
    }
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
    if (QUuid(windowId).isNull() || QUuid(ruleId).isNull())
        return false;
    reload();
    if (!m_error.isEmpty())
        return false;
    const auto rules = m_values.value(QStringLiteral("rules")).toList();
    const bool automatic = std::any_of(rules.cbegin(), rules.cend(), [&ruleId](const auto &entry) {
        const auto rule = entry.toMap();
        const auto behavior = rule.value(QStringLiteral("behavior")).toMap();
        return rule.value(QStringLiteral("id")).toString() == ruleId &&
               behavior.value(QStringLiteral("startInTray")).toBool() &&
               behavior.value(QStringLiteral("minimizeToTray")) == QLatin1String("enabled");
    });
    if (!automatic)
        return false;
    for (const auto &entry : windows()) {
        const auto window = entry.toMap();
        if (window.value(QStringLiteral("uuid")).toString() == windowId && matchingRules(window).contains(ruleId)) {
            Q_EMIT automaticRuleCreated(windowId);
            // QML runs on this thread; read back the actual KWin state before
            // reporting success to the configuration host.
            for (const auto &updated : windows()) {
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
