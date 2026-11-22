function debugLog(message, windowId = "") {
    if (!debugEnabled) return;
    if (typeof scriptConfig.logDiagnostic === "function") scriptConfig.logDiagnostic(message, windowId.toString());
    else console.debug(JSON.stringify({timestamp: new Date().toISOString(), component: "WindowLifecycle",
        operation: "action", outcome: "observed", window: windowId.toString(), detail: message}));
}

function isValidWindow(window) {
    return window && !isProtectedWindow(window) && window.minimizable && window.normalWindow &&
        !window.dialog && !window.modal && !window.specialWindow &&
        !window.appletPopup && !window.splash && !window.utility && !window.transient;
}

function connectSignal(connections, sender, name, callback) {
    const signal = sender[name];
    if (!signal || typeof signal.connect !== "function") throw new Error("Missing KWin signal " + name);
    const connection = {signal: signal, callback: null, active: true};
    connection.callback = (...args) => {
        if (connection.active && !shuttingDown) callback(...args);
    };
    connections.push(connection);
    signal.connect(connection.callback);
}

function disconnectSignals(connections) {
    connections.forEach(connection => {
        // Invalidate already queued calls too; disconnect alone cannot cancel them.
        connection.active = false;
        // A window can already have been destroyed during shutdown.
        try { connection.signal.disconnect(connection.callback); } catch (error) {}
    });
    connections.length = 0;
}

function warnLifecycleFailure(operation, windowId, error) {
    console.warn(JSON.stringify({timestamp: new Date().toISOString(), component: "WindowLifecycle",
        operation: operation, window: windowId, error: String(error)}));
}

// Qt's JS Map searches string keys linearly. Partition the UUID index so a
// crowded workspace stays responsive. The map still compares the complete ID.
function windowBucketIndex(id) {
    let hash = 0;
    for (let i = 0; i < id.length; ++i) hash = (hash * 31 + id.charCodeAt(i)) & 255;
    return hash;
}

function trackedById(windowId) {
    const id = windowId.toString();
    return trackedWindows[windowBucketIndex(id)]?.get(id);
}

function setup(window) {
    if (shuttingDown) return null;
    const id = window.internalId.toString();
    const index = windowBucketIndex(id);
    const existing = trackedWindows[index]?.get(id);
    if (existing) return existing.window === window ? existing : null;
    // UUIDs are data. Giving each window a new JS property name retains QV4
    // object shapes long after the window is gone.
    const tracked = {id, window, connections: [], trayItem: null, automaticPin: false,
                     pinnedByMinimize: false, pinnedByClose: false,
                     decision: "", hidden: null, protection: null, behavior: null,
                     matchOrder: 0, queued: false, previousPending: null, nextPending: null};
    try {
        connectWindowSignals(tracked);
    } catch (error) {
        disconnectSignals(tracked.connections);
        removePendingWindow(tracked);
        tracked.window = null;
        warnLifecycleFailure("track window", id, error);
        return null;
    }
    if (!trackedWindows[index]) trackedWindows[index] = new Map();
    trackedWindows[index].set(id, tracked);
    return tracked;
}

function connectWindowSignals(tracked) {
    const {window, connections} = tracked;
    const watch = (name, callback) => connectSignal(connections, window, name, callback);
    watch("captionChanged", () => {
        updateToolTip(tracked);
        scheduleWindow(tracked);
    });
    watch("windowClassChanged", () => {
        updateWindowIcon(tracked);
        scheduleWindow(tracked, true);
    });
    watch("windowRoleChanged", () => scheduleWindow(tracked, true));
    watch("transientChanged", () => scheduleWindow(tracked, true));
    watch("modalChanged", () => scheduleWindow(tracked, true));
    watch("minimizeableChanged", () => scheduleWindow(tracked, true));
    const placementChanged = () => {
        updateToolTip(tracked);
        if (pendingActivation && pendingActivation.tracked === tracked) finishWindowActivation();
    };
    watch("desktopsChanged", placementChanged);
    watch("activitiesChanged", placementChanged);
    watch("outputChanged", placementChanged);
    watch("demandsAttentionChanged", () => {
        updateDemandsAttention(tracked);
        enforceTrayManagedState(tracked);
    });
    watch("minimizedChanged", () => onMinimizeChanged(tracked));
    // Window has no windowShown signal in KWin 6.8. hiddenChanged is the
    // public visibility notification; minimizedChanged handles normal restores.
    watch("hiddenChanged", () => {
        if (!window.hidden && !window.minimized) onMinimizeChanged(tracked);
    });
    watch("readyForPaintingChanged", () => {
        // Retry initial eligibility without disturbing an existing startup hide.
        if (!tracked.trayItem) scheduleWindow(tracked);
    });
    watch("skipTaskbarChanged", () => enforceTrayManagedState(tracked));
    watch("skipPagerChanged", () => enforceTrayManagedState(tracked));
    watch("skipSwitcherChanged", () => enforceTrayManagedState(tracked));
    watch("iconChanged", () => updateWindowIcon(tracked));
    watch("desktopFileNameChanged", () => {
        updateWindowIcon(tracked);
        scheduleWindow(tracked, true);
    });
}

function forgetWindow(window) {
    const id = window.internalId.toString();
    const index = windowBucketIndex(id);
    const bucket = trackedWindows[index];
    const tracked = bucket?.get(id);
    if (!tracked || tracked.window !== window) return;
    if (typeof scriptConfig.traceDiagnostic === "function") scriptConfig.traceDiagnostic("window disappeared", tracked.id);
    if (pendingActivation && pendingActivation.tracked === tracked) cancelWindowActivation();
    disconnectSignals(tracked.connections);
    tracked.hidden = null; // Never restore a closing window from a pending retry.
    removeTrayIcon(tracked);
    removePendingWindow(tracked);
    bucket.delete(id);
    if (!bucket.size) delete trackedWindows[index];
    tracked.window = null; // Also invalidates a record already detached into a timer batch.
}

function formattedWindowInfo(w) {
    let desktops;
    if (w.onAllDesktops) {
        desktops = qsTranslate("Windows2Tray", "All Desktops");
    } else {
        desktops = w.desktops.map(desktop => desktop.name).join(", ");
    }
    return `${w.caption || w.resourceName || w.resourceClass}\n${desktops} @ ${w.output ? w.output.name : ""}`;
}

function addTrayIcon(tracked, automatic = false) {
    const window = tracked.window;
    if (shuttingDown || !window || isProtectedWindow(window)) return false;
    if (!automatic) {
        cancelStartupProtection(tracked);
        // An explicit shortcut pin takes ownership independently of the rules.
        tracked.automaticPin = false;
        if (tracked.decision === "unpinned") tracked.decision = "shown";
        if (tracked.hidden) tracked.hidden.automatic = false;
    }
    const windowId = window.internalId;
    if (tracked.trayItem) {
        return true;
    }
    const trayItem = trayIconComponent.createObject(root, {
        "icon": window.icon,
        "windowId": windowId,
        "toolTipText": formattedWindowInfo(window),
        "xdgName": window.desktopFileName,
        "demandsAttention": window.demandsAttention
    });
    if (!trayItem) return false;
    try {
        // A library already loaded in KWin can predate these optional icon properties.
        if (typeof trayItem.windowProperties !== "undefined")
            trayItem.windowProperties = {resourceClass: window.resourceClass, resourceName: window.resourceName};
        if (typeof trayItem.iconOverride !== "undefined")
            trayItem.iconOverride = scriptConfig.matchingBehavior(windowInfo(window)).iconOverride || "";
        // destroy() is deferred. A retired item can still signal after a repin.
        const whileOwned = action => () => {
            if (!shuttingDown && tracked.trayItem === trayItem) action(tracked);
        };
        trayItem.requestShowHide.connect(whileOwned(toggleShowHide));
        trayItem.requestClose.connect(whileOwned(closeWindow));
        trayItem.requestUnpin.connect(whileOwned(unpinIcon));
        trayItem.requestAbout.connect(whileOwned(() => scriptConfig.showAbout()));
        trayItem.requestConfigure.connect(whileOwned(() => scriptConfig.configure()));
        trayItem.requestAutomaticRule.connect(whileOwned(() => scriptConfig.addAutomaticRule()));
    } catch (error) {
        // The manager takes ownership only after the item is fully configured.
        trayItem.destroy();
        warnLifecycleFailure("initialize tray icon", windowId.toString(), error);
        return false;
    }
    tracked.trayItem = trayItem;
    ++trayIconCount;
    if (typeof scriptConfig.setTrayCount === "function") scriptConfig.setTrayCount(trayIconCount);
    if (automatic) tracked.automaticPin = true;
    debugLog(automatic ? "added automatic tray icon" : "added manual tray icon", windowId);
    return true;
}

function applyAutomaticRule(windowId) {
    const tracked = trackedById(windowId);
    if (shuttingDown || !tracked || isProtectedWindow(tracked.window)) return;
    // This explicit user request supersedes Show/Unpin for this selected window.
    tracked.decision = "";
    if (!tracked.trayItem && !addTrayIcon(tracked, true)) return;
    hideWindow(tracked, true, "startup");
    scheduleWindow(tracked);
}

function removeTrayIcon(tracked) {
    cancelStartupProtection(tracked);
    if (!tracked.trayItem) {
        return;
    }
    const trayItem = tracked.trayItem;
    tracked.trayItem = null;
    trayIconCount = Math.max(0, trayIconCount - 1);
    if (typeof scriptConfig.setTrayCount === "function") scriptConfig.setTrayCount(trayIconCount);
    tracked.automaticPin = false;
    tracked.pinnedByMinimize = false;
    tracked.pinnedByClose = false;
    trayItem.destroy();
    debugLog("removed tray icon", tracked.id);
}

// Keep workspace order and isolate a window that disappears during an update.
function forEachWorkspaceWindow(operation, callback) {
    Workspace.windows.forEach(window => {
        try {
            callback(window);
        } catch (error) {
            let id = "";
            try { id = window.internalId.toString(); } catch (ignored) {}
            warnLifecycleFailure(operation, id, error);
        }
    });
}

function forEachTracked(callback) {
    trackedWindows.forEach(bucket => bucket.forEach(callback));
}

function restoreManagedWindows() {
    debugLog("restoring managed windows on unload");
    shuttingDown = true;
    cancelAllStartupProtection();
    reconcileTimer.stop();
    disconnectSignals(workspaceConnections);
    forEachTracked(tracked => {
        removePendingWindow(tracked);
        disconnectSignals(tracked.connections);
    });
    cancelWindowActivation();
    forEachWorkspaceWindow("restore window", window => {
        const tracked = trackedForWindow(window);
        if (!tracked) return;
        // Drop tray ownership before restoring flags so the guard cannot rehide it.
        tracked.trayItem = null;
        releaseHiddenWindow(tracked, true);
    });
    forEachTracked(tracked => { tracked.window = null; });
    trackedWindows.length = 0;
    trayIconCount = 0;
    if (typeof scriptConfig.setTrayCount === "function") scriptConfig.setTrayCount(0);
}

function cancelStartupProtection(tracked, expected) {
    const protection = tracked.protection;
    if (!protection || expected && protection !== expected) return false;
    tracked.protection = null;
    protectedWindows.delete(tracked);
    protection.timer.stop();
    protection.timer.destroy();
    const window = tracked.window;
    const hidden = tracked.hidden;
    if (protection.pending && window && !window.minimized && hidden && hidden.automatic && hidden.reason === "startup") {
        // A deferred retry temporarily retains skip flags; cancellation must release them.
        tracked.decision = "shown";
        releaseHiddenWindow(tracked, false);
    }
    return protection.pending;
}

function cancelAllStartupProtection() {
    for (const tracked of Array.from(protectedWindows)) cancelStartupProtection(tracked);
}

function activeWindowBelongsTo(window) {
    const visited = new Set();
    for (let active = Workspace.activeWindow; active && !visited.has(active); active = active.transientFor) {
        if (active === window) return true;
        visited.add(active);
    }
    return false;
}

function cancelActiveStartupProtection() {
    const visited = new Set();
    for (let active = Workspace.activeWindow; active && !visited.has(active); active = active.transientFor) {
        visited.add(active);
        const tracked = trackedForWindow(active);
        if (tracked) cancelStartupProtection(tracked);
    }
}

function armStartupProtection(tracked) {
    const window = tracked.window;
    cancelStartupProtection(tracked);
    const protection = {identity: JSON.stringify(windowInfo(window)),
                        started: scriptConfig.monotonicMilliseconds(), pending: false};
    const timer = startupProtectionComponent.createObject(root);
    if (!timer) return;
    protection.timer = timer;
    tracked.protection = protection;
    protectedWindows.add(tracked);
    // Capture the token directly; createObject's initial properties can copy JS objects.
    timer.triggered.connect(() => cancelStartupProtection(tracked, protection));
    timer.start();
}

function startupProtectionApplies(tracked, protection) {
    const window = tracked.window;
    const hidden = tracked.hidden;
    const age = scriptConfig.monotonicMilliseconds() - protection.started;
    if (shuttingDown || tracked.protection !== protection || !window ||
        !tracked.automaticPin || !tracked.trayItem ||
        !hidden || !hidden.automatic || hidden.reason !== "startup" || age < 0 || age >= 1500 ||
        tracked.decision === "shown" || tracked.decision === "unpinned" ||
        activeWindowBelongsTo(window) || JSON.stringify(windowInfo(window)) !== protection.identity) return false;
    const behavior = scriptConfig.matchingBehavior(windowInfo(window));
    return behavior.matched && behavior.startInTray && behavior.startupProtection;
}

function queueStartupRetry(tracked) {
    const protection = tracked.protection;
    if (!protection) return false;
    if (!startupProtectionApplies(tracked, protection)) {
        cancelStartupProtection(tracked, protection);
        return false;
    }
    if (!protection.pending) {
        protection.pending = true;
        // Let activation and explicit commands win before considering a retry.
        // Use a distinct closure per window: callLater coalesces identical functions.
        Qt.callLater(() => retryStartupProtection(tracked, protection));
    }
    return true;
}

function retryStartupProtection(tracked, protection) {
    if (tracked.protection !== protection) return;
    const window = tracked.window;
    if (!window || window.minimized || !startupProtectionApplies(tracked, protection)) {
        cancelStartupProtection(tracked, protection);
        return;
    }
    // Consume the sole retry before writing window state, including reentrant signals.
    protection.pending = false;
    cancelStartupProtection(tracked, protection);
    hideWindow(tracked, true, "startup");
}

function hideWindow(tracked, automatic = false, reason = "manual") {
    const window = tracked.window;
    const windowId = window.internalId;
    if (reason !== "startup") cancelStartupProtection(tracked);
    if (shuttingDown || !tracked.trayItem ||
        (!isValidWindow(window) && !scriptConfig.matchingBehavior(windowInfo(window)).matched)) return false;
    if (pendingActivation && pendingActivation.tracked === tracked) cancelWindowActivation();
    if (!tracked.hidden) {
        tracked.hidden = {
            automatic: automatic,
            reason: reason,
            skipTaskbar: window.skipTaskbar,
            skipPager: window.skipPager,
            skipSwitcher: window.skipSwitcher
        };
    } else if (!automatic) {
        tracked.hidden.automatic = false;
        tracked.hidden.reason = reason;
    }
    if (automatic && tracked.automaticPin) {
        if (reason === "minimize") tracked.pinnedByMinimize = true;
        if (reason === "close") tracked.pinnedByClose = true;
    }
    debugLog("hide requested: " + reason, windowId);
    window.minimized = true;
    enforceTrayManagedState(tracked);
    return true;
}

function releaseHiddenWindow(tracked, restore) {
    const window = tracked.window;
    const windowId = window.internalId;
    cancelStartupProtection(tracked);
    const hidden = tracked.hidden;
    if (!hidden) return;
    tracked.hidden = null;
    debugLog("released hidden-window state", windowId);
    window.skipTaskbar = hidden.skipTaskbar;
    window.skipPager = hidden.skipPager;
    window.skipSwitcher = hidden.skipSwitcher;
    if (restore) window.minimized = false;
}

function enforceTrayManagedState(tracked) {
    const window = tracked.window;
    if (!tracked.trayItem || !tracked.hidden || !window.minimized) {
        return;
    }

    /*
     * A tray-managed minimized window normally stays out of Plasma Task
     * Manager. Keep the existing attention behaviour by exposing it there
     * only while KWin reports that it demands attention.
     */
    const skipTaskbar = !window.demandsAttention;

    if (window.skipTaskbar !== skipTaskbar) {
        window.skipTaskbar = skipTaskbar;
    }
    if (!window.skipPager) {
        window.skipPager = true;
    }
    if (!window.skipSwitcher) {
        window.skipSwitcher = true;
    }
}

function toggleShowHide(tracked, forceShow = false) {
    if (!tracked.trayItem) return;
    const window = tracked.window;

    const restoring = cancelStartupProtection(tracked);
    if (window.minimized || restoring || forceShow || !onCurrentWorkspace(window)) {
        tracked.decision = "shown";
        activateWindowInPlace(tracked);
    } else {
        hideWindow(tracked);
    }
}

function perOutputDesktops(window) {
    return window.output && typeof Workspace.currentDesktopForScreen === "function" &&
        typeof Workspace.setCurrentDesktopForScreen === "function";
}

function currentDesktop(window) {
    return perOutputDesktops(window) ? Workspace.currentDesktopForScreen(window.output) : Workspace.currentDesktop;
}

function onCurrentWorkspace(window) {
    return (!window.activities.length || window.activities.indexOf(Workspace.currentActivity) !== -1) &&
        (!window.desktops.length || window.desktops.indexOf(currentDesktop(window)) !== -1);
}

function cancelWindowActivation() {
    pendingActivation = null;
    activationTimer.stop();
}

function activateWindowInPlace(tracked) {
    const window = tracked.window;
    debugLog("show requested", window.internalId);
    cancelStartupProtection(tracked);
    pendingActivation = {tracked: tracked,
                         started: scriptConfig.monotonicMilliseconds(), activity: ""};
    activationTimer.restart();
    finishWindowActivation();
}

function finishWindowActivation() {
    const request = pendingActivation;
    if (!request) return;
    const tracked = request.tracked;
    const window = tracked.window;
    if (shuttingDown || !window || isProtectedWindow(window) ||
        scriptConfig.monotonicMilliseconds() - request.started >= activationTimer.interval) {
        cancelWindowActivation();
        return;
    }
    const activities = window.activities;
    if (activities.length && activities.indexOf(Workspace.currentActivity) === -1) {
        // A rejected/unavailable activity switch must not leave an unbounded request.
        // Recheck memberships on their signals, without repeatedly requesting a switch.
        if (request.activity !== activities[0]) {
            request.activity = activities[0];
            Workspace.currentActivity = request.activity;
        }
        return;
    }
    const desktops = window.desktops;
    if (desktops.length && desktops.indexOf(currentDesktop(window)) === -1) {
        const desktop = desktops[desktops.length - 1];
        if (perOutputDesktops(window))
            Workspace.setCurrentDesktopForScreen(desktop, window.output);
        else
            Workspace.currentDesktop = desktop;
    }
    // Setters can emit signals synchronously. A newer request or a closed window wins.
    if (pendingActivation !== request || tracked.window !== window) return;
    cancelWindowActivation();
    // Keep hidden ownership until restoration actually runs, so rule removal and
    // unload can still recover the window while an activity change is pending.
    releaseHiddenWindow(tracked, false);
    // A client's activation request on restore must not move it to the old workspace.
    window.minimized = false;
    Workspace.activeWindow = window;
}

function shortcutWindow(window) {
    const visited = new Set();
    while (window && window.transient) {
        if (visited.has(window) || isProtectedWindow(window)) return null;
        visited.add(window);
        window = window.transientFor;
    }
    return isValidWindow(window) ? window : null;
}

function onMinimizeChanged(tracked) {
    const window = tracked.window;
    if (window.minimized && pendingActivation && pendingActivation.tracked === tracked)
        cancelWindowActivation();
    if (!window.minimized) {
        if (tracked.hidden) {
            if (queueStartupRetry(tracked)) return;
            // External restores have no reliable user/application attribution.
            tracked.decision = "shown";
            releaseHiddenWindow(tracked, false);
        }
    } else if (tracked.hidden) {
        enforceTrayManagedState(tracked);
    } else {
        const behavior = scriptConfig.matchingBehavior(windowInfo(window));
        if (behavior.minimizeToTray && tracked.decision !== "unpinned" &&
            (behavior.matched || tracked.trayItem && isValidWindow(window))) {
            if (!tracked.trayItem && !addTrayIcon(tracked, true)) return;
            hideWindow(tracked, true, "minimize");
        }
    }
}

// This is an opt-in close path, not interception of KWin or application close requests.
function closeOrHideWindow(window) {
    const tracked = trackedForWindow(window);
    if (shuttingDown || !tracked || isProtectedWindow(window)) return;
    const behavior = scriptConfig.matchingBehavior(windowInfo(window));
    if (behavior.matched && behavior.closeToTray && tracked.decision !== "unpinned") {
        if (!tracked.trayItem && !addTrayIcon(tracked, true)) return;
        hideWindow(tracked, true, "close");
    } else if (window.closeable) {
        closeWindow(tracked);
    }
}

function trackedForWindow(window) {
    if (!window) return null;
    const tracked = trackedById(window.internalId);
    return tracked && tracked.window === window ? tracked : null;
}

function getWindow(windowId) {
    const tracked = trackedById(windowId);
    return tracked ? tracked.window : null;
}

function closeWindow(tracked) {
    const window = tracked.window;

    if (pendingActivation && pendingActivation.tracked === tracked) cancelWindowActivation();
    cancelStartupProtection(tracked);
    if (typeof scriptConfig.requestWindowClose === "function") scriptConfig.requestWindowClose(window);
    else window.closeWindow();
}

function unpinIcon(tracked) {
    cancelStartupProtection(tracked);
    tracked.decision = "unpinned";
    removeTrayIcon(tracked);
    releaseHiddenWindow(tracked, false);
    activateWindowInPlace(tracked);
}

function updateToolTip(tracked) {
    const window = tracked.window;
    if (tracked.trayItem) {
        tracked.trayItem.toolTipText = formattedWindowInfo(window);
    }
}

function updateWindowIcon(tracked) {
    const window = tracked.window;
    if (tracked.trayItem) {
        if (typeof tracked.trayItem.windowProperties !== "undefined")
            tracked.trayItem.windowProperties = {resourceClass: window.resourceClass, resourceName: window.resourceName};
        tracked.trayItem.xdgName = window.desktopFileName;
        tracked.trayItem.icon = window.icon;
    }
}

function updateDemandsAttention(tracked) {
    const window = tracked.window;
    if (tracked.trayItem) {
        tracked.trayItem.demandsAttention = window.demandsAttention;
    }
}

function windowInfo(window) {
    return {
        uuid: window.internalId.toString(),
        pid: window.pid,
        resourceClass: window.resourceClass,
        resourceName: window.resourceName,
        desktopFile: window.desktopFileName,
        role: window.windowRole || "",
        caption: window.caption,
        type: window.normalWindow ? "normal" : window.dialog ? "dialog" : window.utility ? "utility" : "other",
        hasTransientParent: window.transient,
        modal: window.modal,
        specialWindow: window.specialWindow || window.appletPopup || window.splash,
        minimizable: window.minimizable,
        minimized: window.minimized
    };
}

function isProtectedWindow(window) {
    return window && scriptConfig.isProtected(windowInfo(window));
}

function scheduleWindow(tracked, identityChanged = false) {
    if (shuttingDown) return;
    if (identityChanged && pendingActivation && pendingActivation.tracked === tracked)
        cancelWindowActivation();
    cancelStartupProtection(tracked);
    queueWindow(tracked);
}

function queueWindow(tracked) {
    if (shuttingDown || !tracked.window || tracked.queued) return;
    tracked.queued = true;
    tracked.previousPending = pendingWindows.last;
    tracked.nextPending = null;
    if (pendingWindows.last) pendingWindows.last.nextPending = tracked;
    else pendingWindows.first = tracked;
    pendingWindows.last = tracked;
    if (!reconcileTimer.running) reconcileTimer.start();
}

function removePendingWindow(tracked) {
    if (!tracked || !tracked.queued) return;
    if (tracked.previousPending) tracked.previousPending.nextPending = tracked.nextPending;
    else pendingWindows.first = tracked.nextPending;
    if (tracked.nextPending) tracked.nextPending.previousPending = tracked.previousPending;
    else pendingWindows.last = tracked.previousPending;
    tracked.previousPending = tracked.nextPending = null;
    tracked.queued = false;
}

function reconcileWindows() {
    if (shuttingDown) return;
    // Detach this turn's work before callbacks can remove or schedule windows.
    const batch = [];
    while (pendingWindows.first && batch.length < 16) {
        const tracked = pendingWindows.first;
        removePendingWindow(tracked);
        batch.push(tracked);
    }
    if (pendingWindows.first) reconcileTimer.start();
    for (const tracked of batch) {
        if (shuttingDown) break;
        if (!tracked.window) continue;
        try {
            reconcileWindow(tracked);
        } catch (error) {
            warnLifecycleFailure("reconcile window", tracked.id, error);
        }
    }
}

function reconcileWindow(tracked) {
    const window = tracked.window;
    const windowId = tracked.id;
    const previous = tracked.behavior || {matched: false, startInTray: false};
    const behavior = scriptConfig.matchingBehavior(windowInfo(window));
    if (!tracked.behavior) tracked.matchOrder = nextMatchOrder++;
    tracked.behavior = behavior;
    if (!behavior.startupProtection) cancelStartupProtection(tracked);
    if (tracked.trayItem && typeof tracked.trayItem.iconOverride !== "undefined")
        tracked.trayItem.iconOverride = behavior.iconOverride || "";
    if (isProtectedWindow(window) || (!behavior.matched && !isValidWindow(window))) {
        removeTrayIcon(tracked);
        releaseHiddenWindow(tracked, true);
        tracked.decision = "";
        return;
    }
    if (debugEnabled && (behavior.matched || previous.matched || tracked.trayItem) &&
        JSON.stringify(previous) !== JSON.stringify(behavior)) {
        debugLog("rule behavior changed", windowId);
    }
    const hidden = tracked.hidden;
    if (!behavior.matched) {
        if (tracked.automaticPin) {
            removeTrayIcon(tracked);
            releaseHiddenWindow(tracked, true);
        } else if (hidden && hidden.automatic) {
            if (hidden.reason === "minimize" && !behavior.minimizeToTray) releaseHiddenWindow(tracked, false);
            else if (hidden.reason === "close") releaseHiddenWindow(tracked, true);
        } else if (tracked.trayItem && window.minimized && behavior.minimizeToTray && !hidden) {
            // Apply the global setting to existing manual pins too.
            hideWindow(tracked, true, "minimize");
        }
        tracked.decision = "";
        return;
    }
    if (tracked.decision === "unpinned") return;
    // Disabling an automatic action releases only the state that action owns.
    if (hidden && hidden.automatic &&
        (hidden.reason === "startup" && !behavior.startInTray ||
         hidden.reason === "minimize" && !behavior.minimizeToTray ||
         hidden.reason === "close" && !behavior.closeToTray)) {
        releaseHiddenWindow(tracked, hidden.reason !== "minimize");
    }
    // Startup actions own a pin immediately. Close and minimize own it only
    // after their action ran, including after the user shows the window again.
    if (!behavior.closeToTray) tracked.pinnedByClose = false;
    if (!behavior.minimizeToTray) tracked.pinnedByMinimize = false;
    const shouldMinimize = behavior.minimizeToTray && window.minimized && !tracked.hidden;
    if (!(behavior.autoPin || behavior.startInTray || tracked.pinnedByMinimize || tracked.pinnedByClose || shouldMinimize)) {
        if (tracked.automaticPin) {
            removeTrayIcon(tracked);
            releaseHiddenWindow(tracked, true);
        }
        return;
    }
    const needsIcon = !tracked.trayItem;
    if (needsIcon && (behavior.autoPin || behavior.startInTray || shouldMinimize)) {
        if (!addTrayIcon(tracked, true)) return;
    }
    // Startup handling never takes ownership of an independently pinned window.
    if (tracked.automaticPin && behavior.startInTray &&
        (!previous.matched || !previous.startInTray || needsIcon) &&
        tracked.decision !== "shown") {
        // Protection belongs only to this initial automatic hide, not later actions.
        if (behavior.startupProtection && !window.minimized) armStartupProtection(tracked);
        if (!hideWindow(tracked, true, "startup")) cancelStartupProtection(tracked);
    } else if (shouldMinimize) {
        hideWindow(tracked, true, "minimize");
    }
}
