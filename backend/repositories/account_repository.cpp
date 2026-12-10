#include "repositories/account_repository.h"

#include <jdbc/cppconn/exception.h>

#include <chrono>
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

[[noreturn]] void throw_account_error(common::InternalErrorCode code, const char* operation,
                                      const std::string& internal_message)
{
    throw common::AppException(code, {common::ErrorDomain::Account, operation}, internal_message);
}

/// 获取数据库连接，不可用时统一抛出业务异常
std::unique_ptr<IDbConnection> acquire_connection(IDbConnectionProvider& provider,
                                                  const char*            operation)
{
    auto conn = provider.acquire();
    if (!conn)
        throw_account_error(common::InternalErrorCode::DatabaseUnavailable, operation,
                            "database connection unavailable");
    return conn;
}

/// 查询账号所需的完整列，时间列转为 Unix 时间戳避免时区解析
std::string select_account_sql(const std::string& table)
{
    return "SELECT id, public_id, user_id, password_hash, salt, iterations, "
           "UNIX_TIMESTAMP(delete_at) AS delete_at_ts, "
           "UNIX_TIMESTAMP(created_at) AS created_at_ts, "
           "UNIX_TIMESTAMP(updated_at) AS updated_at_ts FROM " +
           table;
}

/// 将结果集当前行映射为 AccountRecord；无行时返回 std::nullopt
std::optional<AccountRecord> read_account(dcp::IResultSet& result)
{
    if (!result.next())
        return std::nullopt;

    AccountRecord record;
    record.id                    = result.get_uint64("id");
    record.public_id             = result.get_string("public_id");
    record.user_id               = result.get_string("user_id");
    record.credential.hash       = result.get_string("password_hash");
    record.credential.salt       = result.get_string("salt");
    record.credential.iterations = static_cast<std::uint32_t>(result.get_int("iterations"));

    if (!result.is_null("delete_at_ts"))
        record.deleted_at = Timestamp(std::chrono::seconds(result.get_int64("delete_at_ts")));

    record.created_at = Timestamp(std::chrono::seconds(result.get_int64("created_at_ts")));
    record.updated_at = Timestamp(std::chrono::seconds(result.get_int64("updated_at_ts")));
    return record;
}

}  // namespace

AccountRepository::AccountRepository(IDbConnectionProvider& db_provider, std::string account_table)
    : m_db_provider(db_provider), m_account_table(std::move(account_table))
{
}

std::optional<AccountRecord> AccountRepository::find_by_id(AccountId id)
{
    auto conn = acquire_connection(m_db_provider, "find_by_id");
    try
    {
        conn->prepare_statement(select_account_sql(m_account_table) +
                                " WHERE id = ? AND delete_at IS NULL");
        conn->set_uint64(1, id);
        auto res = conn->execute_query();
        if (!res)
            throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "query_account",
                                "database query returned no result set");
        return read_account(*res);
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s find account by id failed: id=%llu error=%s",
             common::current_request_id().c_str(), static_cast<unsigned long long>(id), e.what());
        throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "find_by_id",
                            "database query failed");
    }
}

std::optional<AccountRecord> AccountRepository::find_by_public_id(const std::string& public_id)
{
    auto conn = acquire_connection(m_db_provider, "find_by_public_id");
    try
    {
        conn->prepare_statement(select_account_sql(m_account_table) +
                                " WHERE public_id = ? AND delete_at IS NULL ");
        conn->set_string(1, public_id);
        auto res = conn->execute_query();
        if (!res)
            throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "query_account",
                                "database query returned no result set");
        return read_account(*res);
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s find account by public_id failed: public_id=%s error=%s",
             common::current_request_id().c_str(), public_id.c_str(), e.what());
        throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "find_by_public_id",
                            "database query failed");
    }
}

std::optional<AccountRecord> AccountRepository::find_by_user_id(const std::string& user_id)
{
    auto conn = acquire_connection(m_db_provider, "find_by_user_id");
    try
    {
        conn->prepare_statement(select_account_sql(m_account_table) +
                                " WHERE user_id = ? AND delete_at IS NULL");
        conn->set_string(1, user_id);
        auto res = conn->execute_query();
        if (!res)
            throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "query_account",
                                "database query returned no result set");
        return read_account(*res);
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s find account by user_id failed: user_id=%s error=%s",
             common::current_request_id().c_str(), user_id.c_str(), e.what());
        throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "find_by_user_id",
                            "database query failed");
    }
}

bool AccountRepository::exists_by_user_id(const std::string& user_id)
{
    auto conn = acquire_connection(m_db_provider, "exists_by_user_id");
    try
    {
        conn->prepare_statement("SELECT 1 FROM " + m_account_table +
                                " WHERE user_id = ? AND delete_at IS NULL");
        conn->set_string(1, user_id);

        auto res = conn->execute_query();
        if (!res)
            throw_account_error(common::InternalErrorCode::DatabaseOperationFailed,
                                "exists_by_user_id", "database query returned no result set");
        return res->next();
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s check account existence failed: user_id=%s error=%s",
             common::current_request_id().c_str(), user_id.c_str(), e.what());
        throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "exists_by_user_id",
                            "database query failed");
    }
}

std::optional<AccountRecord> AccountRepository::create(const CreateAccountParams& params)
{
    auto conn = acquire_connection(m_db_provider, "create");
    try
    {
        conn->prepare_statement("INSERT INTO " + m_account_table +
                                " (public_id,user_id,password_hash,salt,iterations) "
                                "VALUES(?,?,?,?,?)");
        conn->set_string(1, params.public_id);
        conn->set_string(2, params.user_id);
        conn->set_string(3, params.credential.hash);
        conn->set_string(4, params.credential.salt);
        conn->set_int(5, static_cast<int>(params.credential.iterations));

        if (conn->execute_update() == 0)
            throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "create",
                                "insert affected no rows");

        conn->prepare_statement(select_account_sql(m_account_table) +
                                " WHERE user_id = ? AND delete_at IS NULL");
        conn->set_string(1, params.user_id);
        auto res = conn->execute_query();
        if (!res)
            throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "create",
                                "created account row not found");
        return read_account(*res);
    }
    catch (const sql::SQLException& e)
    {
        if (e.getErrorCode() == kDuplicateEntry)
        {
            LOGW("request_id=%s create account conflict: user_id=%s error=%s",
                 common::current_request_id().c_str(), params.user_id.c_str(), e.what());
            return std::nullopt;
        }
        LOGE("request_id=%s create account failed: user_id=%s error=%s",
             common::current_request_id().c_str(), params.user_id.c_str(), e.what());
        throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "create",
                            "database insert failed");
    }
}

bool AccountRepository::update_credential(AccountId id, const PasswordCredential& credential)
{
    auto conn = acquire_connection(m_db_provider, "update_credential");
    try
    {
        conn->prepare_statement("UPDATE " + m_account_table +
                                " SET password_hash = ?, salt = ?, iterations = ? "
                                "WHERE id = ? AND delete_at IS NULL");
        conn->set_string(1, credential.hash);
        conn->set_string(2, credential.salt);
        conn->set_int(3, static_cast<int>(credential.iterations));
        conn->set_uint64(4, id);

        return conn->execute_update() > 0;
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s update account credential failed: id=%llu error=%s",
             common::current_request_id().c_str(), static_cast<unsigned long long>(id), e.what());
        throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "update_credential",
                            "database update failed");
    }
}

bool AccountRepository::soft_delete(AccountId id)
{
    auto conn = acquire_connection(m_db_provider, "soft_delete");
    try
    {
        conn->prepare_statement("UPDATE " + m_account_table +
                                " SET delete_at = NOW() WHERE id = ? AND delete_at IS NULL");
        conn->set_uint64(1, id);

        return conn->execute_update() > 0;
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s soft delete account failed: id=%llu error=%s",
             common::current_request_id().c_str(), static_cast<unsigned long long>(id), e.what());
        throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "soft_delete",
                            "database update failed");
    }
}

bool AccountRepository::hard_delete(AccountId id)
{
    auto conn = acquire_connection(m_db_provider, "hard_delete");
    try
    {
        conn->prepare_statement("DELETE FROM " + m_account_table + " WHERE id = ?");
        conn->set_uint64(1, id);

        return conn->execute_update() > 0;
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s hard delete account failed: id=%llu error=%s",
             common::current_request_id().c_str(), static_cast<unsigned long long>(id), e.what());
        throw_account_error(common::InternalErrorCode::DatabaseOperationFailed, "hard_delete",
                            "database delete failed");
    }
}

}  // namespace repository
