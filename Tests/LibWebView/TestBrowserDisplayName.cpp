/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibCore/BrowserDisplayName.h>
#include <LibTest/TestCase.h>

TEST_CASE(browser_display_name_follows_ui_language)
{
    for (auto language : { "zh"sv, "zh-Hant-TW"sv, "zh-Hans-CN"sv, "yue-HK"sv, "ja-JP"sv, "ko-KR"sv, "JA"sv, "zh_TW.UTF-8"sv })
        EXPECT_EQ(Core::browser_display_name(language), "しちがつ"sv);
    for (auto language : { ""sv, "en-US"sv, "en-JP"sv, "fr-CA"sv, "javanese"sv })
        EXPECT_EQ(Core::browser_display_name(language), "Shichigatsu"sv);
}
