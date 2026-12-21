#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

import argparse
import copy
import importlib
import json
import os
import sys
import tempfile
import time

from contextlib import contextmanager
from pathlib import Path

driver = importlib.import_module("test-webdriver-delete-session")

PREFERENCE_FIELDS = {
    "appearance": (
        "showAllTabsButton", "showSidebarButton", "showHomeButton", "alwaysShowScrollbars",
        "showBookmarksBar", "interfaceTheme", "websiteColorScheme", "colorTheme",
    ),
    "tabs": (
        "horizontalTabSize", "verticalTabsEnabled", "verticalTabsExpandOnHover", "verticalTabsPosition",
        "everythingInSidebar",
    ),
}


@contextmanager
def settings(binary, root, name, *, environment_overrides=None):
    environment = os.environ.copy()
    for variable in ("APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
        directory = root / variable
        directory.mkdir(exist_ok=True)
        environment[variable] = str(directory)
    environment["TEMP" if os.name == "nt" else "XDG_RUNTIME_DIR"] = str(root)
    for variable, value in (environment_overrides or {}).items():
        environment[variable.upper() if os.name == "nt" else variable] = value

    process, port = driver.launch_webdriver(binary, "--headless", f"--profile={name}", env=environment)
    session = None
    try:
        session = driver.create_session(port)

        def command(path, data):
            status, result, body = driver.request(port, "POST", f"/session/{session}/{path}", data)
            assert status == 200, body
            return result["value"]

        def script(source, *args):
            return command("execute/sync", {"script": source, "args": list(args)})

        command("url", {"url": "about:settings#profiles"})
        wait_for(
            script,
            "document.querySelector('#tab-profiles.active #current-profile')?.textContent === arguments[0]",
            name,
        )
        yield script
    finally:
        if session:
            driver.request(port, "DELETE", f"/session/{session}")
        process.terminate()
        process.wait(timeout=5)


def wait_for(script, condition, *args):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        value = script(f"return {condition}", *args)
        if value:
            return value
        time.sleep(0.1)
    raise AssertionError(f"Timed out waiting for {condition}")


def click(script, selector, index=0):
    wait_for(
        script,
        "document.querySelectorAll(arguments[0])[arguments[1]]?.matches(':enabled')"
        " && document.querySelectorAll(arguments[0])[arguments[1]].getClientRects().length",
        selector,
        index,
    )
    script("document.querySelectorAll(arguments[0])[arguments[1]].click()", selector, index)


def native(script, name, data, response):
    return script(
        """
            const [name, data, response] = arguments;
            return new Promise(resolve => {
                document.addEventListener('WebUIMessage', function listener({ detail }) {
                    if (detail.name !== response) return;
                    document.removeEventListener('WebUIMessage', listener);
                    resolve(detail.data);
                });
                ladybird.sendMessage(name, data);
            });
        """,
        name,
        data,
        response,
    )


def preferences(script):
    values = native(script, "loadCurrentSettings", None, "loadSettings")
    return {group: {field: values[group][field] for field in fields} for group, fields in PREFERENCE_FIELDS.items()}


def menu_bar(script, value=None):
    if value is not None:
        script(
            "const input = document.querySelector('#show-menu-bar'); if (input.checked !== arguments[0]) input.click()",
            value,
        )
    current = native(script, "loadCurrentSettings", None, "loadSettings")["appearance"]["showMenuBar"]
    if value is not None:
        assert current == value
    return current


def with_preference(values, group, field, value):
    result = copy.deepcopy(values)
    result[group][field] = value
    return result


def history(script):
    return native(script, "loadSyncHistory", None, "syncHistory")["entries"]


def review(script, minimum_changes=1):
    wait_for(script, "document.querySelector('#sync-review-dialog').open")
    assert script("return document.activeElement.id === 'keep-settings'")
    assert script("return document.querySelectorAll('#sync-review-changes tr').length") >= minimum_changes
    for selector in ("#keep-settings", "#apply-settings"):
        assert script("return !document.querySelector(arguments[0]).disabled", selector)


def peer_count(script, count):
    wait_for(script, "document.querySelector('#peer-count').textContent.trim() === arguments[0]", str(count))


def live(first, second):
    for script in (first, second):
        wait_for(script, "document.querySelector('#pause-peer').getClientRects().length")
        peer_count(script, 1)
        assert script("return !document.querySelector('#sync-review-dialog').open")


def pause(pauser, other):
    click(pauser, "#pause-peer")
    wait_for(pauser, "document.querySelector('#resume-peer').getClientRects().length")
    wait_for(other, "document.querySelector('#peer-status').textContent.includes('Resume on the other device')")
    assert other("return document.querySelector('#pause-peer').hidden && document.querySelector('#resume-peer').hidden")
    peer_count(pauser, 1)
    peer_count(other, 1)


def check_native_sync(script):
    menu_bar(script, False)
    before = preferences(script)
    desired = with_preference(before, "appearance", "colorTheme", "moss")
    desired = with_preference(desired, "tabs", "horizontalTabSize", "large")
    sync_id = native(script, "loadProfiles", None, "profiles")["syncId"]
    payload = {"syncId": sync_id, "expected": before, "values": desired}
    assert native(script, "applySyncPreferences", payload, "syncResult").get("error"), "Unclaimed session saved settings"
    assert native(script, "claimSyncSession", sync_id + "-stale", "syncClaimed").get("error")
    assert not native(script, "claimSyncSession", sync_id, "syncClaimed").get("error")

    incomplete = copy.deepcopy(desired)
    del incomplete["appearance"]["showHomeButton"]
    invalid = [
        ("stale session", {**payload, "syncId": sync_id + "-stale"}),
        ("stale snapshot", {**payload, "expected": with_preference(before, "appearance", "colorTheme", "cherry")}),
        ("incomplete snapshot", {**payload, "values": incomplete}),
        ("invalid value", {**payload, "values": with_preference(desired, "appearance", "showHomeButton", "true")}),
        ("invalid enum", {**payload, "values": with_preference(desired, "tabs", "horizontalTabSize", "huge")}),
        ("memory setting", {**payload, "values": with_preference(desired, "tabs", "discardHiddenTabsAfterMinutes", 30)}),
        ("local menu setting", {**payload, "values": with_preference(desired, "appearance", "showMenuBar", True)}),
        ("local menu expectation", {**payload, "expected": with_preference(before, "appearance", "showMenuBar", False)}),
        ("unapproved group", {**payload, "values": {**desired, "searchEngine": {"engine": "Google"}}}),
        ("invalid expected settings", {**payload, "expected": []}),
    ]
    for label, data in invalid:
        assert native(script, "applySyncPreferences", data, "syncResult").get("error"), label
        assert preferences(script) == before, label
        assert menu_bar(script) is False, label
        assert history(script) == [], label

    result = native(script, "applySyncPreferences", payload, "syncResult")
    assert not result.get("error"), result
    assert preferences(script) == desired
    assert menu_bar(script) is False, "Applying portable preferences changed the local menu bar"
    entries = history(script)
    assert len(entries) == 1 and entries[0]["id"] == result["undoId"], entries
    assert entries[0]["values"] == before and "time" in entries[0], entries
    assert native(script, "applySyncPreferences", payload, "syncResult").get("error"), "Stale write replaced settings"
    assert preferences(script) == desired and history(script) == entries
    print("PASS: native sync rejects stale and invalid writes atomically and records a local undo snapshot")
    return before, desired, result["undoId"]


def check_history_restore(script, index, expected):
    before = preferences(script)
    local_menu = menu_bar(script)
    click(script, "#sync-history-list button", index)
    review(script)
    assert preferences(script) == before, "History restore changed settings before approval"
    assert menu_bar(script) == local_menu
    click(script, "#keep-settings")
    wait_for(script, "!document.querySelector('#sync-review-dialog').open")
    assert preferences(script) == before, "Keeping settings applied a history entry"
    assert menu_bar(script) == local_menu
    click(script, "#sync-history-list button", index)
    review(script)
    click(script, "#apply-settings")
    wait_for(script, "!document.querySelector('#sync-review-dialog').open")
    assert preferences(script) == expected
    assert menu_bar(script) == local_menu, "History restore changed the local menu bar"


def check_recovery_limits(binary, root):
    with settings(binary, root, "recovery") as script:
        sync_id = native(script, "createProfileSync", None, "profiles")["syncId"]
        assert not native(script, "claimSyncSession", sync_id, "syncClaimed").get("error")
        current = preferences(script)
        snapshots = []
        for index in range(12):
            updated = with_preference(current, "appearance", "colorTheme", "moss" if index % 2 == 0 else "cherry")
            payload = {"syncId": sync_id, "expected": current, "values": updated}
            result = native(script, "applySyncPreferences", payload, "syncResult")
            snapshots.insert(0, result["undoId"])
            current = updated
        assert [entry["id"] for entry in history(script)] == snapshots[:10]

    path = root / ("APPDATA" if os.name == "nt" else "XDG_CONFIG_HOME") / "Ladybird/Profiles/recovery"
    journal = path / "PreferenceSyncHistory.json"
    stored = json.loads(journal.read_text())
    assert stored["version"] == 2, stored
    stored["entries"][0]["time"] = int((time.time() - 31 * 86400) * 1000)
    journal.write_text(json.dumps(stored))
    with settings(binary, root, "recovery") as script:
        assert [entry["id"] for entry in history(script)] == snapshots[1:10]
        request = {"id": snapshots[0], "expected": current}
        assert native(script, "restoreSyncPreferences", request, "syncResult").get("error")
        assert preferences(script) == current
    assert len(json.loads(journal.read_text())["entries"]) == 9

    legacy = json.loads(journal.read_text())
    restore_index, entry = next((index, entry) for index, entry in enumerate(legacy["entries"]) if entry["values"] != current)
    expected = copy.deepcopy(entry["values"])
    legacy["version"] = 1
    for entry in legacy["entries"]:
        entry["values"]["appearance"]["showMenuBar"] = False
    journal.write_text(json.dumps(legacy))
    with settings(binary, root, "recovery") as script:
        menu_bar(script, True)
        assert history(script)[restore_index]["values"] == expected
        check_history_restore(script, restore_index, expected)
        current = preferences(script)
    migrated = json.loads(journal.read_text())
    assert migrated["version"] == 2, migrated
    assert all("showMenuBar" not in entry["values"]["appearance"] for entry in migrated["entries"])

    invalid_legacy = copy.deepcopy(legacy)
    invalid_legacy["entries"][0]["values"]["appearance"]["showMenuBar"] = "true"
    incomplete_legacy = copy.deepcopy(legacy)
    del incomplete_legacy["entries"][0]["values"]["appearance"]["showMenuBar"]
    for corrupt in ("{", json.dumps(invalid_legacy), json.dumps(incomplete_legacy)):
        journal.write_text(corrupt)
        with settings(binary, root, "recovery") as script:
            loaded = native(script, "loadSyncHistory", None, "syncHistory")
            assert loaded.get("error") and loaded["entries"] == [], loaded
            assert not native(script, "claimSyncSession", sync_id, "syncClaimed").get("error")
            next_color = "cherry" if current["appearance"]["colorTheme"] == "moss" else "moss"
            desired = with_preference(current, "appearance", "colorTheme", next_color)
            request = {"syncId": sync_id, "expected": current, "values": desired}
            assert native(script, "applySyncPreferences", request, "syncResult").get("error")
            assert native(script, "restoreSyncPreferences", {"id": snapshots[1], "expected": current}, "syncResult").get("error")
            assert preferences(script) == current
            assert menu_bar(script) is True
            assert journal.read_text() == corrupt
    print("PASS: recovery limits, v1 migration and corrupt history preserve portable preferences and the local menu bar")


def observe_peer_transport(script):
    script(
        """
            const observed = window.nearbyTest = { outgoing: 0, incoming: 0, name: null, match: null };
            const send = ladybird.sendMessage.bind(ladybird);
            ladybird.sendMessage = (name, data) => {
                if (name === 'nearbySync') {
                    if (data?.type === 'start') {
                        observed.name = null;
                        observed.match = null;
                    }
                    if (data?.type === 'message') ++observed.outgoing;
                }
                return send(name, data);
            };
            document.addEventListener('WebUIMessage', ({ detail }) => {
                if (detail.name !== 'nearbySyncEvent') return;
                if (detail.data.type === 'devices') observed.name = detail.data.name;
                if (detail.data.type === 'match') observed.match = detail.data.name;
                if (detail.data.type === 'message') ++observed.incoming;
            });
        """
    )


def unconfirmed_peer_state(script):
    return {
        "preferences": preferences(script),
        "history": history(script),
        "messages": script("return [window.nearbyTest.outgoing, window.nearbyTest.incoming]"),
    }


def confirm_peer(script, expected_name):
    wait_for(script, "document.querySelector('#confirm-peer').getClientRects().length"
             " && !document.querySelector('#confirm-peer').disabled")
    assert script(
        """
            if (window.nearbyTest.match !== arguments[0]
                || document.querySelector('#peer-remote-name').textContent !== arguments[0]) return false;
            document.querySelector('#confirm-peer').click();
            return true;
        """,
        expected_name,
    ), "Unexpected pairing device; no confirmation was sent"


def pair(first, second, *, confirmations=2):
    before = [unconfirmed_peer_state(script) for script in (first, second)]
    for script in (first, second):
        click(script, "#find-peers")
    names = [wait_for(script, "window.nearbyTest.name") for script in (first, second)]
    assert names[0] != names[1], "Test browsers must advertise distinct names"
    for script, name in zip((first, second), names):
        assert script("return document.querySelector('#peer-name').textContent === arguments[0]", name)

    wait_for(
        first,
        "Array.from(document.querySelectorAll('#peer-devices [role=listitem]'))"
        ".some(row => row.querySelector('.item-name')?.textContent === arguments[0])",
        names[1],
    )
    assert first(
        """
            const matches = Array.from(document.querySelectorAll('#peer-devices [role=listitem]'))
                .filter(row => row.querySelector('.item-name')?.textContent === arguments[0]);
            if (matches.length !== 1) return false;
            const button = matches[0].querySelector('button');
            if (!button || button.disabled || !button.getClientRects().length) return false;
            button.click();
            return true;
        """,
        names[1],
    ), "Expected exactly one selectable test browser; no device was selected"

    codes = []
    for script, expected_name in ((first, names[1]), (second, names[0])):
        wait_for(script, "document.querySelector('#confirm-peer').getClientRects().length")
        assert script("return document.activeElement.id !== 'confirm-peer'"), "Pairing should require a deliberate choice"
        assert script("return window.nearbyTest.match === arguments[0]", expected_name), "Unexpected pairing device"
        assert script("return document.querySelector('#peer-remote-name').textContent === arguments[0]", expected_name)
        code = script("return document.querySelector('#peer-code').textContent")
        assert len(code) == 6 and code.isascii() and code.isdigit(), "Expected a six-digit comparison number"
        codes.append(code)
    assert codes[0] == codes[1], "Comparison numbers do not match; neither device was confirmed"

    def unchanged():
        for script, expected in zip((first, second), before):
            assert unconfirmed_peer_state(script) == expected, "Pairing exchanged preferences before both confirmations"
            assert script("return !document.querySelector('#sync-review-dialog').open")
            peer_count(script, 0)

    unchanged()
    if confirmations == 0:
        return
    confirm_peer(first, names[1])
    wait_for(first, "document.querySelector('#confirm-peer').disabled")
    first("return new Promise(resolve => setTimeout(resolve, 250))")
    unchanged()
    if confirmations == 1:
        return
    confirm_peer(second, names[0])


def check_pairing_cancellation(first, second):
    for confirmations in (0, 1):
        before = [unconfirmed_peer_state(script) for script in (first, second)]
        pair(first, second, confirmations=confirmations)
        click(second, "#cancel-peer")
        for script, expected in zip((first, second), before):
            wait_for(script, "document.querySelector('#find-peers').getClientRects().length"
                     " && !document.querySelector('#find-peers').disabled")
            assert unconfirmed_peer_state(script) == expected, "Rejecting the number check saved or sent preferences"
            assert script("return !document.querySelector('#sync-review-dialog').open")
            peer_count(script, 0)
    print("PASS: rejecting number comparison before or after one confirmation saves and sends no preferences")


def check_invalid_peer_update(first, second):
    before = [(preferences(script), history(script)) for script in (first, second)]
    pair(first, second)
    review(second, 2)
    second("ladybird.sendMessage('nearbySync', { type: 'message', data: '{' })")
    for script, expected in zip((first, second), before):
        wait_for(script, "document.querySelector('#find-peers').getClientRects().length"
                 " && !document.querySelector('#find-peers').disabled")
        assert (preferences(script), history(script)) == expected, "Invalid peer data changed preferences or history"
        assert script("return !document.querySelector('#sync-review-dialog').open")
        peer_count(script, 0)
    print("PASS: invalid peer data disconnects both test browsers without saving preferences")


def color(script, value):
    script("document.querySelector('input[name=\"color-theme\"][value=\"' + arguments[0] + '\"]').click()", value)
    assert preferences(script)["appearance"]["colorTheme"] == value


def width(script, value):
    script(
        """
            const input = document.querySelector('#horizontal-tab-min-width-preset');
            input.value = arguments[0];
            input.dispatchEvent(new Event('change'));
        """,
        value,
    )
    assert preferences(script)["tabs"]["horizontalTabSize"] == value


def wait_color(script, value):
    wait_for(script, "document.querySelector('input[name=\"color-theme\"]:checked').value === arguments[0]", value)


def check_conflicting_edits(first, second):
    for script in (first, second):
        script("""
            const send = ladybird.sendMessage.bind(ladybird);
            delete window.deliver;
            ladybird.sendMessage = (name, data) => {
                if (name !== 'nearbySync' || data?.type !== 'message' || JSON.parse(data.data).type !== 'change') {
                    return send(name, data);
                }
                ladybird.sendMessage = send;
                window.deliver = () => send(name, data);
            };
        """)
    color(first, "cherry")
    color(second, "blossom")
    for script in (first, second):
        wait_for(script, "typeof window.deliver === 'function'")
        script("window.deliver()")
    for script in (first, second):
        wait_for(script, "document.querySelector('#peer-status').textContent.includes('Both devices')")
    wait_color(first, "cherry")
    wait_color(second, "blossom")
    click(first, "#resume-peer")
    review(second)
    click(first, "#disconnect-peer")
    peer_count(second, 0)
    assert second("return !document.querySelector('#sync-review-dialog').open")
    wait_color(second, "blossom")
    print("PASS: simultaneous edits survive a disconnect during conflict review")


def check_live_sync(first, second):
    for script in (first, second):
        observe_peer_transport(script)
    color(first, "moss")
    color(second, "cherry")
    local_menus = ((first, False), (second, True))
    for script, value in local_menus:
        menu_bar(script, value)
    width(first, "small")
    width(second, "medium")
    second("""
        const timer = document.querySelector('#discard-hidden-tabs-after');
        timer.value = '30';
        timer.dispatchEvent(new Event('change'));
    """)
    first_memory = first("return document.querySelector('#discard-hidden-tabs-after').value")
    before = preferences(second)
    check_pairing_cancellation(first, second)
    check_invalid_peer_update(first, second)
    pair(first, second)
    review(second, 2)
    assert preferences(second) == before, "Joining applied preferences before review"
    click(second, "#keep-settings")
    peer_count(first, 0)
    peer_count(second, 0)
    assert preferences(second) == before

    pair(first, second)
    review(second, 2)
    assert preferences(second) == before
    click(second, "#apply-settings")
    wait_color(second, "moss")
    live(first, second)
    for script, value in local_menus:
        assert menu_bar(script) == value, "Applying peer preferences changed a local menu bar"
    check_conflicting_edits(first, second)
    color(first, "moss")
    pair(first, second)
    review(second)
    click(second, "#apply-settings")
    wait_color(second, "moss")
    live(first, second)
    color(second, "cherry")
    wait_color(first, "cherry")
    live(first, second)
    width(first, "large")
    wait_for(second, "document.querySelector('#horizontal-tab-min-width-preset').value === 'large'")
    live(first, second)
    assert second("return document.querySelector('#discard-hidden-tabs-after').value === '30'")
    assert first("return document.querySelector('#discard-hidden-tabs-after').value") == first_memory

    pause(first, second)
    color(first, "moss")
    assert preferences(second)["appearance"]["colorTheme"] == "cherry", "Pause still sent local changes"
    color(second, "copper")
    second("return new Promise(resolve => setTimeout(resolve, 250))")
    assert preferences(first)["appearance"]["colorTheme"] == "moss"
    assert preferences(second)["appearance"]["colorTheme"] == "copper"
    click(first, "#resume-peer")
    review(second)
    assert preferences(second)["appearance"]["colorTheme"] == "copper"
    click(second, "#apply-settings")
    wait_color(second, "moss")
    live(first, second)

    pause(second, first)
    click(second, "#resume-peer")
    live(first, second)
    undo_values = preferences(first)
    color(second, "blossom")
    wait_color(first, "blossom")
    live(first, second)
    click(first, "#undo-sync")
    review(first)
    assert preferences(first)["appearance"]["colorTheme"] == "blossom", "Undo skipped its preview"
    click(first, "#apply-settings")
    peer_count(first, 0)
    peer_count(second, 0)
    assert preferences(first) == undo_values
    assert preferences(second)["appearance"]["colorTheme"] == "blossom", "Undo leaked into the peer"
    for script, value in local_menus:
        assert menu_bar(script) == value, "Undo changed a local menu bar"

    pair(first, second)
    review(second)
    assert preferences(second)["appearance"]["colorTheme"] == "blossom", "Reconnect reused an earlier approval"
    click(second, "#apply-settings")
    wait_color(second, "moss")
    live(first, second)
    current = preferences(second)
    entries = history(second)
    index, entry = next((index, entry) for index, entry in enumerate(entries) if entry["values"] != current)
    check_history_restore(second, index, entry["values"])
    peer_count(first, 0)
    peer_count(second, 0)
    assert preferences(first) == undo_values, "History restore leaked into the peer"
    for script, value in local_menus:
        assert menu_bar(script) == value, "Peer history restore changed a local menu bar"
    assert second("return document.querySelector('#discard-hidden-tabs-after').value === '30'")
    pair(second, first)
    review(first)
    assert preferences(first) == undo_values, "Reversing roles skipped approval"
    click(first, "#apply-settings")
    live(first, second)
    assert preferences(first) == preferences(second) == entry["values"]
    for script, value in local_menus:
        assert menu_bar(script) == value, "Reversing roles changed a local menu bar"
    print("PASS: both discovery directions, pause, reconnect, undo and restore preserve approval and local settings")
    return preferences(first), preferences(second)


def check_proxy_pairing(binary, root):
    with settings(binary, root, "proxy", environment_overrides={"https_proxy": "http://127.0.0.1:34567"}) as script:
        click(script, "#create-profile-sync")
        before = preferences(script)
        click(script, "#find-peers")
        wait_for(script, "document.querySelector('#peer-status').textContent.toLowerCase().includes('proxy')")
        assert script("return !document.querySelector('#peer-devices').children.length")
        assert script("return document.querySelector('#peer-code').hidden || !document.querySelector('#peer-code').getClientRects().length")
        assert script("return document.querySelector('#disconnect-peer').hidden && !document.querySelector('#find-peers').disabled")
        peer_count(script, 0)
        assert preferences(script) == before
        assert history(script) == []
    print("PASS: a configured proxy stops discovery without offering a device or saving preferences")


def select_avatar(script, label, emoji):
    click(script, "#change-avatar")
    assert script("return document.querySelectorAll('#profile-avatar-options button').length === 10")
    click(script, f'#profile-avatar-options button[aria-label="{label}"]')
    wait_for(script, "document.querySelector('#profile-list .profile-icon').textContent === arguments[0]", emoji)
    assert script("return !document.querySelector('#profile-avatar-dialog').open")


def check_profile_permissions(binary, root):
    with settings(binary, root, "work") as member:
        profile = native(member, "loadProfiles", None, "profiles")
        assert profile["current"] == "work" and profile["isAdmin"] is False
        assert profile["names"] == [] and "avatars" not in profile and not profile["avatar"]
        assert set(profile["spaces"]) == {"work"}
        assert member("return document.querySelector('.profile-spaces').innerText.includes('Research')")
        select_avatar(member, "Heart-eyes cat", "😻")
        for invalid in ("dog", {"profile": "personal", "avatar": "😾"}):
            rejected = native(member, "setProfileAvatar", invalid, "profiles")
            assert rejected["error"] and rejected["avatar"] == "😻" and "avatars" not in rejected
        assert member("""
            return document.querySelector('#profile-list').children.length === 1
                && !document.querySelector('#create-profile-form').getClientRects().length
                && document.querySelector('#profile-name').disabled
                && !document.querySelector('#tab-profiles').textContent.includes('personal')
        """)
        for action in ("createProfile", "openProfile", "deleteProfile"):
            existing = native(member, action, "personal", "profiles")
            missing = native(member, action, "unknown", "profiles")
            assert existing == missing and existing["error"] and not existing["names"]
        member("location.hash = 'clearBrowsingData'")
        wait_for(member, "document.querySelector('#browsing-data-settings-dialog').open")
        for option in ("history", "download-history", "cached-files"):
            assert member("""
                const input = document.querySelector('#clear-browsing-data-' + arguments[0]);
                return !input.disabled && input.checked && input.getClientRects().length > 0;
            """, option)
        member("""
            document.addEventListener('WebUIMessage', ({ detail }) => {
                if (detail.name === 'clearedBrowsingData') window.dataCleared = true;
            });
        """)
        click(member, "#clear-browsing-data-remove-data")
        wait_for(member, "window.dataCleared && !document.querySelector('#browsing-data-settings-dialog').open")
    print("PASS: standard profile can clear its browsing data without listing, opening or creating other profiles")


def check_profile_spaces(first, root):
    initial = native(first, "loadProfiles", None, "profiles")
    assert initial["spaces"]["work"] == [{"name": "work", "default": True, "hidden": True}]
    directory = next(root.rglob(".administrator")).parent
    for profile, title in (("personal", "Reading"), ("work", "Research")):
        catalog = [
            dict(id=0, name="Home", icon="", color=0, pinned=profile == "personal"),
            dict(id=7, name=title, icon="📚", color=1),
        ]
        (directory / profile / "Spaces.json").write_text(json.dumps(catalog), encoding="utf-8")
    data = native(first, "loadProfiles", None, "profiles")
    assert set(data.get("spaces", {})) == {"personal", "work"}, data
    rows = first("return Array.from(document.querySelectorAll('#profile-list .profile-spaces'), row => row.innerText)")
    assert len(rows) == 2 and all("Home" in row and "📚" in row for row in rows), rows
    assert "Reading" in rows[0] and "Research" not in rows[0] and "Hidden" not in rows[0], rows
    assert "Research" in rows[1] and "Reading" not in rows[1] and "Hidden" in rows[1], rows
    click(first, "#tab-button-appearance")
    personal = directory / "personal" / "Spaces.json"
    updated = json.loads(personal.read_text(encoding="utf-8"))
    updated[1]["name"] = "Library"
    personal.write_text(json.dumps(updated), encoding="utf-8")
    click(first, "#tab-button-profiles")
    wait_for(first, "document.querySelector('#profile-list .profile-spaces').innerText.includes('Library')")
    assert first("return document.querySelectorAll('#profile-list .profile-spaces').length") == 2
    print("PASS: Profiles lists default and custom Spaces under the correct owner")


def run_test(binary, root, peer_root, test_peer):
    with settings(binary, root, "personal") as first:
        assert native(first, "loadProfiles", None, "profiles")["isAdmin"] is True
        assert native(first, "deleteProfile", "personal", "profiles")["error"]
        assert native(first, "deleteProfile", "../personal", "profiles")["error"]
        assert native(first, "createProfile", "disposable", "profiles")["created"] == "disposable"
        if os.name == "nt" or sys.platform.startswith("linux"):
            pid_file = root / "Ladybird/Profiles/disposable/Ladybird.pid"
            pid_file.write_text(str(os.getpid()))
            try:
                busy = native(first, "deleteProfile", "disposable", "profiles")
                assert "running" in busy["error"] and "disposable" in busy["names"]
            finally:
                pid_file.unlink()
        remove = 'button[aria-label="Delete profile disposable"]'
        click(first, remove)
        click(first, "#cancel-delete-profile")
        click(first, remove)
        click(first, "#confirm-delete-profile")
        wait_for(first, "!document.querySelector('#profiles-error').hidden || !document.querySelector('#profile-list').innerText.includes('disposable')")
        assert first("return document.querySelector('#profiles-error').hidden"), first("return document.querySelector('#profiles-error').textContent")
        assert "disposable" not in native(first, "loadProfiles", None, "profiles")["names"]
        assert not list(root.rglob("Profiles/disposable"))
        print("PASS: Admin can cancel or confirm deletion of a Standard profile and cannot delete Admin")
        select_avatar(first, "Smiling cat", "😸")
        first("""
            const field = document.querySelector('#profile-name');
            field.value = 'work';
            field.dispatchEvent(new Event('input', { bubbles: true }));
        """)
        click(first, "#create-profile")
        wait_for(first, "document.querySelector('#profile-list').innerText.includes('work')")
        check_profile_spaces(first, root)
        click(first, "#create-profile-sync")
        wait_for(first, "document.querySelector('#delete-profile-sync').getClientRects().length")
        assert first("return document.activeElement.id === 'find-peers'")
        original, saved, undo_id = check_native_sync(first)

    check_profile_permissions(binary, root)
    with settings(binary, root, "personal") as first:
        profile = native(first, "loadProfiles", None, "profiles")
        assert profile["isAdmin"] and set(profile["names"]) == {"personal", "work"}
        assert profile["avatar"] == "😸" and profile["avatars"] == {"work": "😻"}
        assert first("return Array.from(document.querySelectorAll('#profile-list .profile-icon'), icon => icon.textContent)") == ["😸", "😻"]
        click(first, "#change-avatar")
        assert first("return document.activeElement.getAttribute('aria-pressed') === 'true'")
        click(first, "#reset-avatar")
        wait_for(first, "document.querySelector('#profile-list .profile-icon').textContent === 'P'")
        print("PASS: cat avatars persist per profile, survive browsing data cleanup and can be reset")
        assert preferences(first) == saved, "Synced preferences did not survive restart"
        assert menu_bar(first) is False, "The local menu bar did not survive restart"
        menu_bar(first, True)
        entries = history(first)
        assert len(entries) == 1 and entries[0]["id"] == undo_id and entries[0]["values"] == original, entries
        check_history_restore(first, 0, original)
        print("PASS: preferences and local history survive restart, and history restore requires a preview")
        click(first, "#delete-profile-sync")
        assert first("return document.activeElement.id === 'cancel-delete-profile-sync'")
        assert first("return document.querySelector('#delete-profile-sync-title').textContent.includes('personal')")
        click(first, "#cancel-delete-profile-sync")
        with settings(binary, peer_root, "work") as second:
            click(second, "#create-profile-sync")
            if test_peer:
                saved, peer_saved = check_live_sync(first, second)
            else:
                saved = original
            click(first, "#delete-profile-sync")
            click(first, "#confirm-delete-profile-sync")
            wait_for(first, "document.querySelector('#create-profile-sync').getClientRects().length")
            assert second("return document.querySelector('#delete-profile-sync').getClientRects().length")
            if test_peer:
                peer_count(second, 0)

    with settings(binary, root, "personal") as first:
        wait_for(first, "document.querySelector('#create-profile-sync').getClientRects().length")
        assert first("return document.querySelector('#profile-list').innerText.includes('work')")
        assert preferences(first) == saved, "Turning sync off removed preferences or failed to persist them"
    if test_peer:
        with settings(binary, peer_root, "work") as second:
            assert preferences(second) == peer_saved
            assert second("return document.querySelector('#discard-hidden-tabs-after').value === '30'")
            assert history(second), "Peer history did not survive restart"
    print("PASS: named profiles and per-profile sync survive restart, cancellation and deletion")
    check_recovery_limits(binary, root)
    if test_peer:
        check_proxy_pairing(binary, root)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("webdriver_binary")
    parser.add_argument("--peer", action="store_true", help="Also exercise nearby discovery and live sync over the local network")
    args = parser.parse_args()
    # Nesting a second profile root can exceed the Windows WebDriver socket path limit.
    with (
        tempfile.TemporaryDirectory(prefix="", ignore_cleanup_errors=os.name == "nt") as directory,
        tempfile.TemporaryDirectory(prefix="", ignore_cleanup_errors=os.name == "nt") as peer_directory,
    ):
        run_test(args.webdriver_binary, Path(directory), Path(peer_directory), args.peer)
