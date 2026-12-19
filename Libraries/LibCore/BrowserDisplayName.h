/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>
#include <LibCore/Export.h>

namespace Core {

CORE_API StringView system_browser_display_name();

inline StringView browser_display_name(StringView ui_language)
{
    auto language = ui_language.substring_view(0, ui_language.find_any_of("-_."sv).value_or(ui_language.length()));
    if (language.equals_ignoring_ascii_case("zh"sv) || language.equals_ignoring_ascii_case("yue"sv)
        || language.equals_ignoring_ascii_case("ja"sv) || language.equals_ignoring_ascii_case("ko"sv))
        return "しちがつ"sv;
    return "Shichigatsu"sv;
}

}
