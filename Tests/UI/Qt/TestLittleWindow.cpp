/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/MemoryStream.h>
#include <AK/Queue.h>
#include <LibIPC/Attachment.h>
#include <LibIPC/Decoder.h>
#include <LibIPC/Encoder.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibWebCommon/HTML/WebViewHints.h>
#include <UI/Qt/LittleWindow.h>

TEST_CASE(blank_target_links_remain_distinct_from_script_windows_across_ipc)
{
    using Web::HTML::WebViewHints;
    WebViewHints popup;
    popup.popup = true;
    WebViewHints link;
    link.is_blank_target_link = true;
    for (auto const& hints : { WebViewHints {}, popup, link }) {
        IPC::MessageBuffer buffer;
        IPC::Encoder encoder { buffer };
        TRY_OR_FAIL(encoder.encode(hints));
        auto bytes = buffer.take_data();
        FixedMemoryStream stream { bytes.span() };
        Queue<IPC::Attachment> attachments;
        IPC::Decoder decoder { stream, attachments };
        auto decoded = TRY_OR_FAIL(decoder.decode<WebViewHints>());
        EXPECT_EQ(decoded.is_blank_target_link, hints.is_blank_target_link);
        EXPECT_EQ(decoded.popup, hints.popup);
    }
}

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
