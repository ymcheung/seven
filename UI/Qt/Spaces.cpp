/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Application.h>
#include <UI/Qt/Spaces.h>
#include <UI/Qt/StringUtils.h>

#include <QComboBox>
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
#include <QTextBoundaryFinder>
#include <QToolButton>
#include <QWheelEvent>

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
        Space space { profile, static_cast<u32>(id), obj.value("name").toString(), obj.value("icon").toString(), obj.value("color").toInt(-1) };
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
    QList<Space> spaces;
    for (auto const& profile : profiles) {
        auto directory = profile == m_profile ? m_directory : profiles_path(*m_roots) + "/" + profile;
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
    if (spaces != m_spaces) {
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

bool SpaceStore::save(Space const& space)
{
    if (space.profile != m_profile || !valid_space(space))
        return false;
    auto spaces = m_spaces;
    for (auto& existing : spaces) {
        if (existing.profile == m_profile && existing.id == space.id) {
            existing = space;
            return write(spaces);
        }
    }
    spaces.append(space);
    return write(spaces);
}

bool SpaceStore::remove(u32 id)
{
    if (!id)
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
            array.append(QJsonObject { { "id", static_cast<qint64>(space.id) }, { "name", space.name }, { "icon", space.icon }, { "color", space.color } });
    }
    auto bytes = QJsonDocument(array).toJson(QJsonDocument::Compact);
    QSaveFile file(m_directory + "/Spaces.json");
    if (bytes.size() > max_catalog_size || !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return false;
    refresh();
    return true;
}

static BrowserWindow* window_for_space(u32 id)
{
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = qobject_cast<BrowserWindow*>(widget);
        if (window && window->isVisible() && window->is_regular_window() && window->is_private() == WebView::IsPrivate::No && window->space_id() == id)
            return window;
    }
    return nullptr;
}

static void activate_space(u32 id, BrowserWindow* source = nullptr)
{
    auto& app = Application::the();
    auto* store = app.spaces();
    if (!store || !store->find(store->profile(), id).has_value())
        return;

    // A native window already owns a live tab strip, its pins, selection and
    // session recovery. Keep it alive when another Space comes to the front.
    auto* target = window_for_space(id);
    if (!target) {
        auto configuration = app.configuration_for_new_window();
        configuration.space_id = id;
        if (source) {
            configuration.x = source->pos().x();
            configuration.y = source->pos().y();
        }
        target = &app.new_window({ Application::settings().new_tab_page_url() }, configuration);
    }
    // Keep a way back even when this profile normally uses horizontal tabs.
    if (!Application::settings().tab_settings().vertical_tabs_enabled) {
        target->tab_widget().set_vertical_tabs_enabled(true);
        target->tab_widget().set_vertical_tabs_expanded(true);
    }
    target->bring_to_front();
}

// Only the launch and single-instance handoff paths interpret this request.
// It can select a local Space, never a profile, a URL to load or a Settings action.
bool handle_space_request(ReadonlySpan<URL::URL> urls)
{
    if (urls.size() != 1)
        return false;
    auto url = urls.first().serialize();
    constexpr auto prefix = "about:seven-space-"sv;
    if (!url.bytes_as_string_view().starts_with(prefix))
        return false;
    auto id = url.bytes_as_string_view().substring_view(prefix.length()).to_number<u32>();
    auto* store = Application::the().spaces();
    if (!store || !id.has_value())
        return false;
    store->refresh();
    activate_space(store->find(store->profile(), *id).has_value() ? *id : 0);
    return true;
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
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 3, 0, 3);
    column->setSpacing(2);
    m_title = new QToolButton(this);
    m_title->setAutoRaise(true);
    m_title->setFixedHeight(24);
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    connect(m_title, &QToolButton::clicked, this, &SpaceBar::show_menu);
    column->addWidget(m_title);
    m_row = new QHBoxLayout;
    m_row->setSpacing(3);
    column->addLayout(m_row);
    connect(&store, &SpaceStore::changed, this, &SpaceBar::rebuild);
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this] { show_menu(); });
}

static QString label(Space const& space)
{
    if (space.name == space.profile)
        return space.name;
    return QStringLiteral("%1 · %2").arg(space.name, space.profile);
}

static QString symbol(Space const& space)
{
    auto text = space.icon.isEmpty() ? space.name : space.icon;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    auto glyph = text.left(finder.toNextBoundary());
    return space.icon.isEmpty() ? glyph.toUpper() : glyph;
}

QColor SpaceBar::accent() const
{
    auto active = m_store.find(m_store.profile(), m_window.space_id());
    return QColor(colors[active.has_value() ? active->color : 0]);
}

void SpaceBar::update_title()
{
    if (auto space = m_store.find(m_store.profile(), m_window.space_id()); space.has_value()) {
        auto title = fontMetrics().elidedText(label(*space), Qt::ElideRight, qMax(0, width() - 32));
        m_title->setText(escape_ampersands(title) + QStringLiteral("  \u2304"));
    }
}

void SpaceBar::resizeEvent(QResizeEvent*)
{
    int capacity = (width() + 3) / 33;
    m_title->setVisible(capacity >= 3);
    setFixedHeight(capacity >= 3 ? 64 : 38);
    update_title();
    if (capacity != m_capacity) {
        m_capacity = capacity;
        rebuild();
    }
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
    auto button = [&](QString text, QString description) {
        auto* control = new QToolButton(this);
        control->setText(escape_ampersands(text));
        control->setToolTip(description);
        control->setAccessibleName(description);
        control->setAutoRaise(true);
        control->setFixedSize(30, 30);
        control->setFocusPolicy(Qt::StrongFocus);
        row->addWidget(control);
        return control;
    };
    auto const& spaces = m_store.spaces();
    auto current = m_store.find(m_store.profile(), m_window.space_id());
    if (!current.has_value())
        return;
    m_title->setToolTip(label(*current));
    m_title->setAccessibleName(tr("Spaces for %1").arg(label(*current)));
    update_title();
    auto active = spaces.indexOf(*current);
    auto visible = qMax(1, m_capacity - 1);
    auto start = qBound(0, static_cast<int>(active) - visible / 2, qMax(0, static_cast<int>(spaces.size()) - visible));
    row->addStretch();
    for (auto const& space : spaces.mid(start, visible)) {
        bool selected = space == *current;
        auto* control = button(symbol(space), label(space));
        control->setCheckable(selected);
        control->setChecked(selected);
        auto color = QColor(colors[space.color]);
        control->setStyleSheet(QStringLiteral(
            "QToolButton { border: 0; border-radius: 8px; font-size: 15px; }"
            "QToolButton:hover { background: rgba(%1,%2,%3,35); }"
            "QToolButton:checked { background: rgba(%1,%2,%3,60); border-bottom: 3px solid %4; font-weight: bold; }")
                .arg(color.red())
                .arg(color.green())
                .arg(color.blue())
                .arg(color.name()));
        connect(control, &QToolButton::clicked, this, [this, space, selected, control] {
            if (selected) {
                control->setChecked(true);
                show_menu();
            } else {
                activate(space);
            }
        });
    }
    row->addStretch();
    if (m_capacity >= 2) {
        auto* add = button(QStringLiteral("+"), tr("New Space"));
        add->setStyleSheet("QToolButton { font-size: 20px; }");
        connect(add, &QToolButton::clicked, this, [this] { edit_space(true); });
    }
}

void SpaceBar::activate(Space const& space)
{
    m_store.refresh();
    if (!m_store.find(space.profile, space.id).has_value())
        return;
    if (space.profile == m_store.profile()) {
        activate_space(space.id, &m_window);
        return;
    }
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), { "--profile=" + space.profile, QStringLiteral("about:seven-space-%1").arg(space.id) }))
        QMessageBox::warning(this, tr("Spaces"), tr("Could not open %1.").arg(label(space)));
}

void SpaceBar::step(int direction)
{
    auto const& spaces = m_store.spaces();
    auto current = m_store.find(m_store.profile(), m_window.space_id());
    if (!current.has_value())
        return;
    auto index = spaces.indexOf(*current) + direction;
    if (index >= 0 && index < spaces.size())
        activate(Space { spaces.at(index) });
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

void SpaceBar::show_menu()
{
    QMenu menu(this);
    auto* move_tab = new QMenu(tr("Move Tab to Space"), &menu);
    for (auto const& space : m_store.spaces()) {
        auto* action = menu.addAction(escape_ampersands(symbol(space) + "   " + label(space)), this, [this, space] { activate(space); });
        if (space.profile != m_store.profile())
            continue;
        if (space.id == m_window.space_id()) {
            action->setCheckable(true);
            action->setChecked(true);
        } else {
            move_tab->addAction(escape_ampersands(space.name), this, [this, space] {
                auto* tab = m_window.current_tab();
                if (!tab)
                    return;
                auto* target = window_for_space(space.id);
                if (!target) {
                    auto config = Application::the().configuration_for_new_window();
                    config.space_id = space.id;
                    target = &Application::the().new_window({}, config);
                }
                m_window.move_tab_to_window(m_window.tab_index(tab), *target, target->tab_count());
                target->bring_to_front();
            });
        }
    }
    menu.addSeparator();
    menu.addAction(tr("New Space…"), this, [this] { edit_space(true); });
    menu.addAction(tr("Edit Space…"), this, [this] { edit_space(false); });
    if (!move_tab->isEmpty())
        menu.addMenu(move_tab);
    if (m_window.space_id()) {
        menu.addAction(tr("Delete Space…"), this, [this] {
            if (QMessageBox::question(this, tr("Delete Space"), tr("Move the tabs to the first Space in this profile and delete this Space?")) != QMessageBox::Yes)
                return;
            if (!m_store.remove(m_window.space_id())) {
                QMessageBox::warning(this, tr("Spaces"), tr("Could not delete this Space."));
                return;
            }
            activate_space(0, &m_window);
            if (auto* target = window_for_space(0)) {
                while (m_window.tab_count() > 0)
                    m_window.move_tab_to_window(0, *target, target->tab_count(), Web::HTML::ActivateTab::No);
            }
        });
    }
    menu.exec(mapToGlobal(QPoint(0, -menu.sizeHint().height())));
}

void SpaceBar::edit_space(bool create)
{
    auto current = m_store.find(m_store.profile(), m_window.space_id());
    if (!current.has_value())
        return;
    auto space = *current;
    if (create) {
        do {
            space.id = QRandomGenerator::global()->generate();
        } while (m_store.find(m_store.profile(), space.id).has_value());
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
