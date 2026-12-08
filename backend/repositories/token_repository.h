#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "repositories/connection_provider.h"
#include "repositories/repository.h"

namespace repository
{

struct TokenRecord
{
    uint64_t    id;
    std::string token_hash;
    std::string token_type;
    Timestamp   revoked_at;
    Timestamp   expires_at;
};

struct TokenStoreConfig
{
    std::string refresh_token_table;
    std::string hash_secret;
    int         refresh_ttl_s = 0;
    int         access_ttl_s  = 0;
};

struct InsertTokenParams
{
    std::string token_hash;
    std::string token_type;
    Timestamp   expires_at;
};

/// @brief token 持久化与缓存仓库
/// @details
///     refresh_token 写入数据库以便审计，access_token 写入 Redis。
///     通过连接提供者接口获取连接，便于替换为测试替身。
class TokenRepository
{
public:
    /// @brief 构造 token 仓库
    /// @param db_provider 数据库连接提供者
    /// @param cache_provider 缓存连接提供者
    /// @param config token 存储配置
    TokenRepository(IDbConnectionProvider& db_provider, ICacheConnectionProvider& cache_provider,
                    const TokenStoreConfig& config);

    //---------------- 查询 ----------------------

    /// @throws common::AppException 数据库不可用
    bool exist_token(const std::string& token_hash, const std::string& token_type);

    //---------------- 写入 ----------------------

    /// @throws common::AppException 数据库不可用
    bool insert_token(const InsertTokenParams& param);

    const std::string& hash_secret() const noexcept;

private:
    IDbConnectionProvider&    m_db_provider;     ///< 数据库连接提供者
    ICacheConnectionProvider& m_cache_provider;  ///< 缓存连接提供者
    std::string               m_token_table;
    std::string               m_hash_secret;
    int                       m_refresh_ttl_s;
    int                       m_access_ttl_s;
};
}  // namespace repository