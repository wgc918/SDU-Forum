#pragma once

#include <cstdint>
#include <string>

#include "auth/token_signer.h"
#include "config/app_config.h"
#include "services/admin/ban_service.h"

namespace repository
{
class AccountRepository;
class TokenRepository;
}  // namespace repository

namespace infra
{
struct JwtConfig;
}

namespace service
{

/// 认证服务的数据传输对象：仅承载输入/输出数据契约，不含业务逻辑
namespace dto
{

/// 登录请求
struct LoginRequest
{
    std::string user_id;   ///< 必填：登录账号
    std::string password;  ///< 必填：登录密码
};

/// 注册请求
struct SignUpRequest
{
    std::string user_id;   ///< 必填：注册账号
    std::string password;  ///< 必填：注册密码
};

/// 登出请求
struct LogoutRequest
{
    std::string refresh_token;  ///< 必填：待吊销的 refresh token
    std::string access_token;   ///< 必填：待吊销的 access token
};

/// 刷新令牌请求
struct RefreshTokenRequest
{
    uint64_t    id;
    std::string refresh_token;  ///< 必填：当前 refresh token（用于吊销旧 refresh）
    std::string access_token;   ///< 必填：当前 access token（用于吊销旧 access）
};

/// 注销账号请求
struct LogoffRequest
{
    uint64_t    id;             ///< 必填：待注销账号主键id
    std::string refresh_token;  ///< 必填：当前 refresh token（用于吊销旧 refresh）
    std::string access_token;   ///< 必填：当前 access token（用于吊销旧 access）
};

/// 双 Token 响应：登录与刷新令牌共用的输出契约
struct AuthTokenResponse
{
    std::string public_id;              ///< 账号公开标识
    std::string access_token;           ///< 签发的 access token
    int64_t     access_token_exp = 0;   ///< access token 过期时间戳（秒）
    std::string refresh_token;          ///< 签发的 refresh token
    int64_t     refresh_token_exp = 0;  ///< refresh token 过期时间戳（秒）
};

/// 注册响应
struct SignUpResponse
{
    std::string public_id;  ///< 新建账号的公开标识
};

}  // namespace dto

class AuthService
{
public:
    AuthService(repository::AccountRepository& account, repository::TokenRepository& token,
                admin::service::BanService& ban_service, const infra::JwtConfig& jwt_config);

    /// @throws common::AppException
    dto::AuthTokenResponse login(const dto::LoginRequest& request);

    /// @brief 注册新账号

    /// @throws common::AppException
    dto::SignUpResponse signUp(const dto::SignUpRequest& request);

    /// @brief 登出：吊销当前 access / refresh token
    /// @throws common::AppException
    void logout(const dto::LogoutRequest& request);

    /// @brief 刷新 token
    /// @throws common::AppException
    dto::AuthTokenResponse refresh_token(const dto::RefreshTokenRequest& request);

    /// @brief 注销账号
    /// @throws common::AppException
    void logoff(const dto::LogoffRequest& request);

private:
    repository::AccountRepository& m_account_repo;
    repository::TokenRepository&   m_token_repo;
    admin::service::BanService&    m_ban_service;
    infra::TokenSigner             m_access_signer;
    infra::TokenSigner             m_refresh_signer;
    int64_t                        m_access_ttl_seconds;
    int64_t                        m_refresh_ttl_seconds;
};

}  // namespace service
