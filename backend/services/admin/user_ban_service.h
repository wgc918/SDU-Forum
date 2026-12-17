#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "common/ban_enums.h"
#include "repositories/blacklist_repository.h"
#include "repositories/repository.h"

namespace admin::service
{
namespace dto
{
struct BanRequest
{
    repository::AccountId id;
    std::string           operator_id;
    std::string           reason;  // 自定义原因原文（code=Unspecified/ManualCustom 时必填）
    ban::ReasonCode       reason_code = ban::ReasonCode::Unspecified;
    ban::BanType          type        = ban::BanType::All;
    uint16_t              time_type   = 0;  // 0=分钟 1=小时 2=天 0xFFFF=永久
    uint32_t              time        = 0;  // 时长数值；永久时忽略
    uint64_t              ref_id      = 0;  // 关联工单/举报 ID，0=无
    ban::BanSource        source      = ban::BanSource::Manual;
};

struct UnbanRequest
{
    repository::AccountId id;
    std::string           operator_id;
    ban::BanType          type;
    std::string           reason;
};

struct BanHistoryRequest
{
    repository::AccountId id;
    ban::BanType          type;
    int                   page      = 1;
    int                   page_size = 20;
};

struct BanQueryRequest
{
    std::optional<ban::ReasonCode>       reason;  // reason_code
    std::optional<ban::BanType>          type;    // ban_type
    std::optional<repository::Timestamp> from;    // banned_at 起始（含）
    std::optional<repository::Timestamp> to;      // banned_at 结束（含）
    std::optional<ban::BanStatus>        status;  // 按状态语义展开
    std::optional<repository::AccountId> id;      // 指定账号
    int                                  page      = 1;
    int                                  page_size = 20;
};

struct ListBanEntry
{
    std::string           user_id;
    std::string           nike_name;
    repository::Timestamp ban_at;
    repository::Timestamp exp_at;
    std::string           reason;
    std::string           status;
};

struct DetailBanResponse
{
    std::string user_id;
    std::string nike_name;

    uint64_t              id         = 0;
    uint64_t              account_id = 0;
    std::string           reason;  // reason default ''
    ban::ReasonCode       reason_code = ban::ReasonCode::Unspecified;
    ban::BanType          ban_type    = ban::BanType::All;
    std::string           banned_by;     // default auto = 系统自动
    repository::Timestamp banned_at;     // "YYYY-MM-DD HH:MM:SS"
    repository::Timestamp expire_at;     // default 9999-12-30=永久
    repository::Timestamp unbanned_at;   // default 1970-01-01=未解封
    std::string           unbanned_by;   // default ''
    std::string           unban_reason;  // default ''
    ban::BanStatus        status = ban::BanStatus::Active;
    ban::BanSource        source = ban::BanSource::Manual;
    uint64_t              ref_id = 0;  // 0 = 无关联
};

struct BanPageResponse
{
    std::size_t               page;
    std::size_t               page_size;
    std::size_t               total;
    std::vector<ListBanEntry> item;
};
}  // namespace dto

class UserBanService
{
public:
    UserBanService(repository::BlacklistRepository& blacklist_repo);

    // ---------- 黑名单操作 ----------

    /// 将用户加入黑名单（按 ban_type 维度幂等：已存在同维度生效记录则拒绝）
    /// @param user_id     被拉黑的用户 ID
    /// @param operator_id 执行操作的管理员 ID
    /// @param reason      拉黑原因（用于审计）
    void ban(const dto::BanRequest& request);

    /// 解除封禁（按 ban_type 维度；ban_type=All 时解除全部）
    /// @param user_id     被解除的用户 ID
    /// @param operator_id 执行操作的管理员 ID
    void unban(const dto::UnbanRequest& request);

    /// 获取用户全部封禁历史（含已解除/已过期）
    dto::BanPageResponse get_ban_history(const dto::BanHistoryRequest& request) const;

    dto::BanPageResponse search_blacklist(const dto::BanQueryRequest& request);

    /// 对于过期自动解封的处理
    /// 不设定时任务，靠查询时兜底——但"兜底"必须是"查询时不依赖 status 字段"
    /// WHERE account_id = ? AND ban_type = ?
    /// AND status = 1 AND expire_at > NOW()
    /// 周期线程做全局兜底清理

private:
    repository::BlacklistRepository& m_blacklist_repo;
};
}  // namespace admin::service