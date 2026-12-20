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
    EXPECT(second.find("first", 0).has_value());
    EXPECT(first.find("second", 0).has_value());
    EXPECT(!second.remove(0));
    EXPECT(!second.save({ "first", 0, "Changed", "C", 0 }));
    EXPECT(first.save({ "first", 7, "Work", "W", 1 }));
    EXPECT(second.save({ "second", 7, "Study", "S", 2 }));
    second.refresh();
    EXPECT(second.find("first", 7)->name == "Work");
    EXPECT(second.find("second", 7)->name == "Study");
    EXPECT(second.save({ "second", 7, "Art", "A", 3 }));
    SpaceStore restarted("second", qstring_from_ak_string(standard.paths().data), roots);
    EXPECT_EQ(restarted.spaces().size(), 4);
    EXPECT(restarted.find("second", 7)->name == "Art");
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
