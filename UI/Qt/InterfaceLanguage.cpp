/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/InterfaceLanguage.h>
#include <UI/Qt/StringUtils.h>

#include <QActionGroup>
#include <QApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QSettings>
#include <QTranslator>

namespace Ladybird {

static QSettings interface_settings()
{
    return QSettings("Seven", "Browser");
}

InterfaceTranslator::InterfaceTranslator(QObject* parent)
    : QTranslator(parent)
{
    QFile file(":/zh-TW.json");
    if (file.open(QIODevice::ReadOnly))
        m_messages = QJsonDocument::fromJson(file.readAll()).object();
}

QString InterfaceTranslator::translate(char const*, char const* source, char const*, int) const
{
    return m_messages.value(QString::fromUtf8(source)).toString();
}

bool use_taiwan_chinese(QString const& preference, QLocale const& system_locale)
{
    if (!preference.isEmpty())
        return preference == "zh-TW";
    return system_locale.language() == QLocale::Chinese && system_locale.script() == QLocale::TraditionalHanScript;
}

void initialize_interface_language()
{
    auto preference = interface_settings().value("InterfaceLanguage").toString();
    auto languages = QLocale::system().uiLanguages();
    auto locale = languages.isEmpty() ? QLocale::system() : QLocale(languages.first());
    auto use_chinese = use_taiwan_chinese(preference, locale);
    // The process serving built-in pages inherits this independently of website languages.
    qputenv("SEVEN_INTERFACE_LANGUAGE", use_chinese ? "zh-TW" : "en");
    if (use_chinese)
        QCoreApplication::installTranslator(new InterfaceTranslator(qApp));
}

QString ui_text(char const* source)
{
    return QCoreApplication::translate("Browser", source);
}

String ui_string(char const* source)
{
    return ak_string_from_qstring(ui_text(source));
}

void add_interface_language_menu(QMenu& parent)
{
    auto* menu = parent.addMenu(ui_text("Interface Language"));
    auto* group = new QActionGroup(menu);
    auto add_language = [&](QString const& name, QString const& tag) {
        auto* action = menu->addAction(name);
        action->setCheckable(true);
        action->setData(tag);
        group->addAction(action);
    };
    add_language(ui_text("System Default"), {});
    add_language("English", "en");
    add_language(QStringLiteral("中文（台灣）"), "zh-TW");
    QObject::connect(menu, &QMenu::aboutToShow, group, [group] {
        auto preference = interface_settings().value("InterfaceLanguage").toString();
        for (auto* action : group->actions())
            action->setChecked(action->data().toString() == preference);
    });
    QObject::connect(group, &QActionGroup::triggered, menu, [menu](QAction* action) {
        auto settings = interface_settings();
        if (settings.value("InterfaceLanguage").toString() == action->data().toString())
            return;
        settings.setValue("InterfaceLanguage", action->data());
        QMessageBox::information(menu, ui_text("Interface Language"), ui_text("Restart to apply the language change."));
    });
}

}
