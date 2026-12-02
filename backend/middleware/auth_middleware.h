#pragma once

#include <drogon/HttpMiddleware.h>
#include <drogon/HttpRequest.h>
#include <drogon/drogon_callbacks.h>

#include "auth/token_signer.h"
#include "config/app_config.h"
#include "repositories/account_repository.h"
#include "repositories/token_repository.h"
#include "services/admin/ban_service.h"

namespace middleware
{

/**
 * @brief JWT 鉴权中间件
 *
 * 验证 Authorization: Bearer <token>，校验签名、issuer 与有效期后，
 * 把 token 中的认证信息注入请求上下文。
 */
class AuthMiddleware
{
public:
    AuthMiddleware(const infra::JwtConfig& config, repository::TokenRepository& token_repo,
                   repository::AccountRepository& account_repo,
                   admin::service::BanService& ban_service, bool is_access);

    void invoke(const drogon::HttpRequestPtr& req, drogon::MiddlewareNextCallback&& next_cb,
                drogon::MiddlewareCallback&& mcb);

private:
    infra::TokenSigner             m_refresh_signer;
    infra::TokenSigner             m_access_signer;
    repository::TokenRepository&   m_token_repo;
    repository::AccountRepository& m_account_repo;
    admin::service::BanService&    m_ban_service;
    bool                           m_is_access;  // ture 校验access_token ,否则校验refresh_token
};

class AccessAuthMiddleware : public drogon::HttpMiddleware<AccessAuthMiddleware, false>,
                             public AuthMiddleware
{
public:
    AccessAuthMiddleware(const infra::JwtConfig& config, repository::TokenRepository& token_repo,
                         repository::AccountRepository& account_repo,
                         admin::service::BanService&    ban_service);

    void invoke(const drogon::HttpRequestPtr& req, drogon::MiddlewareNextCallback&& next_cb,
                drogon::MiddlewareCallback&& mcb) override;
};

class RefreshAuthMiddleware : public drogon::HttpMiddleware<RefreshAuthMiddleware, false>,
                              public AuthMiddleware
{
public:
    RefreshAuthMiddleware(const infra::JwtConfig& config, repository::TokenRepository& token_repo,
                          repository::AccountRepository& account_repo,
                          admin::service::BanService&    ban_service);

    void invoke(const drogon::HttpRequestPtr& req, drogon::MiddlewareNextCallback&& next_cb,
                drogon::MiddlewareCallback&& mcb) override;
};

}  // namespace middleware
