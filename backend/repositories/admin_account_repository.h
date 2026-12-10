#pragma once

#include <optional>
#include <string>

#include "repositories/account_repository.h"
#include "repositories/connection_provider.h"
#include "repositories/repository.h"

namespace repository
{

/// admin_account 表的行映射
struct AdminAccountRecord
{
    AccountId          id;          // 内部主键，不对外暴露
    std::string        admin_id;    // 登录账号，JWT sub
    PasswordCredential credential;  // 密码凭据
    Timestamp          created_at;
    Timestamp          updated_at;
};

/// 创建管理员账号的输入参数：不包含 id/时间戳等数据库生成字段
struct CreateAdminAccountParams
{
    std::string        admin_id;    // 登录账号，固定 8 位
    PasswordCredential credential;
};

/// admin_account 表仓储：只负责持久化，不负责 ID/凭据生成与业务规则
class AdminAccountRepository
{
public:
    AdminAccountRepository(IDbConnectionProvider& db_provider, std::string admin_table);

    // -------- 查询 --------

    /// @returns 不存在时返回 std::nullopt
    /// @throws common::AppException 数据库不可用
    std::optional<AdminAccountRecord> find_by_admin_id(const std::string& admin_id);

    // -------- 写入 --------

    /// 插入新管理员账号
    /// @returns 成功时返回完整记录（含生成的 id 与时间戳）；
    ///          admin_id 唯一冲突时返回 std::nullopt
    /// @throws common::AppException 数据库不可用
    std::optional<AdminAccountRecord> create(const CreateAdminAccountParams& params);

private:
    IDbConnectionProvider& m_db_provider;
    std::string            m_admin_table;
};

}  // namespace repository
