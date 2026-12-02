// 【阅读导引】
// 账户持久化：仅访问 admin_user；参数通过 bindValue 传入，结果或错误返回业务层。

// 声明 admin_user 表的数据访问对象，封装账号查询和最后登录时间更新。
#ifndef USERMODEL_H
#define USERMODEL_H

#include <QString>

// Model 层：只负责 admin_user 表的数据访问。
class UserModel
{
public:
    UserModel();
    enum CreateResult { Created, Duplicate, BootstrapClosed, CreateError };
    CreateResult createUser(const QString &username, const QString &passwordHash, bool bootstrapOnly = false);
    // 按用户名查询启用账户的 ID 与存储口令摘要，用于应用层校验与平滑升级。
    bool findActiveUserByName(QString &username, int &userId, QString &passwordHash);
    // 原子更新指定账户的口令摘要（如旧 MD5 登录成功后升级为加盐 PBKDF2）。
    bool updatePasswordHash(int userId, const QString &newHash);
    // 统计当前启用管理员数量，用于控制首次初始化与关闭匿名注册。
    bool countActiveUsers(int &count);
    // 按用户名和已加密密码查询用户；成功时写入 userId，匹配到账号返回 true。
    bool queryUserAndPwd(QString &username, QString &password, int &userId);
    // 更新指定用户的最后登录时间；返回受影响的记录数，失败返回负值。
    int updateLoginTime(int &userId);
    // 返回最近一次数据库操作失败时的错误文本。
    QString lastErrorText() const;

private:
    QString last_error_text; // 保存最近一次查询或更新失败的原因。
};

#endif // USERMODEL_H
