// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/Config.h"
#include "core/Database.h"
#include "core/Entry.h"
#include "core/EntryAttributes.h"
#include "core/Group.h"
#include "core/Translator.h"
#include "crypto/Crypto.h"
#include "gui/Application.h"
#include "gui/CloneDialog.h"
#include "gui/PasswordWidget.h"
#include "gui/entry/EditEntryWidget.h"
#include "gui/entry/EntryView.h"
#include "keeshare/KeeShare.h"
#include <QComboBox>
#include <QDialogButtonBox>
#include <QMenu>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QSslSocket>
#include <QToolButton>
#include <QTreeWidget>

class TestHost : public QWidget
{
    Q_OBJECT
public slots:
    void performGlobalAutoType(const QString&) {}
};

class TestLinkedEntries : public QObject
{
    Q_OBJECT
    QTemporaryDir configDir;
    QSharedPointer<Database> db;
    Entry* source = nullptr;

    static void selectAction(int index)
    {
        QTimer::singleShot(0, qApp, [index] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu) {
                menu->setActiveAction(menu->actions().at(index));
                QTest::keyClick(menu, Qt::Key_Return);
            }
        });
    }

private slots:
    void initTestCase()
    {
        QVERIFY(Crypto::init());
        QVERIFY(configDir.isValid());
        if (qEnvironmentVariableIsSet("KPXC_VERIFY_PACKAGE")) {
            QVERIFY(Config::isPortable());
            QCOMPARE(config()->get(Config::GUI_Language).toString(), QString("ru"));
            QVERIFY(QSslSocket::supportsSsl());
        }
        Config::createConfigFromFile(configDir.filePath("test.ini"), {});
        KeeShare::init(qApp);
        Translator::installTranslators("ru");
        config()->set(Config::AutoGeneratePasswordForNewEntries, true);
    }

    void init()
    {
        db = QSharedPointer<Database>::create();
        source = new Entry;
        source->setUuid(QUuid::createUuid());
        source->setGroup(db->rootGroup());
        source->setTitle("Directory");
        source->setUsername("alice");
        source->setPassword("old-demo");
        source->beginUpdate();
        source->setPassword("new-demo");
        source->endUpdate();
        QCOMPARE(source->historyItems().size(), 1);
    }

    void clone_data()
    {
        QTest::addColumn<int>("fields");
        QTest::newRow("normal") << 0;
        QTest::newRow("login") << 1;
        QTest::newRow("password") << 2;
        QTest::newRow("both") << 3;
    }

    void clone()
    {
        QFETCH(int, fields);
        auto* dialog = new CloneDialog(nullptr, db.data(), source);
        auto* all = dialog->findChild<QCheckBox*>("referencesClone");
        auto* user = dialog->findChild<QCheckBox*>("linkUsername");
        auto* pass = dialog->findChild<QCheckBox*>("linkPassword");
        auto* history = dialog->findChild<QCheckBox*>("historyClone");
        QVERIFY(all && user && pass && history);
        QCOMPARE(all->text(), QString::fromUtf8("Связать ссылками с исходной записью"));
        history->click();
        all->click();
        QVERIFY(user->isChecked() && pass->isChecked() && !history->isChecked());
        user->click();
        QVERIFY(all->isChecked() && pass->isChecked());
        pass->click();
        QVERIFY(!all->isChecked() && history->isEnabled());
        all->click();
        all->click();
        QVERIFY(!user->isChecked() && !pass->isChecked());
        if (fields & 1) {
            user->click();
        }
        if (fields & 2) {
            pass->click();
        }
        QCOMPARE(all->isChecked(), fields != 0);
        QCOMPARE(history->isEnabled(), fields == 0);
        QScopedPointer<Entry> draft;
        Entry* copy = nullptr;
        connect(dialog, &CloneDialog::entryCloned, this, [&](Entry* e) { copy = e; });
        connect(dialog, &CloneDialog::editLinkedClone, this, [&](Entry* e, Group* parent) {
            QCOMPARE(parent, source->group());
            draft.reset(e);
        });
        dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        if (!fields) {
            QVERIFY(copy);
            QCOMPARE(copy->password(), source->password());
            QCOMPARE(copy->username(), source->username());
            return;
        }
        QVERIFY(draft && !draft->group() && !copy);
        QCOMPARE(db->rootGroup()->entriesRecursive().size(), 1);
        QVERIFY(draft->historyItems().isEmpty());
        const auto login = Entry::buildReference(source->uuid(), EntryAttributes::UserNameKey);
        const auto secret = Entry::buildReference(source->uuid(), EntryAttributes::PasswordKey);
        QCOMPARE(draft->username(), fields & 1 ? login : source->username());
        QCOMPARE(draft->password(), fields & 2 ? secret : QString());
        EditEntryWidget editor;
        editor.loadEntry(draft.data(), true, false, "Test", db, true);
        QCOMPARE(editor.findChild<PasswordWidget*>("passwordEdit")->text(), draft->password());
        editor.clear();
        QCOMPARE(db->rootGroup()->entriesRecursive().size(), 1);
    }

    void draftLifecycle()
    {
        config()->set(Config::AutoSaveAfterEveryChange, false);
        auto key = QSharedPointer<CompositeKey>::create();
        key->addKey(QSharedPointer<PasswordKey>::create("DemoOnly"));
        QVERIFY(db->setKey(key));
        TestHost host;
        DatabaseWidget widget(db, &host);
        auto* view = widget.findChild<EntryView*>("entryView");
        QVERIFY(view);
        for (bool save : {false, true}) {
            view->setCurrentEntry(source);
            QCOMPARE(widget.currentSelectedEntry(), source);
            widget.cloneEntry();
            auto* dialog = widget.findChild<CloneDialog*>();
            QVERIFY(dialog);
            dialog->findChild<QCheckBox*>("referencesClone")->click();
            dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
            QCOMPARE(widget.currentMode(), DatabaseWidget::Mode::EditEntryMode);
            auto* editor = widget.findChild<EditEntryWidget*>("editEntryWidget");
            QVERIFY(editor);
            QCOMPARE(db->rootGroup()->entriesRecursive().size(), 1);
            QVERIFY(QMetaObject::invokeMethod(editor, save ? "acceptEntry" : "cancel", Qt::DirectConnection));
            QCOMPARE(widget.currentMode(), DatabaseWidget::Mode::ViewMode);
            QCOMPARE(db->rootGroup()->entriesRecursive().size(), save ? 2 : 1);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        auto* copy = db->rootGroup()->entriesRecursive().last();
        QVERIFY(copy != source);
        QCOMPARE(copy->resolvePlaceholder("{PASSWORD}"), source->password());
        view->setCurrentEntry(copy);
        widget.switchToEntryEdit();
        auto* editor = widget.findChild<EditEntryWidget*>("editEntryWidget");
        selectAction(0);
        editor->findChild<QToolButton*>("usernameReference")->click();
        QCOMPARE(editor->currentEntry(), source);
    }

    void linkedDatabase()
    {
        QTemporaryDir temp;
        auto key = QSharedPointer<CompositeKey>::create();
        key->addKey(QSharedPointer<PasswordKey>::create("DemoOnly"));
        QVERIFY(db->setKey(key));
        auto* target = new Entry;
        target->setUuid(QUuid::createUuid());
        target->setTitle("VPN");
        target->setGroup(db->rootGroup());
        const auto uid = target->uuid();
        const auto sid = source->uuid();
        {
            EditEntryWidget editor;
            editor.loadEntry(target, false, false, "Test", db);
            auto* user = editor.findChild<QToolButton*>("usernameReference");
            auto* pass = editor.findChild<QToolButton*>("passwordReference");
            QVERIFY(user && pass);
            QTimer::singleShot(0, &editor, [] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                auto* list = dialog->findChild<QTreeWidget*>();
                if (list->topLevelItemCount() != 1) {
                    dialog->reject();
                    return;
                }
                for (auto* box : dialog->findChildren<QCheckBox*>()) {
                    box->setChecked(true);
                }
                dialog->findChild<QLineEdit*>()->setText("DIRECTORY");
                list->setCurrentItem(list->topLevelItem(0));
                list->topLevelItem(0)->setSelected(true);
                dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
            });
            user->click();
            QVERIFY(user->isChecked() && pass->isChecked());
            selectAction(2);
            QTimer::singleShot(60, &editor, [] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dialog) {
                    return;
                }
                auto parts = dialog->findChildren<QLineEdit*>();
                parts.at(0)->setText("DOMAIN\\");
                dialog->accept();
            });
            user->click();
            bool ok = false;
            QVERIFY(QMetaObject::invokeMethod(&editor, "commitEntry", Qt::DirectConnection, Q_RETURN_ARG(bool, ok)));
            QVERIFY(ok);
        }
        const auto path = temp.filePath("linked.kdbx");
        QString error;
        QVERIFY2(db->saveAs(path, Database::Atomic, {}, &error), qPrintable(error));
        db = QSharedPointer<Database>::create();
        QVERIFY2(db->open(path, key, &error), qPrintable(error));
        target = db->rootGroup()->findEntryByUuid(uid);
        source = db->rootGroup()->findEntryByUuid(sid);
        QVERIFY(target && source);
        QCOMPARE(target->resolveMultiplePlaceholders(target->username()), QString("DOMAIN\\alice"));
        QCOMPARE(target->resolvePlaceholder("{USERNAME}"), QString("DOMAIN\\alice"));
        QCOMPARE(target->resolveMultiplePlaceholders(target->password()), QString("new-demo"));
        const auto link = Entry::buildReference(sid, EntryAttributes::UserNameKey);
        source->setUsername("bob");
        source->setPassword("changed-demo");
        QCOMPARE(target->resolvePlaceholder("{USERNAME}"), QString("DOMAIN\\bob"));
        QCOMPARE(target->resolvePlaceholder("{PASSWORD}"), QString("changed-demo"));
        target->setUsername("DOMAIN/" + link);
        QCOMPARE(target->resolvePlaceholder("{USERNAME}"), QString("DOMAIN/bob"));
        target->setUsername(link + "@example.org");
        QCOMPARE(target->resolvePlaceholder("{USERNAME}"), QString("bob@example.org"));
        {
            EditEntryWidget editor;
            editor.loadEntry(target, false, false, "Test", db);
            selectAction(4);
            editor.findChild<QToolButton*>("usernameReference")->click();
            QCOMPARE(editor.findChild<QComboBox*>("usernameComboBox")->currentText(), QString("bob@example.org"));
            selectAction(4);
            editor.findChild<QToolButton*>("passwordReference")->click();
            QVERIFY(editor.findChild<PasswordWidget*>("passwordEdit")->text().isEmpty());
        }
        target->replaceReferencesWithValues(source);
        QCOMPARE(target->username(), QString("bob@example.org"));
    }
};

int main(int argc, char** argv)
{
    Application app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    TestLinkedEntries test;
    return QTest::qExec(&test, argc, argv);
}

#include "TestLinkedEntries.moc"
