/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/LittleWindow.h>

#include <QAction>
#include <QApplication>

#if defined(AK_OS_WINDOWS)
#    include <AK/Windows.h>
#    include <QAbstractNativeEventFilter>
#elif defined(AK_OS_MACOS)
#    include <Carbon/Carbon.h>
#endif

namespace Ladybird {

#if defined(AK_OS_WINDOWS)
class LittleWindowShortcut final : public QObject, public QAbstractNativeEventFilter {
public:
    explicit LittleWindowShortcut(QAction& action)
        : QObject(&action)
        , m_action(action)
    {
        m_registered = RegisterHotKey(nullptr, hotkey_id, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'N');
        if (m_registered)
            qApp->installNativeEventFilter(this);
    }

    ~LittleWindowShortcut() override
    {
        if (m_registered)
            UnregisterHotKey(nullptr, hotkey_id);
    }

    bool nativeEventFilter(QByteArray const&, void* message, qintptr*) override
    {
        auto const& event = *static_cast<MSG*>(message);
        if (event.message != WM_HOTKEY || event.wParam != hotkey_id || !m_registered)
            return false;
        if (!QApplication::activeModalWidget())
            m_action.trigger();
        return true;
    }

private:
    static constexpr int hotkey_id = 0x537;
    QAction& m_action;
    bool m_registered { false };
};
#elif defined(AK_OS_MACOS)
static constexpr EventHotKeyID little_hotkey { 0x53766e37, 1 };

static OSStatus handle_little_hotkey(EventHandlerCallRef, EventRef event, void* context)
{
    EventHotKeyID id {};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(id), nullptr, &id) != noErr
        || id.signature != little_hotkey.signature || id.id != little_hotkey.id)
        return eventNotHandledErr;
    if (!QApplication::activeModalWidget())
        static_cast<QAction*>(context)->trigger();
    return noErr;
}
#endif

void register_little_window_shortcut([[maybe_unused]] QAction& action)
{
    // If another app owns the chord, the ordinary window shortcut remains available.
#if defined(AK_OS_WINDOWS)
    new LittleWindowShortcut(action);
#elif defined(AK_OS_MACOS)
    EventHotKeyRef key {};
    if (RegisterEventHotKey(kVK_ANSI_N, cmdKey | optionKey, little_hotkey, GetApplicationEventTarget(), 0, &key) != noErr)
        return;
    EventTypeSpec type { kEventClassKeyboard, kEventHotKeyPressed };
    EventHandlerRef handler {};
    if (InstallApplicationEventHandler(handle_little_hotkey, 1, &type, &action, &handler) != noErr) {
        UnregisterEventHotKey(key);
        return;
    }
    QObject::connect(&action, &QObject::destroyed, [key, handler] {
        UnregisterEventHotKey(key);
        RemoveEventHandler(handler);
    });
#endif
}

}
