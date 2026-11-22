import QtQuick
import org.kde.kwin
import io.github.phobosk.windows2tray 1.0
import "../code/utils.js" as Utils

Item {
    id: root
    property var appliedBehavior: null
    property bool debugEnabled: false
    property bool countUseDot: false
    property int countDisplayLimit: 99
    property bool hideOnMinimize: false
    property bool shuttingDown: false
    property var workspaceConnections: []
    property int trayIconCount: 0
    readonly property var trackedWindows: []
    property double nextMatchOrder: 0
    readonly property var protectedWindows: new Set()
    readonly property var pendingWindows: ({first: null, last: null})
    property var pendingActivation: null
    readonly property Component trayIconComponent: TrayIcon {
        countUseDot: root.countUseDot
        countDisplayLimit: root.countDisplayLimit
    }

    // Each startup attempt has its own one-shot expiry, never a polling loop.
    readonly property Component startupProtectionComponent: Timer {
        interval: 1500
    }

    required property QtObject scriptConfig

    Connections {
        target: scriptConfig
        function onValuesChanged() { root.reloadConfig(); }
        function onWindowsRequested() { scriptConfig.setWindows(Workspace.windows.map(window => Utils.windowInfo(window))); }
        function onAutomaticRuleCreated(windowId) { Utils.applyAutomaticRule(windowId); }
        // An older native plugin may still be resident until the next session.
        ignoreUnknownSignals: true
        function onWindowRequested(windowId) {
            const window = Utils.getWindow(windowId);
            scriptConfig.setWindows(window ? [Utils.windowInfo(window)] : []);
        }
        function onNativeTrayChanged() { root.reconcileNativeTray(); }
        function onReconciliationRequested() { root.reloadConfig(true); }
        function onSessionClosing() {
            if (typeof scriptConfig.terminateSessionWindows === "function")
                scriptConfig.terminateSessionWindows(Workspace.windows);
        }
    }

    function reconcileNativeTray() {
        const changed = [];
        Utils.forEachTracked(tracked => {
            const previous = tracked.behavior?.hasNativeTray;
            if (typeof previous !== "boolean" || !tracked.window) return;
            try {
                if (scriptConfig.hasNativeTray(Utils.windowInfo(tracked.window)) !== previous)
                    changed.push(tracked);
            } catch (error) {
                Utils.warnLifecycleFailure("check native tray", tracked.id, error);
            }
        });
        // Schedule affected windows in their original first-match order.
        changed.sort((a, b) => a.matchOrder - b.matchOrder);
        for (const tracked of changed) Utils.queueWindow(tracked);
    }

    function reloadConfig(forceReconcile = false) {
        const config = scriptConfig.values;
        debugEnabled = config.debugEnabled;
        countUseDot = config.countUseDot;
        countDisplayLimit = config.countDisplayLimit;
        hideOnMinimize = config.hideOnMinimize;
        const behavior = JSON.stringify([config.rules, config.hideOnMinimize, config.startupAction]);
        const settingsChanged = appliedBehavior !== behavior;
        if (!settingsChanged && !forceReconcile) return;
        appliedBehavior = behavior;
        if (settingsChanged) {
            Utils.cancelAllStartupProtection();
            Utils.cancelWindowActivation();
        }
        Utils.forEachWorkspaceWindow("reload window", window => {
            const tracked = Utils.trackedForWindow(window);
            if (tracked) {
                Utils.queueWindow(tracked);
                Utils.updateWindowIcon(tracked);
            }
        });
    }

    Timer {
        id: reconcileTimer
        interval: 0
        onTriggered: Utils.reconcileWindows()
    }

    Timer {
        id: activationTimer
        interval: 3000
        onTriggered: Utils.cancelWindowActivation()
    }

    ShortcutHandler {
        name: "Minimize to tray"
        text: qsTranslate("Windows2Tray", "Minimize window to tray")
        sequence: "Meta+Ctrl+PgDown"
        onActivated: {
            const window = Utils.shortcutWindow(Workspace.activeWindow);
            const tracked = Utils.trackedForWindow(window);
            if (!tracked) return;
            const restoring = Utils.cancelStartupProtection(tracked);
            if (Utils.addTrayIcon(tracked)) Utils.toggleShowHide(tracked, restoring);
        }
    }

    ShortcutHandler {
        name: "Close or hide window to tray"
        text: qsTranslate("Windows2Tray", "Close or hide window to tray")
        sequence: ""
        onActivated: Utils.closeOrHideWindow(Workspace.activeWindow)
    }

    ShortcutHandler {
        // Keep the action ID stable for existing shortcut assignments.
        name: "Add automatic tray rule"
        text: qsTranslate("Windows2Tray", "Add tray rule…")
        sequence: ""
        onActivated: scriptConfig.addAutomaticRule()
    }

    Component.onCompleted: {
        try {
            Utils.connectSignal(workspaceConnections, Workspace, "windowActivated", () => Utils.cancelActiveStartupProtection());
            Utils.connectSignal(workspaceConnections, Workspace, "currentActivityChanged", () => Utils.finishWindowActivation());
            Utils.connectSignal(workspaceConnections, Workspace, "windowAdded", window => {
                const tracked = Utils.setup(window);
                if (tracked) Utils.scheduleWindow(tracked);
            });
            Utils.connectSignal(workspaceConnections, Workspace, "windowRemoved", window => Utils.forgetWindow(window));
        } catch (error) {
            shuttingDown = true;
            Utils.disconnectSignals(workspaceConnections);
            Utils.warnLifecycleFailure("track workspace", "", error);
            return;
        }
        Utils.forEachWorkspaceWindow("track window", window => Utils.setup(window));
        reloadConfig();
    }

    Component.onDestruction: {
        Utils.restoreManagedWindows();
    }
}
