/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <UI/Qt/LittleWindow.h>

TEST_CASE(little_window_only_handles_single_external_web_links)
{
    auto site = URL::Parser::basic_parse("https://example.org/"sv).release_value();
    auto other = URL::Parser::basic_parse("http://example.net/"sv).release_value();
    auto file = URL::Parser::basic_parse("file:///example.html"sv).release_value();
    auto new_tab = URL::about_blank();
    using Ladybird::should_open_little_window;
    using WebView::NewWindow;
    EXPECT(should_open_little_window({ &site, 1 }, new_tab, NewWindow::No));
    EXPECT(should_open_little_window({ &other, 1 }, new_tab, NewWindow::No));
    EXPECT(!should_open_little_window({ &site, 1 }, site, NewWindow::No));
    EXPECT(!should_open_little_window({ &site, 1 }, new_tab, NewWindow::Yes));
    EXPECT(!should_open_little_window({ &site, 1 }, new_tab, NewWindow::Private));
    EXPECT(!should_open_little_window({ &file, 1 }, new_tab, NewWindow::No));
    EXPECT(!should_open_little_window({ &new_tab, 1 }, new_tab, NewWindow::No));
    EXPECT(!should_open_little_window({}, new_tab, NewWindow::No));
    Array pair { site, other };
    EXPECT(!should_open_little_window(pair, new_tab, NewWindow::No));
}

TEST_CASE(little_window_is_centered_on_the_selected_screen)
{
    QRect desktop(-1920, 80, 1920, 1000);
    auto window = Ladybird::little_window_rect(desktop);
    EXPECT(window.center() == desktop.center());
    EXPECT(window.x() == -1320);
    EXPECT(window.size() == QSize(720, 640));
    QRect small(40, 90, 640, 480);
    window = Ladybird::little_window_rect(small);
    EXPECT(window.center() == small.center());
    EXPECT(small.contains(window));
}
