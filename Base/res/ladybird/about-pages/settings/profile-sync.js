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
const maximumSignalLength = 65536;
const protocol = "seven-settings-3";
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
        throw new Error("Unsupported settings received.");
    }
    const result = {};
    for (const [group, rules] of Object.entries(preferenceRules)) {
        const fields = values[group];
        if (
            !isObject(fields) ||
            Object.keys(fields).some(key => !Object.hasOwn(rules, key) || !rules[key](fields[key])) ||
            Object.keys(rules).some(key => !Object.hasOwn(fields, key))
        ) {
            throw new Error("Invalid settings received.");
        }
        result[group] = preferences(group, fields);
    }
    return result;
}

function updateControls(message) {
    if (message !== undefined) ui.status.textContent = message;
    const ready =
        !saving && settings.appearance !== null && settings.tabs !== null && typeof RTCPeerConnection === "function";
    ui.count.textContent = session?.channel?.readyState === "open" ? "1" : "0";
    ui.help.hidden = session?.started === true;
    ui.direction.hidden = session?.started === true;
    ui.pause.hidden = session?.phase !== "live";
    ui.resume.hidden = session?.phase !== "paused";
    ui.invite.hidden = ui.join.hidden = session !== null;
    ui.invite.disabled = !ready || session !== null;
    ui.join.disabled = !ready || session !== null || ui.input.value.trim().length === 0;
    ui.connect.hidden = session?.phase !== "invite-ready";
    ui.connect.disabled = ui.input.value.trim().length === 0;
    ui.disconnect.hidden = session === null;
    ui.outputGroup.hidden = ui.output.value.length === 0;
    ui.inputGroup.hidden = session !== null && session.phase !== "invite-ready";
}

function disconnect(message = "No device connected.") {
    const previous = session;
    session = null;
    if (review?.peer) closeReview();
    if (previous) {
        clearTimeout(previous.timeout);
        previous.cancelGathering?.();
        previous.channel?.close();
        previous.connection.close();
        ladybird.sendMessage("releaseSyncSession", null);
    }
    ui.input.value = "";
    ui.output.value = "";
    updateControls(message);
}

const ui = {
    help: document.querySelector("#peer-help"),
    direction: document.querySelector("#peer-direction"),
    input: document.querySelector("#peer-input"),
    output: document.querySelector("#peer-output"),
    inputGroup: document.querySelector("#peer-input-group"),
    outputGroup: document.querySelector("#peer-output-group"),
    invite: document.querySelector("#invite-peer"),
    join: document.querySelector("#join-peer"),
    connect: document.querySelector("#connect-peer"),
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
ui.input.addEventListener("input", () => updateControls());
ui.output.addEventListener("focus", () => ui.output.select());
ui.invite.addEventListener("click", () => pair("offer"));
ui.join.addEventListener("click", () => pair("answer"));
ui.connect.addEventListener("click", connectWithReply);
ui.disconnect.addEventListener("click", () => disconnect());

export function setProfileSync(value) {
    if (value === syncId) return;
    syncId = value;
    ui.lastSync.textContent = "Never";
    disconnect();
    if (syncId && typeof RTCPeerConnection !== "function") {
        updateControls("Peer connections are unavailable in this browser.");
    }
}

function parseSignal(text, type) {
    if (text.length > maximumSignalLength) throw new Error("This pairing code is too long.");
    let signal;
    try {
        signal = JSON.parse(text);
    } catch {
        throw new Error("Paste the complete pairing code from the other device.");
    }
    if (isObject(signal) && typeof signal.protocol === "string" && signal.protocol !== protocol) {
        throw new Error(
            "This pairing code uses an incompatible sync protocol. Both devices need the same version of Seven."
        );
    }
    if (
        !isObject(signal) ||
        signal.protocol !== protocol ||
        !isObject(signal.description) ||
        signal.description.type !== type ||
        typeof signal.description.sdp !== "string" ||
        signal.description.sdp.length > 32768 ||
        !Array.isArray(signal.candidates) ||
        signal.candidates.length > 64
    ) {
        throw new Error(`This is not a valid ${type === "offer" ? "invite" : "reply"}.`);
    }
    const media = signal.description.sdp.split(/\r?\n/).filter(line => line.startsWith("m="));
    if (
        media.length !== 1 ||
        !/^m=application \d+ (?:UDP\/DTLS\/SCTP|DTLS\/SCTP) (?:webrtc-datachannel|\d+)$/.test(media[0])
    ) {
        throw new Error("Pairing codes may only request a settings data channel.");
    }
    const candidates = signal.candidates.map(candidate => {
        if (
            !isObject(candidate) ||
            typeof candidate.candidate !== "string" ||
            !candidate.candidate.startsWith("candidate:") ||
            candidate.candidate.length > 2048 ||
            !(candidate.sdpMid === null || (typeof candidate.sdpMid === "string" && candidate.sdpMid.length <= 256)) ||
            !(candidate.sdpMLineIndex === null || candidate.sdpMLineIndex === 0) ||
            !(
                candidate.usernameFragment == null ||
                (typeof candidate.usernameFragment === "string" && candidate.usernameFragment.length <= 256)
            )
        ) {
            throw new Error("This pairing code contains an invalid network candidate.");
        }
        return {
            candidate: candidate.candidate,
            sdpMid: candidate.sdpMid,
            sdpMLineIndex: candidate.sdpMLineIndex,
            usernameFragment: candidate.usernameFragment ?? null,
        };
    });
    return { description: { type, sdp: signal.description.sdp }, candidates };
}

async function setRemoteSignal(active, signal) {
    await active.connection.setRemoteDescription(signal.description);
    for (const candidate of signal.candidates) {
        if (session !== active) return;
        await active.connection.addIceCandidate(candidate);
    }
}

async function localSignal(active, description) {
    const candidates = [];
    let finish;
    const gathered = new Promise(resolve => (finish = resolve));
    active.cancelGathering = finish;
    active.connection.onicecandidate = event => {
        if (event.candidate) candidates.push(event.candidate.toJSON());
        else finish();
    };
    await active.connection.setLocalDescription(description);
    if (active.connection.iceGatheringState !== "complete") await gathered;
    if (session !== active) return null;
    active.cancelGathering = null;
    if (
        candidates.length === 0 &&
        !active.connection.localDescription.sdp.split(/\r?\n/).some(line => line.startsWith("a=candidate:"))
    ) {
        throw new Error(
            "Could not prepare a local connection. Check your proxy settings and allow local network access, then try again."
        );
    }
    const value = JSON.stringify({
        protocol,
        description: {
            type: active.connection.localDescription.type,
            sdp: active.connection.localDescription.sdp,
        },
        candidates,
    });
    parseSignal(value, description.type);
    return value;
}

function armTimeout(active, message, delay = 30000) {
    clearTimeout(active.timeout);
    active.timeout = setTimeout(() => {
        if (session === active) disconnect(message);
    }, delay);
}

function createSession(role) {
    const connection = new RTCPeerConnection({ iceServers: [] });
    const active = {
        connection,
        role,
        phase: "preparing",
        channel: null,
        revision: 0,
    };
    session = active;
    connection.onconnectionstatechange = () => {
        if (session !== active) return;
        if (["failed", "closed", "disconnected"].includes(connection.connectionState)) {
            disconnect("Connection ended. Create a new invite to reconnect.");
        }
    };
    connection.ondatachannel = event => {
        if (session !== active || role !== "answer" || active.channel || event.channel.label !== protocol) {
            event.channel.close();
            return;
        }
        attachChannel(active, event.channel);
    };
    armTimeout(active, "Could not prepare a connection. Try creating a new invite.");
    return active;
}

async function pair(type) {
    if (!syncId || session) return;
    let active;
    try {
        const remote = type === "answer" ? parseSignal(ui.input.value, "offer") : null;
        active = createSession(type);
        ui.input.value = "";
        updateControls("Preparing the pairing code…");
        await new Promise((resolve, reject) => {
            active.claim = result => (result.error ? reject(new Error(result.error)) : resolve());
            ladybird.sendMessage("claimSyncSession", syncId);
        });
        if (session !== active) return;
        if (remote) await setRemoteSignal(active, remote);
        else attachChannel(active, active.connection.createDataChannel(protocol));
        if (session !== active) return;
        const description = await (type === "offer"
            ? active.connection.createOffer()
            : active.connection.createAnswer());
        const signal = await localSignal(active, description);
        if (session !== active) return;
        active.phase = type === "offer" ? "invite-ready" : "reply-ready";
        ui.output.value = signal;
        armTimeout(active, "Pairing expired. Create a new invite to try again.", 300000);
        updateControls(
            type === "offer"
                ? "Send this invite to your other device, then paste its reply above."
                : "Send this reply back to the inviting device and choose Connect with reply there."
        );
        ui.output.focus();
    } catch (error) {
        if (active && session === active) disconnect(error.message);
        else if (!active) updateControls(error.message);
    }
}

async function connectWithReply() {
    const active = session;
    if (active?.phase !== "invite-ready") return;
    try {
        const signal = parseSignal(ui.input.value, "answer");
        active.phase = "connecting";
        ui.input.value = "";
        ui.output.value = "";
        updateControls("Connecting to the other device…");
        armTimeout(active, "Could not connect. Check that both devices are on the same network and try a new invite.");
        await setRemoteSignal(active, signal);
    } catch (error) {
        if (session !== active) return;
        if (active.phase === "invite-ready") updateControls(error.message);
        else disconnect(error.message);
    }
}

function send(active, message) {
    if (active.channel.bufferedAmount > 65536) throw new Error("The peer is not keeping up. Reconnect to sync again.");
    active.channel.send(JSON.stringify(message));
}

const preferenceLabels = {
    showAllTabsButton: "Tab search button",
    showSidebarButton: "Sidebar button",
    showHomeButton: "Home button",
    alwaysShowScrollbars: "Always show scrollbars",
    showBookmarksBar: "Bookmarks bar",
    interfaceTheme: "Interface theme",
    websiteColorScheme: "Website color scheme",
    colorTheme: "Accent color",
    horizontalTabSize: "Minimum tab width",
    verticalTabsEnabled: "Vertical tabs",
    verticalTabsExpandOnHover: "Expand sidebar on hover",
    verticalTabsPosition: "Sidebar position",
    everythingInSidebar: "Everything in sidebar",
};

function displayValue(value) {
    if (typeof value === "boolean") return value ? "On" : "Off";
    if (value === "neutral") return "System";
    return value.replace(/[A-Z]/g, letter => " " + letter.toLowerCase()).replace(/^./, letter => letter.toUpperCase());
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
    if (peer) disconnect("Kept your settings. No changes were applied.");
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
        ? "Review incoming preferences"
        : "Restore preferences?";
    document.querySelector("#sync-review-description").textContent = peer
        ? "Applying these changes starts two-way sync. Keep your settings to disconnect instead."
        : "Restoring this copy ends live sync on this profile. Other devices keep their settings.";
    document.querySelector("#apply-settings").textContent = peer ? "Apply incoming settings" : "Restore settings";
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
        disconnect("Disconnected for local recovery.");
        saving = item;
        updateControls();
        ladybird.sendMessage("restoreSyncPreferences", { id: item.id, expected: item.expected });
    }
});

function reviewSnapshot(entry) {
    if (!entry || !settings.appearance || !settings.tabs || saving) return;
    const expected = currentPreferences();
    if (!differs(expected, entry.values)) {
        ui.historyStatus.textContent = "This copy already matches your settings.";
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
        ui.historyStatus.textContent = data.error ?? "No recovery copies yet.";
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
        restore.textContent = "Restore";
        restore.setAttribute("aria-label", "Restore settings from " + label.textContent);
        restore.addEventListener("click", () => reviewSnapshot(entry));
        row.append(label, restore);
        ui.history.append(row);
    }
}

function markSynced(active) {
    clearTimeout(active.timeout);
    active.phase = "live";
    ui.lastSync.textContent = new Date().toLocaleTimeString();
    updateControls("Connected. Changes sync both ways.");
}

function applyIncoming(active, expected, values) {
    if (session !== active || saving) return;
    active.phase = "saving";
    clearTimeout(active.timeout);
    saving = { peer: active, expected, values };
    updateControls("Saving a recovery copy and applying preferences…");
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
        ? "Preferences updated. Your previous settings are saved."
        : "Preferences restored on this machine.";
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
    armTimeout(active, "Review expired. Reconnect to try again.", 300000);
    if (active.role === "offer") {
        send(active, { type: "preview", values: active.baseline, revision: ++active.revision });
        updateControls("Waiting for the other device to review your settings…");
    } else {
        updateControls("Waiting for the other device’s preferences…");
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
    pause(session, "Paused. Changes stay on this device until you resume.", true);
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
    armTimeout(active, "The other device did not save this change. Reconnect to review settings.");
    updateControls("Syncing preferences…");
}

function receive(active, message) {
    if (!isObject(message)) throw new Error("Invalid peer message.");
    if (message.type === "pause" && active.phase === "live") {
        pause(active, "Paused. Resume on the other device.", false);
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
    if (!Number.isSafeInteger(revision)) throw new Error("Missing revision.");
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
                ? "Both devices edited preferences. Resume to compare changes."
                : "Both devices edited preferences. Resume on the inviting device to compare changes.",
            inviter
        );
        return;
    }
    if (type !== "change" || active.phase !== "live" || revision !== active.revision + 1 || review) {
        throw new Error("Unexpected update.");
    }
    active.revision = revision;
    applyIncoming(active, active.baseline, values);
}

function attachChannel(active, channel) {
    active.channel = channel;
    channel.onopen = () => {
        if (session !== active || active.started) return;
        active.started = true;
        ui.input.value = "";
        ui.output.value = "";
        beginReview(active);
    };
    channel.onclose = () => {
        if (session === active) disconnect("The other device disconnected. Create a new invite to reconnect.");
    };
    channel.onerror = () => {
        if (session === active) disconnect("The peer connection failed. Create a new invite to reconnect.");
    };
    channel.onmessage = event => {
        if (session !== active) return;
        try {
            if (typeof event.data !== "string" || event.data.length > 8192) throw new Error("Invalid peer message.");
            receive(active, JSON.parse(event.data));
        } catch {
            disconnect("Unexpected or invalid update. Reconnect to review settings.");
        }
    };
    if (channel.readyState === "open") channel.onopen();
}

document.addEventListener("WebUIMessage", event => {
    const { name, data } = event.detail;
    const active = session;
    try {
        if (name === "syncClaimed") {
            active?.claim?.(data);
            return;
        }
        if (name === "syncStopped") return disconnect("Sync stopped on this profile.");
        if (name === "syncHistory") return renderHistory(data);
        if (name === "syncResult") return saved(data);
        if (name !== "loadSettings") return;

        for (const group of Object.keys(preferenceRules)) {
            if (Object.hasOwn(data, group)) settings[group] = data[group];
        }
        if (active && data.saveFailed) {
            disconnect("Settings could not be saved. Sync stopped.");
            return;
        }
        if (active?.phase === "review" && differs(active.baseline, currentPreferences())) {
            disconnect("Preferences changed during review. Reconnect to compare again.");
            return;
        }
        if (active?.phase === "live") sendChanges(active);
        updateControls();
    } catch (error) {
        disconnect(error.message);
    }
});

window.addEventListener("pagehide", () => disconnect());
