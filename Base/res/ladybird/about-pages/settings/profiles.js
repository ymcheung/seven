import { setProfileSync } from "./profile-sync.js";

const currentProfile = document.querySelector("#current-profile");
const profileList = document.querySelector("#profile-list");
const createProfileForm = document.querySelector("#create-profile-form");
const profileName = document.querySelector("#profile-name");
const createProfile = document.querySelector("#create-profile");
const profileTemporaryNote = document.querySelector("#profile-temporary-note");
const profileSyncState = document.querySelector("#profile-sync-state");
const createProfileSync = document.querySelector("#create-profile-sync");
const deleteProfileSync = document.querySelector("#delete-profile-sync");
const profilePeer = document.querySelector("#profile-peer");
const profilesStatus = document.querySelector("#profiles-status");
const profilesError = document.querySelector("#profiles-error");
const deleteSyncDialog = document.querySelector("#delete-profile-sync-dialog");
const deleteSyncTitle = document.querySelector("#delete-profile-sync-title");
const deleteSyncDescription = document.querySelector("#delete-profile-sync-description");
const cancelDeleteSync = document.querySelector("#cancel-delete-profile-sync");
const confirmDeleteSync = document.querySelector("#confirm-delete-profile-sync");

let profiles = null;
let pendingCommand = "loadProfiles";
let syncToDelete = null;

function updateControls() {
    const available = profiles !== null && pendingCommand === null;
    profileName.disabled = !available;
    createProfile.disabled = !available || profileName.value.trim().length === 0;
    createProfileSync.disabled = !available || profiles.temporary;
    deleteProfileSync.disabled = !available || !profiles.syncId;
    confirmDeleteSync.disabled =
        !available ||
        !syncToDelete ||
        syncToDelete.syncId !== profiles.syncId ||
        syncToDelete.profileName !== profiles.current;
    profileList.querySelectorAll("button").forEach(button => {
        button.disabled = !available;
    });
}

function sendCommand(command, data, progress) {
    if (pendingCommand !== null) {
        return;
    }

    pendingCommand = command;
    profilesError.hidden = true;
    profilesStatus.textContent = progress;
    profilesStatus.hidden = false;
    updateControls();
    try {
        ladybird.sendMessage(command, data);
    } catch (error) {
        pendingCommand = null;
        profilesError.textContent = error?.message || "Could not complete this action. Try again.";
        profilesError.hidden = false;
        profilesStatus.hidden = true;
        updateControls();
    }
}

function renderProfiles() {
    currentProfile.textContent = profiles.current;
    profileTemporaryNote.hidden = !profiles.temporary;
    profileSyncState.textContent = profiles.syncId ? "Sync is on for this machine" : "Sync is off";
    createProfileSync.hidden = profiles.syncId !== null;
    deleteProfileSync.hidden = profiles.syncId === null;
    profilePeer.hidden = profiles.syncId === null;

    profileList.replaceChildren(currentProfile.parentElement);
    for (const name of profiles.names) {
        if (name === profiles.current) continue;
        const row = document.createElement("div");
        row.setAttribute("role", "listitem");
        const label = document.createElement("span");
        label.className = "item-name";
        label.textContent = name;
        const open = document.createElement("button");
        open.className = "secondary-button";
        open.textContent = "Open";
        open.setAttribute("aria-label", `Open profile ${name}`);
        open.addEventListener("click", () => {
            sendCommand("openProfile", name, `Opening profile ?${name}??`);
        });
        row.append(label, open);
        profileList.append(row);
    }

    updateControls();
}

profileName.addEventListener("input", () => {
    profileName.classList.remove("error");
    profileName.removeAttribute("aria-invalid");
    updateControls();
});

createProfileForm.addEventListener("submit", event => {
    event.preventDefault();
    const name = profileName.value.trim();
    if (name.length !== 0) {
        sendCommand("createProfile", name, `Creating profile “${name}”…`);
    }
});

profileName.addEventListener("keydown", event => {
    if (event.key === "Enter") {
        event.preventDefault();
        createProfileForm.requestSubmit();
    }
});

createProfileSync.addEventListener("click", () => {
    if (!profiles || profiles.temporary || profiles.syncId || pendingCommand !== null) {
        return;
    }
    sendCommand("createProfileSync", null, "Creating sync…");
});

deleteProfileSync.addEventListener("click", () => {
    if (!profiles || !profiles.syncId || pendingCommand !== null || deleteSyncDialog.open) {
        return;
    }
    syncToDelete = { syncId: profiles.syncId, profileName: profiles.current };
    deleteSyncTitle.textContent = `Turn off sync for “${syncToDelete.profileName}”?`;
    deleteSyncDescription.textContent =
        `This removes the sync setup for “${syncToDelete.profileName}” on this machine and ends its current session. ` +
        "Your local preferences and browsing data stay here. Other devices keep their data and sync setup.";
    updateControls();
    deleteSyncDialog.showModal();
    cancelDeleteSync.focus();
});

cancelDeleteSync.addEventListener("click", () => {
    deleteSyncDialog.close();
});

deleteSyncDialog.addEventListener("keydown", event => {
    if (event.key === "Escape") {
        event.preventDefault();
        deleteSyncDialog.close();
    }
});

confirmDeleteSync.addEventListener("click", () => {
    if (
        !profiles ||
        pendingCommand !== null ||
        !syncToDelete ||
        syncToDelete.syncId !== profiles.syncId ||
        syncToDelete.profileName !== profiles.current
    ) {
        return;
    }

    sendCommand("deleteProfileSync", syncToDelete.syncId, "Turning off sync…");
    deleteSyncDialog.close();
});

deleteSyncDialog.addEventListener("close", () => {
    syncToDelete = null;
    updateControls();
    if (pendingCommand === null) {
        (deleteProfileSync.hidden ? createProfileSync : deleteProfileSync).focus();
    }
});

document.addEventListener("WebUILoaded", () => {
    ladybird.sendMessage("loadProfiles", null);
});

document.addEventListener("WebUIMessage", event => {
    if (event.detail.name !== "profiles") {
        return;
    }

    const { data } = event.detail;
    const completedCommand = pendingCommand;
    profiles = data;
    pendingCommand = null;
    profilesError.textContent = data.error ?? "";
    profilesError.hidden = !data.error;

    if (data.error) {
        profilesStatus.hidden = true;
        if (completedCommand === "createProfile") {
            profileName.classList.add("error");
            profileName.setAttribute("aria-invalid", "true");
        }
    } else {
        if (data.created) {
            profileName.value = "";
            profilesStatus.textContent = `Created profile “${data.created}”.`;
        } else if (data.opened) {
            profilesStatus.textContent = `Opened profile “${data.opened}”.`;
        } else if (completedCommand === "createProfileSync") {
            profilesStatus.textContent = "Sync created for this machine.";
        } else if (completedCommand === "deleteProfileSync") {
            profilesStatus.textContent =
                "Sync is off on this machine. Your local data and other devices are unchanged.";
        } else {
            profilesStatus.textContent = "";
        }
        profilesStatus.hidden = profilesStatus.textContent.length === 0;
    }

    renderProfiles();
    if (
        deleteSyncDialog.open &&
        (data.error || syncToDelete?.syncId !== data.syncId || syncToDelete?.profileName !== data.current)
    ) {
        deleteSyncDialog.close();
    }

    setProfileSync(data.syncId);
    if (completedCommand === "createProfile") {
        profileName.focus();
    } else if (completedCommand === "createProfileSync" || completedCommand === "deleteProfileSync") {
        if (data.error) {
            profilesError.focus();
        } else if (completedCommand === "createProfileSync") {
            document.querySelector("#find-peers").focus();
        } else {
            createProfileSync.focus();
        }
    }
});
