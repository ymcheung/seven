/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/InterfaceLanguage.h>

#include <QApplication>
#include <QLocale>
#include <QMenu>

TEST_CASE(interface_language_can_override_the_system_language)
{
    EXPECT(Ladybird::use_taiwan_chinese({}, QLocale("zh-TW")));
    EXPECT(Ladybird::use_taiwan_chinese({}, QLocale("zh-Hant")));
    EXPECT(!Ladybird::use_taiwan_chinese({}, QLocale("zh-CN")));
    EXPECT(!Ladybird::use_taiwan_chinese("en", QLocale("zh-TW")));
    EXPECT(Ladybird::use_taiwan_chinese("zh-TW", QLocale("en-US")));
}

TEST_CASE(taiwan_interface_translates_menus_and_falls_back_to_the_source_text)
{
    Ladybird::InterfaceTranslator translator;
    EXPECT(QApplication::installTranslator(&translator));
    QMenu menu;
    Ladybird::add_interface_language_menu(menu);
    EXPECT(menu.actions().first()->text() == QStringLiteral("介面語言"));
    EXPECT(Ladybird::ui_string("New Tab") == "新分頁"sv);
    EXPECT(QObject::tr("Search processes") == QStringLiteral("搜尋處理程序"));
    EXPECT(Ladybird::ui_text("Search %1 tabs").arg(3) == QStringLiteral("搜尋 3 個分頁"));
    EXPECT(Ladybird::ui_text("Unknown message") == "Unknown message");
    QApplication::removeTranslator(&translator);
    EXPECT(Ladybird::ui_text("New Tab") == "New Tab");
}
