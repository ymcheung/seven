const preferenceRules = {
    appearance: {
        showAllTabsButton: value => typeof value === "boolean",
        showSidebarButton: value => typeof value === "boolean",
        showHomeButton: value => typeof value === "boolean",
        alwaysShowScrollbars: value => typeof value === "boolean",
        showBookmarksBar: value => ["always", "never", "onHover", "onNewTabPage"].includes(value),
        interfaceTheme: value => ["system", "light", "dark"].includes(value),
        websiteColorScheme: value => ["system", "light", "dark"].includes(value),
        colorTheme: value =>
            [
                "neutral",
                "harbor",
                "glacier",
                "lagoon",
                "moss",
                "saffron",
                "copper",
                "cherry",
                "blossom",
                "lavender",
            ].includes(value),
    },
    tabs: {
        horizontalTabSize: value => ["small", "medium", "large"].includes(value),
        verticalTabsEnabled: value => typeof value === "boolean",
        verticalTabsExpandOnHover: value => typeof value === "boolean",
        verticalTabsPosition: value => ["left", "right"].includes(value),
        everythingInSidebar: value => typeof value === "boolean",
    },
};

const settings = { appearance: null, tabs: null };
let syncId;
let session = null;
let review = null;
let saving = null;
let historyEntries = [];
let undoId;

function isObject(value) {
    return value !== null && typeof value === "object" && !Array.isArray(value);
}

function preferences(group, values) {
    return Object.fromEntries(Object.keys(preferenceRules[group]).map(key => [key, values[key]]));
}

function currentPreferences() {
    return { appearance: preferences("appearance", settings.appearance), tabs: preferences("tabs", settings.tabs) };
}

function validatePreferences(values) {
    if (!isObject(values) || Object.keys(values).some(group => !Object.hasOwn(preferenceRules, group))) {
        throw new Error(translateUI("Unsupported settings received."));
    }
    const result = {};
    for (const [group, rules] of Object.entries(preferenceRules)) {
        const fields = values[group];
        if (
            !isObject(fields) ||
            Object.keys(fields).some(key => !Object.hasOwn(rules, key) || !rules[key](fields[key])) ||
            Object.keys(rules).some(key => !Object.hasOwn(fields, key))
        ) {
            throw new Error(translateUI("Invalid settings received."));
        }
        result[group] = preferences(group, fields);
    }
    return result;
}

function updateControls(message) {
    if (message !== undefined) ui.status.textContent = message;
    const ready = !saving && syncId && settings.appearance !== null && settings.tabs !== null;
    ui.count.textContent = session?.started ? "1" : "0";
    ui.name.textContent = session?.name ?? translateUI("Hidden");
    ui.help.hidden = session !== null;
    ui.direction.hidden = session !== null && session.phase !== "searching";
    ui.pause.hidden = session?.phase !== "live";
    ui.resume.hidden = session?.phase !== "paused";
    ui.find.hidden = session !== null;
    ui.find.disabled = !ready || session !== null;
    ui.devices.hidden = ui.empty.hidden = session?.phase !== "searching";
    ui.empty.hidden ||= ui.devices.children.length !== 0;
    ui.verification.hidden = !["verifying", "confirming"].includes(session?.phase);
    ui.confirm.disabled = session?.phase !== "verifying";
    ui.cancel.hidden = session === null || session.started;
    ui.disconnect.hidden = !session?.started;
}

function disconnect(message = translateUI("No device connected.")) {
    const previous = session;
    session = null;
    if (review?.peer) closeReview();
    if (previous) {
        clearTimeout(previous.timeout);
        ladybird.sendMessage("releaseSyncSession", null);
    }
    ui.devices.replaceChildren();
    ui.code.textContent = "";
    updateControls(message);
}

const ui = {
    help: document.querySelector("#peer-help"),
    direction: document.querySelector("#peer-direction"),
    find: document.querySelector("#find-peers"),
    name: document.querySelector("#peer-name"),
    devices: document.querySelector("#peer-devices"),
    empty: document.querySelector("#peer-empty"),
    verification: document.querySelector("#peer-verification"),
    remoteName: document.querySelector("#peer-remote-name"),
    code: document.querySelector("#peer-code"),
    confirm: document.querySelector("#confirm-peer"),
    cancel: document.querySelector("#cancel-peer"),
    disconnect: document.querySelector("#disconnect-peer"),
    pause: document.querySelector("#pause-peer"),
    resume: document.querySelector("#resume-peer"),
    count: document.querySelector("#peer-count"),
    lastSync: document.querySelector("#peer-last-sync"),
    dialog: document.querySelector("#sync-review-dialog"),
    changes: document.querySelector("#sync-review-changes"),
    history: document.querySelector("#sync-history-list"),
    historyStatus: document.querySelector("#sync-history-status"),
    undo: document.querySelector("#undo-sync"),
    status: document.querySelector("#peer-status"),
};
ui.find.addEventListener("click", findDevices);
ui.confirm.addEventListener("click", () => {
    const active = session;
    if (active?.phase !== "verifying") return;
    active.phase = "confirming";
    updateControls(translateUI("Waiting for the other device to confirm the numbers…"));
    ui.cancel.focus();
    ladybird.sendMessage("nearbySync", { type: "confirm" });
});
ui.cancel.addEventListener("click", () => disconnect(translateUI("Cancelled. No settings were shared.")));
ui.disconnect.addEventListener("click", () => disconnect());

export function setProfileSync(value) {
    if (value === syncId) return;
    syncId = value;
    ui.lastSync.textContent = "—";
    disconnect();
}

function armTimeout(active, message, delay = 30000) {
    clearTimeout(active.timeout);
    active.timeout = setTimeout(() => {
        if (session === active) disconnect(message);
    }, delay);
}

function findDevices() {
    if (!syncId || session || saving || !settings.appearance || !settings.tabs) return;
    const active = { phase: "claiming", role: null, revision: 0, started: false, name: translateUI("Waiting…") };
    session = active;
    armTimeout(active, translateUI("Couldn’t start the search. Choose Find devices to try again."));
    updateControls(translateUI("Starting search…"));
    ladybird.sendMessage("claimSyncSession", syncId);
}

function send(active, message) {
    if (session !== active || !active.started) throw new Error(translateUI("The device is not connected."));
    ladybird.sendMessage("nearbySync", { type: "message", data: JSON.stringify(message) });
}

const preferenceLabels = {
    showAllTabsButton: translateUI("Tab search button"),
    showSidebarButton: translateUI("Sidebar button"),
    showHomeButton: translateUI("Home button"),
    alwaysShowScrollbars: translateUI("Always show scrollbars"),
    showBookmarksBar: translateUI("Bookmarks bar"),
    interfaceTheme: translateUI("Interface theme"),
    websiteColorScheme: translateUI("Website color scheme"),
    colorTheme: translateUI("Accent color"),
    horizontalTabSize: translateUI("Minimum tab width"),
    verticalTabsEnabled: translateUI("Vertical tabs"),
    verticalTabsExpandOnHover: translateUI("Expand sidebar on hover"),
    verticalTabsPosition: translateUI("Sidebar position"),
    everythingInSidebar: translateUI("Everything in sidebar"),
};

function displayValue(value) {
    if (typeof value === "boolean") return value ? translateUI("On") : translateUI("Off");
    if (value === "neutral") return translateUI("System");
    const label = value.replace(/[A-Z]/g, letter => " " + letter.toLowerCase()).replace(/^./, letter => letter.toUpperCase());
    return translateUI(label);
}

function differs(left, right) {
    return Object.entries(preferenceRules).some(([group, rules]) =>
        Object.keys(rules).some(key => left[group][key] !== right[group][key])
    );
}

function closeReview() {
    review = null;
    ui.dialog.close();
}

function cancelReview() {
    const peer = review?.peer;
    closeReview();
    if (peer) disconnect(translateUI("Kept your settings. No changes were applied."));
}

function showReview(item) {
    if (review || saving) return;
    const { expected, values, peer } = item;
    review = item;
    ui.changes.replaceChildren();
    for (const [group, fields] of Object.entries(values)) {
        for (const [key, value] of Object.entries(fields)) {
            const previous = expected[group][key];
            if (previous === value) continue;
            const row = ui.changes.insertRow();
            row.insertCell().textContent = preferenceLabels[key];
            row.insertCell().textContent = displayValue(previous);
            row.insertCell().textContent = displayValue(value);
        }
    }
    document.querySelector("#sync-review-title").textContent = peer
        ? translateUI("Review changes")
        : translateUI("Restore saved settings?");
    document.querySelector("#sync-review-description").textContent = peer
        ? translateUI("Apply these changes to sync both ways. Choose Keep my settings to disconnect.")
        : translateUI("Restoring this copy disconnects this profile from sync. Other devices keep their settings.");
    document.querySelector("#apply-settings").textContent = peer ? translateUI("Apply and sync") : translateUI("Restore settings");
    ui.dialog.showModal();
    document.querySelector("#keep-settings").focus();
}

ui.dialog.addEventListener("cancel", event => {
    event.preventDefault();
    cancelReview();
});
document.querySelector("#keep-settings").addEventListener("click", cancelReview);
document.querySelector("#apply-settings").addEventListener("click", () => {
    if (!review) return;
    const item = review;
    closeReview();
    if (item.peer) {
        applyIncoming(item.peer, item.expected, item.values);
    } else {
        disconnect(translateUI("Disconnected to restore settings."));
        saving = item;
        updateControls();
        ladybird.sendMessage("restoreSyncPreferences", { id: item.id, expected: item.expected });
    }
});

function reviewSnapshot(entry) {
    if (!entry || !settings.appearance || !settings.tabs || saving) return;
    const expected = currentPreferences();
    if (!differs(expected, entry.values)) {
        ui.historyStatus.textContent = translateUI("This copy already matches your settings.");
        return;
    }
    showReview({ id: entry.id, expected, values: entry.values });
}

ui.undo.addEventListener("click", () => reviewSnapshot(historyEntries.find(entry => entry.id === undoId)));
document.addEventListener("WebUILoaded", () => ladybird.sendMessage("loadSyncHistory", null));

function renderHistory(data) {
    historyEntries = data.entries ?? [];
    ui.undo.hidden = !historyEntries.some(entry => entry.id === undoId);
    ui.history.replaceChildren();
    if (data.error || historyEntries.length === 0) {
        ui.historyStatus.textContent = data.error ?? translateUI("No saved settings yet.");
        return;
    }
    if (!undoId) ui.historyStatus.textContent = "";
    for (const entry of historyEntries) {
        const row = document.createElement("div");
        row.setAttribute("role", "listitem");
        const label = document.createElement("span");
        label.className = "item-name";
        label.textContent =
            new Date(entry.time).toLocaleString() + " · " + displayValue(entry.values.appearance.colorTheme);
        const restore = document.createElement("button");
        restore.className = "secondary-button";
        restore.textContent = translateUI("Restore");
        restore.setAttribute("aria-label", translateUI("Restore settings from ") + label.textContent);
        restore.addEventListener("click", () => reviewSnapshot(entry));
        row.append(label, restore);
        ui.history.append(row);
    }
}

function markSynced(active) {
    clearTimeout(active.timeout);
    active.phase = "live";
    ui.lastSync.textContent = new Date().toLocaleTimeString();
    updateControls(translateUI("Connected. Changes sync both ways."));
}

function applyIncoming(active, expected, values) {
    if (session !== active || saving) return;
    active.phase = "saving";
    clearTimeout(active.timeout);
    saving = { peer: active, expected, values };
    updateControls(translateUI("Saving a copy before applying changes…"));
    ladybird.sendMessage("applySyncPreferences", { syncId, expected, values });
}

function saved(result) {
    const item = saving;
    saving = null;
    if (!item) return;
    if (result.error) {
        ui.historyStatus.textContent = result.error;
        disconnect(result.error);
        return;
    }
    undoId = result.undoId;
    ui.historyStatus.textContent = item.peer
        ? translateUI("Settings updated. Your previous settings are saved.")
        : translateUI("Settings restored on this device.");
    const active = item.peer;
    if (!active || session !== active) {
        updateControls();
        return;
    }
    active.baseline = item.values;
    send(active, { type: "saved", revision: active.revision });
    markSynced(active);
}

function beginReview(active) {
    active.phase = "review";
    active.baseline = currentPreferences();
    armTimeout(active, translateUI("Review expired. Reconnect to try again."), 300000);
    if (active.role === "offer") {
        send(active, { type: "preview", values: active.baseline, revision: ++active.revision });
        updateControls(translateUI("Waiting for the other device to review your settings…"));
    } else {
        updateControls(translateUI("Waiting for settings from the other device…"));
    }
}

function pause(active, message, local) {
    clearTimeout(active.timeout);
    active.phase = local ? "paused" : "peer-paused";
    updateControls(message);
}

ui.pause.addEventListener("click", () => {
    if (session?.phase !== "live") return;
    send(session, { type: "pause" });
    pause(session, translateUI("Paused. Changes stay on this device until you resume."), true);
});
ui.resume.addEventListener("click", () => {
    if (session?.phase !== "paused") return;
    send(session, { type: "resume" });
    beginReview(session);
});

function sendChanges(active) {
    const values = currentPreferences();
    if (!differs(active.baseline, values)) return;
    active.baseline = values;
    active.phase = "sending";
    send(active, { type: "change", revision: ++active.revision, values });
    armTimeout(active, translateUI("The other device did not save this change. Reconnect to review settings."));
    updateControls(translateUI("Syncing settings…"));
}

function receive(active, message) {
    if (!isObject(message)) throw new Error(translateUI("Couldn’t read the other device’s message."));
    if (message.type === "pause" && active.phase === "live") {
        pause(active, translateUI("Paused. Resume on the other device."), false);
        return;
    }
    if (message.type === "resume" && active.phase === "peer-paused") {
        beginReview(active);
        return;
    }
    const { revision, type } = message;
    if (
        type === "saved" &&
        revision === active.revision &&
        (active.phase === "sending" || (active.phase === "review" && active.role === "offer"))
    ) {
        markSynced(active);
        sendChanges(active);
        return;
    }
    if (!Number.isSafeInteger(revision)) throw new Error(translateUI("The update is incomplete."));
    const values = validatePreferences(message.values);
    if (
        type === "preview" &&
        active.role === "answer" &&
        active.phase === "review" &&
        !review &&
        revision === active.revision + 1
    ) {
        active.revision = revision;
        if (differs(active.baseline, values)) {
            showReview({ peer: active, values, expected: active.baseline });
        } else {
            send(active, { type: "saved", revision });
            markSynced(active);
        }
        return;
    }
    if (type === "change" && active.phase === "sending" && revision === active.revision) {
        const inviter = active.role === "offer";
        pause(
            active,
            inviter
                ? translateUI("Both devices have changes. Resume to compare them.")
                : translateUI("Both devices have changes. Resume on the other device to compare them."),
            inviter
        );
        return;
    }
    if (type !== "change" || active.phase !== "live" || revision !== active.revision + 1 || review) {
        throw new Error(translateUI("Unexpected update."));
    }
    active.revision = revision;
    applyIncoming(active, active.baseline, values);
}

function nearbyEvent(active, data) {
    if (!active) return;
    if (!isObject(data)) throw new Error(translateUI("Invalid device response."));
    if (data.type === "closed") {
        disconnect(typeof data.reason === "string" ? data.reason : translateUI("Connection ended. Find devices to reconnect."));
        return;
    }
    if (data.type === "devices") {
        if (active.phase !== "searching") return;
        if (
            typeof data.name !== "string" ||
            !data.name ||
            data.name.length > 128 ||
            !Array.isArray(data.devices) ||
            data.devices.length > 100
        ) {
            throw new Error(translateUI("Invalid nearby device list."));
        }
        const ids = new Set();
        for (const device of data.devices) {
            if (
                !isObject(device) ||
                typeof device.id !== "string" ||
                !device.id ||
                device.id.length > 256 ||
                ids.has(device.id) ||
                typeof device.name !== "string" ||
                !device.name ||
                device.name.length > 128
            ) {
                throw new Error(translateUI("Invalid nearby device list."));
            }
            ids.add(device.id);
        }
        active.name = data.name;
        if (
            active.devices?.length === data.devices.length &&
            data.devices.every(
                (device, index) => device.id === active.devices[index].id && device.name === active.devices[index].name
            )
        ) {
            updateControls();
            return;
        }
        const focusedId = document.activeElement?.closest("#peer-devices button")?.dataset.peerId;
        active.devices = data.devices;
        ui.devices.replaceChildren();
        for (const device of data.devices) {
            const row = document.createElement("div");
            row.setAttribute("role", "listitem");
            const label = document.createElement("span");
            label.className = "item-name";
            label.textContent = device.name;
            const choose = document.createElement("button");
            choose.className = "secondary-button";
            choose.type = "button";
            choose.dataset.peerId = device.id;
            choose.textContent = translateUI("Choose");
            choose.setAttribute("aria-label", translateUI("Choose ") + device.name);
            choose.addEventListener("click", () => {
                if (session !== active || active.phase !== "searching") return;
                active.phase = "pairing";
                armTimeout(active, translateUI("Pairing timed out. Find devices to try again."), 120000);
                updateControls(translateUI("Connecting to ") + device.name + "…");
                ui.cancel.focus();
                ladybird.sendMessage("nearbySync", { type: "select", id: device.id });
            });
            row.append(label, choose);
            ui.devices.append(row);
            if (device.id === focusedId) choose.focus();
        }
        updateControls();
        return;
    }
    if (data.type === "match") {
        if (!["searching", "pairing"].includes(active.phase)) throw new Error(translateUI("Unexpected pairing request."));
        if (
            typeof data.name !== "string" ||
            !data.name ||
            data.name.length > 128 ||
            typeof data.code !== "string" ||
            data.code.length !== 6 ||
            !/^[0-9]{6}$/.test(data.code)
        ) {
            throw new Error(translateUI("Invalid pairing number. Find devices to try again."));
        }
        active.phase = "verifying";
        ui.remoteName.textContent = data.name;
        ui.code.textContent = data.code;
        armTimeout(active, translateUI("Time ran out. Choose Find devices to try again."), 120000);
        updateControls(translateUI("Confirm on both devices within one minute."));
        ui.verification.focus();
        return;
    }
    if (data.type === "connected") {
        if (active.phase !== "confirming" || !["offer", "answer"].includes(data.role)) {
            throw new Error(translateUI("Device connected without number confirmation."));
        }
        active.role = data.role;
        active.started = true;
        ui.code.textContent = "";
        ui.devices.replaceChildren();
        beginReview(active);
        return;
    }
    if (data.type === "message") {
        if (!active.started || typeof data.data !== "string" || data.data.length > 8192) {
            throw new Error(translateUI("Couldn’t read the other device’s message."));
        }
        receive(active, JSON.parse(data.data));
        return;
    }
    throw new Error(translateUI("Unexpected device response."));
}

document.addEventListener("WebUIMessage", event => {
    const { name, data } = event.detail;
    const active = session;
    try {
        if (name === "syncClaimed") {
            if (active?.phase !== "claiming") return;
            if (data.error) return disconnect(data.error);
            active.phase = "searching";
            armTimeout(active, translateUI("Device search expired. Choose Find devices to search again."), 180000);
            updateControls(translateUI("Looking for devices. Choose Find devices on your other device too."));
            ladybird.sendMessage("nearbySync", { type: "start" });
            return;
        }
        if (name === "nearbySyncEvent") return nearbyEvent(active, data);
        if (name === "syncStopped") return disconnect(translateUI("Sync stopped on this profile."));
        if (name === "syncHistory") return renderHistory(data);
        if (name === "syncResult") return saved(data);
        if (name !== "loadSettings") return;

        for (const group of Object.keys(preferenceRules)) {
            if (Object.hasOwn(data, group)) settings[group] = data[group];
        }
        if (active && data.saveFailed) {
            disconnect(translateUI("Settings could not be saved. Sync stopped."));
            return;
        }
        if (active?.phase === "review" && differs(active.baseline, currentPreferences())) {
            disconnect(translateUI("Settings changed during review. Reconnect to compare again."));
            return;
        }
        if (active?.phase === "live") sendChanges(active);
        updateControls();
    } catch (error) {
        disconnect(error.message);
    }
});

window.addEventListener("pagehide", () => disconnect());
