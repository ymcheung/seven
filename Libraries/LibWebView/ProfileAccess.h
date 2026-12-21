/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Error.h>
#include <AK/String.h>
#include <LibWebView/Export.h>

namespace WebView {

class Profile;

WEBVIEW_API String read_profile_avatar(StringView config_directory);
WEBVIEW_API ErrorOr<void> delete_standard_profile(Profile const& admin, StringView name);

WEBVIEW_API bool is_profile_admin(Profile const&);

}
