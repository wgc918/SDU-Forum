#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "common/ban_enums.h"
#include "repositories/connection_provider.h"
#include "repositories/repository.h"

namespace repository
{

/// 永久封禁的 expire_at 哨兵值，落库时映射为 '9999-12-30 23:59:59'
inline constexpr Timestamp kPermanentExpire = Timestamp::max();
/// 未解封的 unbanned_at 哨兵值，对应库中 '1970-01-01 00:00:00'
inline constexpr Timestamp kNotUnbanned{};

/// blacklist 表的行映射
struct BlacklistRecord
{
    uint64_t        id         = 0;
    uint64_t        account_id = 0;  // 被封账号内部 ID，外键引用 account.id
    std::string     reason;          // 展示原因，默认空串
    ban::ReasonCode reason_code = ban::ReasonCode::Unspecified;
    ban::BanType    ban_type    = ban::BanType::All;
    std::string     banned_by;  // 操作人 admin_id，系统写入 auto
    Timestamp       banned_at;
    Timestamp       expire_at;    // 永久封禁为 kPermanentExpire
    Timestamp       unbanned_at;  // 未解封为 kNotUnbanned
    std::string     unbanned_by;  // 解封操作人，自动过期写 system
    std::string     unban_reason;
    ban::BanStatus  status = ban::BanStatus::Active;
    ban::BanSource  source = ban::BanSource::Manual;
    uint64_t        ref_id = 0;  // 关联举报单/工单 ID，0 = 无关联
};

/// 插入封禁记录的输入参数：不包含 id/banned_at 等数据库生成字段
struct InsertBlacklistParams
{
    uint64_t        account_id = 0;
    std::string     reason;
    ban::ReasonCode reason_code = ban::ReasonCode::Unspecified;
    ban::BanType    ban_type    = ban::BanType::All;
    std::string     banned_by;  // 操作人 admin_id，系统写入 auto
    Timestamp       expire_at;  // 永久封禁为 kPermanentExpire
    ban::BanStatus  status = ban::BanStatus::Active;
    ban::BanSource  source = ban::BanSource::Manual;
    uint64_t        ref_id = 0;
};

/// 解除封禁的输入参数
struct UnbanBlacklistParams
{
    uint64_t     account_id = 0;
    ban::BanType ban_type   = ban::BanType::All;  // All 表示解除该账号全部生效记录
    std::string  operator_id;                     // 解封操作人 admin_id
    std::string  unban_reason;
};

/// 条件查询的输入参数：各过滤字段为 nullopt 表示不过滤
struct BlacklistQueryParams
{
    std::optional<ban::ReasonCode> reason;      // reason_code
    std::optional<ban::BanType>    type;        // ban_type
    std::optional<Timestamp>       from;        // banned_at 起始（含）
    std::optional<Timestamp>       to;          // banned_at 结束（含）
    std::optional<ban::BanStatus>  status;      // 按状态语义展开
    std::optional<uint64_t>        account_id;  // 指定账号
    int                            page      = 1;
    int                            page_size = 20;
};

/// 条件查询的分页结果
struct BlacklistPageResult
{
    std::vector<BlacklistRecord> items;
    uint64_t                     total = 0;
};

/// blacklist 表仓储：负责封禁记录的持久化与生效判定
/// @details
///     生效判定统一为 `status = 1 AND expire_at > NOW()`，禁止只看 status。
///     `BanType::All` 不展开为多条记录，判定时先看 All 再看具体维度（见开发文档 §2.3、§3.1）。
class BlacklistRepository
{
public:
    BlacklistRepository(IDbConnectionProvider& db_provider, std::string blacklist_table);

    // -------- 写入 --------

    /// 插入一条封禁记录
    /// @returns 受影响行数大于 0 时返回 true
    /// @throws common::AppException 数据库不可用
    bool insert(const InsertBlacklistParams& params);

    /// 解除封禁（按维度；ban_type = All 时解除该账号全部生效记录）
    /// 会写入 unbanned_at = NOW()、unbanned_by、unban_reason、status = 0
    /// @returns 实际更新的行数
    /// @throws common::AppException 数据库不可用
    int unban(const UnbanBlacklistParams& params);

    /// 全局兜底：把已过期但仍为 status = 1 的记录批量置为 status = 2（已过期）
    /// @returns 受影响行数
    /// @throws common::AppException 数据库不可用
    int expire_outdated();

    // -------- 查询（生效判定统一：status = 1 AND expire_at 未到） --------

    /// 检查某账号在某维度是否存在生效中记录
    /// @note 仅按维度精确匹配，不包含 All 覆盖的情况；All 由认证中间件单独校验
    /// @throws common::AppException 数据库不可用
    bool exists_active(uint64_t account_id, ban::BanType type);

    /// 任一维度存在生效记录即返回 true
    /// @throws common::AppException 数据库不可用
    bool has_active_ban(uint64_t account_id);

    /// 某维度的生效封禁详情
    /// @returns 无生效记录时返回 std::nullopt
    /// @throws common::AppException 数据库不可用
    std::optional<BlacklistRecord> find_active_ban(uint64_t account_id, ban::BanType type);

    /// 条件查询（分页），按 banned_at DESC 排序
    /// @throws common::AppException 数据库不可用
    BlacklistPageResult search(const BlacklistQueryParams& params);

private:
    IDbConnectionProvider& m_db_provider;
    std::string            m_blacklist_table;
};

}  // namespace repository
