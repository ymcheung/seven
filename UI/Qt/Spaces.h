/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/OwnPtr.h>
#include <LibURL/URL.h>
#include <LibWebView/Profile.h>
#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QMap>
#include <QWidget>

class QHBoxLayout;
class QScrollArea;

namespace Ladybird {

class BrowserWindow;
struct WindowConfiguration;

struct Space {
    QString profile;
    u32 id { 0 };
    QString name;
    QString icon;
    int color { 0 };
    bool pinned { false };

    bool in_sidebar() const { return id != 0 || pinned; }

    bool operator==(Space const&) const = default;
};

// Each profile writes only its own catalog. Other profiles see just the labels
// and IDs needed to ask the owning browser to activate a Space.
class SpaceStore final : public QObject {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    SpaceStore(QString profile, QString data_directory, Optional<WebView::ProfileRoots> roots);
    static OwnPtr<SpaceStore> create(StringView identifier, StringView data_directory);

    QString const& profile() const { return m_profile; }
    QList<Space> const& spaces() const { return m_spaces; }
    Optional<Space> find(QString const& profile, u32 id) const;
    QString avatar(QString const& profile) const { return m_avatars.value(profile); }
    void refresh();
    Optional<Space> last_space() const;
    Optional<Space> startup_space(Optional<Space> const& saved, u32 restored_id) const;
    void remember_space(Space const&);
    bool save(Space const&);
    bool remove(u32 id);

signals:
    void changed();

private:
    bool write(QList<Space> const&);

    QString m_profile;
    QString m_directory;
    Optional<WebView::ProfileRoots> m_roots;
    QFileSystemWatcher m_watcher;
    QList<Space> m_spaces;
    QMap<QString, QString> m_avatars;
    bool m_writable { false };
};

class SpaceBar final : public QWidget {
public:
    SpaceBar(BrowserWindow&, SpaceStore&);
    enum class Action : int { Switch, ConfirmRemoval, EditDefault, AddDefault };
    void edit_space(bool create, Optional<u32> id = {});
    void activate(Space const&, Action = Action::Switch);
    void space_changed(u32 previous);
    void remember_selection();
#if defined(AK_OS_WINDOWS)
    void receive_activation(u32 id, WId sender);
#endif
    bool swipe(QWheelEvent const&);
    QColor accent() const;

private:
    void step(int direction);
    bool eventFilter(QObject*, QEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void rebuild();
    void show_menu(Space const&);

    BrowserWindow& m_window;
    SpaceStore& m_store;
    QHBoxLayout* m_row { nullptr };
    QScrollArea* m_strip { nullptr };
    int m_scroll_distance { 0 };
    QElapsedTimer m_last_scroll;
#if defined(AK_OS_WINDOWS)
    bool m_closing_pane { false };
#endif
    bool m_switching { false };
    bool m_switched { false };
};

enum class SpaceFrameAction {
    Minimize,
    ToggleMaximized,
    Move,
    Close,
};

struct SpacePlacement {
    int x { 0 };
    int y { 0 };
    int width { 0 };
    int height { 0 };
    int maximized { 0 };
    int ready { 0 };
    SpaceBar::Action action { SpaceBar::Action::Switch };
#if defined(AK_OS_WINDOWS)
    WId frame { 0 };
#endif
};

#if defined(AK_OS_WINDOWS)
unsigned space_slide_message();
unsigned space_selection_message();
unsigned space_activation_message();
#endif
bool forward_space_frame_action(QWidget&, SpaceFrameAction);
bool handle_space_request(ReadonlySpan<URL::URL>, WindowConfiguration const* startup = nullptr);
bool restore_parked_space();

}
