/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibCore/BrowserDisplayName.h>
#include <string.h>

#if defined(AK_OS_WINDOWS)
#    include <AK/Windows.h>
#elif defined(AK_OS_MACOS)
#    include <CoreFoundation/CoreFoundation.h>
#else
#    include <stdlib.h>
#endif

namespace Core {

StringView system_browser_display_name()
{
#if defined(AK_OS_WINDOWS)
    // The preferred keyboard language may differ from the Windows display language.
    wchar_t language[LOCALE_NAME_MAX_LENGTH];
    if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), language, LOCALE_NAME_MAX_LENGTH, 0) > 0) {
        char code[LOCALE_NAME_MAX_LENGTH];
        size_t length = 0;
        while (language[length] && language[length] != L'-') {
            code[length] = static_cast<char>(language[length]);
            ++length;
        }
        return browser_display_name({ code, length });
    }
#elif defined(AK_OS_MACOS)
    if (auto languages = CFLocaleCopyPreferredLanguages()) {
        char tag[128] {};
        if (CFArrayGetCount(languages) > 0) {
            auto first = static_cast<CFStringRef>(CFArrayGetValueAtIndex(languages, 0));
            if (!CFStringGetCString(first, tag, sizeof(tag), kCFStringEncodingUTF8))
                tag[0] = 0;
        }
        CFRelease(languages);
        return browser_display_name({ tag, strlen(tag) });
    }
#else
    for (auto variable : { "LC_ALL", "LC_MESSAGES", "LANG" }) {
        if (auto* value = getenv(variable); value && *value)
            return browser_display_name({ value, strlen(value) });
    }
#endif
    return browser_display_name({});
}

}
