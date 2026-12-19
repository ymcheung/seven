/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibCore/BrowserDisplayName.h>
#include <LibCore/BrowserVersion.h>
#include <UI/Qt/StringUtils.h>

namespace Ladybird {

inline QString browser_display_name()
{
    static auto const name = qstring_from_ak_string(Core::system_browser_display_name());
    return name;
}

inline QString browser_product_name()
{
    auto stage = QStringLiteral(BROWSER_RELEASE_STAGE);
    return stage.isEmpty() ? browser_display_name() : browser_display_name() + " " + stage;
}

}
