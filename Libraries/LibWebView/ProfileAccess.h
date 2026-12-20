/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibWebView/Export.h>

namespace WebView {

class Profile;

WEBVIEW_API bool is_profile_admin(Profile const&);

}
