import { setProfileSync } from "./profile-sync.js";

const currentProfile = document.querySelector("#current-profile");
const currentRow = currentProfile.closest('[role="listitem"]');
const changeAvatar = document.querySelector("#change-avatar");
const avatarDialog = document.querySelector("#profile-avatar-dialog");
const avatarOptions = document.querySelector("#profile-avatar-options");
const resetAvatar = document.querySelector("#reset-avatar");
const cats = new Map([
    ["🐱", "Cat face"],
    ["😺", "Grinning cat"],
    ["😸", "Smiling cat"],
    ["😹", "Cat with tears of joy"],
    ["😻", "Heart-eyes cat"],
    ["😼", "Smirking cat"],
    ["😽", "Kissing cat"],
    ["🙀", "Surprised cat"],
    ["😿", "Crying cat"],
    ["😾", "Pouting cat"],
]);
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
    const canManage = available && profiles.isAdmin;
    profileName.disabled = !canManage;
    createProfile.disabled = !canManage || profileName.value.trim().length === 0;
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

function chooseAvatar(avatar) {
    avatarDialog.close();
    if (avatar !== profiles.avatar) {
        sendCommand("setProfileAvatar", avatar, "Saving avatar…");
    }
}

for (const [emoji, label] of cats) {
    const button = document.createElement("button");
    button.textContent = emoji;
    button.title = label;
    button.setAttribute("aria-label", label);
    button.addEventListener("click", () => chooseAvatar(emoji));
    avatarOptions.append(button);
}

changeAvatar.addEventListener("click", () => {
    avatarDialog.showModal();
    (avatarOptions.querySelector('[aria-pressed="true"]') ?? avatarOptions.firstElementChild).focus();
});
document.querySelector("#close-avatar").addEventListener("click", () => avatarDialog.close());
resetAvatar.addEventListener("click", () => chooseAvatar(""));

function profileIcon(name, avatar) {
    const icon = document.createElement("span");
    icon.className = "profile-icon";
    if (cats.has(avatar)) {
        icon.classList.add("cat");
        icon.setAttribute("role", "img");
        icon.setAttribute("aria-label", cats.get(avatar));
        icon.textContent = avatar;
    } else {
        icon.setAttribute("aria-hidden", "true");
        icon.textContent = name.charAt(0).toUpperCase();
    }
    return icon;
}

function renderProfiles() {
    const admin = profiles.isAdmin === true;
    const title = admin ? "Profiles" : "Profile";
    document.querySelector("#tab-button-profiles").textContent = title;
    document.querySelector("#tab-profiles").dataset.title = title;
    document.querySelector("#profile-heading").textContent = admin ? "Profiles on this machine" : "Your profile";
    document.querySelector("#profile-role").textContent = admin ? "Admin · Current profile" : "";
    createProfileForm.hidden = !admin;
    createProfileForm.classList.toggle("hidden", !admin);
    currentProfile.textContent = profiles.current;
    currentRow.querySelector(".profile-icon")?.remove();
    currentRow.prepend(profileIcon(profiles.current, profiles.avatar));
    for (const button of avatarOptions.children) {
        button.setAttribute("aria-pressed", String(button.textContent === profiles.avatar));
    }
    resetAvatar.disabled = !profiles.avatar;
    profileTemporaryNote.hidden = !profiles.temporary;
    profileSyncState.textContent = profiles.syncId ? "Sync is on for this machine" : "Sync is off";
    createProfileSync.hidden = profiles.syncId !== null;
    deleteProfileSync.hidden = profiles.syncId === null;
    profilePeer.hidden = profiles.syncId === null;

    profileList.replaceChildren(currentRow);
    for (const name of admin ? profiles.names : []) {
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
            sendCommand("openProfile", name, `Opening profile “${name}”…`);
        });
        row.append(profileIcon(name, profiles.avatars?.[name]), label, open);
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
    if (profiles?.isAdmin && name.length !== 0) {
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
    if (completedCommand === "setProfileAvatar") {
        changeAvatar.focus();
    } else if (completedCommand === "createProfile") {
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
