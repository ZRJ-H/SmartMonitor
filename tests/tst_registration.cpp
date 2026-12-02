#include <QtTest>
#include <QSqlQuery>
#include <QDialog>
#include <QPasswordDigestor>
#include <QRegularExpression>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include "../view/loginwidget.h"
#include "../service/userservice.h"
#include "../util/dbconn.h"
class RegistrationTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        qputenv("SMART_MONITOR_DB_DRIVER", "QSQLITE");
        qputenv("SMART_MONITOR_DB_NAME", ":memory:");
    }
    void init() {
        QSqlQuery q(DbConn::getInstance()->database());
        QVERIFY(q.exec("CREATE TABLE admin_user (id INTEGER PRIMARY KEY, username TEXT UNIQUE COLLATE NOCASE, password TEXT NOT NULL, status INTEGER DEFAULT 1, last_login_time TEXT)"));
    }
    void cleanup() {
        QSqlQuery q(DbConn::getInstance()->database());
        QVERIFY(q.exec("DROP TABLE IF EXISTS admin_user"));
    }
    void validation() {
        UserService s;
        QCOMPARE(s.registerUser("bad", "abcdef", "abcdef").status, RegistrationResult::InvalidUserName);
        QCOMPARE(s.registerUser("tester01", "a b c d", "a b c d").status, RegistrationResult::InvalidPassword);
        QCOMPARE(s.registerUser("tester01", "abcdef", "abcdeg").status, RegistrationResult::PasswordMismatch);
    }
    void registerAndLogin() {
        UserService s;
        QCOMPARE(s.registerUser(" tester01 ", "abcdef", "abcdef").status, RegistrationResult::Success);
        QCOMPARE(s.registerUser("TESTER01", "ghijkl", "ghijkl", true).status, RegistrationResult::DuplicateUser);
        QCOMPARE(s.login("tester01", "abcdef").status, LoginResult::Success);
        QSqlQuery q(DbConn::getInstance()->database());
        QVERIFY(q.exec("SELECT password, last_login_time FROM admin_user WHERE username='tester01'"));
        QVERIFY(q.next()); QVERIFY(q.value(0).toString() != "abcdef"); QVERIFY(!q.value(1).isNull());
        QVERIFY(q.exec("UPDATE admin_user SET status=0 WHERE username='tester01'"));
        QCOMPARE(s.registerUser("tester01", "ghijkl", "ghijkl").status, RegistrationResult::DuplicateUser);
    }
    void bootstrapClosesAndAuthorizedAccountsUseDistinctSalts() {
        UserService s;
        const QString password(64, 'a');
        QCOMPARE(s.registerUser("admin01", password, password).status, RegistrationResult::Success);
        const auto denied = s.registerUser("admin02", password, password);
        QCOMPARE(denied.status, RegistrationResult::RegistrationClosed);
        QCOMPARE(denied.message, QStringLiteral("系统已存在管理员，请由管理员登录后创建账号。"));
        QCOMPARE(s.registerUser("admin02", password, password, true).status, RegistrationResult::Success);

        QSqlQuery query(DbConn::getInstance()->database());
        QVERIFY(query.exec("SELECT password FROM admin_user ORDER BY id"));
        QList<QByteArray> salts, digests;
        while (query.next()) {
            const QString stored = query.value(0).toString();
            QVERIFY(QRegularExpression(R"(^pbkdf2_sha256\$100000\$[0-9a-f]{32}\$[0-9a-f]{64}$)").match(stored).hasMatch());
            const auto fields = stored.toLatin1().split('$');
            salts << QByteArray::fromHex(fields.at(2));
            digests << QByteArray::fromHex(fields.at(3));
            QCOMPARE(digests.last(), QPasswordDigestor::deriveKeyPbkdf2(
                    QCryptographicHash::Sha256, password.toUtf8(), salts.last(), 100000, 32));
        }
        QCOMPARE(salts.size(), 2);
        QVERIFY(salts.first() != salts.last());
        QVERIFY(digests.first() != digests.last());
        QCOMPARE(s.login("admin02", "wrong-password").status, LoginResult::InvalidCredentials);
        QCOMPARE(s.login("admin02", password).status, LoginResult::Success);
    }
    void legacyPasswordUpgradesOnlyOnSuccessfulLogin() {
        QSqlQuery query(DbConn::getInstance()->database());
        const QString legacy = QStringLiteral("E80B5017098950FC58AAD83C8C14978E"); // MD5("abcdef")
        query.prepare("INSERT INTO admin_user(username,password) VALUES('legacy01',?)");
        query.addBindValue(legacy);
        QVERIFY(query.exec());
        UserService s;
        QCOMPARE(s.login("legacy01", "wrong-password").status, LoginResult::InvalidCredentials);
        QVERIFY(query.exec("SELECT password FROM admin_user"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), legacy);
        QCOMPARE(s.login("legacy01", "abcdef").status, LoginResult::Success);
        QVERIFY(query.exec("SELECT password FROM admin_user"));
        QVERIFY(query.next());
        const auto upgraded = query.value(0).toString();
        QVERIFY(upgraded.startsWith("pbkdf2_sha256$100000$"));
        QCOMPARE(s.login("legacy01", "abcdef").status, LoginResult::Success);
        QVERIFY(query.exec("SELECT password FROM admin_user"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), upgraded);
    }
    void buttonFlow() {
        LoginWidget w;
        QSignalSpy loggedIn(&w, &LoginWidget::login_success);
        QSignalSpy cancelled(&w, &LoginWidget::login_cancelled);
        bool submitted = false;
        QTimer::singleShot(0, &w, [&] {
            auto *d = w.findChild<QDialog *>("registrationDialog");
            if (!d) { if (auto *modal = QApplication::activeModalWidget()) modal->close(); return; }
            d->findChild<QLineEdit *>("registrationName")->setText("newuser1");
            d->findChild<QLineEdit *>("registrationPassword")->setText("abcdef");
            d->findChild<QLineEdit *>("registrationConfirmation")->setText("abcdef");
            d->findChild<QPushButton *>("registrationSubmit")->click();
            submitted = d->result() == QDialog::Accepted;
            if (!submitted) d->reject();
        });
        w.findChild<QPushButton *>("registerButton")->click();
        QVERIFY(submitted);
        QCOMPARE(w.findChild<QLineEdit *>("loginUserName")->text(), QString("newuser1"));
        QVERIFY(w.findChild<QLineEdit *>("loginPassword")->text().isEmpty());
        QCOMPARE(loggedIn.count(), 0); QCOMPARE(cancelled.count(), 0);
        UserService s; QCOMPARE(s.login("newuser1", "abcdef").status, LoginResult::Success);
    }
    void databaseFailure() {
        QSqlQuery q(DbConn::getInstance()->database()); QVERIFY(q.exec("DROP TABLE admin_user"));
        UserService s; QCOMPARE(s.registerUser("tester02", "abcdef", "abcdef").status, RegistrationResult::DatabaseError);
    }
    void cleanupTestCase() { DbConn::releaseDbConn(); }
};
QTEST_MAIN(RegistrationTests)
#include "tst_registration.moc"
