#include "token_repository.h"

#include <jdbc/cppconn/exception.h>

#include <chrono>
#include <memory>
#include <optional>

#include "auth/token_signer.h"
#include "common/errors.h"
#include "common/request_context.h"
#include "conn-pool/pooledConnGuard.h"
#include "log.h"
#include "redis-pool/RedisConnGuard.h"
#include "repositories/connection_provider.h"
#include "utils/utils.h"

namespace repository
{

namespace
{
/// MySQL 唯一键冲突错误码（ER_DUP_ENTRY）
constexpr int         kDuplicateEntry  = 1062;
constexpr const char* kNullSentinel    = "__NULL__";    // 空值哨兵（防缓存穿透）
constexpr const char* kPresentSentinel = "__EXISTS__";  // 仅用于 exist_token 的存在标记

std::string make_token_cache_key(const std::string& token_hash, const std::string& token_type)
{
    return "token:" + token_type + ":" + token_hash;
}

[[noreturn]] void throw_token_error(common::InternalErrorCode code, const char* operation,
                                    const std::string& internal_message)
{
    throw common::AppException(code, {common::ErrorDomain::Token, operation}, internal_message);
}

/// 获取数据库连接，不可用时统一抛出业务异常
std::unique_ptr<IDbConnection> acquire_db_connection(IDbConnectionProvider& provider,
                                                     const char*            operation)
{
    auto conn = provider.acquire();
    if (!conn)
        throw_token_error(common::InternalErrorCode::DatabaseUnavailable, operation,
                          "database connection unavailable");
    return conn;
}

std::unique_ptr<ICacheConnection> acquire_cache_connection(ICacheConnectionProvider& provider,
                                                           const char*               operation)
{
    auto conn = provider.acquire();
    if (!conn)
        throw_token_error(common::InternalErrorCode::CacheUnavailable, operation,
                          "redis connection unavailable");
    return conn;
}
}  // namespace

TokenRepository::TokenRepository(IDbConnectionProvider&    db_provider,
                                 ICacheConnectionProvider& cache_provider,
                                 const TokenStoreConfig&   config)
    : m_db_provider(db_provider),
      m_cache_provider(cache_provider),
      m_token_table(config.refresh_token_table),
      m_hash_secret(config.hash_secret),
      m_refresh_ttl_s(config.refresh_ttl_s),
      m_access_ttl_s(config.access_ttl_s)
{
}

/// @throws common::AppException 数据库不可用
bool TokenRepository::exist_token(const std::string& token_hash, const std::string& token_type)
{
    auto redis_conn = acquire_cache_connection(m_cache_provider, "exist token");
    auto db_conn    = acquire_db_connection(m_db_provider, "exist token");

    const std::string key = make_token_cache_key(token_hash, token_type);
    // cache
    try
    {
        auto cached = redis_conn->get(key);
        if (cached.has_value())
        {
            // 命中空哨兵，表示数据库中明确不存在
            if (*cached == kNullSentinel)
            {
                return false;
            }
            return true;
        }
    }
    catch (const sw::redis::Error& e)
    {
        LOGW("request_id=%s redis get token failed: token_type=%s error=%s",
             common::current_request_id().c_str(), token_type.c_str(), e.what());
    }

    // mysql
    bool exists = false;
    try
    {
        db_conn->prepare_statement("SELECT 1 FROM " + m_token_table +
                                   " WHERE token_hash = ? AND token_type = ?");
        db_conn->set_string(1, token_hash);
        db_conn->set_string(2, token_type);
        auto res = db_conn->execute_query();
        if (!res)
            throw_token_error(common::InternalErrorCode::DatabaseOperationFailed, "exist",
                              "query failed");
        exists = res->next();
    }
    catch (const sql::SQLException& e)
    {
        LOGE("request_id=%s find token failed: token_type=%s error=%s",
             common::current_request_id().c_str(), token_type.c_str(), e.what());
        throw_token_error(common::InternalErrorCode::DatabaseOperationFailed, "query",
                          "database query failed");
    }

    // backfill
    try
    {
        if (exists)
        {
            redis_conn->set(
                key, kPresentSentinel,
                token_type == infra::kAccessTokenType ? m_access_ttl_s : m_refresh_ttl_s);
        }
        else
        {
            redis_conn->set(key, kNullSentinel, m_access_ttl_s);
        }
    }
    catch (const sw::redis::Error& e)
    {
        LOGW("request_id=%s redis backfill failed: token_type=%s error=%s",
             common::current_request_id().c_str(), token_type.c_str(), e.what());
    }
    return exists;
}

//---------------- 写入 ----------------------

/// @throws common::AppException 数据库不可用
bool TokenRepository::insert_token(const InsertTokenParams& param)
{
    auto conn = acquire_db_connection(m_db_provider, "revoke token");
    try
    {
        conn->prepare_statement("INSERT INTO " + m_token_table +
                                " (token_hash, token_type, expires_at) VALUES (?, ?, ?)");
        conn->set_string(1, param.token_hash);
        conn->set_string(2, param.token_type);
        conn->set_datetime(
            3, utils::timestamp_to_string(std::chrono::duration_cast<std::chrono::seconds>(
                                              param.expires_at.time_since_epoch())
                                              .count()));
        return conn->execute_update() > 0;
    }
    catch (const sql::SQLException& e)
    {
        if (e.getErrorCode() == kDuplicateEntry)
        {
            LOGW("request_id=%s insert token conflict: token_type=%s error=%s",
                 common::current_request_id().c_str(), param.token_type.c_str(), e.what());
            return false;
        }
        LOGE("request_id=%s insert token failed: token_type=%s error=%s",
             common::current_request_id().c_str(), param.token_type.c_str(), e.what());
        throw_token_error(common::InternalErrorCode::DatabaseOperationFailed, "insert",
                          "database insert failed");
    }
}

const std::string& TokenRepository::hash_secret() const noexcept
{
    return m_hash_secret;
}

}  // namespace repository