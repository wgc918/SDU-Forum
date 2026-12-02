#pragma once

#include <drogon/HttpMiddleware.h>
#include <drogon/HttpRequest.h>
#include <drogon/drogon_callbacks.h>

#include "auth/token_signer.h"
#include "config/app_config.h"
#include "repositories/token_repository.h"

namespace middleware
{

/**
 * @brief JWT 鉴权中间件
 *
 * 验证 Authorization: Bearer <token>，校验签名、issuer 与有效期后，
 * 把 token 中的认证信息注入请求上下文。
 */
class AdminAuthMiddleware
{
public:
    AdminAuthMiddleware(const infra::JwtConfig& config, repository::TokenRepository& token_repo,
                        bool is_access);

    void invoke(const drogon::HttpRequestPtr& req, drogon::MiddlewareNextCallback&& next_cb,
                drogon::MiddlewareCallback&& mcb);

private:
    infra::TokenSigner           m_refresh_signer;
    infra::TokenSigner           m_access_signer;
    repository::TokenRepository& m_token_repo;
    bool                         m_is_access;  // ture 校验access_token ,否则校验refresh_token
};

class AdminAccessAuthMiddleware : public drogon::HttpMiddleware<AdminAccessAuthMiddleware, false>,
                                  public AdminAuthMiddleware
{
public:
    AdminAccessAuthMiddleware(const infra::JwtConfig&      config,
                              repository::TokenRepository& token_repo);

    void invoke(const drogon::HttpRequestPtr& req, drogon::MiddlewareNextCallback&& next_cb,
                drogon::MiddlewareCallback&& mcb) override;
};

class AdminRefreshAuthMiddleware : public drogon::HttpMiddleware<AdminRefreshAuthMiddleware, false>,
                                   public AdminAuthMiddleware
{
public:
    AdminRefreshAuthMiddleware(const infra::JwtConfig&      config,
                               repository::TokenRepository& token_repo);

    void invoke(const drogon::HttpRequestPtr& req, drogon::MiddlewareNextCallback&& next_cb,
                drogon::MiddlewareCallback&& mcb) override;
};

}  // namespace middleware
