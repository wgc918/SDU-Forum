#include "services/admin/user_ban_service.h"

#include <chrono>
#include <cstddef>
#include <string>

#include "common/ban_enums.h"
#include "common/errors.h"
#include "common/request_context.h"
#include "log.h"

namespace admin::service
{
namespace
{

/// 永久封禁的时间单位标记
constexpr uint16_t kPermanentTimeType = 0xFFFF;

[[noreturn]] void throw_ban_error(common::InternalErrorCode code, const char* operation,
                                  const std::string& internal_message)
{
    throw common::AppException(code, {common::ErrorDomain::Ban, operation}, internal_message);
}

/// 根据封禁时长计算过期时间；永久封禁返回 kPermanentExpire
/// @throws common::AppException 时长参数非法
repository::Timestamp resolve_expire_at(const dto::BanRequest& request)
{
    if (request.time_type == kPermanentTimeType)
        return repository::kPermanentExpire;

    std::chrono::seconds offset{0};
    switch (request.time_type)
    {
        case 0:
            offset = std::chrono::seconds(static_cast<long long>(request.time) * 60);
            break;
        case 1:
            offset = std::chrono::seconds(static_cast<long long>(request.time) * 3600);
            break;
        case 2:
            offset = std::chrono::seconds(static_cast<long long>(request.time) * 86400);
            break;
        default:
            break;
    }
    return std::chrono::system_clock::now() + offset;
}

/// 取写库用的原因原文：自定义原因用请求原文，标准原因用标准文案兜底
std::string resolve_reason_text(const dto::BanRequest& request)
{
    if (request.reason_code == ban::ReasonCode::Unspecified ||
        request.reason_code == ban::ReasonCode::ManualCustom)
        return request.reason;
    return ban::ReasonDisplayText(request.reason_code);
}

/// 封禁记录 -> 列表项；昵称由用户模块补充，封禁模块只保有账号 ID
dto::ListBanEntry to_list_entry(const repository::BlacklistRecord& record)
{
    dto::ListBanEntry entry;
    entry.user_id = common::current_user_id();
    entry.ban_at  = record.banned_at;
    entry.exp_at  = record.expire_at;  // 永久封禁保留 kPermanentExpire 哨兵值
    entry.reason  = record.reason;
    entry.status  = ban::ban_status_to_string(record.status);
    return entry;
}

/// 条件查询黑名单并转换为分页响应
/// @throws common::AppException 参数非法 / 数据库不可用
dto::BanPageResponse query_blacklist(repository::BlacklistRepository& blacklist_repo,
                                     repository::BlacklistQueryParams params, int page,
                                     int page_size)
{
    params.page      = page;
    params.page_size = page_size;

    const repository::BlacklistPageResult result = blacklist_repo.search(params);

    dto::BanPageResponse response;
    response.page      = static_cast<std::size_t>(page);
    response.page_size = static_cast<std::size_t>(page_size);
    response.total     = static_cast<std::size_t>(result.total);
    response.item.reserve(result.items.size());
    for (const auto& record : result.items)
        response.item.push_back(to_list_entry(record));
    return response;
}

/// 请求 DTO -> 仓储查询参数（分页字段由 query_blacklist 统一填充）
repository::BlacklistQueryParams to_query_params(const dto::BanQueryRequest& request)
{
    repository::BlacklistQueryParams params;
    params.reason     = request.reason;
    params.type       = request.type;
    params.from       = request.from;
    params.to         = request.to;
    params.status     = request.status;
    params.account_id = request.id;
    return params;
}

}  // namespace

UserBanService::UserBanService(repository::BlacklistRepository& blacklist_repo)
    : m_blacklist_repo(blacklist_repo)
{
}

void UserBanService::ban(const dto::BanRequest& request)
{
    /// BanType::All 在语义上是所有维度的并集：已有 All 时任何维度都不能再插入
    if (m_blacklist_repo.exists_active(request.id, ban::BanType::All))
    {
        LOGW("request_id=%s ban failed: account already banned, account_id=%llu, ban_type=%u",
             common::current_request_id().c_str(), static_cast<unsigned long long>(request.id),
             static_cast<unsigned>(request.type));
        throw_ban_error(common::InternalErrorCode::Conflict, "ban", "account is already banned");
    }

    /// 同维度幂等：已有具体维度记录时只拒绝该维度
    if (request.type != ban::BanType::All &&
        m_blacklist_repo.exists_active(request.id, request.type))
    {
        LOGW("request_id=%s ban failed: account already banned, account_id=%llu, ban_type=%u",
             common::current_request_id().c_str(), static_cast<unsigned long long>(request.id),
             static_cast<unsigned>(request.type));
        throw_ban_error(common::InternalErrorCode::Conflict, "ban", "account is already banned");
    }

    repository::InsertBlacklistParams params;
    params.account_id  = request.id;
    params.reason      = resolve_reason_text(request);
    params.reason_code = request.reason_code;
    params.ban_type    = request.type;
    params.banned_by   = request.operator_id;
    params.expire_at   = resolve_expire_at(request);
    params.status      = ban::BanStatus::Active;
    params.source      = request.source;
    params.ref_id      = request.ref_id;

    if (!m_blacklist_repo.insert(params))
    {
        LOGW("request_id=%s ban failed: insert blacklist failed, account_id=%llu",
             common::current_request_id().c_str(), static_cast<unsigned long long>(request.id));
        throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "ban",
                        "failed to insert blacklist record");
    }

    LOGI("request_id=%s ban succeeded: account_id=%llu, ban_type=%u, operator_id=%s",
         common::current_request_id().c_str(), static_cast<unsigned long long>(request.id),
         static_cast<unsigned>(request.type), request.operator_id.c_str());
}

void UserBanService::unban(const dto::UnbanRequest& request)
{
    /// 1.封禁 All 时解除单一维度无效
    /// 2.封禁单一维度（含多个）用 All 可全部解除
    const bool has_active = request.type == ban::BanType::All
                                ? m_blacklist_repo.has_active_ban(request.id)
                                : m_blacklist_repo.exists_active(request.id, request.type);
    if (!has_active)
    {
        LOGW("request_id=%s unban failed: no active ban, account_id=%llu, ban_type=%u",
             common::current_request_id().c_str(), static_cast<unsigned long long>(request.id),
             static_cast<unsigned>(request.type));
        throw_ban_error(common::InternalErrorCode::ResourceNotFound, "unban",
                        "no active ban record");
    }

    repository::UnbanBlacklistParams params;
    params.account_id   = request.id;
    params.ban_type     = request.type;
    params.operator_id  = request.operator_id;
    params.unban_reason = request.reason;

    if (m_blacklist_repo.unban(params) <= 0)
    {
        LOGW("request_id=%s unban failed: no record updated, account_id=%llu",
             common::current_request_id().c_str(), static_cast<unsigned long long>(request.id));
        throw_ban_error(common::InternalErrorCode::ResourceNotFound, "unban",
                        "no active ban record");
    }

    LOGI("request_id=%s unban succeeded: account_id=%llu, ban_type=%u, operator_id=%s",
         common::current_request_id().c_str(), static_cast<unsigned long long>(request.id),
         static_cast<unsigned>(request.type), request.operator_id.c_str());
}

dto::BanPageResponse UserBanService::get_ban_history(const dto::BanHistoryRequest& request) const
{
    repository::BlacklistQueryParams params;
    params.account_id = request.id;
    if (request.type != ban::BanType::All)
        params.type = request.type;

    return query_blacklist(m_blacklist_repo, params, request.page, request.page_size);
}

dto::BanPageResponse UserBanService::search_blacklist(const dto::BanQueryRequest& request)
{
    return query_blacklist(m_blacklist_repo, to_query_params(request), request.page,
                           request.page_size);
}

}  // namespace admin::service
