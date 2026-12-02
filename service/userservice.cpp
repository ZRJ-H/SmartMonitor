// 【阅读导引】
// 用户业务：把格式校验、失败限流、密码摘要和数据库操作组织成登录/注册用例。
// 返回结果对象供界面解释；数据库故障与账号密码不匹配分开处理。

// 实现登录用例的完整决策顺序：格式校验、锁定检查、凭据查询、失败计数和成功收尾。
#include "userservice.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QRegularExpression>

namespace {
constexpr int iterations = 100000;

QByteArray derivePassword(const QString &password, const QByteArray &salt)
{
    return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256,
                                               password.toUtf8(), salt, iterations, 32);
}

bool equalDigest(const QByteArray &actual, const QByteArray &expected)
{
    if (actual.size() != expected.size()) return false;
    volatile unsigned char difference = 0;
    for (qsizetype i = 0; i < actual.size(); ++i)
        difference |= static_cast<unsigned char>(actual.at(i) ^ expected.at(i));
    return difference == 0;
}
}

// 构造对象并初始化所需成员；冒号后的初始化列表先于函数体执行。
UserService::UserService()
    : user_model(),
      login_throttle()
{
}

// 按格式→锁定→凭据→更新时间的顺序决策，返回包含身份和限流信息的结果。
LoginResult UserService::login(const QString &userName,
                               const QString &plainPassword)
{
    LoginResult result;
    QString confirmed_name = userName.trimmed();

    if (!AuthPolicy::isUserNameValid(confirmed_name)) {
        result.status = LoginResult::InvalidUserNameFormat;
        return result;
    }
    if (!AuthPolicy::isPasswordValid(plainPassword)) {
        result.status = LoginResult::InvalidPasswordFormat;
        return result;
    }

    const QDateTime now = QDateTime::currentDateTime();
    const QString throttleKey = confirmed_name.toCaseFolded();
    if (login_throttle.isLocked(throttleKey, now, &result.lockSeconds)) {
        result.status = LoginResult::Locked;
        result.remainingAttempts = 0;
        return result;
    }

    QString storedHash;
    bool needsUpgrade = false;
    int user_id = -1;

    if (!user_model.findActiveUserByName(confirmed_name, user_id, storedHash)
        || !verifyPassword(plainPassword, storedHash, &needsUpgrade)) {
        if (!user_model.lastErrorText().isEmpty()) {
            result.status = LoginResult::DatabaseError;
            result.errorText = user_model.lastErrorText();
            return result;
        }

        const LoginFailure failure =
            login_throttle.recordFailure(throttleKey, now);
        result.remainingAttempts = failure.remainingAttempts;
        result.lockSeconds = failure.lockSeconds;
        if (failure.locked) {
            result.status = LoginResult::Locked;
        }
        return result;
    }

    if (needsUpgrade && !user_model.updatePasswordHash(user_id, hashPassword(plainPassword))) {
        result.status = LoginResult::DatabaseError;
        result.errorText = user_model.lastErrorText();
        return result;
    }
    if (user_model.updateLoginTime(user_id) < 0) {
        result.status = LoginResult::DatabaseError;
        result.errorText = user_model.lastErrorText().isEmpty()
                ? QStringLiteral("更新最近登录时间失败")
                : user_model.lastErrorText();
        return result;
    }

    result.status = LoginResult::Success;
    result.userId = user_id;
    result.userName = confirmed_name;
    login_throttle.recordSuccess(throttleKey);
    return result;
}

// 生成兼容现有课程数据库的十六进制 MD5；它不是现代密码存储方案。
QString UserService::md5Text(const QString &text)
{
    const QByteArray digest = QCryptographicHash::hash(
        text.toUtf8(),
        QCryptographicHash::Md5
    );
    return QString::fromLatin1(digest.toHex());
}

QString UserService::hashPassword(const QString &plainPassword)
{
    quint32 randomWords[4];
    QRandomGenerator::system()->fillRange(randomWords);
    const QByteArray salt(reinterpret_cast<const char *>(randomWords), sizeof(randomWords));
    return QStringLiteral("pbkdf2_sha256$%1$%2$%3").arg(iterations)
            .arg(QString::fromLatin1(salt.toHex()),
                 QString::fromLatin1(derivePassword(plainPassword, salt).toHex()));
}

bool UserService::verifyPassword(const QString &plainPassword, const QString &storedHash,
                                 bool *needsUpgrade)
{
    if (needsUpgrade) *needsUpgrade = false;
    static const QRegularExpression modern(
            QStringLiteral(R"(\Apbkdf2_sha256\$100000\$([a-fA-F0-9]{32})\$([a-fA-F0-9]{64})\z)"));
    const auto match = modern.match(storedHash);
    if (match.hasMatch()) {
        const QByteArray salt = QByteArray::fromHex(match.captured(1).toLatin1());
        return equalDigest(derivePassword(plainPassword, salt),
                           QByteArray::fromHex(match.captured(2).toLatin1()));
    }
    static const QRegularExpression legacy(QStringLiteral(R"(\A[a-fA-F0-9]{32}\z)"));
    if (!legacy.match(storedHash).hasMatch()) return false;
    const bool valid = equalDigest(md5Text(plainPassword).toLatin1(), storedHash.toLatin1().toLower());
    if (needsUpgrade) *needsUpgrade = valid;
    return valid;
}

// 先验证格式及两次密码一致，再创建用户；把重复账号与数据库故障区分。
RegistrationResult UserService::registerUser(const QString &name, const QString &password,
                                             const QString &confirmation, bool authorizedByAdmin)
{
    if (!AuthPolicy::isUserNameValid(name.trimmed()))
        return {RegistrationResult::InvalidUserName, QStringLiteral("账号须为 6-10 位字母、数字或下划线。")};
    if (!AuthPolicy::isPasswordValid(password))
        return {RegistrationResult::InvalidPassword, QStringLiteral("密码须为 6-64 位且不能包含空白字符。")};
    if (password != confirmation)
        return {RegistrationResult::PasswordMismatch, QStringLiteral("两次输入的密码不一致。")};
    const RegistrationResult closed{RegistrationResult::RegistrationClosed,
        QStringLiteral("系统已存在管理员，请由管理员登录后创建账号。")};
    if (!authorizedByAdmin) {
        int activeCount;
        if (!user_model.countActiveUsers(activeCount))
            return {RegistrationResult::DatabaseError, user_model.lastErrorText()};
        if (activeCount > 0) return closed;
    }
    const auto result = user_model.createUser(name.trimmed(), hashPassword(password), !authorizedByAdmin);
    if (result == UserModel::BootstrapClosed) return closed;
    if (result == UserModel::Duplicate)
        return {RegistrationResult::DuplicateUser, QStringLiteral("该用户名已存在，请更换用户名。")};
    if (result != UserModel::Created)
        return {RegistrationResult::DatabaseError, QStringLiteral("注册失败，请检查数据库连接后重试。")};
    return {RegistrationResult::Success, QStringLiteral("注册成功，请输入密码和验证码登录。")};
}
