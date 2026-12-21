/*
 * Copyright (c) 2025-2026, Tim Flynn <trflynn89@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/InsertionSort.h>
#include <AK/JsonArray.h>
#include <AK/LexicalPath.h>
#include <AK/NeverDestroyed.h>
#include <AK/Platform.h>
#include <AK/Random.h>
#include <AK/ScopeGuard.h>
#include <AK/Time.h>
#include <AK/Utf16String.h>
#include <LibCore/BrowserVersion.h>
#include <LibCore/Directory.h>
#include <LibCore/EventLoop.h>
#include <LibCore/File.h>
#include <LibCore/GeolocationProvider.h>
#include <LibCore/Promise.h>
#include <LibCore/Process.h>
#include <LibCore/System.h>
#include <LibFileSystem/FileSystem.h>
#include <LibRequests/RequestControlClient.h>
#include <LibURL/Parser.h>
#include <LibWebCommon/HTML/AutoplayPolicy.h>
#include <LibWebCommon/WebView/Utilities.h>
#include <LibWebView/Application.h>
#include <LibWebView/AuthenticatorManager.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/CrashReport.h>
#include <LibWebView/CrashReportStore.h>
#include <LibWebView/DefaultBrowser.h>
#include <LibWebView/PermissionManager.h>
#include <LibWebView/ProfileAccess.h>
#include <LibWebView/RequestServerManager.h>
#include <LibWebView/SearchEngine.h>
#include <LibWebView/WebContentClient.h>
#include <LibWebView/WebUI/SettingsUI.h>
#include <RustFFI.h>

#if defined(AK_OS_WINDOWS)
#    include <AK/Windows.h>
#else
#    include <unistd.h>
#endif

namespace WebView {

static NeverDestroyed<Vector<WeakPtr<SettingsUI>>> s_profile_settings_pages;
static NeverDestroyed<WeakPtr<SettingsUI>> s_sync_page;
static NeverDestroyed<ByteString> s_claimed_sync_id;

struct SyncPreferenceRule {
    StringView group;
    StringView key;
    StringView choices;
};

static constexpr SyncPreferenceRule s_sync_preference_rules[] {
    { "appearance"sv, "showAllTabsButton"sv, {} },
    { "appearance"sv, "showSidebarButton"sv, {} },
    { "appearance"sv, "showHomeButton"sv, {} },
    { "appearance"sv, "alwaysShowScrollbars"sv, {} },
    { "appearance"sv, "showBookmarksBar"sv, "always|never|onHover|onNewTabPage"sv },
    { "appearance"sv, "interfaceTheme"sv, "system|light|dark"sv },
    { "appearance"sv, "websiteColorScheme"sv, "system|light|dark"sv },
    { "appearance"sv, "colorTheme"sv, "neutral|harbor|glacier|lagoon|moss|saffron|copper|cherry|blossom|lavender"sv },
    { "tabs"sv, "horizontalTabSize"sv, "small|medium|large"sv },
    { "tabs"sv, "verticalTabsEnabled"sv, {} },
    { "tabs"sv, "verticalTabsExpandOnHover"sv, {} },
    { "tabs"sv, "verticalTabsPosition"sv, "left|right"sv },
    { "tabs"sv, "everythingInSidebar"sv, {} },
};

static bool valid_sync_preferences(JsonValue const& value)
{
    if (!value.is_object() || value.as_object().size() != 2)
        return false;
    auto appearance = value.as_object().get_object("appearance"sv);
    auto tabs = value.as_object().get_object("tabs"sv);
    if (!appearance.has_value() || !tabs.has_value() || appearance->size() + tabs->size() != AK::array_size(s_sync_preference_rules))
        return false;
    for (auto const& rule : s_sync_preference_rules) {
        auto field = value.as_object().get_object(rule.group)->get(rule.key);
        if (!field.has_value())
            return false;
        if (rule.choices.is_empty()) {
            if (!field->is_bool())
                return false;
        } else if (!field->is_string() || !rule.choices.split_view('|').contains_slow(field->as_string().bytes_as_string_view())) {
            return false;
        }
    }
    return true;
}

static JsonValue sync_preferences(JsonValue const& settings)
{
    JsonObject result;
    for (auto group : { "appearance"sv, "tabs"sv }) {
        JsonObject fields;
        for (auto const& rule : s_sync_preference_rules) {
            if (rule.group == group)
                fields.set(rule.key, settings.as_object().get_object(group)->get(rule.key).value());
        }
        result.set(group, move(fields));
    }
    return result;
}

static ErrorOr<void> write_json_atomically(ByteString const& path, JsonValue const& value)
{
    auto directory = TRY(Core::Directory::create(LexicalPath { path }.parent(), Core::Directory::CreateDirectories::Yes));
    auto temporary_path = ByteString::formatted("{}.{}", path, generate_random_uuid());
    auto file = TRY(Core::File::open(temporary_path, Core::File::OpenMode::Write | Core::File::OpenMode::MustBeNew, 0600));
    ScopeGuard cleanup = [&] { (void)FileSystem::remove(temporary_path, FileSystem::RecursionMode::Disallowed); };
    TRY(file->write_until_depleted(value.serialized()));
#if defined(AK_OS_WINDOWS)
    if (!FlushFileBuffers(file->handle().native()))
        return Error::from_windows_error();
    file->close();
    auto source_path = TRY(to_wide_string(temporary_path));
    auto destination_path = TRY(to_wide_string(path));
    auto source = Core::Handle::adopt(CreateFileW(source_path.data(), DELETE | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!source.is_valid())
        return Error::from_windows_error();
    auto name_size = (destination_path.size() - 1) * sizeof(wchar_t);
    Vector<u8> buffer;
    TRY(buffer.try_resize(offsetof(FILE_RENAME_INFO, FileName) + name_size + sizeof(wchar_t)));
    auto& rename = *reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    rename.ReplaceIfExists = TRUE;
    rename.RootDirectory = nullptr;
    rename.FileNameLength = static_cast<DWORD>(name_size);
    memcpy(rename.FileName, destination_path.data(), name_size + sizeof(wchar_t));
    if (!SetFileInformationByHandle(source.native(), FileRenameInfo, &rename, static_cast<DWORD>(buffer.size())))
        return Error::from_windows_error();
#else
    if (fsync(file->fd()) < 0)
        return Error::from_errno(errno);
    file->close();
    TRY(Core::System::rename(temporary_path, path));
    // A completed rename must be reflected in memory even if the directory flush fails.
    if (fsync(directory.fd()) < 0)
        warnln("Unable to flush preference directory: {}", Error::from_errno(errno));
#endif
    return {};
}

static bool is_profile_avatar(JsonValue const& avatar)
{
    return avatar.is_string() && avatar.as_string().is_one_of(""sv, "🐱"sv, "😺"sv, "😸"sv, "😹"sv, "😻"sv, "😼"sv, "😽"sv, "🙀"sv, "😿"sv, "😾"sv);
}

static ByteString avatar_path(StringView config_directory)
{
    return LexicalPath::join(config_directory, "Avatar.json"sv).string();
}

String read_profile_avatar(StringView config_directory)
{
    auto file = Core::File::open(avatar_path(config_directory), Core::File::OpenMode::Read | Core::File::OpenMode::NoFollow);
    if (file.is_error())
        return {};
    auto status = file.value()->stat();
    if (status.is_error() || !S_ISREG(status.value().st_mode) || status.value().st_size > 32)
        return {};
    auto bytes = file.value()->read_until_eof();
    if (bytes.is_error())
        return {};
    auto avatar = JsonValue::from_string(bytes.value());
    if (avatar.is_error() || !is_profile_avatar(avatar.value()))
        return {};
    return avatar.value().as_string();
}

struct SyncSnapshot {
    String id;
    i64 time;
    JsonValue values;
};

static constexpr size_t max_sync_snapshots = 10;
static constexpr i64 sync_snapshot_lifetime_ms = 30LL * 24 * 60 * 60 * 1000;

static ByteString sync_history_path()
{
    return LexicalPath::join(Application::profile().paths().config, "PreferenceSyncHistory.json"sv).string();
}

static JsonArray serialize_sync_history(Vector<SyncSnapshot> const& history)
{
    JsonArray entries;
    for (auto const& snapshot : history) {
        JsonObject entry;
        entry.set("id"sv, snapshot.id);
        entry.set("time"sv, snapshot.time);
        entry.set("values"sv, snapshot.values);
        entries.must_append(move(entry));
    }
    return entries;
}

static ErrorOr<void> save_sync_history(Vector<SyncSnapshot> const& history)
{
    JsonObject file;
    file.set("version"sv, 2);
    file.set("entries"sv, serialize_sync_history(history));
    return write_json_atomically(sync_history_path(), file);
}

static ErrorOr<Vector<SyncSnapshot>> read_sync_history()
{
    auto file = Core::File::open(sync_history_path(), Core::File::OpenMode::Read | Core::File::OpenMode::NoFollow);
    if (file.is_error()) {
        if (file.error().is_errno() && file.error().code() == ENOENT)
            return Vector<SyncSnapshot> {};
        return file.release_error();
    }
    auto status = TRY(file.value()->stat());
    if (!S_ISREG(status.st_mode) || status.st_size > 65536)
        return Error::from_string_literal("The local preference history is invalid");
    auto json = TRY(JsonValue::from_string(TRY(file.value()->read_until_eof())));
    file.value()->close();
    if (!json.is_object())
        return Error::from_string_literal("The local preference history is invalid");
    auto version = json.as_object().get_integer<int>("version"sv);
    if (version != 1 && version != 2)
        return Error::from_string_literal("The local preference history is invalid");
    auto entries = json.as_object().get_array("entries"sv);
    if (!entries.has_value())
        return Error::from_string_literal("The local preference history is invalid");
    Vector<SyncSnapshot> history;
    auto oldest = UnixDateTime::now().milliseconds_since_epoch() - sync_snapshot_lifetime_ms;
    for (auto& entry : entries->values()) {
        if (!entry.is_object())
            return Error::from_string_literal("The local preference history is invalid");
        auto id = entry.as_object().get_string("id"sv);
        auto time = entry.as_object().get_integer<i64>("time"sv);
        auto values = entry.as_object().get("values"sv);
        if (!id.has_value() || id->is_empty() || id->bytes().size() > 128 || !time.has_value() || *time < 0
            || *time > 9007199254740991LL || !values.has_value())
            return Error::from_string_literal("The local preference history is invalid");
        if (*version == 1) {
            if (!values->is_object())
                return Error::from_string_literal("The local preference history is invalid");
            auto appearance = values->as_object().get_object("appearance"sv);
            if (!appearance.has_value() || !appearance->get_bool("showMenuBar"sv).has_value())
                return Error::from_string_literal("The local preference history is invalid");
            appearance->remove("showMenuBar"sv);
        }
        if (!valid_sync_preferences(*values))
            return Error::from_string_literal("The local preference history is invalid");
        if (*time >= oldest)
            history.append({ *id, *time, *values });
    }
    insertion_sort(history, [](auto const& a, auto const& b) { return a.time > b.time; });
    if (history.size() > max_sync_snapshots)
        history.shrink(max_sync_snapshots);
    if (history.size() != entries->size())
        TRY(save_sync_history(history));
    return history;
}

static StringView config_variable_type_to_string(JsonValue::Type type)
{
    switch (type) {
    case JsonValue::Type::Null:
        return "null"sv;
    case JsonValue::Type::Bool:
        return "boolean"sv;
    case JsonValue::Type::Number:
        return "number"sv;
    case JsonValue::Type::String:
        return "string"sv;
    case JsonValue::Type::Array:
        return "array"sv;
    case JsonValue::Type::Object:
        return "object"sv;
    }

    VERIFY_NOT_REACHED();
}

static bool should_show_config_variable(ConfigVariableID id)
{
    // NB: The Debug menu has the toggle for this one.
    if (id == ConfigVariableID::ShowTabPerformanceMonitor)
        return false;
    if (id == ConfigVariableID::ShowFeedbackButton)
        return !BROWSER_IS_FINAL_RELEASE;
    if (id == ConfigVariableID::UseClientSideWindowDecorations)
        return Application::the().supports_client_side_window_decorations();
    if (id == ConfigVariableID::VerticalTabsHoverExpandDelay || id == ConfigVariableID::VerticalTabsHoverExpandAnimationDuration)
        return Application::the().supports_vertical_tabs();
    return true;
}

SettingsUISitePermissionsObserver::SettingsUISitePermissionsObserver(SettingsUI& settings_ui)
    : m_settings_ui(settings_ui)
    , m_manager(*Application::default_session().permission_manager)
{
    m_manager->register_observer(*this);
}

// The settings page can outlive the browsing session at shutdown.
SettingsUISitePermissionsObserver::~SettingsUISitePermissionsObserver()
{
    if (auto* manager = m_manager.ptr())
        manager->unregister_observer(*this);
}

void SettingsUISitePermissionsObserver::permissions_changed(PermissionManager const&)
{
    m_settings_ui.broadcast_settings_change();
}

void SettingsUI::register_interfaces()
{
    m_site_permissions_observer = make<SettingsUISitePermissionsObserver>(*this);

    register_interface("loadFeatures"sv, [this](auto const&) {
        load_features();
    });
    register_interface("loadCurrentSettings"sv, [this](auto const&) {
        load_current_settings();
    });
    register_interface("refreshSettings"sv, [this](auto const&) {
        broadcast_settings_change();
    });
    register_interface("loadAvailableEngines"sv, [this](auto const&) {
        load_available_engines();
    });

    register_interface("setTabSettings"sv, [this](auto const& data) {
        set_tab_settings(data);
    });
    register_interface("setSearchEngineSettings"sv, [this](auto const& data) {
        set_search_engine_settings(data);
    });
    register_interface("setContentBlockerEnabled"sv, [this](auto const& data) {
        set_content_blocker_enabled(data);
    });
    register_interface("setContentBlockerEnabledForSite"sv, [this](auto const& data) {
        set_content_blocker_enabled_for_site(data);
    });
    register_interface("setContentBlockerListEnabled"sv, [this](auto const& data) {
        set_content_blocker_list_enabled(data);
    });
    register_interface("setFilterListUpdatesEnabled"sv, [this](auto const& data) {
        set_filter_list_updates_enabled(data);
    });
#if defined(LADYBIRD_HAS_UPDATE_CHECK)
    register_interface("setUpdateChecksEnabled"sv, [this](auto const& data) {
        set_update_checks_enabled(data);
    });
#endif
    register_interface("setAppearance"sv, [this](auto const& data) {
        set_appearance(data);
    });
    register_interface("makeDefaultBrowser"sv, [this](auto const& data) {
        make_default_browser(data);
    });

    if (host() == "welcome"sv) {
        register_interface("completeFirstRun"sv, [this](auto const& data) {
            complete_first_run(data);
        });
        return;
    }

    s_profile_settings_pages->remove_all_matching([](auto const& page) { return page.is_null(); });
    s_profile_settings_pages->append(make_weak_ptr<SettingsUI>());
    register_interface("loadProfiles"sv, [this](auto const& data) { load_profiles(data); });
    register_interface("setProfileAvatar"sv, [this](auto const& avatar) {
        JsonObject result;
        if (!is_profile_avatar(avatar))
            result.set("error"sv, "Choose an available profile avatar."sv);
        else if (auto saved = write_json_atomically(avatar_path(Application::profile().paths().config), avatar); saved.is_error())
            result.set("error"sv, "Could not save your avatar. Try again."sv);
        bool saved = !result.has("error"sv);
        send_profiles(move(result));
        if (saved)
            broadcast_profiles_change();
    });
    register_interface("createProfile"sv, [this](auto const& data) { create_profile(data); });
    register_interface("deleteProfile"sv, [this](auto const& data) {
        JsonObject result;
        auto deleted = delete_standard_profile(Application::profile(), data.is_string() ? data.as_string().bytes_as_string_view() : ""sv);
        if (deleted.is_error())
            result.set("error"sv, MUST(String::formatted("{}", deleted.error())));
        else
            result.set("deleted"sv, data.as_string());
        send_profiles(move(result));
        if (!deleted.is_error())
            broadcast_profiles_change();
    });
    register_interface("openProfile"sv, [this](auto const& data) { open_profile(data); });
    register_interface("createProfileSync"sv, [this](auto const& data) { create_profile_sync(data); });
    register_interface("deleteProfileSync"sv, [this](auto const& data) { delete_profile_sync(data); });
    register_interface("claimSyncSession"sv, [this](auto const& data) { claim_sync_session(data); });
    register_interface("nearbySync"sv, [this](auto const& data) { handle_nearby_sync(data); });
    register_interface("releaseSyncSession"sv, [this](auto const&) {
        close_nearby_sync();
        if (s_sync_page->ptr() == this) {
            *s_sync_page = {};
            *s_claimed_sync_id = {};
        }
    });
    register_interface("loadSyncHistory"sv, [this](auto const& data) { load_sync_history(data); });
    register_interface("applySyncPreferences"sv, [this](auto const& data) { change_sync_preferences(data, false); });
    register_interface("restoreSyncPreferences"sv, [this](auto const& data) { change_sync_preferences(data, true); });

    register_interface("loadCrashReportsWaiting"sv, [this](auto const&) {
        crash_reports_changed();
    });
    register_interface("showCrashReports"sv, [this](auto const&) {
        if (!CrashReport::is_supported()) {
            async_send_message("crashReportsStatus"sv, "Crash reporting is not available on this platform yet."_string);
            return;
        }
        auto result = CrashReportStore::the().show_directory();
        async_send_message("crashReportsStatus"sv, result.is_error() ? "Could not open the crash reports folder."_string : String {});
    });

    register_interface("setNewTabPageURL"sv, [this](auto const& data) {
        set_new_tab_page_url(data);
    });
    register_interface("setRestorePreviousSession"sv, [this](auto const& data) {
        set_restore_previous_session(data);
    });
    register_interface("setLanguages"sv, [this](auto const& data) {
        set_languages(data);
    });
    register_interface("resetHostSetting"sv, [this](auto const& data) {
        reset_host_setting(data);
    });
    register_interface("setContentSettings"sv, [this](auto const& data) {
        set_content_settings(data);
    });
    register_interface("setBrowsingBehavior"sv, [this](auto const& data) {
        set_browsing_behavior(data);
    });
    register_interface("setConfigVariable"sv, [this](auto const& data) {
        set_config_variable(data);
    });

    register_interface("addCustomSearchEngine"sv, [this](auto const& data) {
        add_custom_search_engine(data);
    });
    register_interface("removeCustomSearchEngine"sv, [this](auto const& data) {
        remove_custom_search_engine(data);
    });

    register_interface("loadForciblyEnabledSiteSettings"sv, [this](auto const&) {
        load_forcibly_enabled_site_settings();
    });
    register_interface("setSiteSettingPolicy"sv, [this](auto const& data) {
        set_site_setting_policy(data);
    });
    register_interface("addSiteSettingFilter"sv, [this](auto const& data) {
        add_site_setting_filter(data);
    });
    register_interface("removeSiteSettingFilter"sv, [this](auto const& data) {
        remove_site_setting_filter(data);
    });
    register_interface("removeAllSiteSettingFilters"sv, [this](auto const& data) {
        remove_all_site_setting_filters(data);
    });

    register_interface("estimateBrowsingDataSizes"sv, [this](auto const& data) {
        estimate_browsing_data_sizes(data);
    });
    register_interface("clearBrowsingData"sv, [this](auto const& data) {
        clear_browsing_data(data);
    });
    register_interface("loadPasskeys"sv, [this](auto const&) {
        load_passkeys();
    });
    register_interface("removePasskey"sv, [this](auto const& data) {
        remove_passkey(data);
    });
    register_interface("setGlobalPrivacyControl"sv, [this](auto const& data) {
        set_global_privacy_control(data);
    });
    register_interface("setCrashReportSending"sv, [this](auto const& data) {
        set_crash_report_sending(data);
    });

    register_interface("setServicesNetworkAccessEnabled"sv, [this](auto const& data) {
        set_services_network_access_enabled(data);
    });
    register_interface("updateContentBlockerLists"sv, [this](auto const& data) {
        update_content_blocker_lists(data);
    });
    register_interface("addCustomContentBlockerSubscription"sv, [this](auto const& data) {
        add_custom_content_blocker_subscription(data);
    });
    register_interface("removeContentBlockerList"sv, [this](auto const& data) {
        remove_content_blocker_list(data);
    });
    register_interface("importLocalContentBlockerList"sv, [this](auto const& data) {
        import_local_content_blocker_list(data);
    });
    register_interface("setCustomContentBlockerFilters"sv, [this](auto const& data) {
        set_custom_content_blocker_filters(data);
    });

    register_interface("setDNSSettings"sv, [this](auto const& data) {
        set_dns_settings(data);
    });
    register_interface("setDNSExceptions"sv, [](auto const& data) {
        Application::settings().set_dns_exceptions(Settings::parse_dns_exceptions(data));
    });
    register_interface("detectDNSServer"sv, [this](auto const& data) {
        detect_dns_server(data);
    });
}

void SettingsUI::load_features()
{
    auto& application = Application::the();

    JsonObject features;
    features.set("menuBar"_string, application.supports_system_menu_bar());
    features.set("primaryPaste"_string, application.supports_clipboard_type(Application::ClipboardType::Selection));
    features.set("verticalTabs"_string, application.supports_vertical_tabs());
    features.set("geolocation"_string, Core::GeolocationProvider::is_available());

    async_send_message("loadFeatures"sv, move(features));
}

JsonObject SettingsUI::serialize_settings() const
{
    auto settings_json = Application::settings().serialize_json();
    auto settings = move(settings_json.as_object());

    settings.set("defaultNewTabPageURL"sv, Settings::default_new_tab_page_url().serialize());
    settings.set("saveFailed"sv, Application::settings().last_save_failed());

    switch (Application::the().default_browser().status()) {
    case DefaultBrowserStatus::Unknown:
        break;
    case DefaultBrowserStatus::Unavailable:
        settings.set("defaultBrowser"sv, "unavailable"_string);
        break;
    case DefaultBrowserStatus::NotDefault:
        settings.set("defaultBrowser"sv, "not-default"_string);
        break;
    case DefaultBrowserStatus::Default:
        settings.set("defaultBrowser"sv, "default"_string);
        break;
    }

    // The sites the user allowed or blocked, for each permission.
    JsonObject site_settings;
    site_settings.set("autoplay"sv, settings.get("autoplay"sv).value());
    for (auto name : Web::Permissions::PERMISSION_NAMES) {
        JsonArray sites;
        for (auto const& site : Application::default_session().permission_manager->site_decisions(name)) {
            JsonObject entry;
            entry.set("filter"sv, site.origin.serialize());
            switch (site.decision) {
            case PermissionDecision::Allow:
                entry.set("policy"sv, "allow"_string);
                break;
            case PermissionDecision::AllowOnce:
                entry.set("policy"sv, "allow-once"_string);
                break;
            case PermissionDecision::Block:
                entry.set("policy"sv, "block"_string);
                break;
            }
            sites.must_append(move(entry));
        }

        JsonObject setting;
        setting.set("policy"sv, Application::settings().permission_policy(name) == PermissionPolicy::Block ? "block"sv : "ask"sv);
        setting.set("siteFilters"sv, move(sites));
        site_settings.set(Web::Permissions::to_string(name), move(setting));
    }

    settings.set("siteSettings"sv, move(site_settings));

    JsonArray config_variables;
    for (auto const& variable : config_variable_definitions()) {
        if (!should_show_config_variable(variable.id))
            continue;

        JsonObject variable_object;
        variable_object.set("name"sv, variable.name);
        variable_object.set("title"sv, variable.title);
        variable_object.set("description"sv, variable.description);
        variable_object.set("type"sv, config_variable_type_to_string(variable.default_value.type()));
        if (variable.array_element_type.has_value())
            variable_object.set("elementType"sv, config_variable_type_to_string(*variable.array_element_type));
        if (variable.depends_on.has_value())
            variable_object.set("dependsOn"sv, config_variable_definition(*variable.depends_on).name);
        variable_object.set("defaultValue"sv, variable.default_value);
        variable_object.set("value"sv, Application::settings().config_variable(variable.id));

        config_variables.must_append(move(variable_object));
    }

    settings.set("configVariableDefinitions"sv, move(config_variables));

    JsonArray lists;
    for (auto const& list : Application::settings().content_blocker_lists()) {
        JsonObject object;
        object.set("identifier"sv, list.identifier);
        object.set("name"sv, list.name);
        object.set("description"sv, list.description);
        object.set("url"sv, list.url.has_value() ? JsonValue(list.url->serialize()) : JsonValue {});
        object.set("builtIn"sv, list.built_in);
        object.set("languageSpecific"sv, list.language_specific);
        object.set("enabled"sv, list.enabled);
        auto updated = Application::the().content_blocker_list_last_updated_at(list.identifier);
        object.set("lastUpdatedAt"sv, updated.has_value() ? JsonValue(updated->milliseconds_since_epoch()) : JsonValue {});
        lists.must_append(move(object));
    }
    settings.set("contentBlockerLists"sv, move(lists));
    settings.set("contentBlockerListUpdateInProgress"sv, Application::the().content_blocker_list_update_in_progress());

    return settings;
}

void SettingsUI::load_current_settings()
{
    m_current_settings = serialize_settings();
    async_send_message("loadSettings"sv, *m_current_settings);
}

static JsonArray profile_spaces(StringView directory, StringView profile)
{
    JsonArray spaces;
    auto path = LexicalPath::join(directory, "Spaces.json"sv).string();
    auto file = Core::File::open(path, Core::File::OpenMode::Read | Core::File::OpenMode::NoFollow);
    if (file.is_error()) {
        // SpaceStore creates the default in memory until the first edit.
        if (file.error().is_errno() && file.error().code() == ENOENT) {
            JsonObject home;
            home.set("name"sv, profile);
            home.set("default"sv, true);
            home.set("hidden"sv, true);
            spaces.must_append(move(home));
        }
        return spaces;
    }
    auto status = file.value()->stat();
    if (status.is_error() || !S_ISREG(status.value().st_mode) || status.value().st_size > 256 * 1024)
        return {};
    auto bytes = file.value()->read_until_eof();
    if (bytes.is_error())
        return {};
    auto catalog = JsonValue::from_string(bytes.value());
    if (catalog.is_error() || !catalog.value().is_array())
        return {};
    for (auto const& entry : catalog.value().as_array().values()) {
        if (!entry.is_object())
            return {};
        auto const& object = entry.as_object();
        auto id = object.get_u32("id"sv);
        auto name = object.get_string("name"sv);
        if (!id.has_value() || !name.has_value() || name->is_empty() || (id.value() == 0) != spaces.is_empty())
            return {};
        JsonObject space;
        space.set("name"sv, *name);
        if (auto icon = object.get_string("icon"sv); icon.has_value())
            space.set("icon"sv, *icon);
        space.set("default"sv, id.value() == 0);
        space.set("hidden"sv, id.value() == 0 && !object.get_bool("pinned"sv).value_or(false));
        spaces.must_append(move(space));
    }
    return spaces;
}

void SettingsUI::send_profiles(JsonObject data)
{
    auto const& profile = Application::profile();
    data.set("current"sv, profile.display_name());
    data.set("avatar"sv, read_profile_avatar(profile.paths().config));
    data.set("temporary"sv, profile.is_temporary());
    auto admin = is_profile_admin(profile);
    data.set("isAdmin"sv, admin);

    auto report_error = [&](Error const& error) {
        if (!data.has("error"sv))
            data.set("error"sv, MUST(String::formatted("{}", error)));
    };

    JsonObject spaces;
    if (!profile.is_temporary())
        spaces.set(profile.display_name(), profile_spaces(profile.paths().data, profile.identifier()));
    JsonArray names;
    if (admin) {
        auto roots = Profile::standard_roots();
        if (roots.is_error()) {
            report_error(roots.error());
        } else {
            auto profiles = Profile::named_profiles(roots.value());
            if (profiles.is_error())
                report_error(profiles.error());
            else {
                JsonObject avatars;
                for (auto const& name : profiles.value()) {
                    names.must_append(name.view());
                    if (name == profile.identifier())
                        continue;
                    auto directory = LexicalPath::join(roots.value().data, "Ladybird"sv, "Profiles"sv, name).string();
                    spaces.set(name.view(), profile_spaces(directory, name));
                    auto config = LexicalPath::join(roots.value().config, "Ladybird"sv, "Profiles"sv, name).string();
                    auto avatar = read_profile_avatar(config);
                    if (!avatar.is_empty())
                        avatars.set(name.view(), move(avatar));
                }
                data.set("avatars"sv, move(avatars));
            }
        }
    }
    data.set("names"sv, move(names));
    data.set("spaces"sv, move(spaces));

    data.set("syncId"sv, JsonValue {});
    auto id = profile.sync_id();
    if (id.is_error())
        report_error(id.error());
    else if (id.value().has_value())
        data.set("syncId"sv, id.value()->view());

    async_send_message("profiles"sv, move(data));
}

void SettingsUI::broadcast_profiles_change()
{
    s_profile_settings_pages->remove_all_matching([](auto const& page) { return page.is_null(); });
    for (auto const& page : *s_profile_settings_pages) {
        if (auto settings_ui = page.strong_ref(); settings_ui && settings_ui.ptr() != this && settings_ui->has_client())
            settings_ui->send_profiles();
    }
}

void SettingsUI::load_profiles(JsonValue const& data)
{
    JsonObject result;
    if (!data.is_null())
        result.set("error"sv, "Loading profiles does not accept arguments"sv);
    send_profiles(move(result));
}

void SettingsUI::create_profile(JsonValue const& data)
{
    JsonObject result;
    auto create = [&]() -> ErrorOr<void> {
        if (!is_profile_admin(Application::profile()))
            return Error::from_string_literal("Profile management is unavailable");
        if (!data.is_string())
            return Error::from_string_literal("A profile name is required");
        auto roots = TRY(Profile::standard_roots());
        TRY(Profile::create_named(data.as_string(), roots));
        return {};
    }();
    if (create.is_error()) {
        result.set("error"sv, MUST(String::formatted("{}", create.error())));
    } else {
        result.set("created"sv, data.as_string());
    }
    send_profiles(move(result));
    if (!create.is_error())
        broadcast_profiles_change();
}

void SettingsUI::open_profile(JsonValue const& data)
{
    JsonObject result;
    auto open = [&]() -> ErrorOr<void> {
        if (!is_profile_admin(Application::profile()))
            return Error::from_string_literal("Profile management is unavailable");
        if (!data.is_string() || !Profile::is_valid_name(data.as_string()))
            return Error::from_string_literal("A valid profile name is required");
        auto roots = TRY(Profile::standard_roots());
        auto names = TRY(Profile::named_profiles(roots));
        if (!names.contains_slow(data.as_string().to_byte_string()))
            return Error::from_string_literal("The named profile does not exist");
        auto paths = TRY(get_paths_for_helper_process("ladybird"sv));
        Vector<ByteString> arguments { ByteString::formatted("--profile={}", data.as_string()) };
        ErrorOr<Core::Process> process = Error::from_string_literal("Could not find the browser executable");
        for (auto const& path : paths) {
            process = Core::Process::spawn(path.view(), arguments);
            if (!process.is_error())
                return {};
        }
        return process.release_error();
    }();
    if (open.is_error())
        result.set("error"sv, MUST(String::formatted("{}", open.error())));
    else
        result.set("opened"sv, data.as_string());
    send_profiles(move(result));
}

void SettingsUI::create_profile_sync(JsonValue const& data)
{
    JsonObject result;
    if (!data.is_null()) {
        result.set("error"sv, "Creating profile sync does not accept arguments"sv);
    } else if (auto create = Application::profile().create_sync(); create.is_error()) {
        result.set("error"sv, MUST(String::formatted("{}", create.error())));
    }
    bool succeeded = !result.has("error"sv);
    send_profiles(move(result));
    if (succeeded)
        broadcast_profiles_change();
}

void SettingsUI::delete_profile_sync(JsonValue const& data)
{
    JsonObject result;
    if (!data.is_string()) {
        result.set("error"sv, "The current sync ID is required"sv);
    } else if (auto remove = Application::profile().delete_sync(data.as_string()); remove.is_error()) {
        result.set("error"sv, MUST(String::formatted("{}", remove.error())));
    }
    bool succeeded = !result.has("error"sv);
    if (succeeded)
        stop_sync_sessions();
    send_profiles(move(result));
    if (succeeded)
        broadcast_profiles_change();
}

void SettingsUI::claim_sync_session(JsonValue const& data)
{
    JsonObject result;
    auto claim = [&]() -> ErrorOr<void> {
        if (!data.is_string())
            return Error::from_string_literal("The current sync ID is required");
        auto id = TRY(Application::profile().sync_id());
        if (!id.has_value() || id->view() != data.as_string())
            return Error::from_string_literal("Profile sync is off or its ID changed");
        if (auto previous = s_sync_page->strong_ref()) {
            previous->close_nearby_sync();
            if (previous.ptr() != this && previous->has_client())
                previous->async_send_message("syncStopped"sv, JsonObject {});
        }
        *s_sync_page = make_weak_ptr<SettingsUI>();
        *s_claimed_sync_id = *id;
        return {};
    }();
    if (claim.is_error())
        result.set("error"sv, MUST(String::formatted("{}", claim.error())));
    async_send_message("syncClaimed"sv, move(result));
}

SettingsUI::~SettingsUI()
{
    close_nearby_sync();
}

void SettingsUI::close_nearby_sync(StringView reason)
{
    if (m_nearby_timer)
        m_nearby_timer->stop();
    m_nearby_timer = nullptr;
    if (m_nearby_session)
        FFI::nearby_free(exchange(m_nearby_session, nullptr));
    m_nearby_connected = false;
    if (!reason.is_empty() && has_client()) {
        JsonObject event;
        event.set("type"sv, "closed"sv);
        event.set("reason"sv, reason);
        async_send_message("nearbySyncEvent"sv, move(event));
    }
}

void SettingsUI::handle_nearby_sync(JsonValue const& data)
{
    if (!data.is_object() || s_sync_page->ptr() != this)
        return close_nearby_sync("Start a new search from the active profile."sv);

    auto type = data.as_object().get_string("type"sv);
    if (type == "start"sv) {
        if (m_nearby_session || data.as_object().size() != 1)
            return close_nearby_sync("Search already started. Try again."sv);
        if (!Application::request_server_options().proxy_configuration.is_empty() || Application::web_content_options().proxy_autoconfig_url.has_value())
            return close_nearby_sync("Nearby sync is unavailable while a proxy is configured."sv);
        m_nearby_session = FFI::nearby_start();
        if (!m_nearby_session)
            return close_nearby_sync("Could not start local network discovery."sv);
        m_nearby_timer = Core::Timer::create_repeating(AK::Duration::from_milliseconds(100), [weak_this = make_weak_ptr<SettingsUI>()] {
            if (auto self = weak_this.strong_ref())
                self->poll_nearby_sync();
        });
        m_nearby_timer->start();
        return;
    }

    if (!m_nearby_session || !type.has_value() || !type->is_one_of("select"sv, "confirm"sv, "message"sv))
        return close_nearby_sync("Start a new search to connect."sv);
    auto command = data.serialized();
    auto bytes = command.bytes();
    if (bytes.size() > 16384 || !FFI::nearby_send(m_nearby_session, { bytes.data(), bytes.size() }))
        close_nearby_sync("Connection ended. Search again to reconnect."sv);
}

void SettingsUI::poll_nearby_sync()
{
    if (!has_client() || s_sync_page->ptr() != this)
        return close_nearby_sync();

    // Limit work per tick so a busy peer cannot monopolize the browser event loop.
    for (int i = 0; m_nearby_session && i < 16; ++i) {
        JsonValue event;
        if (!FFI::nearby_poll(m_nearby_session, &event, [](void* context, FFI::FfiBytes bytes) {
                auto parsed = JsonValue::from_string(StringView { reinterpret_cast<char const*>(bytes.data), bytes.length });
                if (!parsed.is_error())
                    *static_cast<JsonValue*>(context) = parsed.release_value();
            }))
            return;
        if (!event.is_object())
            return close_nearby_sync("Invalid connection response."sv);
        auto type = event.as_object().get_string("type"sv);
        if (type == "closed"sv)
            close_nearby_sync();
        else if (type == "connected"sv)
            m_nearby_connected = true;
        async_send_message("nearbySyncEvent"sv, move(event));
    }
}

void SettingsUI::stop_sync_sessions()
{
    if (auto active = s_sync_page->strong_ref())
        active->close_nearby_sync();
    *s_sync_page = {};
    *s_claimed_sync_id = {};
    s_profile_settings_pages->remove_all_matching([](auto const& page) { return page.is_null(); });
    for (auto const& page : *s_profile_settings_pages) {
        if (auto settings_ui = page.strong_ref(); settings_ui && settings_ui->has_client())
            settings_ui->async_send_message("syncStopped"sv, JsonObject {});
    }
}

void SettingsUI::load_sync_history(JsonValue const& data)
{
    JsonObject result;
    result.set("entries"sv, JsonArray {});
    if (!data.is_null()) {
        result.set("error"sv, "Loading preference history does not accept arguments"sv);
    } else if (auto history = read_sync_history(); history.is_error()) {
        result.set("error"sv, MUST(String::formatted("{}", history.error())));
    } else {
        result.set("entries"sv, serialize_sync_history(history.value()));
    }
    async_send_message("syncHistory"sv, move(result));
}

void SettingsUI::change_sync_preferences(JsonValue const& data, bool restore)
{
    JsonObject result;
    auto change = [&]() -> ErrorOr<void> {
        if (!data.is_object() || data.as_object().size() != (restore ? 2u : 3u))
            return Error::from_string_literal("Invalid preference request");
        auto expected = data.as_object().get("expected"sv);
        if (!expected.has_value() || !valid_sync_preferences(*expected))
            return Error::from_string_literal("Invalid expected preferences");

        auto& settings = Application::settings();
        if (settings.last_save_failed())
            return Error::from_string_literal("Save your local settings successfully before syncing or restoring preferences.");
        auto merged_settings = settings.serialize_json();
        auto previous = sync_preferences(merged_settings);
        if (!previous.equals(*expected))
            return Error::from_string_literal("Your preferences changed. Review the latest values and try again.");

        auto history = TRY(read_sync_history());
        JsonValue values;
        if (restore) {
            auto id = data.as_object().get_string("id"sv);
            if (!id.has_value())
                return Error::from_string_literal("A history entry is required");
            for (auto const& snapshot : history) {
                if (snapshot.id == *id) {
                    values = snapshot.values;
                    break;
                }
            }
            if (values.is_null())
                return Error::from_string_literal("This history entry is no longer available");
        } else {
            if (m_nearby_session && !m_nearby_connected)
                return Error::from_string_literal("Both devices must confirm the pairing number");
            auto id = data.as_object().get_string("syncId"sv);
            auto current_id = TRY(Application::profile().sync_id());
            if (!id.has_value() || !current_id.has_value() || current_id->view() != *id
                || s_sync_page->ptr() != this || s_claimed_sync_id->view() != *id)
                return Error::from_string_literal("This page no longer owns an active sync session");
            auto requested_values = data.as_object().get("values"sv);
            if (!requested_values.has_value() || !valid_sync_preferences(*requested_values))
                return Error::from_string_literal("Invalid incoming preferences");
            values = *requested_values;
        }

        if (restore)
            stop_sync_sessions();
        if (previous.equals(values))
            return {};

        auto undo_id = generate_random_uuid();
        history.prepend({ undo_id, UnixDateTime::now().milliseconds_since_epoch(), previous });
        if (history.size() > max_sync_snapshots)
            history.shrink(max_sync_snapshots);
        TRY(save_sync_history(history));

        for (auto const& rule : s_sync_preference_rules)
            merged_settings.as_object().get_object(rule.group)->set(rule.key, values.as_object().get_object(rule.group)->get(rule.key).value());
        auto path = LexicalPath::join(Application::profile().paths().config, "Settings.json"sv).string();
        TRY(write_json_atomically(path, merged_settings));
        settings.replace_with_json(merged_settings, Settings::PersistChange::No);
        if (settings.on_persist)
            settings.on_persist(merged_settings);
        result.set("undoId"sv, undo_id);
        return {};
    }();
    if (change.is_error())
        result.set("error"sv, MUST(String::formatted("{}", change.error())));
    async_send_message("syncResult"sv, move(result));
    s_profile_settings_pages->remove_all_matching([](auto const& page) { return page.is_null(); });
    for (auto const& page : *s_profile_settings_pages) {
        if (auto settings_ui = page.strong_ref(); settings_ui && settings_ui->has_client())
            settings_ui->load_sync_history(JsonValue {});
    }
}

void SettingsUI::broadcast_settings_change()
{
    if (!m_current_settings.has_value() || m_settings_change_scheduled)
        return;
    m_settings_change_scheduled = true;

    // Defer to allow the current handler to finish, including any downloads started after changing a setting.
    Core::deferred_invoke([weak_this = make_weak_ptr<SettingsUI>()] {
        auto* self = weak_this.ptr();
        if (!self)
            return;

        auto settings = self->serialize_settings();
        JsonObject changes;

        settings.for_each_member([&](auto const& name, auto const& value) {
            auto previous = self->m_current_settings->get(name);
            if (!previous.has_value() || !previous->equals(value))
                changes.set(name, value);
        });

        self->m_current_settings->for_each_member([&](auto const& name, auto const&) {
            if (!settings.has(name))
                changes.set(name, JsonValue {});
        });
        self->m_current_settings = move(settings);
        self->m_settings_change_scheduled = false;

        if (!changes.is_empty())
            self->async_send_message("loadSettings"sv, changes);
    });
}

void SettingsUI::complete_first_run(JsonValue const&)
{
    auto& settings = Application::settings();

    if (auto result = settings.complete_first_run(); result.is_error()) {
        async_send_message("firstRunError"sv, "Could not save your settings. Please try again."_string);
        return;
    }

    async_send_message("firstRunCompleted"sv, settings.new_tab_page_url().serialize());
}

void SettingsUI::make_default_browser(JsonValue const&)
{
    Application::the().default_browser().make_default([weak_this = make_weak_ptr<SettingsUI>()](MakeDefaultBrowserResult const& result) {
        auto self = weak_this.strong_ref();
        if (!self)
            return;

        if (!result.failed) {
            self->async_send_message("defaultBrowserResult"sv, JsonValue {});
            return;
        }

        auto failure = result.system_message.has_value()
            ? MUST(String::formatted("Could not set the default browser. The system reported: {}", *result.system_message))
            : "Could not set the default browser. Choose it in your system settings instead."_string;
        self->async_send_message("defaultBrowserResult"sv, move(failure));
    });
}

void SettingsUI::set_new_tab_page_url(JsonValue const& new_tab_page_url)
{
    if (!new_tab_page_url.is_string())
        return;

    auto parsed_new_tab_page_url = URL::Parser::basic_parse(new_tab_page_url.as_string());
    if (!parsed_new_tab_page_url.has_value())
        return;

    Application::settings().set_new_tab_page_url(parsed_new_tab_page_url.release_value());
}

void SettingsUI::set_restore_previous_session(JsonValue const& restore_previous_session)
{
    if (!restore_previous_session.is_bool())
        return;

    Application::settings().set_restore_previous_session(restore_previous_session.as_bool());
}

void SettingsUI::set_languages(JsonValue const& languages)
{
    auto parsed_languages = Settings::parse_json_languages(languages);
    Application::settings().set_languages(move(parsed_languages));
}

void SettingsUI::set_appearance(JsonValue const& appearance)
{
    auto parsed_appearance = Settings::parse_appearance(appearance);
    Application::settings().set_appearance(parsed_appearance);
}

void SettingsUI::set_content_settings(JsonValue const& content_settings)
{
    auto& settings = Application::settings();
    auto parsed_content_settings = Settings::parse_content_settings(content_settings);
    auto const& current_content_settings = settings.content_settings();

    // Host choices change through their own controls, independently of edits to the default.
    parsed_content_settings.zoom_per_host = current_content_settings.zoom_per_host;
    parsed_content_settings.force_dark_per_host = current_content_settings.force_dark_per_host;

    Application::settings().set_content_settings(move(parsed_content_settings));
}

void SettingsUI::reset_host_setting(JsonValue const& data)
{
    if (!data.is_object())
        return;

    auto setting = data.as_object().get_string("setting"sv);
    auto host = data.as_object().get_string("host"sv);
    if (data.as_object().has("host"sv) && !host.has_value())
        return;

    auto host_view = host.map([](auto const& value) { return value.bytes_as_string_view(); });

    if (setting == "zoom"sv)
        Application::settings().reset_host_setting(HostSetting::Zoom, host_view);
    else if (setting == "force-dark"sv)
        Application::settings().reset_host_setting(HostSetting::ForceDark, host_view);
}

void SettingsUI::set_tab_settings(JsonValue const& tab_settings)
{
    auto& settings = Application::settings();
    auto parsed_tab_settings = Settings::parse_tab_settings(tab_settings);
    auto const& current_tab_settings = settings.tab_settings();

    // Collapsed/expanded vertical tabs and their width are not controlled by the settings UI. Don't overwrite them.
    parsed_tab_settings.vertical_tabs_expanded = current_tab_settings.vertical_tabs_expanded;
    parsed_tab_settings.vertical_tabs_expanded_width = current_tab_settings.vertical_tabs_expanded_width;

    // NB: A sidebar layout picked on the welcome page opens expanded, so the choice shows in the window at once.
    if (host() == "welcome"sv && parsed_tab_settings.vertical_tabs_enabled)
        parsed_tab_settings.vertical_tabs_expanded = true;

    settings.set_tab_settings(parsed_tab_settings);
}

void SettingsUI::set_browsing_behavior(JsonValue const& browsing_behavior)
{
    auto parsed_browsing_behavior = Settings::parse_browsing_behavior(browsing_behavior);
    Application::settings().set_browsing_behavior(parsed_browsing_behavior);
}

void SettingsUI::set_config_variable(JsonValue const& variable)
{
    if (!variable.is_object())
        return;

    auto name = variable.as_object().get_string("name"sv);
    auto value = variable.as_object().get("value"sv);
    if (!name.has_value() || !value.has_value())
        return;

    Application::settings().set_config_variable(*name, *value);
}

void SettingsUI::load_available_engines()
{
    JsonArray search_engines;
    for (auto const& engine : WebView::builtin_search_engines()) {
        JsonObject object;
        object.set("name"sv, engine.name);
        object.set("supportsSuggestions"sv, engine.suggestions_url.has_value());
        search_engines.must_append(move(object));
    }

    JsonObject engines;
    engines.set("search"sv, move(search_engines));

    async_send_message("loadEngines"sv, move(engines));
}

void SettingsUI::set_search_engine_settings(JsonValue const& data)
{
    if (!data.is_object())
        return;

    auto engine = data.as_object().get("engine"sv);
    auto suggestions = data.as_object().get_bool("suggestions"sv);
    if (!engine.has_value() || (!engine->is_null() && !engine->is_string()) || !suggestions.has_value())
        return;

    auto& settings = Application::settings();
    SearchEngineSettings search_engine_settings;
    if (engine->is_string())
        search_engine_settings.engine = settings.find_search_engine_by_name(engine->as_string());
    search_engine_settings.suggestions = *suggestions;
    settings.set_search_engine_settings(move(search_engine_settings));
}

void SettingsUI::add_custom_search_engine(JsonValue const& search_engine)
{
    if (auto custom_engine = Settings::parse_custom_search_engine(search_engine); custom_engine.has_value())
        Application::settings().add_custom_search_engine(custom_engine.release_value());
}

void SettingsUI::remove_custom_search_engine(JsonValue const& search_engine)
{
    if (auto custom_engine = Settings::parse_custom_search_engine(search_engine); custom_engine.has_value())
        Application::settings().remove_custom_search_engine(*custom_engine);
}

void SettingsUI::load_forcibly_enabled_site_settings()
{
    JsonArray site_settings;

    if (Application::web_content_options().enable_autoplay == EnableAutoplay::Yes)
        site_settings.must_append("autoplay"sv);

    async_send_message("forciblyEnableSiteSettings"sv, move(site_settings));
}

void SettingsUI::set_site_setting_policy(JsonValue const& site_setting)
{
    if (!site_setting.is_object())
        return;

    auto setting = site_setting.as_object().get_string("setting"sv);
    auto policy = site_setting.as_object().get_string("policy"sv);
    if (!setting.has_value() || !policy.has_value() || !policy->is_ascii())
        return;

    if (*setting == "autoplay"sv) {
        auto policy_utf16 = Utf16View::from_ascii(*policy);
        if (auto parsed = Web::HTML::autoplay_policy_from_string(policy_utf16); parsed.has_value())
            Application::settings().set_autoplay_policy(*parsed);
    } else if (auto name = Web::Permissions::permission_name_from_string(*setting); name.has_value()) {
        if (*policy == "ask"sv)
            Application::settings().set_permission_policy(*name, PermissionPolicy::Ask);
        else if (*policy == "block"sv)
            Application::settings().set_permission_policy(*name, PermissionPolicy::Block);
    }
}

static Optional<URL::Origin> site_setting_origin(String const& filter)
{
    auto url = URL::Parser::basic_parse(filter.bytes_as_string_view().trim_whitespace());
    if (!url.has_value() || url->origin().is_opaque())
        return {};
    return url->origin();
}

void SettingsUI::add_site_setting_filter(JsonValue const& site_setting)
{
    if (!site_setting.is_object())
        return;

    auto setting = site_setting.as_object().get_string("setting"sv);
    auto filter = site_setting.as_object().get_string("filter"sv);
    auto policy = site_setting.as_object().get_string("policy"sv);
    if (!setting.has_value() || !filter.has_value() || !policy.has_value() || !policy->is_ascii())
        return;

    auto origin = site_setting_origin(*filter);
    if (!origin.has_value())
        return;

    if (*setting == "autoplay"sv) {
        auto policy_utf16 = Utf16String::from_utf8_without_validation(*policy);
        if (auto parsed = Web::HTML::autoplay_policy_from_string(policy_utf16.utf16_view()); parsed.has_value())
            Application::settings().add_autoplay_site_filter(origin->serialize(), *parsed);
    } else if (auto name = Web::Permissions::permission_name_from_string(*setting); name.has_value()) {
        PermissionDecision decision;
        if (*policy == "allow"sv)
            decision = PermissionDecision::Allow;
        else if (*policy == "block"sv)
            decision = PermissionDecision::Block;
        else
            return;

        Application::default_session().permission_manager->set_decision(*name, *origin, decision);
    }
}

void SettingsUI::remove_site_setting_filter(JsonValue const& site_setting)
{
    if (!site_setting.is_object())
        return;

    auto setting = site_setting.as_object().get_string("setting"sv);
    auto filter = site_setting.as_object().get_string("filter"sv);
    if (!setting.has_value() || !filter.has_value())
        return;

    auto origin = site_setting_origin(*filter);
    if (!origin.has_value())
        return;

    if (*setting == "autoplay"sv) {
        Application::settings().remove_autoplay_site_filter(origin->serialize());
    } else if (auto name = Web::Permissions::permission_name_from_string(*setting); name.has_value()) {
        Application::default_session().permission_manager->set_decision(*name, *origin, {});
    }
}

void SettingsUI::remove_all_site_setting_filters(JsonValue const& site_setting)
{
    if (!site_setting.is_object())
        return;

    auto setting = site_setting.as_object().get_string("setting"sv);
    if (!setting.has_value())
        return;

    if (*setting == "autoplay"sv) {
        Application::settings().remove_all_autoplay_site_filters();
    } else if (auto name = Web::Permissions::permission_name_from_string(*setting); name.has_value()) {
        auto& manager = *Application::default_session().permission_manager;

        for (auto const& site : manager.site_decisions(*name))
            manager.set_decision(*name, site.origin, {});
    }
}

void SettingsUI::estimate_browsing_data_sizes(JsonValue const& options)
{
    if (!options.is_object())
        return;

    auto& application = Application::the();

    auto since = [&]() {
        if (auto since = options.as_object().get_integer<i64>("since"sv); since.has_value())
            return UnixDateTime::from_milliseconds_since_epoch(*since);
        return UnixDateTime::earliest();
    }();

    application.estimate_browsing_data_size_accessed_since(since)
        ->when_resolved([weak_this = make_weak_ptr<SettingsUI>()](Application::BrowsingDataSizes const& sizes) {
            JsonObject result;

            result.set("cacheSizeSinceRequestedTime"sv, sizes.cache_size_since_requested_time);
            result.set("totalCacheSize"sv, sizes.total_cache_size);

            result.set("siteDataSizeSinceRequestedTime"sv, sizes.site_data_size_since_requested_time);
            result.set("totalSiteDataSize"sv, sizes.total_site_data_size);

            if (auto self = weak_this.strong_ref())
                self->async_send_message("estimatedBrowsingDataSizes"sv, move(result));
        })
        .when_rejected([](Error const& error) {
            dbgln("Failed to estimate browsing data sizes: {}", error);
        });
}

void SettingsUI::clear_browsing_data(JsonValue const& options)
{
    if (!options.is_object())
        return;

    Application::ClearBrowsingDataOptions clear_browsing_data_options;

    if (auto since = options.as_object().get_integer<i64>("since"sv); since.has_value())
        clear_browsing_data_options.since = UnixDateTime::from_milliseconds_since_epoch(*since);

    clear_browsing_data_options.delete_cached_files = options.as_object().get_bool("cachedFiles"sv).value_or(false)
        ? Application::ClearBrowsingDataOptions::Delete::Yes
        : Application::ClearBrowsingDataOptions::Delete::No;

    clear_browsing_data_options.delete_history = options.as_object().get_bool("history"sv).value_or(false)
        ? Application::ClearBrowsingDataOptions::Delete::Yes
        : Application::ClearBrowsingDataOptions::Delete::No;

    clear_browsing_data_options.delete_download_history = options.as_object().get_bool("downloadHistory"sv).value_or(false)
        ? Application::ClearBrowsingDataOptions::Delete::Yes
        : Application::ClearBrowsingDataOptions::Delete::No;

    clear_browsing_data_options.delete_site_data = options.as_object().get_bool("siteData"sv).value_or(false)
        ? Application::ClearBrowsingDataOptions::Delete::Yes
        : Application::ClearBrowsingDataOptions::Delete::No;

    auto& application = Application::the();

    application.clear_browsing_data(clear_browsing_data_options)
        ->when_resolved([weak_this = make_weak_ptr<SettingsUI>()](Empty) {
            if (auto self = weak_this.strong_ref())
                self->async_send_message("clearedBrowsingData"sv, {});
        })
        .when_rejected([](Error const& error) {
            dbgln("Failed to clear browser data: {}", error);
        });
}

void SettingsUI::set_global_privacy_control(JsonValue const& global_privacy_control)
{
    if (!global_privacy_control.is_bool())
        return;

    Application::settings().set_global_privacy_control(global_privacy_control.as_bool() ? GlobalPrivacyControl::Yes : GlobalPrivacyControl::No);
}

void SettingsUI::load_passkeys()
{
    // NB: The user opened the settings to see the passkeys, so the platform can ask them to open what keeps them.
    AuthenticatorManager::the().open_platform_passkeys([weak_this = make_weak_ptr<SettingsUI>()] {
        if (auto self = weak_this.strong_ref())
            self->send_passkeys();
    });
}

void SettingsUI::platform_passkeys_did_change(Badge<AuthenticatorManager>)
{
    if (m_shows_passkeys)
        send_passkeys();
}

void SettingsUI::send_passkeys()
{
    auto& manager = AuthenticatorManager::the();
    JsonArray passkeys;
    // NB: A first read of the passkeys tells the pages that show them that they changed. This page gets them below.
    m_shows_passkeys = false;
    auto stored_passkeys = manager.platform_passkeys();
    m_shows_passkeys = true;
    for (auto const& passkey : stored_passkeys.has_value() ? stored_passkeys->span() : ReadonlySpan<AuthenticatorManager::StoredPasskey> {}) {
        JsonObject entry;
        entry.set("id"sv, passkey.id);
        entry.set("site"sv, passkey.rp_id);
        entry.set("account"sv, passkey.account.to_utf8());
        // NB: Milliseconds since the epoch, as a JS Date takes them.
        if (passkey.creation_time.has_value())
            entry.set("created"sv, passkey.creation_time->milliseconds_since_epoch());
        if (passkey.last_used_time.has_value())
            entry.set("lastUsed"sv, passkey.last_used_time->milliseconds_since_epoch());
        passkeys.must_append(move(entry));
    }
    JsonObject data;
    data.set("available"sv, manager.has_platform_passkeys());
    data.set("failed"sv, !stored_passkeys.has_value());
    data.set("passkeys"sv, move(passkeys));
    async_send_message("loadPasskeys"sv, move(data));
}

void SettingsUI::remove_passkey(JsonValue const& id)
{
    if (!id.is_string())
        return;
    // NB: The user asked to remove the passkey, so the platform can ask them to open what keeps it. The platform
    //     removes nothing while that is not open.
    AuthenticatorManager::the().open_platform_passkeys([weak_this = make_weak_ptr<SettingsUI>(), id = id.as_string()] {
        auto self = weak_this.strong_ref();
        if (!self)
            return;
        // NB: A removal that passes sends the passkeys to each page that shows them, and this is one.
        if (!AuthenticatorManager::the().remove_platform_passkey(id)) {
            self->async_send_message("passkeyRemovalFailed"sv, JsonValue {});
            self->send_passkeys();
        }
    });
}

void SettingsUI::crash_reports_changed()
{
    if (has_client())
        async_send_message("crashReportsWaiting"sv, CrashReportOutbox::the().waiting_report_count());
}

void SettingsUI::set_crash_report_sending(JsonValue const& crash_report_sending)
{
    if (!crash_report_sending.is_string())
        return;

    auto sending = crash_report_sending_from_string(crash_report_sending.as_string());
    Application::settings().set_crash_report_sending(sending);

    if (sending == CrashReportSending::NeverSend)
        CrashReportOutbox::the().discard_all();
}

void SettingsUI::set_services_network_access_enabled(JsonValue const& enabled)
{
    if (!enabled.is_bool())
        return;

    Application::settings().set_background_networking_enabled(enabled.as_bool());
}

void SettingsUI::set_filter_list_updates_enabled(JsonValue const& enabled)
{
    if (!enabled.is_bool())
        return;

    Application::settings().set_filter_list_updates_enabled(enabled.as_bool());
}

#if defined(LADYBIRD_HAS_UPDATE_CHECK)
void SettingsUI::set_update_checks_enabled(JsonValue const& enabled)
{
    if (!enabled.is_bool())
        return;

    Application::settings().set_update_checks_enabled(enabled.as_bool());
}
#endif

void SettingsUI::update_content_blocker_lists(JsonValue const&)
{
    Application::the().update_content_blocker_lists({});
    broadcast_settings_change();
}

void SettingsUI::set_content_blocker_enabled(JsonValue const& enabled)
{
    if (!enabled.is_bool())
        return;

    Application::settings().set_content_blocker_enabled(enabled.as_bool());

    if (enabled.as_bool()) {
        for (auto const& list : Application::settings().content_blocker_lists()) {
            if (list.enabled)
                Application::the().download_content_blocker_list_if_needed({}, list.identifier);
        }
    }
}

void SettingsUI::set_content_blocker_enabled_for_site(JsonValue const& value)
{
    if (!value.is_object())
        return;

    auto site = value.as_object().get_string("site"sv);
    auto enabled = value.as_object().get_bool("enabled"sv);
    if (!site.has_value() || !enabled.has_value())
        return;

    if (auto result = Application::settings().set_content_blocker_enabled_for_site(*site, *enabled); result.is_error())
        dbgln("Unable to change content blocking for {}: {}", *site, result.error());
}

void SettingsUI::set_content_blocker_list_enabled(JsonValue const& value)
{
    if (!value.is_object())
        return;

    auto identifier = value.as_object().get_string("identifier"sv);
    auto enabled = value.as_object().get_bool("enabled"sv);
    if (!identifier.has_value() || !enabled.has_value())
        return;

    Application::settings().set_content_blocker_list_enabled(*identifier, *enabled);
    if (*enabled && Application::settings().content_blocker_enabled())
        Application::the().download_content_blocker_list_if_needed({}, *identifier);
}

void SettingsUI::add_custom_content_blocker_subscription(JsonValue const& value)
{
    if (!value.is_string())
        return;

    auto url = URL::Parser::basic_parse(value.as_string());
    if (!url.has_value() || !url->scheme().is_one_of("http"sv, "https"sv)) {
        report_content_blocker_result("subscription"_string, "Enter an HTTP or HTTPS URL."_string);
        return;
    }

    for (auto const& subscription : Application::settings().content_blocker_lists()) {
        if (!subscription.built_in && subscription.url == url) {
            report_content_blocker_result("subscription"_string, "Subscription already added."_string);
            return;
        }
    }

    auto identifier = Application::settings().add_content_blocker_list(url->serialize(), url);
    Application::the().download_content_blocker_list_if_needed({}, identifier);
    report_content_blocker_result("subscription"_string, "Subscription added."_string);
}

void SettingsUI::remove_content_blocker_list(JsonValue const& value)
{
    if (!value.is_string())
        return;

    Application::the().remove_content_blocker_list({}, value.as_string());
}

void SettingsUI::import_local_content_blocker_list(JsonValue const& value)
{
    if (!value.is_object())
        return;

    auto name = value.as_object().get_string("name"sv);
    auto contents = value.as_object().get_string("contents"sv);
    if (!name.has_value() || name->is_empty() || !contents.has_value())
        return;

    if (auto result = Application::the().import_local_content_blocker_list(*name, *contents); result.is_error())
        report_content_blocker_result("import"_string, MUST(String::formatted("Unable to import list: {}", result.error())));
    else
        report_content_blocker_result("import"_string, MUST(String::formatted("{} imported.", *name)));
}

void SettingsUI::set_custom_content_blocker_filters(JsonValue const& value)
{
    if (!value.is_string() || value.as_string().bytes().size() > 4 * MiB)
        return;

    Application::settings().set_custom_content_blocker_filters(value.as_string());
}

void SettingsUI::report_content_blocker_result(String operation, String message)
{
    JsonObject result;
    result.set("operation"sv, move(operation));
    result.set("message"sv, move(message));
    async_send_message("contentBlockerResult"sv, result);
}

void SettingsUI::set_dns_settings(JsonValue const& dns_settings)
{
    auto is_automatic = dns_settings.is_object() && dns_settings.as_object().get_bool("auto"sv).value_or(false);
    Application::settings().set_dns_settings(Settings::parse_dns_settings(dns_settings), false, is_automatic);
}

// Finds the preferred way to ask the DNS server that the page names, { server: string, port: u16 } where a port of 0
// means the default one, and tells the page what it is, if any:
// { asked: { server, port }, detected?: { type: "udp" | "tls" | "https", server: string, port: u16, path?: string } }
void SettingsUI::detect_dns_server(JsonValue const& data)
{
    if (!data.is_object())
        return;

    // The page waits for an answer, so it gets one whatever happens.
    auto report_nothing_detected = [this, &data] {
        JsonObject result;
        result.set("asked"sv, data);
        async_send_message("loadDetectedDNSServer"sv, move(result));
    };

    auto server = data.as_object().get_string("server"sv);
    auto port = data.as_object().get_u16("port"sv);
    if (!server.has_value() || !port.has_value()) {
        report_nothing_detected();
        return;
    }

    auto instance = Application::request_server_manager().browser_instance(Application::default_session());
    if (instance.is_error()) {
        dbgln("Failed to detect the DNS server: {}", instance.error());
        report_nothing_detected();
        return;
    }

    auto& control_client = instance.value()->control_client();
    control_client.detect_dns_server(server->to_byte_string(), *port)
        ->when_resolved([weak_this = make_weak_ptr<SettingsUI>(), asked = data.as_object()](ByteString const& detected) mutable {
            JsonObject result;
            result.set("asked"sv, move(asked));

            if (auto url = URL::Parser::basic_parse(detected); url.has_value() && url->scheme().is_one_of("udp"sv, "tls"sv, "https"sv)) {
                auto host = url->serialized_host().to_byte_string();
                if (host.starts_with('[') && host.ends_with(']'))
                    host = host.substring(1, host.length() - 2);

                JsonObject server;
                server.set("type"sv, url->scheme());
                server.set("server"sv, MUST(String::from_byte_string(host)));
                server.set("port"sv, url->port_or_default());
                if (url->scheme() == "https"sv)
                    server.set("path"sv, url->serialize_path());
                result.set("detected"sv, move(server));
            }

            if (auto self = weak_this.strong_ref())
                self->async_send_message("loadDetectedDNSServer"sv, move(result));
        })
        .when_rejected([weak_this = make_weak_ptr<SettingsUI>(), asked = data.as_object()](Error const& error) mutable {
            dbgln("Failed to detect the DNS server: {}", error);

            JsonObject result;
            result.set("asked"sv, move(asked));

            if (auto self = weak_this.strong_ref())
                self->async_send_message("loadDetectedDNSServer"sv, move(result));
        });
}

}
