/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/OwnPtr.h>
#include <LibURL/URL.h>
#include <LibWebView/Profile.h>
#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QWidget>

class QHBoxLayout;
class QToolButton;

namespace Ladybird {

class BrowserWindow;

struct Space {
    QString profile;
    u32 id { 0 };
    QString name;
    QString icon;
    int color { 0 };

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
    void refresh();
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
    bool m_writable { false };
};

class SpaceBar final : public QWidget {
public:
    SpaceBar(BrowserWindow&, SpaceStore&);
    void edit_space(bool create);
    bool swipe(QWheelEvent const&);
    QColor accent() const;

private:
    void step(int direction);
    void resizeEvent(QResizeEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void update_title();
    void rebuild();
    void show_menu();
    void activate(Space const&);

    BrowserWindow& m_window;
    SpaceStore& m_store;
    QToolButton* m_title { nullptr };
    QHBoxLayout* m_row { nullptr };
    int m_capacity { -1 };
    int m_scroll_distance { 0 };
    QElapsedTimer m_last_scroll;
    bool m_switched { false };
};

bool handle_space_request(ReadonlySpan<URL::URL>);

}
