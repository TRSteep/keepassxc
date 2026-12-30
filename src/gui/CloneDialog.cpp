/*
 *  Copyright (C) 2017 KeePassXC Team <team@keepassxc.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 or (at your option)
 *  version 3 of the License.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "CloneDialog.h"
#include "ui_CloneDialog.h"

CloneDialog::CloneDialog(DatabaseWidget* parent, Database* db, Entry* entry)
    : QDialog(parent)
    , m_ui(new Ui::CloneDialog())
{
    m_db = db;
    m_entry = entry;
    m_parent = parent;

    m_ui->setupUi(this);

    const auto syncFields = [this] {
        const bool linked = m_ui->linkUsername->isChecked() || m_ui->linkPassword->isChecked();
        m_ui->referencesClone->setChecked(linked);
        if (linked) {
            m_ui->historyClone->setChecked(false);
        }
        m_ui->historyClone->setEnabled(!linked);
    };
    connect(m_ui->referencesClone, &QCheckBox::clicked, this, [this](bool checked) {
        m_ui->linkUsername->setChecked(checked);
        m_ui->linkPassword->setChecked(checked);
    });
    connect(m_ui->linkUsername, &QCheckBox::toggled, this, syncFields);
    connect(m_ui->linkPassword, &QCheckBox::toggled, this, syncFields);

    window()->layout()->setSizeConstraint(QLayout::SetFixedSize);
#if QT_VERSION >= QT_VERSION_CHECK(5, 9, 0)
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
#else
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
#endif
    setAttribute(Qt::WA_DeleteOnClose);

    connect(m_ui->buttonBox, SIGNAL(rejected()), SLOT(close()));
    connect(m_ui->buttonBox, SIGNAL(accepted()), SLOT(cloneEntry()));
}

void CloneDialog::cloneEntry()
{
    if (!m_entry || !m_entry->group()) {
        reject();
        return;
    }
    Entry::CloneFlags flags = Entry::CloneNewUuid | Entry::CloneResetTimeInfo;

    if (m_ui->titleClone->isChecked()) {
        flags |= Entry::CloneRenameTitle;
    }

    const bool user = m_ui->linkUsername->isChecked();
    const bool password = m_ui->linkPassword->isChecked();
    if (user) {
        flags |= Entry::CloneUserAsRef;
    }
    if (password) {
        flags |= Entry::ClonePassAsRef;
    }

    if (!user && !password && m_ui->historyClone->isChecked()) {
        flags |= Entry::CloneIncludeHistory;
    }

    auto entry = m_entry->clone(flags);
    if (user || password) {
        if (!password) {
            entry->setPassword({});
        }
        // Keep the draft out of the database until the editor accepts it.
        emit editLinkedClone(entry, m_entry->group());
    } else {
        entry->setGroup(m_entry->group());
        emit entryCloned(entry);
    }
    close();
}

CloneDialog::~CloneDialog()
{
}
