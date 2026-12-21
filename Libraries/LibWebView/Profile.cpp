/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/CharacterTypes.h>
#include <AK/Hex.h>
#include <AK/LexicalPath.h>
#include <AK/QuickSort.h>
#include <AK/Random.h>
#include <AK/ScopeGuard.h>
#include <AK/String.h>
#include <LibCore/Directory.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibCrypto/Hash/Hash.h>
#include <LibFileSystem/FileSystem.h>
#include <LibWebView/Process.h>
#include <LibWebView/Profile.h>
#include <LibWebView/ProfileAccess.h>

#if defined(AK_OS_WINDOWS)
#    include <AK/Windows.h>
#elif defined(AK_OS_LINUX)
#    include <fcntl.h>
#    include <sys/stat.h>
#endif

namespace WebView {

static ByteString profile_path(StringView root, StringView identifier)
{
    return LexicalPath::join(root, "Ladybird"sv, "Profiles"sv, identifier).string();
}

static ErrorOr<void> create_profile_directories(ProfilePaths const& paths)
{
    TRY(Core::Directory::create(paths.config, Core::Directory::CreateDirectories::Yes, 0700));
    TRY(Core::Directory::create(paths.data, Core::Directory::CreateDirectories::Yes, 0700));
    TRY(Core::Directory::create(paths.cache, Core::Directory::CreateDirectories::Yes, 0700));
    TRY(Core::Directory::create(paths.runtime, Core::Directory::CreateDirectories::Yes, 0700));
    return {};
}

Profile::Profile(ByteString identifier, ProfilePaths paths, Kind kind, Optional<ByteString> temporary_root)
    : m_identifier(move(identifier))
    , m_paths(move(paths))
    , m_kind(kind)
    , m_temporary_root(move(temporary_root))
{
}

Profile::Profile(Profile&& other)
    : m_identifier(move(other.m_identifier))
    , m_paths(move(other.m_paths))
    , m_kind(other.m_kind)
    , m_temporary_root(move(other.m_temporary_root))
{
    other.m_temporary_root.clear();
}

Profile& Profile::operator=(Profile&& other)
{
    if (this == &other)
        return *this;

    remove_temporary_root();
    m_identifier = move(other.m_identifier);
    m_paths = move(other.m_paths);
    m_kind = other.m_kind;
    m_temporary_root = move(other.m_temporary_root);
    other.m_temporary_root.clear();
    return *this;
}

Profile::~Profile()
{
    remove_temporary_root();
}

void Profile::remove_temporary_root()
{
    if (!m_temporary_root.has_value())
        return;
    if (FileSystem::exists(*m_temporary_root)) {
        if (auto result = FileSystem::remove(*m_temporary_root, FileSystem::RecursionMode::Allowed); result.is_error())
            warnln("Unable to remove temporary Ladybird profile '{}': {}", *m_temporary_root, result.error());
    }
    m_temporary_root.clear();
}

bool Profile::is_valid_name(StringView name)
{
    if (name.is_empty())
        return false;

    for (auto character : name.bytes()) {
        if (!is_ascii_lower_alpha(character) && !is_ascii_digit(character) && character != '_' && character != '-')
            return false;
    }
    return true;
}

ByteString Profile::routing_identifier(StringView canonical_profile_root)
{
    auto digest = Crypto::Hash::digest(Crypto::Hash::HashKind::SHA256, canonical_profile_root.bytes());
    return encode_hex(digest.bytes().slice(0, 16));
}

static constexpr auto admin_file_name = ".administrator"sv;

bool is_profile_admin(Profile const& profile)
{
    if (profile.kind() != Profile::Kind::Named)
        return profile.kind() == Profile::Kind::Legacy;

    auto path = LexicalPath(profile.paths().data).parent().append(admin_file_name).string();
    auto file = Core::File::open(path, Core::File::OpenMode::Read | Core::File::OpenMode::NoFollow);
    if (file.is_error())
        return false;
    auto stat = file.value()->stat();
    if (stat.is_error() || !S_ISREG(stat.value().st_mode) || stat.value().st_size != static_cast<off_t>(profile.identifier().length()))
        return false;
    auto bytes = file.value()->read_until_eof();
    return !bytes.is_error() && StringView { bytes.value() } == profile.identifier();
}

static Optional<u64> profile_creation_time(ByteString const& path)
{
#if defined(AK_OS_WINDOWS)
    auto wide_path = to_wide_string(path);
    WIN32_FILE_ATTRIBUTE_DATA data {};
    if (wide_path.is_error() || !GetFileAttributesExW(wide_path.value().data(), GetFileExInfoStandard, &data))
        return {};
    return (static_cast<u64>(data.ftCreationTime.dwHighDateTime) << 32) | data.ftCreationTime.dwLowDateTime;
#elif defined(AK_OS_MACOS)
    auto info = Core::System::stat(path);
    if (info.is_error())
        return {};
    auto time = info.value().st_birthtimespec;
    return static_cast<u64>(time.tv_sec) * 1'000'000'000 + time.tv_nsec;
#elif defined(AK_OS_LINUX) && defined(STATX_BTIME)
    struct statx info {};
    if (statx(AT_FDCWD, path.characters(), AT_SYMLINK_NOFOLLOW, STATX_BTIME, &info) != 0 || !(info.stx_mask & STATX_BTIME))
        return {};
    return static_cast<u64>(info.stx_btime.tv_sec) * 1'000'000'000 + info.stx_btime.tv_nsec;
#else
    (void)path;
    return {};
#endif
}

// An empty marker leaves administration unassigned when an older installation
// has no unambiguous first profile. Never promote a different profile on restart.
static ErrorOr<ByteString> initial_admin(ProfileRoots const& roots, ByteString const& first)
{
    auto names = TRY(Profile::named_profiles(roots));
    if (names.is_empty())
        return first;
    if (names.size() == 1)
        return names.first();
    ByteString selected;
    Optional<u64> oldest;
    for (auto const& name : names) {
        auto created = profile_creation_time(profile_path(roots.data, name));
        if (!created.has_value() || *created == 0)
            return ByteString {};
        if (!oldest.has_value() || *created < *oldest) {
            selected = name;
            oldest = created;
        } else if (*created == *oldest) {
            selected = {};
        }
    }
    return selected;
}

static ErrorOr<NonnullOwnPtr<Core::File>> lock_profile_metadata(StringView, StringView);

static ErrorOr<void> initialize_named_profile(ProfileRoots const& roots, ByteString const& identifier, ProfilePaths const& paths)
{
    auto directory = LexicalPath(paths.data).parent().string();
    auto marker = LexicalPath::join(directory, admin_file_name).string();
    if (FileSystem::exists(marker))
        return create_profile_directories(paths);

    TRY(Core::Directory::create(directory, Core::Directory::CreateDirectories::Yes, 0700));
    auto lock = TRY(lock_profile_metadata(directory, ".administrator.lock"sv));
    if (FileSystem::exists(marker))
        return create_profile_directories(paths);

    auto admin = TRY(initial_admin(roots, identifier));
    TRY(create_profile_directories(paths));
    auto temporary_path = ByteString::formatted("{}.{}", marker, generate_random_uuid());
    auto file = TRY(Core::File::open(temporary_path, Core::File::OpenMode::Write | Core::File::OpenMode::MustBeNew, 0600));
    ScopeGuard cleanup = [&] { (void)FileSystem::remove(temporary_path, FileSystem::RecursionMode::Disallowed); };
    TRY(file->write_until_depleted(admin.bytes()));
    file->close();
    return FileSystem::rename_without_replacing(marker, temporary_path);
}

ErrorOr<Profile> Profile::create(ProfileSelection const& selection, ProfileRoots const& roots)
{
    auto selector_count = static_cast<unsigned>(selection.name.has_value())
        + static_cast<unsigned>(selection.path.has_value())
        + static_cast<unsigned>(selection.temporary);
    if (selector_count > 1)
        return Error::from_string_literal("Profile selectors are mutually exclusive");

    if (selection.name.has_value() && !is_valid_name(*selection.name))
        return Error::from_string_literal("Profile names may only contain lowercase ASCII letters, digits, '_' and '-'");

    if (selection.path.has_value()) {
        auto root = LexicalPath { *selection.path };
        if (!root.is_absolute())
            return Error::from_string_literal("Profile path must be absolute");

        TRY(Core::Directory::create(root, Core::Directory::CreateDirectories::Yes, 0700));
        root = LexicalPath { TRY(FileSystem::real_path(root.string())) };
        auto canonical_root = root.string();
        ProfilePaths paths {
            .config = root.append("config"sv).string(),
            .data = root.append("data"sv).string(),
            .cache = root.append("cache"sv).string(),
            .runtime = root.append("runtime"sv).string(),
            .identity = canonical_root,
        };
        TRY(create_profile_directories(paths));
        return Profile { "custom"sv, move(paths), Kind::Custom };
    }

    if (selection.temporary) {
        TRY(Core::Directory::create(roots.temporary, Core::Directory::CreateDirectories::Yes, 0700));

        auto root = LexicalPath::join(roots.temporary, ByteString::formatted("ladybird-profile-{:016x}-{:016x}", get_random<u64>(), get_random<u64>())).string();
        TRY(Core::Directory::create(root, Core::Directory::CreateDirectories::Yes, 0700));
        root = TRY(FileSystem::real_path(root));

        ProfilePaths paths {
            .config = LexicalPath::join(root, "config"sv).string(),
            .data = LexicalPath::join(root, "data"sv).string(),
            .cache = LexicalPath::join(root, "cache"sv).string(),
            .runtime = LexicalPath::join(root, "runtime"sv).string(),
            .identity = root,
        };
        auto result = create_profile_directories(paths);
        if (result.is_error()) {
            MUST(FileSystem::remove(root, FileSystem::RecursionMode::Allowed));
            return result.release_error();
        }
        return Profile { "temporary"sv, move(paths), Kind::Temporary, move(root) };
    }

    auto identifier = selection.name.value_or(DEFAULT_PROFILE_NAME);

    ProfilePaths paths {
        .config = profile_path(roots.config, identifier),
        .data = profile_path(roots.data, identifier),
        .cache = profile_path(roots.cache, identifier),
        .runtime = profile_path(roots.runtime, identifier),
        .identity = profile_path(roots.data, identifier),
    };

    TRY(initialize_named_profile(roots, identifier, paths));
    paths.identity = TRY(FileSystem::real_path(paths.identity));
    return Profile { move(identifier), move(paths) };
}

ErrorOr<Profile> Profile::create_legacy(ProfileRoots const& roots)
{
    ProfilePaths paths {
        .config = LexicalPath::join(roots.config, "Ladybird"sv).string(),
        .data = LexicalPath::join(roots.data, "Ladybird"sv).string(),
        .cache = LexicalPath::join(roots.cache, "Ladybird"sv).string(),
        .runtime = roots.runtime,
        .identity = LexicalPath::join(roots.data, "Ladybird"sv).string(),
    };

    TRY(create_profile_directories(paths));
    paths.identity = TRY(FileSystem::real_path(paths.identity));
    return Profile { "legacy"sv, move(paths), Kind::Legacy };
}

ErrorOr<ProfileRoots> Profile::standard_roots()
{
    ProfileRoots roots {
        .config = Core::StandardPaths::config_directory(),
        .data = Core::StandardPaths::user_data_directory(),
        .cache = Core::StandardPaths::cache_directory(),
        .runtime = TRY(Core::StandardPaths::runtime_directory()),
        .temporary = Core::StandardPaths::tempfile_directory(),
    };
#if defined(AK_OS_WINDOWS)
    // These StandardPaths already contain Ladybird on Windows.
    roots.data = LexicalPath { roots.data }.parent().string();
    roots.cache = LexicalPath { roots.cache }.parent().string();
#endif
    return roots;
}

ErrorOr<Vector<ByteString>> Profile::named_profiles(ProfileRoots const& roots)
{
    Vector<ByteString> names;
    auto directory = LexicalPath::join(roots.data, "Ladybird"sv, "Profiles"sv).string();
    Core::DirIterator iterator { directory, Core::DirIterator::SkipDots };
    while (iterator.has_next()) {
        auto entry = iterator.next().release_value();
        if (entry.type == Core::DirectoryEntry::Type::Directory && is_valid_name(entry.name))
            names.append(move(entry.name));
    }
    if (iterator.has_error() && !(iterator.error().is_errno() && iterator.error().code() == ENOENT))
        return iterator.error();
    quick_sort(names);
    return names;
}

static ErrorOr<NonnullOwnPtr<Core::File>> lock_profile_metadata(StringView directory, StringView name)
{
    auto file = TRY(Core::File::open(LexicalPath::join(directory, name).string(), Core::File::OpenMode::ReadWrite | Core::File::OpenMode::NoFollow, 0600));
    if (!TRY(file->try_lock_until_closed()))
        return Error::from_string_literal("Profile metadata is busy. Please try again.");
    return file;
}

ErrorOr<Profile> Profile::create_named(StringView name, ProfileRoots const& roots)
{
    if (!is_valid_name(name))
        return Error::from_string_literal("Profile names may only contain lowercase ASCII letters, digits, '_' and '-'");

    auto directory = LexicalPath::join(roots.config, "Ladybird"sv, "Profiles"sv).string();
    TRY(Core::Directory::create(directory, Core::Directory::CreateDirectories::Yes, 0700));
    auto lock = TRY(lock_profile_metadata(directory, ".profiles.lock"sv));
    for (auto const* root : { &roots.config, &roots.data, &roots.cache, &roots.runtime }) {
        auto path = profile_path(*root, name);
        if (FileSystem::exists(path) || FileSystem::is_link(path))
            return Error::from_string_literal("A profile with that name already exists");
    }
    return create(ProfileSelection { .name = name.to_byte_string() }, roots);
}

ErrorOr<void> delete_standard_profile(Profile const& admin, StringView name)
{
    if (admin.kind() != Profile::Kind::Named || !is_profile_admin(admin))
        return Error::from_string_literal("Profile management is unavailable");
    if (!Profile::is_valid_name(name) || name == admin.identifier())
        return Error::from_string_literal("Choose a Standard profile to delete");

    auto roots = TRY(Profile::standard_roots());
    auto directory = LexicalPath::join(roots.config, "Ladybird"sv, "Profiles"sv).string();
    auto lock = TRY(lock_profile_metadata(directory, ".profiles.lock"sv));
    if (admin.paths().data != profile_path(roots.data, admin.identifier()) || !TRY(Profile::named_profiles(roots)).contains_slow(name.to_byte_string()))
        return Error::from_string_literal("The named profile does not exist");

    auto runtime = profile_path(roots.runtime, name);
    Vector<ByteString> paths;
    for (auto const* root : { &roots.cache, &roots.config, &roots.data, &roots.runtime }) {
        auto path = profile_path(*root, name);
        if (FileSystem::is_link(path))
            return Error::from_string_literal("Cannot delete a linked profile directory");
        if (FileSystem::exists(path) && !paths.contains_slow(path))
            paths.append(move(path));
    }

    // Serialize with BrowserProcess::connect, including when the profile has only hidden windows.
    OwnPtr<Core::File> startup_lock;
    if (FileSystem::exists(runtime)) {
        startup_lock = TRY(lock_profile_metadata(runtime, "startup.lock"sv));
        auto pid_path = TRY(Process::paths_for_process("Ladybird"sv, runtime)).pid_path;
        if (TRY(Process::get_process_pid("Ladybird"sv, pid_path)).has_value())
            return Error::from_string_literal("This profile is running. Switch to it and quit it before deleting it.");
    }

    // Stage all roots before erasing anything. Some platforms share the cache and data roots.
    auto suffix = generate_random_uuid();
    Vector<ByteString> staged;
    ArmedScopeGuard rollback = [&] {
        for (size_t i = 0; i < staged.size(); ++i)
            (void)FileSystem::rename_without_replacing(paths[i], staged[i]);
    };
    for (auto const& path : paths) {
        auto destination = LexicalPath(path).parent().append(ByteString::formatted(".deleted-{}", suffix)).string();
#if defined(AK_OS_WINDOWS)
        // Windows refuses to move a directory containing an open lock file.
        // The runtime root is last, after the profile data has been moved.
        if (path == runtime)
            startup_lock = nullptr;
#endif
        TRY(FileSystem::rename_without_replacing(destination, path));
        staged.append(move(destination));
    }
    rollback.disarm();
    startup_lock = nullptr;
    for (auto const& path : staged)
        TRY(FileSystem::remove(path, FileSystem::RecursionMode::Allowed));
    return {};
}

StringView Profile::display_name() const
{
    switch (m_kind) {
    case Kind::Named:
        return m_identifier;
    case Kind::Custom:
        return "Custom profile"sv;
    case Kind::Temporary:
        return "Temporary profile"sv;
    case Kind::Legacy:
        return "Default profile"sv;
    }
    VERIFY_NOT_REACHED();
}

static ErrorOr<Optional<ByteString>> read_sync_id(StringView config_directory)
{
    auto path = LexicalPath::join(config_directory, "profile-sync-id"sv).string();
    auto file = Core::File::open(path, Core::File::OpenMode::Read | Core::File::OpenMode::NoFollow);
    if (file.is_error()) {
        if (file.error().is_errno() && file.error().code() == ENOENT)
            return Optional<ByteString> {};
        return file.release_error();
    }
    auto stat = TRY(file.value()->stat());
    if (!S_ISREG(stat.st_mode) || stat.st_size != 36)
        return Error::from_string_literal("The profile sync ID is invalid");
    auto bytes = TRY(file.value()->read_until_eof());
    auto id = StringView { bytes };
    if (id.length() != 36)
        return Error::from_string_literal("The profile sync ID is invalid");
    for (size_t i = 0; i < id.length(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (id[i] != '-')
                return Error::from_string_literal("The profile sync ID is invalid");
        } else if (!is_ascii_hex_digit(id[i])) {
            return Error::from_string_literal("The profile sync ID is invalid");
        }
    }
    return Optional<ByteString> { id.to_byte_string() };
}

ErrorOr<Optional<ByteString>> Profile::sync_id() const
{
    if (is_temporary())
        return Optional<ByteString> {};
    auto lock = TRY(lock_profile_metadata(paths().config, ".profile-sync.lock"sv));
    return read_sync_id(paths().config);
}

ErrorOr<ByteString> Profile::create_sync() const
{
    if (is_temporary())
        return Error::from_string_literal("Temporary profiles cannot sync");
    auto lock = TRY(lock_profile_metadata(paths().config, ".profile-sync.lock"sv));
    if (auto id = TRY(read_sync_id(paths().config)); id.has_value())
        return id.release_value();

    auto id = generate_random_uuid().to_byte_string();
    auto destination = LexicalPath::join(paths().config, "profile-sync-id"sv).string();
    auto temporary_path = ByteString::formatted("{}.{}", destination, id);
    auto file = TRY(Core::File::open(temporary_path, Core::File::OpenMode::Write | Core::File::OpenMode::MustBeNew, 0600));
    ScopeGuard cleanup = [&] { (void)FileSystem::remove(temporary_path, FileSystem::RecursionMode::Disallowed); };
    TRY(file->write_until_depleted(id.bytes()));
    file->close();
    TRY(FileSystem::rename_without_replacing(destination, temporary_path));
    return id;
}

ErrorOr<void> Profile::delete_sync(StringView expected_id) const
{
    if (is_temporary())
        return Error::from_string_literal("Temporary profiles cannot sync");
    auto lock = TRY(lock_profile_metadata(paths().config, ".profile-sync.lock"sv));
    auto id = TRY(read_sync_id(paths().config));
    if (!id.has_value())
        return {};
    if (id != expected_id)
        return Error::from_string_literal("The profile sync ID changed. Please try again.");
    return FileSystem::remove(LexicalPath::join(paths().config, "profile-sync-id"sv).string(), FileSystem::RecursionMode::Disallowed);
}

}
