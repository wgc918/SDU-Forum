#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include "repositories/connection_provider.h"

namespace repository
{

using AccountId = std::uint64_t;
using Timestamp = std::chrono::system_clock::time_point;

/// 密码学凭据：由上层认证服务生成，仓储只负责持久化
struct PasswordCredential
{
    std::string   hash;        // password_hash, PBKDF2-SHA256 hex
    std::string   salt;        // salt, 随机盐 hex
    std::uint32_t iterations;  // PBKDF2 迭代次数
};

/// account 表的行映射
struct AccountRecord
{
    AccountId                id;
    std::string              public_id;
    std::string              user_id;
    PasswordCredential       credential;
    std::optional<Timestamp> deleted_at;  // 对应列 delete_at
    Timestamp                created_at;
    Timestamp                updated_at;
};

/// 创建账号的输入参数：不包含 id/时间戳等数据库生成字段
struct CreateAccountParams
{
    std::string        public_id;  // 对外公开 ID，由上层生成
    std::string        user_id;    // 登录账号
    PasswordCredential credential;
};

/// account 表仓储：只负责持久化，不负责 ID/凭据生成与业务规则
class AccountRepository
{
public:
    AccountRepository(IDbConnectionProvider& db_provider, std::string account_table);

    // -------- 查询（默认过滤已软删除记录） --------

    /// @returns 不存在或已软删除时返回 std::nullopt
    /// @throws common::AppException 数据库不可用
    std::optional<AccountRecord> find_by_id(AccountId id);

    /// @returns 不存在或已软删除时返回 std::nullopt
    /// @throws common::AppException 数据库不可用
    std::optional<AccountRecord> find_by_public_id(const std::string& public_id);

    /// @returns 不存在或已软删除时返回 std::nullopt
    /// @throws common::AppException 数据库不可用
    std::optional<AccountRecord> find_by_user_id(const std::string& user_id);

    /// @throws common::AppException 数据库不可用
    bool exists_by_user_id(const std::string& user_id);

    // -------- 写入 --------

    /// 插入新账号
    /// @returns 成功时返回完整记录（含生成的 id 与时间戳）；
    ///          user_id 或 public_id 唯一冲突时返回 std::nullopt
    /// @throws common::AppException 数据库不可用
    std::optional<AccountRecord> create(const CreateAccountParams& params);

    /// 更新密码凭据（改密/重置）
    /// @returns 记录不存在或已软删除时返回 false
    /// @throws common::AppException 数据库不可用
    bool update_credential(AccountId id, const PasswordCredential& credential);

    /// 软删除（写入 deleted_at），用于注销
    /// @returns 记录不存在或已删除时返回 false
    /// @throws common::AppException 数据库不可用
    bool soft_delete(AccountId id);

    /// 硬删除（谨慎使用，通常仅用于数据清理/合规擦除）
    /// @returns 记录不存在时返回 false
    /// @throws common::AppException 数据库不可用
    bool hard_delete(AccountId id);

private:
    IDbConnectionProvider& m_db_provider;
    std::string            m_account_table;
};

}  // namespace repository