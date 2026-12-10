#include "admin_account_repository.h"

#include <jdbc/cppconn/exception.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <utility>

#include "common/errors.h"
#include "common/request_context.h"
#include "database/IResultSet.h"
#include "log.h"

namespace repository
{
namespace
{

/// MySQL 唯一键冲突错误码（ER_DUP_ENTRY）
constexpr int kDuplicateEntry = 1062;

[[noreturn]] void throw_admin_account_error(common::InternalErrorCode code, const char* operation,
                                            const std::string& internal_message)
{
    throw common::AppException(code, {common::ErrorDomain::AdminAuth, operation}, internal_message);
}

/// 获取数据库连接，不可用时统一抛出业务异常
std::unique_ptr<IDbConnection> acquire_connection(IDbConnectionProvider& provider,
                                                  const char*            operation)
{
    auto conn = provider.acquire();
    if (!conn)
        throw_admin_account_error(common::InternalErrorCode::DatabaseUnavailable, operation,
                                  "database connection unavailable");
    return conn;
}

/// 查询管理员账号所需的完整列，时间列转为 Unix 时间戳避免时区解析
std::string select_admin_account_sql(const std::string& table)
{
    return "SELECT id, admin_id, password_hash, salt, iterations, "
           "UNIX_TIMESTAMP(created_at) AS created_at_ts, "
           "UNIX_TIMESTAMP(updated_at) AS updated_at_ts FROM " +
           table;
}

/// 将结果集当前行映射为 AdminAccountRecord；无行时返回 std::nullopt
std::optional<AdminAccountRecord> read_admin_account(dcp::IResultSet& result)
{
    if (!result.next())
        return std::nullopt;

    AdminAccountRecord record;
    record.id                    = result.get_uint64("id");
    record.admin_id              = result.get_string("admin_id");
    record.credential.hash       = result.get_string("password_hash");
    record.credential.salt       = result.get_string("salt");
    record.credential.iterations = static_cast<uint32_t>(result.get_int("iterations"));
    record.created_at = Timestamp(std::chrono::seconds(result.get_int64("created_at_ts")));
    record.updated_at = Timestamp(std::chrono::seconds(result.get_int64("updated_at_ts")));
    return record;
}

}  // namespace

AdminAccountRepository::AdminAccountRepository(IDbConnectionProvider& db_provider,
                                               std::string            admin_table)
    : m_db_provider(db_provider), m_admin_table(std::move(admin_table))
{
}

std::optional<AdminAccountRecord> AdminAccountRepository::find_by_admin_id(
    const std::string& admin_id)
{
    auto conn = acquire_connection(m_db_provider, "find_by_admin_id");
    try
    {
        conn->prepare_statement(select_admin_account_sql(m_admin_table) +
                                " WHERE admin_id = ?");
        conn->set_string(1, admin_id);
        auto res = conn->execute_query();
        if (!res)
            throw_admin_account_error(common::InternalErrorCode::DatabaseOperationFailed,
                                      "query_admin_account",
                                      "database query returned no result set");
        return read_admin_account(*res);
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s find admin account failed: admin_id=%s error=%s",
             common::current_request_id().c_str(), admin_id.c_str(), e.what());
        throw_admin_account_error(common::InternalErrorCode::DatabaseOperationFailed,
                                  "find_by_admin_id", "database query failed");
    }
}

std::optional<AdminAccountRecord> AdminAccountRepository::create(
    const CreateAdminAccountParams& params)
{
    auto conn = acquire_connection(m_db_provider, "create");
    try
    {
        conn->prepare_statement("INSERT INTO " + m_admin_table +
                                " (admin_id,password_hash,salt,iterations) VALUES(?,?,?,?)");
        conn->set_string(1, params.admin_id);
        conn->set_string(2, params.credential.hash);
        conn->set_string(3, params.credential.salt);
        conn->set_int(4, static_cast<int>(params.credential.iterations));

        if (conn->execute_update() == 0)
            throw_admin_account_error(common::InternalErrorCode::DatabaseOperationFailed,
                                      "create", "insert affected no rows");

        conn->prepare_statement(select_admin_account_sql(m_admin_table) + " WHERE admin_id = ?");
        conn->set_string(1, params.admin_id);
        auto res = conn->execute_query();
        if (!res)
            throw_admin_account_error(common::InternalErrorCode::DatabaseOperationFailed,
                                      "create", "created admin account row not found");
        return read_admin_account(*res);
    }
    catch (const sql::SQLException& e)
    {
        if (e.getErrorCode() == kDuplicateEntry)
        {
            LOGW("request_id=%s create admin account conflict: admin_id=%s error=%s",
                 common::current_request_id().c_str(), params.admin_id.c_str(), e.what());
            return std::nullopt;
        }
        LOGE("request_id=%s create admin account failed: admin_id=%s error=%s",
             common::current_request_id().c_str(), params.admin_id.c_str(), e.what());
        throw_admin_account_error(common::InternalErrorCode::DatabaseOperationFailed, "create",
                                  "database insert failed");
    }
}

}  // namespace repository
