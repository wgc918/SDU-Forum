#pragma once

#include <cstdint>
#include <string>

#include "auth/token_signer.h"
#include "config/app_config.h"
#include "repositories/token_repository.h"

namespace repository
{
class AdminAccountRepository;
class TokenRepository;
}  // namespace repository

namespace infra
{
struct JwtConfig;
}

namespace admin::service
{

/// 管理员认证服务的数据传输对象：仅承载输入/输出数据契约，不含业务逻辑
namespace dto
{

/// 登录请求
struct LoginRequest
{
    std::string admin_id;  ///< 必填：管理员登录账号
    std::string password;  ///< 必填：登录密码
};

/// 登出请求
struct LogoutRequest
{
    std::string access_token;   ///< 必填：待吊销的 access token
    std::string refresh_token;  ///< 必填：待吊销的 refresh token
};

/// 刷新令牌请求
struct RefreshTokenRequest
{
    std::string refresh_token;  ///< 必填：当前 refresh token（用于吊销旧 refresh）
    std::string access_token;   ///< 必填：当前 access token（用于吊销旧 access）
};

/// 双 Token 响应：登录与刷新令牌共用的输出契约
struct AuthTokenResponse
{
    std::string admin_id;               ///< 管理员登录账号
    std::string access_token;           ///< 签发的 access token
    int64_t     access_token_exp = 0;   ///< access token 过期时间戳（秒）
    std::string refresh_token;          ///< 签发的 refresh token
    int64_t     refresh_token_exp = 0;  ///< refresh token 过期时间戳（秒）
};

}  // namespace dto

/// 管理员认证编排：密码校验 -> 双 Token 签发 / 刷新 / 吊销
class AdminAuthService
{
public:
    AdminAuthService(repository::AdminAccountRepository& account_repo,
                     repository::TokenRepository& token_repo, const infra::JwtConfig& jwt_config);

    /// @brief 登录：密码校验 -> 双 Token 签发
    /// @throws common::AppException
    dto::AuthTokenResponse login(const dto::LoginRequest& request);

    /// @brief 登出：吊销当前 access / refresh token
    /// @throws common::AppException
    void logout(const dto::LogoutRequest& request);

    /// @brief 刷新令牌：吊销旧令牌，按需轮换 refresh token
    /// @throws common::AppException
    dto::AuthTokenResponse refresh_token(const dto::RefreshTokenRequest& request);

private:
    repository::AdminAccountRepository& m_admin_account_repo;
    repository::TokenRepository&        m_token_repo;
    infra::TokenSigner                  m_access_signer;
    infra::TokenSigner                  m_refresh_signer;
    int64_t                             m_access_ttl_seconds;
    int64_t                             m_refresh_ttl_seconds;
};

}  // namespace admin::service
