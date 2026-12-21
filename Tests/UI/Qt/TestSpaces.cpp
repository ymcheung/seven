/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <LibWebView/ProfileAccess.h>
#include <UI/Qt/Spaces.h>
#include <UI/Qt/StringUtils.h>

#include <QDir>
#include <QTemporaryDir>

using Ladybird::SpaceStore;

TEST_CASE(spaces_are_selectable_across_profiles_but_writable_only_by_the_owner)
{
    QTemporaryDir temp;
    VERIFY(temp.isValid());
    auto root = ak_byte_string_from_qstring(temp.path());
    WebView::ProfileRoots roots { root, root, root, root, root };
    auto admin = TRY_OR_FAIL(WebView::Profile::create_named("first"sv, roots));
    auto standard = TRY_OR_FAIL(WebView::Profile::create_named("second"sv, roots));
    SpaceStore first("first", qstring_from_ak_string(admin.paths().data), roots);
    SpaceStore second("second", qstring_from_ak_string(standard.paths().data), roots);
    EXPECT_EQ(first.spaces().size(), 2);
    int changes = 0;
    QObject::connect(&second, &SpaceStore::changed, &second, [&] { ++changes; });
    QFile avatar(qstring_from_ak_string(admin.paths().config) + "/Avatar.json");
    VERIFY(avatar.open(QIODevice::WriteOnly));
    avatar.write("\"😸\"");
    avatar.close();
    second.refresh();
    EXPECT_EQ(changes, 1);
    EXPECT(second.avatar("first") == QStringLiteral("😸"));
    VERIFY(avatar.open(QIODevice::WriteOnly | QIODevice::Truncate));
    avatar.write("\"\"");
    avatar.close();
    second.refresh();
    EXPECT_EQ(changes, 2);
    EXPECT(second.avatar("first").isEmpty());
    EXPECT(second.find("first", 0).has_value());
    EXPECT(first.find("second", 0).has_value());
    EXPECT(!second.find("first", 0)->in_sidebar());
    auto home = first.find("first", 0).release_value();
    home.pinned = true;
    EXPECT(first.save(home));
    home.pinned = false;
    EXPECT(!first.save(home));
    EXPECT(!first.remove(0));
    home.pinned = true;
    home.name = "Renamed";
    EXPECT(first.save(home));
    second.refresh();
    EXPECT(second.find("first", 0)->name == "Renamed");
    EXPECT(second.find("first", 0)->in_sidebar());
    EXPECT(!second.find("second", 0)->in_sidebar());
    EXPECT(!second.remove(0));
    EXPECT(!second.save({ "first", 0, "Changed", "C", 0 }));
    EXPECT(first.save({ "first", 7, "Work", "W", 1 }));
    EXPECT(second.save({ "second", 7, "Study", "S", 2 }));
    second.refresh();
    EXPECT(second.find("first", 7)->in_sidebar());
    EXPECT(second.find("first", 7)->name == "Work");
    EXPECT(second.find("second", 7)->name == "Study");
    EXPECT(second.save({ "second", 7, "Art", "A", 3 }));
    SpaceStore restarted("second", qstring_from_ak_string(standard.paths().data), roots);
    EXPECT_EQ(restarted.spaces().size(), 4);
    EXPECT(restarted.find("second", 7)->name == "Art");
    EXPECT(!restarted.remove(7));
    EXPECT(restarted.find("second", 7).has_value());
    auto second_home = restarted.find("second", 0).release_value();
    second_home.pinned = true;
    VERIFY(restarted.save(second_home));
    EXPECT(restarted.remove(7));
    EXPECT(!restarted.find("second", 7).has_value());
    EXPECT(restarted.find("first", 7).has_value());
    EXPECT(WebView::is_profile_admin(admin));
    EXPECT(!WebView::is_profile_admin(standard));
}

TEST_CASE(custom_space_catalog_is_local_and_bad_data_is_not_overwritten)
{
    QTemporaryDir temp;
    VERIFY(temp.isValid());
    SpaceStore store("custom", temp.path(), {});
    EXPECT_EQ(store.spaces().size(), 1);
    EXPECT(!store.save({ "custom", 2, " ", "A", 0 }));
    EXPECT(!store.save({ "custom", 2, "Art", "A", -1 }));
    EXPECT(!store.save({ "../other", 3, "Art", "A", 0 }));
    QFile file(temp.filePath("Spaces.json"));
    VERIFY(file.open(QIODevice::WriteOnly));
    file.write("invalid");
    file.close();
    store.refresh();
    EXPECT(store.find("custom", 0).has_value());
    EXPECT(!store.save({ "custom", 2, "Art", "A", 0 }));
    VERIFY(file.open(QIODevice::ReadOnly));
    EXPECT(file.readAll() == "invalid");
}

TEST_CASE(startup_restores_the_profile_and_space_even_without_a_tab_session)
{
    QTemporaryDir temp;
    VERIFY(temp.isValid());
    auto root = ak_byte_string_from_qstring(temp.path());
    WebView::ProfileRoots roots { root, root, root, root, root };
    auto first = TRY_OR_FAIL(WebView::Profile::create_named("first"sv, roots));
    auto second = TRY_OR_FAIL(WebView::Profile::create_named("second"sv, roots));
    auto directory = qstring_from_ak_string(first.paths().data);
    SpaceStore local("first", directory, roots);
    SpaceStore other("second", qstring_from_ak_string(second.paths().data), roots);
    VERIFY(local.save({ "first", 7, "Work", "W", 1 }));
    VERIFY(other.save({ "second", 7, "Study", "S", 2 }));
    local.refresh();
    local.remember_space(local.find("second", 7).value());
    SpaceStore restarted("first", directory, roots);
    auto selected = restarted.startup_space(restarted.last_space(), 7);
    VERIFY(selected.has_value());
    EXPECT(selected->profile == "second");
    EXPECT_EQ(selected->id, 7u);
    VERIFY(other.save({ "second", 8, "Art", "A", 3 }));
    VERIFY(other.remove(7));
    EXPECT(!other.remove(8));
    restarted.refresh();
    EXPECT(!restarted.last_space().has_value());
    auto fallback = restarted.startup_space(restarted.last_space(), 0);
    VERIFY(fallback.has_value());
    EXPECT(fallback->profile == "first");
    EXPECT_EQ(fallback->id, 7u);
}
