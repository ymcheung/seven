/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibURL/URL.h>
#include <LibWebView/Options.h>

#include <QRect>

class QAction;

namespace Ladybird {

inline bool should_open_little_window(ReadonlySpan<URL::URL> urls, URL::URL const& new_tab_page, WebView::NewWindow request)
{
    // A handover with no arguments also arrives as a single URL, the user's new tab page.
    return request == WebView::NewWindow::No && urls.size() == 1
        && urls[0] != new_tab_page && urls[0].scheme().is_one_of("http"sv, "https"sv);
}

inline QRect little_window_rect(QRect const& available)
{
    auto size = QSize(720, 640).boundedTo(available.size() * 0.9);
    auto margins = available.size() - size;
    return { available.topLeft() + QPoint(margins.width() / 2, margins.height() / 2), size };
}

void register_little_window_shortcut(QAction&);

}
