#include "admin_auth_middleware.h"

#include <drogon/HttpRequest.h>
#include <drogon/drogon_callbacks.h>

#include <cctype>
#include <optional>
#include <utility>

#include "auth/token_signer.h"
#include "common/api_response.h"
#include "common/errors.h"
#include "common/request_context.h"
#include "config/app_config.h"
#include "log.h"
#include "repositories/token_repository.h"
#include "utils/utils.h"

namespace middleware
{

AdminAuthMiddleware::AdminAuthMiddleware(const infra::JwtConfig&      config,
                                         repository::TokenRepository& token_repo, bool is_access)
    : m_refresh_signer(config.admin_refresh_secret, config.issuer),
      m_access_signer(config.admin_access_secret, config.issuer),
      m_token_repo(token_repo),
      m_is_access(is_access)
{
}

void AdminAuthMiddleware::invoke(const drogon::HttpRequestPtr&    req,
                                 drogon::MiddlewareNextCallback&& next_cb,
                                 drogon::MiddlewareCallback&&     mcb)
{
    utils::BearerError bearer_error = utils::BearerError::None;
    auto               token = utils::parse_bearer(req->getHeader("authorization"), &bearer_error);
    if (!token)
    {
        LOGW("request_id=%s auth failed: reason=%s path=%s", common::current_request_id().c_str(),
             utils::bearer_error_message(bearer_error), req->path().c_str());
        mcb(common::error_response(common::ErrorCode::Unauthorized,
                                   utils::bearer_error_message(bearer_error)));
        return;
    }

    infra::TokenPayload payload;
    if (m_is_access)
    {
        if (m_token_repo.exist_token(
                utils::hmac_sha256_base64url(m_token_repo.hash_secret(), *token),
                infra::kAccessTokenType))
        {
            LOGW("request_id=%s old access token: path=%s", common::current_request_id().c_str(),
                 req->path().c_str());
            mcb(common::error_response(common::ErrorCode::Unauthorized, "the access token is old"));
            return;
        }
        payload = m_access_signer.verify(*token);
        if (payload.token_type != infra::kAccessTokenType || payload.aud != infra::kAdminAudience)
        {
            mcb(common::error_response(common::ErrorCode::Unauthorized, "invalid access token"));
            return;
        }
    }
    else
    {
        if (m_token_repo.exist_token(
                utils::hmac_sha256_base64url(m_token_repo.hash_secret(), *token),
                infra::kRefreshTokenType))
        {
            LOGW("request_id=%s old refresh token: path=%s", common::current_request_id().c_str(),
                 req->path().c_str());
            mcb(common::error_response(common::ErrorCode::Unauthorized,
                                       "the refresh token is old"));
            return;
        }
        payload = m_refresh_signer.verify(*token);
        if (payload.token_type != infra::kRefreshTokenType || payload.aud != infra::kAdminAudience)
        {
            mcb(common::error_response(common::ErrorCode::Unauthorized, "invalid refresh token"));
            return;
        }
    }

    /// request_id 已由 registerPreRoutingAdvice 统一注入
    common::request_ctx.user_id    = payload.sub;
    common::request_ctx.public_id  = "";
    common::request_ctx.role       = payload.role;
    common::request_ctx.account_id = 0;

    next_cb(std::move(mcb));
}

AdminAccessAuthMiddleware::AdminAccessAuthMiddleware(const infra::JwtConfig&      config,
                                                     repository::TokenRepository& token_repo)
    : AdminAuthMiddleware(config, token_repo, true)
{
}

void AdminAccessAuthMiddleware::invoke(const drogon::HttpRequestPtr&    req,
                                       drogon::MiddlewareNextCallback&& next_cb,
                                       drogon::MiddlewareCallback&&     mcb)
{
    AdminAuthMiddleware::invoke(req, std::move(next_cb), std::move(mcb));
}

AdminRefreshAuthMiddleware::AdminRefreshAuthMiddleware(const infra::JwtConfig&      config,
                                                       repository::TokenRepository& token_repo)
    : AdminAuthMiddleware(config, token_repo, false)
{
}

void AdminRefreshAuthMiddleware::invoke(const drogon::HttpRequestPtr&    req,
                                        drogon::MiddlewareNextCallback&& next_cb,
                                        drogon::MiddlewareCallback&&     mcb)
{
    AdminAuthMiddleware::invoke(req, std::move(next_cb), std::move(mcb));
}

}  // namespace middleware
