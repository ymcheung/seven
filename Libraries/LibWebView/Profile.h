/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/Optional.h>
#include <AK/Vector.h>
#include <LibCore/BrowserVersion.h>
#include <LibWebView/Export.h>

namespace WebView {

constexpr inline auto DEFAULT_PROFILE_NAME = BROWSER_IS_RELEASE_BUILD ? "default"sv : "developer"sv;

struct ProfileSelection {
    Optional<ByteString> name {};
    Optional<ByteString> path {};
    bool temporary { false };
};

struct ProfileRoots {
    ByteString config;
    ByteString data;
    ByteString cache;
    ByteString runtime;
    ByteString temporary;
};

struct ProfilePaths {
    ByteString config;
    ByteString data;
    ByteString cache;
    ByteString runtime;
    ByteString identity;
};

class WEBVIEW_API Profile {
    AK_MAKE_NONCOPYABLE(Profile);

public:
    enum class Kind {
        Named,
        Custom,
        Temporary,
        Legacy,
    };

    Profile(Profile&&);
    Profile& operator=(Profile&&);
    ~Profile();

    static ErrorOr<Profile> create(ProfileSelection const&, ProfileRoots const&);
    static ErrorOr<Profile> create_legacy(ProfileRoots const&);
    static ErrorOr<ProfileRoots> standard_roots();
    static ErrorOr<Vector<ByteString>> named_profiles(ProfileRoots const&);
    static ErrorOr<Profile> create_named(StringView, ProfileRoots const&);
    static ByteString routing_identifier(StringView canonical_profile_root);
    static bool is_valid_name(StringView);

    ProfilePaths const& paths() const { return m_paths; }
    StringView identifier() const { return m_identifier; }
    Kind kind() const { return m_kind; }
    StringView display_name() const;
    bool is_temporary() const { return m_temporary_root.has_value(); }

    ErrorOr<Optional<ByteString>> sync_id() const;
    ErrorOr<ByteString> create_sync() const;
    ErrorOr<void> delete_sync(StringView expected_id) const;

private:
    Profile(ByteString identifier, ProfilePaths, Kind = Kind::Named, Optional<ByteString> temporary_root = {});
    void remove_temporary_root();

    ByteString m_identifier;
    ProfilePaths m_paths;
    Kind m_kind;
    Optional<ByteString> m_temporary_root;
};

}
