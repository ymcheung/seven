/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWebView/ProfileAccess.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/Spaces.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/SystemAppearance.h>

#include <QComboBox>
#include <QDeadlineTimer>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QWindow>
#include <QSharedMemory>
#include <QTimer>
#include <QUuid>
#include <QTextBoundaryFinder>
#include <QThread>
#include <QToolButton>
#include <QVariantAnimation>
#include <QWheelEvent>

#if defined(AK_OS_WINDOWS)
#    include <AK/Windows.h>
#endif

namespace Ladybird {

static constexpr char const* colors[] = { "#7385df", "#28a597", "#d38c39", "#cb709b", "#9574d3", "#659d53" };

static QString profiles_path(WebView::ProfileRoots const& roots)
{
    return QDir(qstring_from_ak_string(roots.data)).filePath("Ladybird/Profiles");
}

OwnPtr<SpaceStore> SpaceStore::create(StringView identifier, StringView data_directory)
{
    auto profile = qstring_from_ak_string(identifier);
    auto directory = qstring_from_ak_string(data_directory);
    auto roots = WebView::Profile::standard_roots();
    // A custom profile can also be called "custom". Only named profiles
    // whose data directory is in the standard tree participate in switching.
    if (!roots.is_error() && WebView::Profile::is_valid_name(identifier)
        && QDir(directory) == QDir(profiles_path(roots.value()) + "/" + profile))
        return make<SpaceStore>(profile, directory, roots.release_value());
    return make<SpaceStore>(profile, directory, Optional<WebView::ProfileRoots> {});
}

SpaceStore::SpaceStore(QString profile, QString directory, Optional<WebView::ProfileRoots> roots)
    : m_profile(profile)
    , m_directory(directory)
    , m_roots(move(roots))
{
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &SpaceStore::refresh);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &SpaceStore::refresh);
    refresh();
}

static bool valid_space(Space const& space)
{
    return !space.name.trimmed().isEmpty() && space.name.size() <= 48 && space.icon.size() <= 16
        && space.color >= 0 && space.color < static_cast<int>(std::size(colors));
}

static constexpr int max_catalog_size = 256 * 1024;

static bool read_spaces(QString const& path, QString const& profile, QList<Space>& spaces)
{
    QFile file(path);
    if (!file.exists())
        return true;
    if (!file.open(QIODevice::ReadOnly))
        return false;
    auto json = QJsonDocument::fromJson(file.read(max_catalog_size + 1));
    if (!file.atEnd() || !json.isArray() || json.array().isEmpty())
        return false;
    QSet<u32> ids;
    QList<Space> parsed;
    for (auto const& entry : json.array()) {
        auto obj = entry.toObject();
        auto id = obj.value("id").toInteger(-1);
        if (id < 0 || id > UINT32_MAX || ids.contains(id))
            return false;
        Space space { profile, static_cast<u32>(id), obj.value("name").toString(), obj.value("icon").toString(), obj.value("color").toInt(-1), obj.value("pinned").toBool() };
        if (!valid_space(space))
            return false;
        ids.insert(space.id);
        parsed.append(space);
    }
    if (parsed.first().id != 0)
        return false;
    spaces.append(parsed);
    return true;
}

void SpaceStore::refresh()
{
    QStringList profiles { m_profile };
    QStringList watch;
    if (m_roots.has_value()) {
        watch.append(profiles_path(*m_roots));
        auto names = WebView::Profile::named_profiles(*m_roots);
        if (!names.is_error()) {
            for (auto const& name : names.value()) {
                auto profile = qstring_from_ak_string(name);
                if (profile != m_profile)
                    profiles.append(profile);
            }
        }
    }
    profiles.sort();
    QMap<QString, QString> avatars;
    QList<Space> spaces;
    for (auto const& profile : profiles) {
        auto directory = profile == m_profile ? m_directory : profiles_path(*m_roots) + "/" + profile;
        auto config = m_roots.has_value()
            ? QDir(qstring_from_ak_string(m_roots->config)).filePath("Ladybird/Profiles/" + profile)
            : QDir(directory).absoluteFilePath("../config");
        auto avatar_path = config + "/Avatar.json";
        watch.append(QFile::exists(avatar_path) ? avatar_path : config);
        avatars.insert(profile, qstring_from_ak_string(WebView::read_profile_avatar(ak_byte_string_from_qstring(config))));
        auto path = directory + "/Spaces.json";
        watch.append(QFile::exists(path) ? path : directory);
        auto count = spaces.size();
        auto ok = read_spaces(path, profile, spaces);
        if (profile == m_profile)
            m_writable = ok;
        if (spaces.size() == count)
            spaces.append({ profile, 0, profile.left(48), {}, static_cast<int>(qHash(profile, 0) % std::size(colors)) });
    }
    auto watched = m_watcher.directories() + m_watcher.files();
    for (auto const& path : watched) {
        if (!watch.contains(path))
            m_watcher.removePath(path);
    }
    for (auto const& path : watch) {
        if (!watched.contains(path))
            m_watcher.addPath(path);
    }
    if (spaces != m_spaces || avatars != m_avatars) {
        m_avatars = move(avatars);
        m_spaces = spaces;
        emit changed();
    }
}

Optional<Space> SpaceStore::find(QString const& profile, u32 id) const
{
    for (auto const& space : m_spaces) {
        if (space.profile == profile && space.id == id)
            return space;
    }
    return {};
}

// Selection belongs to the profile that launched the frame. Its destination
// may be in another profile, where the same numeric ID has a different meaning.
Optional<Space> SpaceStore::last_space() const
{
    QFile file(m_directory + "/LastSpace.json");
    if (!file.open(QIODevice::ReadOnly) || file.size() > 4096)
        return {};
    auto object = QJsonDocument::fromJson(file.readAll()).object();
    auto id = object.value("id").toInteger(-1);
    if (id < 0 || id > UINT32_MAX || !object.value("profile").isString())
        return {};
    return find(object.value("profile").toString(), static_cast<u32>(id));
}

Optional<Space> SpaceStore::startup_space(Optional<Space> const& saved, u32 restored_id) const
{
    if (saved.has_value() && saved->in_sidebar())
        return saved;
    auto restored = find(m_profile, restored_id);
    if (restored.has_value() && restored->in_sidebar())
        return restored;
    Optional<Space> first;
    for (auto const& space : m_spaces) {
        if (!space.in_sidebar())
            continue;
        if (space.profile == m_profile)
            return space;
        if (!first.has_value())
            first = space;
    }
    if (first.has_value())
        return first;
    return saved.has_value() ? saved : find(m_profile, 0);
}

void SpaceStore::remember_space(Space const& space)
{
    auto last = last_space();
    if (last.has_value() && last->profile == space.profile && last->id == space.id)
        return;
    QSaveFile file(m_directory + "/LastSpace.json");
    auto bytes = QJsonDocument(QJsonObject { { "profile", space.profile }, { "id", static_cast<qint64>(space.id) } }).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        qWarning("Could not save the selected Space");
}

bool SpaceStore::save(Space const& space)
{
    if (space.profile != m_profile || !valid_space(space))
        return false;
    auto spaces = m_spaces;
    for (auto& existing : spaces) {
        if (existing.profile == m_profile && existing.id == space.id) {
            if (!existing.id && existing.pinned && !space.pinned)
                return false;
            existing = space;
            return write(spaces);
        }
    }
    spaces.append(space);
    return write(spaces);
}

static bool can_remove_space(SpaceStore const& store, QString const& profile, u32 id)
{
    if (!id)
        return false;
    for (auto const& space : store.spaces()) {
        if (space.profile == profile && space.id != id && space.in_sidebar())
            return true;
    }
    return false;
}

bool SpaceStore::remove(u32 id)
{
    if (!can_remove_space(*this, m_profile, id))
        return false;
    auto spaces = m_spaces;
    return spaces.removeIf([&](auto const& space) { return space.profile == m_profile && space.id == id; }) && write(spaces);
}

bool SpaceStore::write(QList<Space> const& spaces)
{
    if (!m_writable)
        return false;
    QJsonArray array;
    for (auto const& space : spaces) {
        if (space.profile == m_profile)
            array.append(QJsonObject { { "id", static_cast<qint64>(space.id) }, { "name", space.name }, { "icon", space.icon }, { "color", space.color }, { "pinned", space.pinned } });
    }
    auto bytes = QJsonDocument(array).toJson(QJsonDocument::Compact);
    if (bytes.size() > max_catalog_size)
        return false;
#if defined(AK_OS_WINDOWS)
    // Another reader can briefly block atomic replacement on Windows.
    constexpr int max_retries = 2;
#else
    constexpr int max_retries = 0;
#endif
    for (int attempt = 0;; ++attempt) {
        QSaveFile file(m_directory + "/Spaces.json");
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
            return false;
        if (file.commit())
            break;
        qWarning() << "Could not commit Spaces.json:" << file.errorString();
        if (file.error() != QFileDevice::RenameError || attempt >= max_retries)
            return false;
        QThread::msleep(10);
    }
    refresh();
    return true;
}

#if defined(AK_OS_WINDOWS)
// One native frame hosts all profiles. Each profile owns a single tab strip
// and runs its Hub in its own process, regardless of how many Spaces it has.
static constexpr auto pane_property = L"Seven.SpacePane";
static constexpr auto active_property = L"Seven.ActivePane";

static std::wstring profile_key(QString const& profile)
{
    return (QStringLiteral("Seven.Profile.") + profile).toStdWString();
}

unsigned space_activation_message()
{
    static auto message = RegisterWindowMessageW(L"Seven.ActivateSpace");
    return message;
}

static std::wstring space_key(QString const& profile, u32 id)
{
    return QStringLiteral("Seven.Space.%1.%2").arg(profile).arg(id).toStdWString();
}

static HWND space_frame(QWidget& window)
{
    auto handle = reinterpret_cast<HWND>(window.winId());
    return GetAncestor(handle, GA_ROOT);
}

static void resize_space_pane(HWND frame)
{
    auto pane = static_cast<HWND>(GetPropW(frame, active_property));
    if (!pane || GetParent(pane) != frame)
        return;
    RECT rect {};
    GetClientRect(frame, &rect);
    SetWindowPos(pane, HWND_TOP, 0, 0, rect.right, rect.bottom, SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

unsigned space_selection_message()
{
    static auto message = RegisterWindowMessageW(L"Seven.SpaceSelected");
    return message;
}

unsigned space_slide_message()
{
    static auto message = RegisterWindowMessageW(L"Seven.SpaceSlide");
    return message;
}

static void select_space_pane(HWND frame, HWND pane, bool animate = true)
{
    auto previous = static_cast<HWND>(GetPropW(frame, active_property));
    if (!previous || GetParent(previous) != frame)
        previous = frame;
    if (pane == previous)
        return;

    if (pane == frame) {
        RemovePropW(frame, active_property);
    } else {
        SetPropW(frame, active_property, pane);
        resize_space_pane(frame);
        ShowWindowAsync(pane, SW_SHOWNA);
    }
    if (previous != frame)
        ShowWindowAsync(previous, SW_HIDE);
    SetFocus(pane);
    // Closing the frame briefly exposes each pane for beforeunload checks.
    if (animate)
        PostMessageW(frame, space_selection_message(), 0, 0);
    if (!animate || SystemAppearance::prefers_reduced_motion())
        return;

    // Tell the destination profile which side to enter from. Its own Qt
    // thread animates only the tab list, never the frame or the Space row.
    for (auto const& space : Application::the().spaces()->spaces()) {
        auto key = space_key(space.profile, space.id);
        if (GetPropW(previous, key.c_str()) || GetPropW(pane, key.c_str())) {
            PostMessageW(pane, space_slide_message(), GetPropW(previous, key.c_str()) != nullptr, 0);
            break;
        }
    }
}

static HWND loaded_profile(HWND frame, QString const& profile)
{
    auto key = profile_key(profile);
    if (GetPropW(frame, key.c_str()) == frame)
        return frame;
    for (auto pane = GetWindow(frame, GW_CHILD); pane; pane = GetWindow(pane, GW_HWNDNEXT)) {
        if (GetPropW(pane, pane_property) == frame && GetPropW(pane, key.c_str()) == frame)
            return pane;
    }
    return nullptr;
}

void SpaceBar::receive_activation(u32 id, WId sender)
{
    auto frame = space_frame(m_window);
    auto pane = reinterpret_cast<HWND>(m_window.winId());
    auto active = static_cast<HWND>(GetPropW(frame, active_property));
    if (reinterpret_cast<HWND>(sender) != (active ? active : frame) || loaded_profile(frame, m_store.profile()) != pane)
        return;
    m_store.refresh();
    if (!m_store.find(m_store.profile(), id).has_value())
        return;
    m_window.switch_space(id);
    select_space_pane(frame, pane);
}

static bool attach_space(BrowserWindow& target, HWND frame, QString const& profile)
{
    auto pane = reinterpret_cast<HWND>(target.winId());
    if (pane == frame)
        return false;
    auto style = GetWindowLongPtrW(pane, GWL_STYLE);
    auto child_style = (style & ~(WS_POPUP | WS_OVERLAPPEDWINDOW)) | WS_CHILD | WS_CLIPSIBLINGS;
    SetWindowLongPtrW(pane, GWL_STYLE, child_style);
    SetParent(pane, frame);
    if (GetParent(pane) != frame) {
        SetWindowLongPtrW(pane, GWL_STYLE, style);
        return false;
    }
    SetPropW(pane, pane_property, frame);
    SetPropW(pane, profile_key(profile).c_str(), frame);
    SetPropW(pane, space_key(profile, target.space_id()).c_str(), frame);
    target.show();
    select_space_pane(frame, pane);
    return true;
}

static bool valid_space_frame(HWND frame, QString const& token)
{
    if (!frame || GetAncestor(frame, GA_ROOT) != frame || !GetPropW(frame, token.toStdWString().c_str()))
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(frame, &pid);
    auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;
    wchar_t path[MAX_PATH];
    DWORD size = MAX_PATH;
    auto ok = QueryFullProcessImageNameW(process, 0, path, &size);
    CloseHandle(process);
    return ok && QDir::fromNativeSeparators(QString::fromWCharArray(path, size)).compare(QCoreApplication::applicationFilePath(), Qt::CaseInsensitive) == 0;
}
#endif

bool forward_space_frame_action(QWidget& widget, SpaceFrameAction action)
{
#if defined(AK_OS_WINDOWS)
    auto pane = reinterpret_cast<HWND>(widget.window()->internalWinId());
    if (!pane || !GetPropW(pane, pane_property))
        return false;
    auto frame = GetAncestor(pane, GA_ROOT);
    switch (action) {
    case SpaceFrameAction::Minimize:
        return PostMessageW(frame, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    case SpaceFrameAction::ToggleMaximized:
        return PostMessageW(frame, WM_SYSCOMMAND, IsZoomed(frame) ? SC_RESTORE : SC_MAXIMIZE, 0);
    case SpaceFrameAction::Move:
        ReleaseCapture();
        return PostMessageW(frame, WM_NCLBUTTONDOWN, HTCAPTION, GetMessagePos());
    case SpaceFrameAction::Close:
        return PostMessageW(frame, WM_CLOSE, 0, 0);
    }
#else
    (void)widget;
    (void)action;
#endif
    return false;
}

static BrowserWindow* profile_window()
{
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = qobject_cast<BrowserWindow*>(widget);
        if (window && (window->isVisible() || window->property("parkedSpace").toBool()) && window->is_regular_window() && window->is_private() == WebView::IsPrivate::No)
            return window;
    }
    return nullptr;
}

// The two profiles have independent browser processes. Only share placement and an
// acknowledgement, so a failed launch never strands the user in a hidden window.
static SpacePlacement placement_of(BrowserWindow& window)
{
    auto rect = window.normalGeometry();
    SpacePlacement placement { rect.x(), rect.y(), rect.width(), rect.height(), window.isMaximized(), 0 };
#if defined(AK_OS_WINDOWS)
    auto frame = space_frame(window);
    placement.frame = reinterpret_cast<WId>(frame);
    if (frame == reinterpret_cast<HWND>(window.winId())) {
        auto const& profile = Application::the().spaces()->profile();
        SetPropW(frame, profile_key(profile).c_str(), frame);
        SetPropW(frame, space_key(profile, window.space_id()).c_str(), frame);
    }
#endif
    return placement;
}

static void park_space(BrowserWindow& window)
{
    window.setProperty("parkedSpace", true);
    window.hide();
}

bool restore_parked_space()
{
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = qobject_cast<BrowserWindow*>(widget);
        if (!window || !window->property("parkedSpace").toBool() || !window->is_regular_window() || window->is_private() != WebView::IsPrivate::No)
            continue;
        window->setProperty("parkedSpace", false);
        window->show();
        window->bring_to_front();
        if (auto* bar = window->tab_widget().space_bar())
            bar->remember_selection();
        return true;
    }
    return false;
}

static void confirm_space_removal(BrowserWindow& window, Space const& target, bool returning_to_sender = false)
{
    auto* store = Application::the().spaces();
    if (!target.id || !store || store->profile() != target.profile)
        return;
    store->refresh();
    auto space = store->find(target.profile, target.id);
    if (!space.has_value() || *space != target || !can_remove_space(*store, target.profile, target.id))
        return;
    auto home = store->find(target.profile, 0);
    if (!home.has_value())
        return;
    QMessageBox question(QMessageBox::Question, SpaceBar::tr("Delete Space"),
        SpaceBar::tr("Delete “%1” from profile “%2”? Its tabs will move to “%3”.").arg(target.name, target.profile, home->name),
        QMessageBox::Yes | QMessageBox::No, &window);
    question.setTextFormat(Qt::PlainText);
    question.setDefaultButton(QMessageBox::No);
    if (question.exec() != QMessageBox::Yes)
        return;

    store->refresh();
    auto latest = store->find(target.profile, target.id);
    if (!latest.has_value() || *latest != target)
        return;
    bool was_active = window.space_id() == target.id;
    auto row = store->spaces();
    row.removeIf([](auto const& space) { return !space.in_sidebar(); });
    auto index = row.indexOf(target);
    if (!store->remove(target.id)) {
        QMessageBox::warning(&window, SpaceBar::tr("Spaces"), SpaceBar::tr("Could not delete this Space."));
        return;
    }
    // The same profile can also have explicitly opened windows. None may
    // retain a tab collection under a deleted catalog entry.
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* local = qobject_cast<BrowserWindow*>(widget);
        if (local && local->is_regular_window() && local->is_private() == WebView::IsPrivate::No)
            local->retire_space(target.id);
    }
    if (was_active && !returning_to_sender && index >= 0 && row.size() > 1) {
        auto const& next = row.at(index > 0 ? index - 1 : 1);
        if (auto* bar = window.tab_widget().space_bar())
            bar->activate(next);
    }
}

static void add_default_to_sidebar(SpaceStore& store, BrowserWindow& window)
{
    auto home = store.find(store.profile(), 0);
    if (!home.has_value() || home->pinned)
        return;
    home->pinned = true;
    if (!store.save(*home))
        QMessageBox::warning(&window, SpaceBar::tr("Spaces"), SpaceBar::tr("Could not update the sidebar."));
}

static bool activate_space(u32 id, BrowserWindow* source = nullptr, Optional<SpacePlacement> placement = {})
{
    auto& app = Application::the();
    auto* store = app.spaces();
    if (!store || !store->find(store->profile(), id).has_value())
        return false;

#if defined(AK_OS_WINDOWS)
    auto frame = placement.has_value() ? reinterpret_cast<HWND>(placement->frame) : nullptr;
    auto sender = frame ? static_cast<HWND>(GetPropW(frame, active_property)) : nullptr;
    if (!sender)
        sender = frame;
#endif
    auto activated = [&](BrowserWindow& window) {
        // A request from another profile may open a prompt, but only the
        // owning profile can confirm and change its catalog.
        if (placement.has_value() && placement->action != SpaceBar::Action::Switch) {
            auto action = placement->action;
            auto space = store->find(store->profile(), id);
            if (space.has_value())
                QTimer::singleShot(0, &window, [=, &window, target = *space] {
                    if (action == SpaceBar::Action::AddDefault && !target.id) {
                        add_default_to_sidebar(*store, window);
                        return;
                    }
                    if (action == SpaceBar::Action::EditDefault && !target.id) {
                        if (auto* bar = window.tab_widget().space_bar())
                            bar->edit_space(false, target.id);
                    } else if (action == SpaceBar::Action::ConfirmRemoval) {
#if defined(AK_OS_WINDOWS)
                        confirm_space_removal(window, target, true);
#else
                        confirm_space_removal(window, target);
#endif
                    }
#if defined(AK_OS_WINDOWS)
                    if (IsWindow(frame) && (sender == frame || GetPropW(sender, pane_property) == frame))
                        select_space_pane(frame, sender);
#endif
                });
        }
        return true;
    };
    auto* target = profile_window();
#if defined(AK_OS_WINDOWS)
    if (placement.has_value()) {
        if (auto pane = loaded_profile(frame, store->profile())) {
            auto* local = qobject_cast<BrowserWindow*>(QWidget::find(reinterpret_cast<WId>(pane)));
            if (!local)
                return false;
            local->switch_space(id);
            select_space_pane(frame, pane);
            return activated(*local);
        }
        if (source && !source->isVisible() && source->is_regular_window() && source->is_private() == WebView::IsPrivate::No)
            target = source;
        if (target && GetPropW(reinterpret_cast<HWND>(target->internalWinId()), pane_property))
            target = nullptr;
        if (target)
            target->switch_space(id);
        bool created = !target;
        if (!target) {
            WindowConfiguration configuration;
            configuration.space_id = id;
            target = &app.new_window({ Application::settings().new_tab_page_url() }, configuration, BrowserWindow::IsPopupWindow::No, WebView::IsPrivate::No, {}, ShowWindow::No);
        }
        if (!Application::settings().tab_settings().vertical_tabs_enabled) {
            target->tab_widget().set_vertical_tabs_enabled(true);
            target->tab_widget().set_vertical_tabs_expanded(true);
        }
        if (attach_space(*target, frame, store->profile()))
            return activated(*target);
        if (created)
            target->close();
        return false;
    }
#endif
    if (!target && source && !source->isVisible() && source->is_regular_window() && source->is_private() == WebView::IsPrivate::No)
        target = source;
    if (!target) {
        auto configuration = app.configuration_for_new_window();
        configuration.space_id = id;
        if (placement.has_value()) {
            configuration.x = placement->x;
            configuration.y = placement->y;
            configuration.width = placement->width;
            configuration.height = placement->height;
            configuration.maximized = placement->maximized != 0;
        }
        target = &app.new_window({ Application::settings().new_tab_page_url() }, configuration);
    } else {
        target->switch_space(id);
        if (placement.has_value()) {
            target->setWindowState(Qt::WindowNoState);
            target->setGeometry(placement->x, placement->y, placement->width, placement->height);
        }
        target->setProperty("parkedSpace", false);
        if (placement.has_value() && placement->maximized)
            target->showMaximized();
        else
            target->show();
    }
    // Keep a way back even when this profile normally uses horizontal tabs.
    if (!Application::settings().tab_settings().vertical_tabs_enabled) {
        target->tab_widget().set_vertical_tabs_enabled(true);
        target->tab_widget().set_vertical_tabs_expanded(true);
    }
    target->bring_to_front();
    if (source && target != source && source->is_regular_window() && source->is_private() == WebView::IsPrivate::No)
        park_space(*source);
    return activated(*target);
}

// Only the launch and single-instance handoff paths interpret this request.
// It can select a local Space, never a profile, a URL to load or a Settings action.
bool handle_space_request(ReadonlySpan<URL::URL> urls, WindowConfiguration const* startup)
{
    if (urls.size() != 1)
        return false;
    auto url = urls.first().serialize();
    constexpr auto prefix = "about:seven-space-"sv;
    if (!url.bytes_as_string_view().starts_with(prefix))
        return false;
    auto request = qstring_from_ak_string(url).mid(prefix.length());
    bool valid = false;
    auto id = request.section('-', 0, 0).toUInt(&valid);
    auto* store = Application::the().spaces();
    if (!store || !valid)
        return false;
    store->refresh();
    if (!request.contains('-')) {
        if (startup)
            return false;
        activate_space(store->find(store->profile(), id).has_value() ? id : 0);
        return true;
    }
    auto token = QUuid::fromString(request.section('-', 1));
    if (token.isNull() || !store->find(store->profile(), id).has_value())
        return false;
    QSharedMemory message("SevenSpace-" + token.toString(QUuid::WithoutBraces));
    if (!message.attach() || message.size() < static_cast<qsizetype>(sizeof(SpacePlacement)) || !message.lock())
        return false;
    auto placement = *static_cast<SpacePlacement const*>(message.constData());
    message.unlock();
#if defined(AK_OS_WINDOWS)
    if (!valid_space_frame(reinterpret_cast<HWND>(placement.frame), token.toString(QUuid::WithoutBraces)))
        return false;
#endif
    auto& app = Application::the();
    auto* source = startup ? app.restore_previous_session(*startup, ShowWindow::No) : app.non_private_window_if_any();
    if (!activate_space(id, source, placement))
        return false;
    if (message.lock()) {
        static_cast<SpacePlacement*>(message.data())->ready = 1;
        message.unlock();
    }
    return true;
}

static QString label(Space const& space)
{
    if (space.name == space.profile)
        return space.name;
    return QStringLiteral("%1 · %2").arg(space.name, space.profile);
}

static QString symbol(Space const& space)
{
    if (space.icon.isEmpty())
        return space.id ? QStringLiteral("🌐") : QStringLiteral("🏠");
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, space.icon);
    return space.icon.left(finder.toNextBoundary());
}

SpaceBar::SpaceBar(BrowserWindow& window, SpaceStore& store)
    : QWidget(&window)
    , m_window(window)
    , m_store(store)
{
    setObjectName("SidebarSpaces");
    setAccessibleName(tr("Spaces"));
    setFixedHeight(38);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 3, 0, 3);
    layout->setSpacing(3);
    m_strip = new QScrollArea(this);
    m_strip->setFrameShape(QFrame::NoFrame);
    m_strip->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_strip->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_strip->setWidgetResizable(true);
    m_strip->setFocusPolicy(Qt::NoFocus);
    m_strip->viewport()->installEventFilter(this);
    auto* icons = new QWidget;
    m_strip->setWidget(icons);
    m_strip->setAutoFillBackground(false);
    m_strip->viewport()->setAutoFillBackground(false);
    icons->setAutoFillBackground(false);
    m_row = new QHBoxLayout(icons);
    m_row->setSizeConstraint(QLayout::SetMinAndMaxSize);
    m_row->setContentsMargins(0, 0, 0, 0);
    m_row->setSpacing(3);
    layout->addWidget(m_strip, 1);
    auto* add = new QToolButton(this);
    add->setText(QStringLiteral("+"));
    add->setAutoRaise(true);
    add->setFixedSize(30, 30);
    add->setToolTip(tr("Add Space"));
    add->setAccessibleName(tr("Add Space"));
    add->setStyleSheet("QToolButton { font-size: 20px; }");
    connect(add, &QToolButton::clicked, this, [this, add] {
        m_store.refresh();
        auto defaults = m_store.spaces();
        defaults.removeIf([](auto const& space) { return space.in_sidebar(); });
        if (defaults.isEmpty()) {
            edit_space(true);
            return;
        }
        auto* menu = new QMenu(this);
        connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        menu->addAction(tr("New Space…"), this, [this] { edit_space(true); });
        menu->addSeparator();
        for (auto const& home : defaults) {
            auto avatar = m_store.avatar(home.profile);
            auto prefix = avatar.isEmpty() ? symbol(home) : avatar + "  " + symbol(home);
            auto title = tr("Add %1 to Sidebar").arg(prefix + "  " + label(home));
            menu->addAction(escape_ampersands(title), this, [this, home] {
                if (home.profile == m_store.profile()) {
                    add_default_to_sidebar(m_store, m_window);
                    activate(home);
                } else {
                    activate(home, Action::AddDefault);
                }
            });
        }
        menu->popup(add->mapToGlobal(QPoint(0, -menu->sizeHint().height())));
    });
    layout->addWidget(add);
    connect(&store, &SpaceStore::changed, this, &SpaceBar::rebuild);
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this] {
        if (auto current = m_store.find(m_store.profile(), m_window.space_id()); current.has_value())
            show_menu(*current);
    });
    m_window.installEventFilter(this);
    rebuild();
}

QColor SpaceBar::accent() const
{
    auto active = m_store.find(m_store.profile(), m_window.space_id());
    return QColor(colors[active.has_value() ? active->color : 0]);
}

bool SpaceBar::eventFilter(QObject* object, QEvent* event)
{
    if (object == m_strip->viewport() && event->type() == QEvent::Wheel) {
        auto& wheel = *static_cast<QWheelEvent*>(event);
        auto* bar = m_strip->horizontalScrollBar();
        if (bar->maximum() > 0) {
            auto delta = wheel.pixelDelta().isNull() ? wheel.angleDelta() / 3 : wheel.pixelDelta();
            bar->setValue(bar->value() - (delta.x() ? delta.x() : delta.y()));
            return true;
        }
        wheelEvent(&wheel);
        return true;
    }
    if (object == &m_window && event->type() == QEvent::Show)
        m_window.setProperty("parkedSpace", false);
#if defined(AK_OS_WINDOWS)
    if (object == &m_window && event->type() == QEvent::Show && m_window.internalWinId() && m_window.is_regular_window()) {
        auto handle = reinterpret_cast<HWND>(m_window.internalWinId());
        SetPropW(handle, space_key(m_store.profile(), m_window.space_id()).c_str(), GetAncestor(handle, GA_ROOT));
    }
    if (object == &m_window && event->type() == QEvent::Close && m_window.internalWinId()) {
        // Destroying a parent HWND directly bypasses the other profiles' Qt
        // close handlers. Let each pane run its own beforeunload checks first.
        auto frame = reinterpret_cast<HWND>(m_window.internalWinId());
        for (auto pane = GetWindow(frame, GW_CHILD); pane; pane = GetWindow(pane, GW_HWNDNEXT)) {
            if (GetPropW(pane, pane_property) != frame)
                continue;
            event->ignore();
            if (m_closing_pane)
                return true;
            select_space_pane(frame, pane, false);
            PostMessageW(pane, WM_CLOSE, 0, 0);
            m_closing_pane = true;
            auto* timer = new QTimer(this);
            connect(timer, &QTimer::timeout, this, [this, timer, frame, pane, deadline = QDeadlineTimer(30000)] {
                bool closed = GetPropW(pane, pane_property) != frame;
                if (!closed && !deadline.hasExpired())
                    return;
                timer->stop();
                timer->deleteLater();
                m_closing_pane = false;
                if (closed) {
                    RemovePropW(frame, active_property);
                    m_window.close();
                }
            });
            timer->start(40);
            return true;
        }
    }
    if (object == &m_window && event->type() == QEvent::Resize && m_window.internalWinId())
        resize_space_pane(reinterpret_cast<HWND>(m_window.internalWinId()));
#endif
    return QWidget::eventFilter(object, event);
}

void SpaceBar::rebuild()
{
    parentWidget()->update();
    auto* row = m_row;
    while (auto* item = row->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    auto spaces = m_store.spaces();
    spaces.removeIf([](auto const& space) { return !space.in_sidebar(); });
    auto current = m_store.find(m_store.profile(), m_window.space_id());
    if (!current.has_value())
        return;
    row->addStretch();
    for (auto const& space : spaces) {
        bool selected = space == *current;
        auto text = symbol(space);
        auto color = QColor(colors[space.color]);
        QWidget* control = nullptr;
        if (selected) {
            auto* indicator = new QLabel(m_strip->widget());
            indicator->setTextFormat(Qt::PlainText);
            indicator->setText(text);
            indicator->setAlignment(Qt::AlignCenter);
            indicator->setAccessibleName(tr("Current Space · %1").arg(space.name));
            indicator->setStyleSheet(QStringLiteral(
                "QLabel { border: 0; border-radius: 8px; font-size: 15px; font-weight: bold;"
                " background: rgba(%1,%2,%3,60); border-bottom: 3px solid %4; }")
                    .arg(color.red())
                    .arg(color.green())
                    .arg(color.blue())
                    .arg(color.name()));
            QTimer::singleShot(0, indicator, [this, indicator] { m_strip->ensureWidgetVisible(indicator, 3, 0); });
            control = indicator;
        } else {
            auto* destination = new QToolButton(m_strip->widget());
            destination->setText(escape_ampersands(text));
            destination->setAccessibleName(space.name);
            destination->setAutoRaise(true);
            destination->setFocusPolicy(Qt::StrongFocus);
            destination->setStyleSheet(QStringLiteral(
                "QToolButton { border: 0; border-radius: 8px; font-size: 15px; }"
                "QToolButton:hover { background: rgba(%1,%2,%3,35); }")
                    .arg(color.red())
                    .arg(color.green())
                    .arg(color.blue()));
            connect(destination, &QToolButton::clicked, this, [this, space] { activate(space); });
            control = destination;
        }
        row->addWidget(control);
        control->setFixedSize(30, 30);
        control->setToolTip(space.name);
        control->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(control, &QWidget::customContextMenuRequested, this, [this, space] { show_menu(space); });
    }
    row->addStretch();
}

void SpaceBar::remember_selection()
{
    if (!m_window.isVisible() || !m_window.is_regular_window())
        return;
#if defined(AK_OS_WINDOWS)
    auto handle = reinterpret_cast<HWND>(m_window.internalWinId());
    if (!handle || m_closing_pane)
        return;
    auto frame = GetAncestor(handle, GA_ROOT);
    auto pane = static_cast<HWND>(GetPropW(frame, active_property));
    if (handle != frame) {
        if (handle == pane)
            PostMessageW(frame, space_selection_message(), 0, 0);
        return;
    }
    if (pane && GetParent(pane) == frame) {
        for (auto const& space : m_store.spaces()) {
            if (GetPropW(pane, space_key(space.profile, space.id).c_str()) == frame) {
                m_store.remember_space(space);
                break;
            }
        }
        return;
    }
#endif
    if (auto current = m_store.find(m_store.profile(), m_window.space_id()); current.has_value())
        m_store.remember_space(*current);
}

void SpaceBar::space_changed(u32 previous)
{
#if defined(AK_OS_WINDOWS)
    if (auto handle = reinterpret_cast<HWND>(m_window.internalWinId())) {
        RemovePropW(handle, space_key(m_store.profile(), previous).c_str());
        SetPropW(handle, space_key(m_store.profile(), m_window.space_id()).c_str(), GetAncestor(handle, GA_ROOT));
    }
#else
    (void)previous;
#endif
    rebuild();
    remember_selection();
}

void SpaceBar::activate(Space const& space, Action action)
{
    m_store.refresh();
    if (!m_store.find(space.profile, space.id).has_value())
        return;
    if (m_switching)
        return;
    auto current = m_store.find(m_store.profile(), m_window.space_id());
    if (space.profile == m_store.profile() && space.id == m_window.space_id())
        return;

    // A loaded profile can select any of its collections directly. Only
    // starting a profile needs the single-instance launch handshake.
    auto placement = placement_of(m_window);
    bool loaded = space.profile == m_store.profile();
#if defined(AK_OS_WINDOWS)
    loaded = loaded || loaded_profile(reinterpret_cast<HWND>(placement.frame), space.profile);
#endif
    placement.action = action;
    if (loaded && action == Action::Switch) {
        auto direction = current.has_value() && m_store.spaces().indexOf(space) < m_store.spaces().indexOf(*current) ? -1 : 1;
        bool animate = !SystemAppearance::prefers_reduced_motion();
        auto select = [this, space, direction, animate] {
            m_switching = false;
            if (!m_store.find(space.profile, space.id).has_value())
                return;
            if (space.profile == m_store.profile()) {
                m_window.switch_space(space.id);
                if (animate)
                    m_window.tab_widget().slide_space_tabs(direction, true);
                return;
            }
#if defined(AK_OS_WINDOWS)
            auto frame = space_frame(m_window);
            if (auto pane = loaded_profile(frame, space.profile))
                PostMessageW(pane, space_activation_message(), space.id, static_cast<LPARAM>(m_window.winId()));
#endif
        };
        if (!animate)
            return select();
        m_switching = true;
        auto* slide = m_window.tab_widget().slide_space_tabs(direction, false);
        connect(slide, &QVariantAnimation::finished, this, select);
        return;
    }

    auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto* message = new QSharedMemory("SevenSpace-" + token, this);
    auto fail = [this, message, space] {
        message->deleteLater();
        m_switching = false;
        QMessageBox::warning(this, tr("Spaces"), tr("Could not open %1.").arg(label(space)));
    };
    if (!message->create(sizeof(SpacePlacement)) || !message->lock())
        return fail();
    *static_cast<SpacePlacement*>(message->data()) = placement;
#if defined(AK_OS_WINDOWS)
    auto frame = reinterpret_cast<HWND>(placement.frame);
    SetPropW(frame, token.toStdWString().c_str(), frame);
    connect(message, &QObject::destroyed, [frame, token] {
        RemovePropW(frame, token.toStdWString().c_str());
    });
#endif
    message->unlock();
    auto request = QStringLiteral("about:seven-space-%1-%2").arg(space.id).arg(token);
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), { "--profile=" + space.profile, request }))
        return fail();
    m_switching = true;
    auto* timer = new QTimer(message);
    connect(timer, &QTimer::timeout, this, [=, this, deadline = QDeadlineTimer(15000)] {
        if (!message->lock())
            return fail();
        bool ready = static_cast<SpacePlacement const*>(message->constData())->ready;
        message->unlock();
        if (!ready && !deadline.hasExpired())
            return;
        timer->stop();
        if (!ready)
            return fail();
        m_switching = false;
        message->deleteLater();
#if !defined(AK_OS_WINDOWS)
        m_store.remember_space(space);
        park_space(m_window);
#endif
    });
    timer->start(40);
}

void SpaceBar::step(int direction)
{
    auto const& spaces = m_store.spaces();
    auto current = m_store.find(m_store.profile(), m_window.space_id());
    if (!current.has_value())
        return;
    for (auto index = spaces.indexOf(*current) + direction; index >= 0 && index < spaces.size(); index += direction) {
        if (spaces.at(index).in_sidebar()) {
            activate(Space { spaces.at(index) });
            return;
        }
    }
}

bool SpaceBar::swipe(QWheelEvent const& event)
{
    auto delta = event.pixelDelta().isNull() ? event.angleDelta() : event.pixelDelta();
    if (qAbs(delta.x()) <= qAbs(delta.y()) || event.modifiers() != Qt::NoModifier)
        return false;
    if (!m_last_scroll.isValid() || m_last_scroll.elapsed() > 250 || event.phase() == Qt::ScrollBegin) {
        m_scroll_distance = 0;
        m_switched = false;
    }
    m_last_scroll.start();
    m_scroll_distance += delta.x();
    if (!m_switched && event.phase() != Qt::ScrollMomentum && qAbs(m_scroll_distance) >= 60) {
        m_switched = true;
        step(m_scroll_distance < 0 ? 1 : -1);
    }
    return true;
}

void SpaceBar::wheelEvent(QWheelEvent* event)
{
    if (swipe(*event)) {
        event->accept();
        return;
    }
    auto amount = event->angleDelta().y();
    if (amount && (event->phase() == Qt::NoScrollPhase || event->phase() == Qt::ScrollBegin))
        step(amount > 0 ? -1 : 1);
    event->accept();
}

void SpaceBar::show_menu(Space const& requested)
{
    m_store.refresh();
    auto target = m_store.find(requested.profile, requested.id);
    if (!target.has_value())
        return;
    auto* menu = new QMenu(this);
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    if (!target->id) {
        menu->addAction(tr("Edit Space…"), this, [this, space = *target] {
            if (space.profile == m_store.profile())
                edit_space(false, space.id);
            else
                activate(space, Action::EditDefault);
        });
        menu->popup(mapToGlobal(QPoint(0, -menu->sizeHint().height())));
        return;
    }
    if (can_remove_space(m_store, target->profile, target->id)) {
        menu->addAction(tr("Delete Space “%1”…").arg(escape_ampersands(target->name)), this, [this, space = *target] {
            if (space.profile == m_store.profile())
                confirm_space_removal(m_window, space);
            else
                activate(space, Action::ConfirmRemoval);
        });
        menu->addSeparator();
    }
    auto* move_tab = new QMenu(tr("Move Tab to Space"), menu);
    for (auto const& space : m_store.spaces()) {
        if (space.profile != m_store.profile() || space.id == m_window.space_id() || !space.in_sidebar())
            continue;
        move_tab->addAction(escape_ampersands(space.name), this, [this, space] {
            m_window.move_tab_to_space(space.id);
        });
    }
    menu->addAction(tr("New Space…"), this, [this] { edit_space(true); });
    if (target->profile == m_store.profile() && target->id == m_window.space_id())
        menu->addAction(tr("Edit Space…"), this, [this] { edit_space(false); });
    if (!move_tab->isEmpty())
        menu->addMenu(move_tab);
    menu->popup(mapToGlobal(QPoint(0, -menu->sizeHint().height())));
}

void SpaceBar::edit_space(bool create, Optional<u32> id)
{
    auto current = m_store.find(m_store.profile(), id.value_or(m_window.space_id()));
    if (!current.has_value())
        return;
    auto space = *current;
    if (create) {
        do {
            space.id = QRandomGenerator::global()->generate();
        } while (m_store.find(m_store.profile(), space.id).has_value());
        space.pinned = false;
        space.name = tr("New Space");
        space.icon.clear();
        space.color = (space.color + 1) % std::size(colors);
    }

    QDialog dialog(this);
    dialog.setWindowTitle(create ? tr("New Space") : tr("Edit Space"));
    auto* form = new QFormLayout(&dialog);
    auto* name = new QLineEdit(space.name);
    name->setMaxLength(48);
    name->setMinimumWidth(220);
    auto* icon = new QLineEdit(space.icon);
    icon->setMaxLength(16);
    icon->setPlaceholderText(tr("Emoji or initial"));
    auto* color = new QComboBox;
    QStringList names { tr("Indigo"), tr("Teal"), tr("Amber"), tr("Rose"), tr("Violet"), tr("Leaf") };
    for (auto const& value : colors) {
        QPixmap swatch(16, 16);
        swatch.fill(QColor(value));
        color->addItem(QIcon(swatch), names.at(color->count()));
    }
    color->setCurrentIndex(space.color);
    form->addRow(tr("Profile"), new QLabel(space.profile));
    form->addRow(tr("Name"), name);
    form->addRow(tr("Icon"), icon);
    form->addRow(tr("Color"), color);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(name, &QLineEdit::textChanged, &dialog, [buttons](QString const& value) {
        buttons->button(QDialogButtonBox::Save)->setEnabled(!value.trimmed().isEmpty());
    });
    name->selectAll();
    if (dialog.exec() != QDialog::Accepted)
        return;
    space.name = name->text().trimmed();
    space.icon = icon->text().trimmed();
    space.color = color->currentIndex();
    if (!m_store.save(space))
        QMessageBox::warning(this, tr("Spaces"), tr("Could not save this Space."));
    else if (create)
        activate(space);
}

}
