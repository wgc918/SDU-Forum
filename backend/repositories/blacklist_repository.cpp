#include "repositories/blacklist_repository.h"

#include <jdbc/cppconn/exception.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/ban_enums.h"
#include "common/errors.h"
#include "common/request_context.h"
#include "database/IResultSet.h"
#include "log.h"

namespace repository
{
namespace
{

/// 查询封禁记录所需的完整列，时间列转为 Unix 时间戳避免时区解析；
/// 永久封禁与未解封哨兵值分别映射为 NULL 与 0
constexpr char kSelectColumns[] =
    "id, account_id, reason, reason_code, ban_type, banned_by, "
    "UNIX_TIMESTAMP(banned_at) AS banned_at_ts, "
    "CASE WHEN expire_at = '9999-12-30 23:59:59' THEN NULL "
    "ELSE UNIX_TIMESTAMP(expire_at) END AS expire_at_ts, "
    "CASE WHEN unbanned_at = '1970-01-01 00:00:00' THEN 0 "
    "ELSE UNIX_TIMESTAMP(unbanned_at) END AS unbanned_at_ts, "
    "unbanned_by, unban_reason, `status`, source, ref_id";

/// 把时间点转换为 Unix 秒，用于 FROM_UNIXTIME 绑定
uint64_t to_epoch_seconds(Timestamp value)
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(value.time_since_epoch()).count());
}

[[noreturn]] void throw_ban_error(common::InternalErrorCode code, const char* operation,
                                  const std::string& internal_message)
{
    throw common::AppException(code, {common::ErrorDomain::Ban, operation}, internal_message);
}

/// 获取数据库连接，不可用时统一抛出业务异常
std::unique_ptr<IDbConnection> acquire_connection(IDbConnectionProvider& provider,
                                                  const char*            operation)
{
    auto conn = provider.acquire();
    if (!conn)
        throw_ban_error(common::InternalErrorCode::DatabaseUnavailable, operation,
                        "database connection unavailable");
    return conn;
}

/// 将结果集当前行映射为 BlacklistRecord；调用方负责推进游标
BlacklistRecord read_record(dcp::IResultSet& result)
{
    BlacklistRecord record;
    record.id           = result.get_uint64("id");
    record.account_id   = result.get_uint64("account_id");
    record.reason       = result.get_string("reason");
    record.reason_code  = static_cast<ban::ReasonCode>(result.get_uint("reason_code"));
    record.ban_type     = static_cast<ban::BanType>(result.get_uint("ban_type"));
    record.banned_by    = result.get_string("banned_by");
    record.banned_at    = Timestamp(std::chrono::seconds(result.get_int64("banned_at_ts")));
    record.expire_at    = result.is_null("expire_at_ts")
                              ? kPermanentExpire
                              : Timestamp(std::chrono::seconds(result.get_int64("expire_at_ts")));
    record.unbanned_at  = Timestamp(std::chrono::seconds(result.get_int64("unbanned_at_ts")));
    record.unbanned_by  = result.get_string("unbanned_by");
    record.unban_reason = result.get_string("unban_reason");
    record.status       = static_cast<ban::BanStatus>(result.get_int("status"));
    record.source       = ban::string_to_ban_source(result.get_string("source"));
    record.ref_id       = result.get_uint64("ref_id");
    return record;
}

/// 状态筛选按开发文档 §4.5 的语义展开为 SQL 条件
std::string status_condition(ban::BanStatus status)
{
    switch (status)
    {
        case ban::BanStatus::Active:
            return "`status` = 1 AND expire_at > NOW()";
        case ban::BanStatus::Expired:
            return "(`status` = 2 OR (`status` = 1 AND expire_at <= NOW()))";
        case ban::BanStatus::Revoked:
            return "`status` = 0";
    }
    return {};
}

/// 根据过滤条件拼装 WHERE 子句（不含参数绑定）
std::vector<std::string> build_conditions(const BlacklistQueryParams& params)
{
    std::vector<std::string> conditions;
    if (params.reason.has_value())
        conditions.emplace_back("reason_code = ?");
    if (params.type.has_value())
        conditions.emplace_back("ban_type = ?");
    if (params.from.has_value())
        conditions.emplace_back("banned_at >= FROM_UNIXTIME(?)");
    if (params.to.has_value())
        conditions.emplace_back("banned_at <= FROM_UNIXTIME(?)");
    if (params.status.has_value())
    {
        std::string condition = status_condition(*params.status);
        if (!condition.empty())
            conditions.emplace_back(std::move(condition));
    }
    if (params.account_id.has_value())
        conditions.emplace_back("account_id = ?");
    return conditions;
}

/// 把过滤条件参数依次绑定到语句，返回下一个可用参数下标
uint16_t bind_filter_params(IDbConnection& conn, const BlacklistQueryParams& params)
{
    uint16_t index = 1;
    if (params.reason.has_value())
        conn.set_int(index++, static_cast<int>(*params.reason));
    if (params.type.has_value())
        conn.set_int(index++, static_cast<int>(*params.type));
    if (params.from.has_value())
        conn.set_uint64(index++, to_epoch_seconds(*params.from));
    if (params.to.has_value())
        conn.set_uint64(index++, to_epoch_seconds(*params.to));
    if (params.account_id.has_value())
        conn.set_uint64(index++, *params.account_id);
    return index;
}

std::string join_conditions(const std::vector<std::string>& conditions)
{
    std::string clause;
    for (std::size_t i = 0; i < conditions.size(); i++)
    {
        if (i > 0)
            clause += " AND ";
        clause += conditions[i];
    }
    return clause;
}

}  // namespace

BlacklistRepository::BlacklistRepository(IDbConnectionProvider& db_provider,
                                         std::string            blacklist_table)
    : m_db_provider(db_provider), m_blacklist_table(std::move(blacklist_table))
{
}

bool BlacklistRepository::insert(const InsertBlacklistParams& params)
{
    // 维度幂等由业务层判断；仓储只负责写入
    auto conn = acquire_connection(m_db_provider, "insert");
    try
    {
        std::string sql = "INSERT INTO " + m_blacklist_table +
                          " (account_id, reason, reason_code, ban_type, banned_by,"
                          " expire_at, `status`, source, ref_id) ";
        // 永久封禁落库为哨兵字符串，其余时间点交由 FROM_UNIXTIME 按会话时区转换
        const bool permanent = params.expire_at == kPermanentExpire;
        if (permanent)
            sql += "VALUES (?,?,?,?,?,?,?,?,?)";
        else
            sql += "VALUES (?,?,?,?,?,FROM_UNIXTIME(?),?,?,?)";
        conn->prepare_statement(sql);
        conn->set_uint64(1, params.account_id);
        conn->set_string(2, params.reason);
        conn->set_int(3, static_cast<int>(params.reason_code));
        conn->set_int(4, static_cast<int>(params.ban_type));
        conn->set_string(5, params.banned_by);
        if (permanent)
            conn->set_datetime(6, "9999-12-30 23:59:59");
        else
            conn->set_uint64(6, to_epoch_seconds(params.expire_at));
        conn->set_int(7, static_cast<int>(params.status));
        conn->set_string(8, ban::ban_source_to_string(params.source));
        conn->set_uint64(9, params.ref_id);

        return conn->execute_update() > 0;
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s insert blacklist failed: account_id=%llu error=%s",
             common::current_request_id().c_str(),
             static_cast<unsigned long long>(params.account_id), e.what());
        throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "insert",
                        "database insert failed");
    }
}

int BlacklistRepository::unban(const UnbanBlacklistParams& params)
{
    auto conn = acquire_connection(m_db_provider, "unban");
    try
    {
        std::string sql = "UPDATE " + m_blacklist_table +
                          " SET unbanned_at = NOW(), unbanned_by = ?, unban_reason = ?,"
                          " `status` = ? WHERE account_id = ? AND `status` = ?"
                          " AND expire_at > NOW()";
        // ban_type = All 表示解除该账号全部生效记录
        if (params.ban_type != ban::BanType::All)
            sql += " AND ban_type = ?";

        conn->prepare_statement(sql);
        conn->set_string(1, params.operator_id);
        conn->set_string(2, params.unban_reason);
        conn->set_int(3, static_cast<int>(ban::BanStatus::Revoked));
        conn->set_uint64(4, params.account_id);
        conn->set_int(5, static_cast<int>(ban::BanStatus::Active));
        if (params.ban_type != ban::BanType::All)
            conn->set_int(6, static_cast<int>(params.ban_type));

        return conn->execute_update();
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s unban failed: account_id=%llu ban_type=%u error=%s",
             common::current_request_id().c_str(),
             static_cast<unsigned long long>(params.account_id),
             static_cast<unsigned>(params.ban_type), e.what());
        throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "unban",
                        "database update failed");
    }
}

int BlacklistRepository::expire_outdated()
{
    auto conn = acquire_connection(m_db_provider, "expire_outdated");
    try
    {
        conn->prepare_statement("UPDATE " + m_blacklist_table +
                                " SET unbanned_at = expire_at, `status` = ?, unbanned_by = ?,"
                                " unban_reason = ? WHERE `status` = ? AND expire_at < NOW()");
        conn->set_int(1, static_cast<int>(ban::BanStatus::Expired));
        conn->set_string(2, "system");
        conn->set_string(3, "到期自动解除");
        conn->set_int(4, static_cast<int>(ban::BanStatus::Active));

        int affected = conn->execute_update();
        LOGI("expire outdated ban rows=%d", affected);
        return affected;
    }
    catch (const sql::SQLException& e)
    {
        // 兜底任务不因单次失败中断，记录日志后返回 0
        LOGE("expire outdated ban failed: error=%s", e.what());
        return 0;
    }
}

bool BlacklistRepository::exists_active(uint64_t account_id, ban::BanType type)
{
    auto conn = acquire_connection(m_db_provider, "exists_active");
    try
    {
        conn->prepare_statement("SELECT 1 FROM " + m_blacklist_table +
                                " WHERE account_id = ? AND ban_type = ? AND `status` = ?"
                                " AND expire_at > NOW()");
        conn->set_uint64(1, account_id);
        conn->set_int(2, static_cast<int>(type));
        conn->set_int(3, static_cast<int>(ban::BanStatus::Active));

        auto res = conn->execute_query();
        if (!res)
            throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "exists_active",
                            "database query returned no result set");
        return res->next();
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s exists active ban failed: account_id=%llu ban_type=%u error=%s",
             common::current_request_id().c_str(), static_cast<unsigned long long>(account_id),
             static_cast<unsigned>(type), e.what());
        throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "exists_active",
                        "database query failed");
    }
}

bool BlacklistRepository::has_active_ban(uint64_t account_id)
{
    auto conn = acquire_connection(m_db_provider, "has_active_ban");
    try
    {
        conn->prepare_statement("SELECT 1 FROM " + m_blacklist_table +
                                " WHERE account_id = ? AND `status` = ?"
                                " AND expire_at > NOW()");
        conn->set_uint64(1, account_id);
        conn->set_int(2, static_cast<int>(ban::BanStatus::Active));

        auto res = conn->execute_query();
        if (!res)
            throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "has_active_ban",
                            "database query returned no result set");
        return res->next();
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s query active ban failed: account_id=%llu error=%s",
             common::current_request_id().c_str(), static_cast<unsigned long long>(account_id),
             e.what());
        throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "has_active_ban",
                        "database query failed");
    }
}

std::optional<BlacklistRecord> BlacklistRepository::find_active_ban(uint64_t     account_id,
                                                                    ban::BanType type)
{
    auto conn = acquire_connection(m_db_provider, "find_active_ban");
    try
    {
        conn->prepare_statement("SELECT " + std::string(kSelectColumns) + " FROM " +
                                m_blacklist_table +
                                " WHERE account_id = ? AND ban_type = ? AND `status` = ?"
                                " AND expire_at > NOW()");
        conn->set_uint64(1, account_id);
        conn->set_int(2, static_cast<int>(type));
        conn->set_int(3, static_cast<int>(ban::BanStatus::Active));

        auto res = conn->execute_query();
        if (!res)
            throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "find_active_ban",
                            "database query returned no result set");
        if (!res->next())
            return std::nullopt;
        return read_record(*res);
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s query ban detail failed: account_id=%llu ban_type=%u error=%s",
             common::current_request_id().c_str(), static_cast<unsigned long long>(account_id),
             static_cast<unsigned>(type), e.what());
        throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "find_active_ban",
                        "database query failed");
    }
}

BlacklistPageResult BlacklistRepository::search(const BlacklistQueryParams& params)
{
    if (params.page < 1 || params.page_size < 1)
        return {};

    auto conn = acquire_connection(m_db_provider, "search");
    try
    {
        const std::vector<std::string> conditions = build_conditions(params);
        const std::string              where_clause =
            conditions.empty() ? "" : " WHERE " + join_conditions(conditions);

        BlacklistPageResult result;
        conn->prepare_statement("SELECT COUNT(*) FROM " + m_blacklist_table + where_clause);
        bind_filter_params(*conn, params);
        auto res = conn->execute_query();
        if (!res)
            throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "search",
                            "database query returned no result set");
        if (res->next())
            result.total = res->get_uint64(1);

        conn->prepare_statement("SELECT " + std::string(kSelectColumns) + " FROM " +
                                m_blacklist_table + where_clause +
                                " ORDER BY banned_at DESC LIMIT ? OFFSET ?");
        uint16_t index = bind_filter_params(*conn, params);
        conn->set_int(index++, params.page_size);
        conn->set_int(index++, (params.page - 1) * params.page_size);

        res = conn->execute_query();
        if (!res)
            throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "search",
                            "database query returned no result set");

        while (res->next())
            result.items.push_back(read_record(*res));
        return result;
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s search blacklist failed: page=%d page_size=%d error=%s",
             common::current_request_id().c_str(), params.page, params.page_size, e.what());
        throw_ban_error(common::InternalErrorCode::DatabaseOperationFailed, "search",
                        "database query failed");
    }
}

}  // namespace repository
