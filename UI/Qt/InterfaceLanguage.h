/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/String.h>
#include <QJsonObject>
#include <QTranslator>

class QLocale;
class QMenu;

namespace Ladybird {

class InterfaceTranslator final : public QTranslator {
public:
    explicit InterfaceTranslator(QObject* parent = nullptr);
    bool isEmpty() const override { return m_messages.isEmpty(); }
    QString translate(char const*, char const* source, char const*, int) const override;

private:
    QJsonObject m_messages;
};

bool use_taiwan_chinese(QString const& preference, QLocale const& system_locale);
void initialize_interface_language();
void add_interface_language_menu(QMenu&);
QString ui_text(char const*);
String ui_string(char const*);

}
