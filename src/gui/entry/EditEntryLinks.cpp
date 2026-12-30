// SPDX-License-Identifier: GPL-2.0-or-later
#include "EditEntryWidget.h"
#include "ui_EditEntryWidgetMain.h"
#include "core/Database.h"
#include "core/Entry.h"
#include "core/EntryAttributes.h"
#include "core/Group.h"
#include "core/Tools.h"
#include "gui/PasswordWidget.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QTreeWidget>

namespace
{
    // Only manage simple, same-field UUID links. Leave other KeePass expressions editable as text.
    QRegularExpressionMatch fieldLink(const QString& value, bool password)
    {
        static const QRegularExpression userLink(
            R"(^([^{}]*)\{REF:U@I:([0-9a-f]{32})\}([^{}]*)$)", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression passLink(
            R"(^()\{REF:P@I:([0-9a-f]{32})\}$)", QRegularExpression::CaseInsensitiveOption);
        return (password ? passLink : userLink).match(value);
    }

    Entry* findSource(Database* db, const QUuid& id, const QUuid& current)
    {
        auto* entry = db && !id.isNull() && id != current ? db->rootGroup()->findEntryByUuid(id) : nullptr;
        return entry && !entry->isRecycled() ? entry : nullptr;
    }
}

void EditEntryWidget::updateLinks()
{
    for (bool password : {false, true}) {
        auto* button = password ? m_mainUi->passwordReference : m_mainUi->usernameReference;
        const auto value = password ? m_mainUi->passwordEdit->text() : m_mainUi->usernameComboBox->currentText();
        const auto match = fieldLink(value, password);
        const bool linked = match.hasMatch();
        button->setEnabled(m_entry && !m_history);
        button->setChecked(linked);
        QString hint = password ? tr("Link password") : tr("Link username");
        if (linked && m_entry) {
            auto* source = findSource(m_db.data(), Tools::hexToUuid(match.captured(2)), m_entry->uuid());
            hint = source ? tr("Linked to %1 / %2").arg(source->group()->fullPath(), source->title())
                          : tr("Source unavailable");
        }
        button->setAccessibleName(hint);
        button->setToolTip(Qt::convertFromPlainText(hint));
    }
}

void EditEntryWidget::manageLink(bool password)
{
    updateLinks();
    if (!m_entry || !m_db || m_history) {
        return;
    }
    const auto current = m_entry->uuid();
    const auto raw = password ? m_mainUi->passwordEdit->text() : m_mainUi->usernameComboBox->currentText();
    const auto match = fieldLink(raw, password);
    if (!match.hasMatch()) {
        chooseSource(password);
        return;
    }
    const auto id = Tools::hexToUuid(match.captured(2));
    auto* source = findSource(m_db.data(), id, current);
    QMenu menu(this);
    auto* open = menu.addAction(tr("Open source entry"));
    open->setEnabled(source);
    auto* change = menu.addAction(tr("Change source…"));
    auto* format = password ? nullptr : menu.addAction(tr("Set username format…"));
    menu.addSeparator();
    auto* keep = menu.addAction(tr("Unlink and keep value"));
    const auto field = password ? EntryAttributes::PasswordKey : EntryAttributes::UserNameKey;
    keep->setEnabled(source && !source->isAttributeReference(field));
    auto* clear = menu.addAction(tr("Unlink and clear"));
    auto* button = password ? m_mainUi->passwordReference : m_mainUi->usernameReference;
    auto* action = menu.exec(button->mapToGlobal(QPoint(0, button->height())));
    if (!action || !m_entry || !m_db || m_entry->uuid() != current || m_history) {
        return;
    }
    source = findSource(m_db.data(), id, current);
    if (action == change) {
        chooseSource(password);
    } else if (action == format) {
        formatUsername();
    } else if (action == open && source) {
        if (m_create) {
            setModified();
        }
        cancel(); // Follow the editor's existing Save / Discard / Cancel flow.
        if (!m_entry) {
            emit openReference(id);
        }
    } else if (action == clear || (action == keep && source && !source->isAttributeReference(field))) {
        if (password) {
            m_mainUi->passwordEdit->setShowPassword(false);
            m_mainUi->passwordEdit->setText(action == keep ? source->password() : QString());
        } else {
            const auto text = action == keep ? match.captured(1) + source->username() + match.captured(3) : QString();
            m_mainUi->usernameComboBox->lineEdit()->setText(text);
        }
    }
}

void EditEntryWidget::chooseSource(bool password)
{
    const auto current = m_entry->uuid();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Link fields to another entry"));
    QVBoxLayout layout(&dialog);
    QLineEdit search;
    search.setPlaceholderText(tr("Search by title, group or UUID"));
    layout.addWidget(&search);
    QTreeWidget list;
    list.setRootIsDecorated(false);
    list.setHeaderLabels({tr("Title"), tr("Group")});
    layout.addWidget(&list);
    QCheckBox user(tr("Username"));
    QCheckBox pass(tr("Password"));
    user.setChecked(!password);
    pass.setChecked(password);
    QHBoxLayout fields;
    fields.addWidget(&user);
    fields.addWidget(&pass);
    layout.addLayout(&fields);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout.addWidget(&buttons);
    auto* ok = buttons.button(QDialogButtonBox::Ok);
    ok->setText(tr("Link selected fields"));
    ok->setEnabled(false);
    for (const auto* entry : m_db->rootGroup()->entriesRecursive()) {
        if (entry->uuid() == current || entry->isRecycled()) {
            continue;
        }
        auto* item = new QTreeWidgetItem(&list, {entry->title(), entry->group()->fullPath()});
        item->setData(0, Qt::UserRole, entry->uuid());
        item->setToolTip(0, entry->uuidToHex());
        item->setData(0, Qt::UserRole + 1, entry->isAttributeReference(EntryAttributes::UserNameKey));
        item->setData(0, Qt::UserRole + 2, entry->isAttributeReference(EntryAttributes::PasswordKey));
    }
    list.sortItems(0, Qt::AscendingOrder);
    list.setColumnWidth(0, 270);
    const auto filter = [&] {
        auto* selected = list.selectedItems().value(0);
        const auto query = search.text().trimmed();
        for (int i = 0; i < list.topLevelItemCount(); ++i) {
            auto* item = list.topLevelItem(i);
            const bool chained = (user.isChecked() && item->data(0, Qt::UserRole + 1).toBool())
                                 || (pass.isChecked() && item->data(0, Qt::UserRole + 2).toBool());
            item->setHidden(chained || (!item->text(0).contains(query, Qt::CaseInsensitive)
                                        && !item->text(1).contains(query, Qt::CaseInsensitive)
                                        && !item->toolTip(0).contains(query, Qt::CaseInsensitive)));
        }
        if (selected && selected->isHidden()) {
            list.clearSelection();
        }
        ok->setEnabled(!list.selectedItems().isEmpty() && (user.isChecked() || pass.isChecked()));
    };
    connect(&search, &QLineEdit::textChanged, &dialog, filter);
    connect(&user, &QCheckBox::toggled, &dialog, filter);
    connect(&pass, &QCheckBox::toggled, &dialog, filter);
    connect(&list, &QTreeWidget::itemSelectionChanged, ok, [&] {
        ok->setEnabled(!list.selectedItems().isEmpty() && (user.isChecked() || pass.isChecked()));
    });
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    filter();
    dialog.resize(610, 420);
    if (dialog.exec() != QDialog::Accepted || list.selectedItems().isEmpty() || !m_entry
        || m_entry->uuid() != current || m_history) {
        return;
    }
    const auto id = list.selectedItems().first()->data(0, Qt::UserRole).toUuid();
    auto* source = findSource(m_db.data(), id, current);
    if (!source || (user.isChecked() && source->isAttributeReference(EntryAttributes::UserNameKey))
        || (pass.isChecked() && source->isAttributeReference(EntryAttributes::PasswordKey))) {
        return;
    }
    if (user.isChecked()) {
        const auto old = fieldLink(m_mainUi->usernameComboBox->currentText(), false);
        const auto link = Entry::buildReference(id, EntryAttributes::UserNameKey);
        m_mainUi->usernameComboBox->lineEdit()->setText(old.captured(1) + link + old.captured(3));
    }
    if (pass.isChecked()) {
        m_mainUi->passwordEdit->setText(Entry::buildReference(id, EntryAttributes::PasswordKey));
    }
}

void EditEntryWidget::formatUsername()
{
    const auto current = m_entry->uuid();
    const auto match = fieldLink(m_mainUi->usernameComboBox->currentText(), false);
    if (!match.hasMatch()) {
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Set username format…"));
    QFormLayout layout(&dialog);
    QLineEdit prefix(match.captured(1)), suffix(match.captured(3));
    prefix.setPlaceholderText(QStringLiteral("DOMAIN\\"));
    suffix.setPlaceholderText(QStringLiteral("@example.org"));
    layout.addRow(tr("Prefix"), &prefix);
    layout.addRow(tr("Suffix"), &suffix);
    QLabel preview;
    preview.setTextFormat(Qt::PlainText);
    layout.addRow(tr("Example"), &preview);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout.addRow(&buttons);
    const auto update = [&] {
        const auto parts = prefix.text() + suffix.text();
        const bool valid = !parts.contains('{') && !parts.contains('}');
        buttons.button(QDialogButtonBox::Ok)->setEnabled(valid);
        preview.setText(valid ? prefix.text() + QStringLiteral("user") + suffix.text() : tr("Braces are not allowed"));
    };
    connect(&prefix, &QLineEdit::textChanged, &dialog, update);
    connect(&suffix, &QLineEdit::textChanged, &dialog, update);
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    update();
    if (dialog.exec() == QDialog::Accepted && m_entry && m_entry->uuid() == current && !m_history) {
        const auto link = Entry::buildReference(Tools::hexToUuid(match.captured(2)), EntryAttributes::UserNameKey);
        m_mainUi->usernameComboBox->lineEdit()->setText(prefix.text() + link + suffix.text());
    }
}
